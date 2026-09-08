#pragma once

#include "mm/book.hpp"
#include "mm/event.hpp"

#include <cstdint>
#include <vector>

namespace mm {

// The single channel through which a strategy learns anything about the
// market. This is the no-lookahead enforcement mechanism: MarketView is a
// plain value type (copying it copies only a timestamp and a small POD
// book snapshot) with a *private* constructor, so only Replay -- its
// friend -- can ever build one. A strategy cannot construct a MarketView
// with a fabricated future timestamp, and it cannot reach the underlying
// event vector through this object because it holds no reference to it at
// all: there is nothing in the type to call that would return a future
// event. Strategy code that tries to do so simply has no API surface for
// it and fails to compile.
class MarketView {
public:
    std::int64_t now_ns() const noexcept { return now_ns_; }
    const BookState& book() const noexcept { return book_; }

private:
    MarketView(std::int64_t now_ns, BookState book) : now_ns_(now_ns), book_(book) {}
    std::int64_t now_ns_;
    BookState book_;
    friend class Replay;
};

// A strategy's desired two-sided quote as of the event it just observed.
// `active=false` means "not quoting right now" (e.g. flattened at the end
// of the session, or withdrawn by VolGuardQuoter -- see quoter.hpp).
struct QuoteAction {
    bool active = false;
    double bid_px = 0.0, bid_qty = 0.0;
    double ask_px = 0.0, ask_qty = 0.0;
};

// Implemented by every quoting policy (see quoter.hpp) and by anything
// else that wants to observe the replay (e.g. a recording/audit strategy
// in tests). `event` is passed *by value* -- a copy, never a reference
// into Replay-owned storage -- for the same reason MarketView carries no
// vector reference: there must be no reachable handle to anything but the
// current and past state.
class Quoter {
public:
    virtual ~Quoter() = default;
    virtual QuoteAction on_event(const MarketView& view, Event event, double inventory) = 0;
};

// Drives a single-pass, event-driven loop over a pre-loaded event stream.
// Deterministic: the same events and the same quoter produce the same
// sequence of on_event calls and the same sequence of returned
// QuoteActions, every time, on any run.
//
// Section 2 scope: this class only proves and tests the no-lookahead and
// determinism properties (see test_replay.cpp) by driving `quoter` and
// exposing the book state as it evolves. Fill simulation, inventory risk
// limits, and P&L/metrics collection are layered on top of this same loop
// in later sections (fill_model.hpp / risk.hpp / metrics.hpp) rather than
// changing it.
class Replay {
public:
    explicit Replay(std::vector<Event> events) : events_(std::move(events)) {}

    // Throws std::runtime_error -- loudly, not a silent skip -- if the
    // event stream is ever found to be non-monotonic in timestamp. This is
    // the harness-level backstop for the no-lookahead guarantee: even if
    // some future change to the data pipeline ever produced an
    // out-of-order file, replay would refuse to run it rather than quietly
    // handing a strategy a MarketView that misrepresents "now".
    void run(Quoter& quoter);

    const BookState& book() const noexcept { return book_; }
    const std::vector<Event>& events() const noexcept { return events_; }

private:
    std::vector<Event> events_;
    BookState book_;
};

} // namespace mm
