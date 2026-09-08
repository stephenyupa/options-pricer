#include "mm/fill_model.hpp"
#include "test_utils.hpp"

using namespace mm;
using testutils::check;
using testutils::check_near;

namespace {

Event make_quote(std::int64_t ts_ns, double bid, double ask) {
    Event e;
    e.ts_ns = ts_ns;
    e.type = EventType::Quote;
    e.bid_px = bid;
    e.bid_qty = 1.0;
    e.ask_px = ask;
    e.ask_qty = 1.0;
    return e;
}

Event make_quote_qty(std::int64_t ts_ns, double bid, double bid_qty, double ask) {
    Event e = make_quote(ts_ns, bid, ask);
    e.bid_qty = bid_qty;
    return e;
}

Event make_trade(std::int64_t ts_ns, double px, double qty, bool is_buyer_maker) {
    Event e;
    e.ts_ns = ts_ns;
    e.type = EventType::Trade;
    e.trade_px = px;
    e.trade_qty = qty;
    e.is_buyer_maker = is_buyer_maker;
    return e;
}

BookState book_of(double bid, double bid_qty, double ask, double ask_qty) {
    BookState b;
    b.bid_px = bid;
    b.bid_qty = bid_qty;
    b.ask_px = ask;
    b.ask_qty = ask_qty;
    b.valid = true;
    return b;
}

} // namespace

int main() {
    // --- A: a quote strictly inside the spread fills when a trade prints
    // through it ------------------------------------------------------
    {
        FillModel fm(FillModelConfig{/*latency_ms=*/0.0});
        const BookState book = book_of(99.0, 3.0, 101.0, 3.0);

        fm.submit(100, QuoteAction{/*active=*/true, /*bid_px=*/100.0, /*bid_qty=*/1.0,
                                    /*ask_px=*/105.0, /*ask_qty=*/1.0});
        auto f0 = fm.on_event(make_quote(100, 99.0, 101.0), book);
        check(f0.empty(), "no fill on a Quote event");
        check(fm.bid().at_touch && fm.bid().queue_ahead == 0.0,
              "a quote strictly better than the touch is alone at the front of the queue");

        auto f1 = fm.on_event(make_trade(150, 99.5, 0.3, /*is_buyer_maker=*/true), book);
        check(f1.size() == 1, "a trade printing through an inside-the-spread bid fills");
        if (f1.size() == 1) {
            check(f1[0].is_buy, "hit bid fill is a buy");
            check_near(f1[0].px, 100.0, 1e-12, "fill price is the quoted price");
            check_near(f1[0].qty, 0.3, 1e-12, "fill quantity matches the trade (no queue ahead)");
        }
    }

    // --- B: a quote outside the touch never fills, even against a trade
    // that prints (at the touch, not reaching this price) --------------
    {
        FillModel fm(FillModelConfig{/*latency_ms=*/0.0});
        const BookState book = book_of(99.0, 3.0, 101.0, 3.0);

        fm.submit(100, QuoteAction{true, 95.0, 1.0, 110.0, 1.0});
        fm.on_event(make_quote(100, 99.0, 101.0), book);
        check(!fm.bid().at_touch, "a bid priced worse than the touch is not treated as at-touch");

        auto f = fm.on_event(make_trade(150, 99.0, 1000.0, /*is_buyer_maker=*/true), book);
        check(f.empty(), "a quote outside the touch never fills, regardless of trade size");
        check_near(fm.bid().remaining_qty, 1.0, 1e-12, "unfilled quote keeps its full remaining size");
    }

    // --- C: latency -- the old quote stays live and fillable until its
    // replacement's effective time arrives ------------------------------
    {
        FillModel fm(FillModelConfig{/*latency_ms=*/50.0});
        const BookState book = book_of(99.0, 3.0, 101.0, 3.0);

        fm.submit(0, QuoteAction{true, 100.0, 1.0, 200.0, 1.0});          // v1, effective at 50ms
        fm.on_event(make_quote(0, 99.0, 101.0), book);
        check(!fm.bid().active, "quote is not live before its latency has elapsed");

        fm.submit(10'000'000, QuoteAction{true, 90.0, 1.0, 200.0, 1.0}); // v2, effective at 60ms
        fm.on_event(make_quote(10'000'000, 99.0, 101.0), book);
        check(!fm.bid().active, "still not live 10ms in, well before either effective time");

        fm.on_event(make_quote(50'000'000, 99.0, 101.0), book);
        check(fm.bid().active && fm.bid().px == 100.0,
              "at t=50ms, v1 (the first-submitted quote) is live -- not v2, which is still pending");

        auto f = fm.on_event(make_trade(55'000'000, 99.5, 0.4, /*is_buyer_maker=*/true), book);
        check(f.size() == 1 && f[0].px == 100.0,
              "a trade during the latency window fills against the stale (already-superseded) "
              "quote, not the one still in flight -- this is the adverse-selection mechanism");

        fm.on_event(make_quote(60'000'000, 99.0, 101.0), book);
        check(fm.bid().active && fm.bid().px == 90.0,
              "at t=60ms, v2 has taken effect and fully replaced v1 (including its size)");
        check(!fm.bid().at_touch, "v2's price (90) is worse than the touch (99), so it is unfillable");
    }

    // --- D: queue decay and the min(trade-after-queue, remaining) rule --
    {
        FillModel fm(FillModelConfig{/*latency_ms=*/0.0});

        fm.submit(0, QuoteAction{true, 100.0, 1.0, 200.0, 1.0});
        fm.on_event(make_quote_qty(0, 100.0, 10.0, 101.0), book_of(100.0, 10.0, 101.0, 3.0));
        check_near(fm.bid().queue_ahead, 10.0, 1e-12,
                   "joining an existing price level queues behind the full observed size");

        // Visible size shrinks 10 -> 5 with no intervening trade: inferred
        // cancellations, queue position decays proportionally (by half).
        fm.on_event(make_quote_qty(10, 100.0, 5.0, 101.0), book_of(100.0, 5.0, 101.0, 3.0));
        check_near(fm.bid().queue_ahead, 5.0, 1e-12,
                   "queue position decays proportionally when observed size shrinks");

        auto f1 = fm.on_event(make_trade(15, 100.0, 3.0, /*is_buyer_maker=*/true),
                               book_of(100.0, 5.0, 101.0, 3.0));
        check(f1.empty(), "a trade smaller than the remaining queue ahead does not fill us");
        check_near(fm.bid().queue_ahead, 2.0, 1e-12, "the trade consumes queue ahead first");

        auto f2 = fm.on_event(make_trade(16, 100.0, 5.0, /*is_buyer_maker=*/true),
                               book_of(100.0, 5.0, 101.0, 3.0));
        check(f2.size() == 1, "a trade large enough to exhaust the remaining queue fills us");
        if (f2.size() == 1) {
            check_near(f2[0].qty, 1.0, 1e-12,
                       "fill is min(trade size after consuming queue ahead [5-2=3], "
                       "remaining quote size [1.0]) = 1.0, not 3.0");
        }
        check(!fm.bid().active, "fully filled quote is no longer active");
    }

    return testutils::report("test_fills");
}
