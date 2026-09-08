#include "mm/replay.hpp"
#include "test_utils.hpp"

#include <cstdint>
#include <stdexcept>
#include <type_traits>
#include <vector>

using namespace mm;
using testutils::check;

namespace {

Event make_quote(std::int64_t ts_ns, std::int64_t seq, double bid, double ask) {
    Event e;
    e.ts_ns = ts_ns;
    e.seq = seq;
    e.type = EventType::Quote;
    e.bid_px = bid;
    e.bid_qty = 1.0;
    e.ask_px = ask;
    e.ask_qty = 1.0;
    return e;
}

Event make_trade(std::int64_t ts_ns, std::int64_t seq, double px, bool is_buyer_maker) {
    Event e;
    e.ts_ns = ts_ns;
    e.seq = seq;
    e.type = EventType::Trade;
    e.trade_px = px;
    e.trade_qty = 0.5;
    e.is_buyer_maker = is_buyer_maker;
    return e;
}

// Records exactly what it was handed through the sanctioned Quoter
// interface: (now_ns, book snapshot, event) for every call. Two runs of
// the same Replay over the same events must produce identical logs -- this
// is the determinism check -- and every logged now_ns must equal that
// call's event timestamp -- this is the no-lookahead check, verified via
// the only channel a real strategy has.
class RecordingQuoter : public Quoter {
public:
    struct Seen {
        std::int64_t view_now_ns;
        double view_bid, view_ask;
        std::int64_t event_ts_ns;
        std::int64_t event_seq;
    };

    QuoteAction on_event(const MarketView& view, Event event, double /*inventory*/) override {
        Seen s;
        s.view_now_ns = view.now_ns();
        s.view_bid = view.book().bid_px;
        s.view_ask = view.book().ask_px;
        s.event_ts_ns = event.ts_ns;
        s.event_seq = event.seq;
        log.push_back(s);
        return QuoteAction{};
    }

    std::vector<Seen> log;
};

// Demonstrates the realistic "attack": a strategy author who, entirely
// outside the sanctioned Quoter contract, keeps their own reference to
// the full event vector (e.g. obtained from Replay::events(), which is
// legitimately public for post-hoc metrics/markout computation -- see
// metrics.hpp -- and therefore cannot be hidden from application code in
// general). This is not something the type system can prevent in C++: a
// misbehaving strategy can always do its own independent, out-of-band
// I/O. What the harness actually guarantees -- checked below -- is that
// the sanctioned (view, event) parameters *themselves* never carry that
// information, regardless of what a strategy separately holds.
class CheatingQuoter : public Quoter {
public:
    explicit CheatingQuoter(const std::vector<Event>& all_events) : all_events_(all_events) {}

    QuoteAction on_event(const MarketView& view, Event event, double /*inventory*/) override {
        const auto next_index = static_cast<std::size_t>(event.seq) + 1;
        if (next_index < all_events_.size()) {
            // A real cheat would use this to trade with perfect foresight.
            peeked_future_ts.push_back(all_events_[next_index].ts_ns);
        }
        // The point under test: even holding this side-channel, the
        // contract's own `view` still only ever reports the current clock.
        contract_now_ns.push_back(view.now_ns());
        return QuoteAction{};
    }

    std::vector<std::int64_t> peeked_future_ts;
    std::vector<std::int64_t> contract_now_ns;

private:
    const std::vector<Event>& all_events_;
};

} // namespace

int main() {
    const std::vector<Event> events = {
        make_quote(100, 0, 99.0, 101.0),
        make_quote(200, 1, 99.5, 100.5),
        make_trade(200, 2, 100.5, false),
        make_quote(350, 3, 99.0, 101.0),
        make_trade(500, 4, 99.0, true),
        make_quote(500, 5, 98.5, 100.0),
    };

    // --- Structural (compile-time) no-lookahead enforcement ---------------
    // MarketView's constructor is private with `friend class Replay`, so it
    // is not constructible from outside Replay. This is checked here, not
    // just asserted in a comment: if this ever regressed (e.g. someone
    // "simplified" MarketView by making the constructor public), this
    // static_assert would fail the build -- the type system rejects a
    // fabricated/future MarketView by refusing to compile one.
    static_assert(!std::is_constructible<MarketView, std::int64_t, BookState>::value,
                  "MarketView must not be constructible outside Replay -- "
                  "this is the no-lookahead guarantee's structural enforcement");

    // --- Determinism --------------------------------------------------
    {
        Replay r1(events);
        Replay r2(events);
        RecordingQuoter q1, q2;
        r1.run(q1);
        r2.run(q2);

        check(q1.log.size() == events.size(), "recorded one callback per event");
        bool identical = (q1.log.size() == q2.log.size());
        for (std::size_t i = 0; identical && i < q1.log.size(); ++i) {
            identical = identical &&
                        q1.log[i].view_now_ns == q2.log[i].view_now_ns &&
                        q1.log[i].view_bid == q2.log[i].view_bid &&
                        q1.log[i].view_ask == q2.log[i].view_ask &&
                        q1.log[i].event_ts_ns == q2.log[i].event_ts_ns &&
                        q1.log[i].event_seq == q2.log[i].event_seq;
        }
        check(identical, "two runs over identical input produce bit-identical callback logs");
    }

    // --- No lookahead, checked through the sanctioned interface --------
    {
        Replay r(events);
        RecordingQuoter q;
        r.run(q);

        bool clock_never_ahead = true;
        bool book_never_ahead = true;
        double sim_bid = 0.0, sim_ask = 0.0;
        for (std::size_t i = 0; i < q.log.size(); ++i) {
            clock_never_ahead = clock_never_ahead && (q.log[i].view_now_ns == q.log[i].event_ts_ns);
            // Independently replay the same book-update rule the test
            // applies here, and require the callback saw exactly that --
            // never a later quote pulled forward.
            if (events[i].type == EventType::Quote) {
                sim_bid = events[i].bid_px;
                sim_ask = events[i].ask_px;
            }
            book_never_ahead =
                book_never_ahead && (q.log[i].view_bid == sim_bid) && (q.log[i].view_ask == sim_ask);
        }
        check(clock_never_ahead, "MarketView.now_ns() always equals the current event's own timestamp");
        check(book_never_ahead, "MarketView.book() never reflects a later quote than the current event");
    }

    // --- The deliberately cheating strategy: the *contract* still holds --
    {
        Replay r(events);
        CheatingQuoter cheater(events);
        r.run(cheater);

        check(cheater.peeked_future_ts.size() == events.size() - 1,
              "cheating strategy successfully peeked ahead via its own out-of-band reference "
              "(demonstrating the realistic attack surface this harness does not claim to close)");

        bool contract_never_leaked_future = true;
        for (std::size_t i = 0; i < cheater.contract_now_ns.size(); ++i) {
            contract_never_leaked_future =
                contract_never_leaked_future && (cheater.contract_now_ns[i] == events[i].ts_ns);
        }
        check(contract_never_leaked_future,
              "even for a cheating strategy, the sanctioned view/event parameters themselves "
              "never carry future information -- only an independent, out-of-band reference does");
    }

    // --- Runtime backstop: a non-monotonic stream is rejected loudly ---
    {
        std::vector<Event> corrupted = events;
        std::swap(corrupted[2], corrupted[3]); // ts 350 now appears before ts 200

        Replay r(corrupted);
        RecordingQuoter q;
        bool threw = false;
        try {
            r.run(q);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        check(threw, "Replay::run rejects a non-monotonic event stream (fails loudly, not silently)");
    }

    return testutils::report("test_replay");
}
