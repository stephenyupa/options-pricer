#pragma once

#include "mm/book.hpp"
#include "mm/event.hpp"
#include "mm/replay.hpp"

#include <cstdint>
#include <deque>
#include <vector>

namespace mm {

struct FillModelConfig {
    // One-way quote-update latency. A quote revision issued at event time t
    // does not take effect until t + latency_ms; whatever was resting
    // before remains live (and fillable) for that whole window. This is
    // the single mechanism that generates adverse selection in this
    // backtester, and the parameter the latency sweep (Section 6) varies.
    double latency_ms = 0.0;
};

// A single completed fill, timestamped and priced for later markout
// analysis (Section 6).
struct Fill {
    std::int64_t ts_ns = 0;
    bool is_buy = false; // true: our bid was hit (we bought). false: our ask was lifted (we sold).
    double px = 0.0;
    double qty = 0.0;
    double mid_at_fill = 0.0;
    double time_in_queue_s = 0.0; // seconds between this side becoming active and this fill
};

// Simulates whether and how much of a resting quote executes, given only
// top-of-book (L1) data -- there is no real order in Binance's book, so
// this approximates the strategy's position in the queue at its quoted
// price rather than observing it directly.
//
// THIS IS DELIBERATELY COARSE, AND DELIBERATELY CONSERVATIVE ABOUT IT:
//   - A quote that joins the touch is assumed to join at the *back* of the
//     observed queue (the worst allowed position, never the front) --
//     never assumes better queue priority than is justified by the data.
//   - When the observed size at that price shrinks between updates with no
//     trade to explain the whole difference, the excess is attributed to
//     other participants cancelling, and the strategy's queue position
//     decays *proportionally* with the observed queue (a standard
//     queue-reactive approximation: if the visible queue shrinks by 30%,
//     assume the strategy's position within it also improves by 30%,
//     rather than assuming cancellations happen to occur entirely ahead of
//     or behind the strategy).
//   - A quote priced worse than the current top of book is treated as
//     unfillable until the market comes to it -- there is no depth data to
//     justify crediting a fill on a price level this model cannot see.
// See mm/README.md for the full discussion of where this is optimistic vs.
// conservative.
class FillModel {
public:
    explicit FillModel(FillModelConfig config);

    // Called whenever the (risk-adjusted) quoting policy produces a new
    // desired two-sided quote at `issue_ts_ns`. Enqueues it to take effect
    // at issue_ts_ns + latency; a resubmission identical to what is already
    // live or already pending on a side is a no-op, so re-affirming an
    // unchanged price does not reset that side's queue position.
    void submit(std::int64_t issue_ts_ns, const QuoteAction& action);

    // Advances any pending quote updates whose effective time has arrived,
    // updates queue-ahead estimates from the current book, and -- for
    // Trade events -- generates fills. Call once per replay event, after
    // the book has been updated for that event.
    std::vector<Fill> on_event(const Event& event, const BookState& book);

    // Cancels both sides immediately (no latency) and returns their
    // remaining size -- used to flatten/withdraw without waiting out a
    // latency window (see risk.hpp for the end-of-session flatten).
    void cancel_all();

    struct Side {
        bool active = false;
        double px = 0.0;
        double remaining_qty = 0.0;
        double queue_ahead = 0.0;
        double last_observed_qty = 0.0;
        bool at_touch = false;
        std::int64_t activated_ts_ns = 0; // when this resting order became live
    };
    const Side& bid() const noexcept { return bid_; }
    const Side& ask() const noexcept { return ask_; }

private:
    struct PendingUpdate {
        std::int64_t effective_ts_ns;
        bool active;
        double px;
        double qty;
    };

    static void apply_pending(std::deque<PendingUpdate>& pending, Side& side, std::int64_t now_ns);
    static void update_queue_from_book(Side& side, const BookState& book, bool is_bid_side);

    FillModelConfig config_;
    std::int64_t latency_ns_;

    Side bid_, ask_;
    std::deque<PendingUpdate> pending_bid_, pending_ask_;

    // Last *submitted* action per side, to suppress no-op resubmissions
    // (re-affirming an unchanged quote must not reset queue position).
    bool has_last_bid_ = false, has_last_ask_ = false;
    bool last_bid_active_ = false, last_ask_active_ = false;
    double last_bid_px_ = 0.0, last_bid_qty_ = 0.0;
    double last_ask_px_ = 0.0, last_ask_qty_ = 0.0;
};

} // namespace mm
