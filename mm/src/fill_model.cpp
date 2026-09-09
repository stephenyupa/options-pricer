#include "mm/fill_model.hpp"

#include <algorithm>
#include <cmath>

namespace mm {

FillModel::FillModel(FillModelConfig config)
    : config_(config), latency_ns_(static_cast<std::int64_t>(config.latency_ms * 1e6)) {}

void FillModel::submit(std::int64_t issue_ts_ns, const QuoteAction& action) {
    const std::int64_t eff = issue_ts_ns + latency_ns_;

    const bool want_bid = action.active && action.bid_qty > 0.0;
    const bool bid_unchanged = has_last_bid_ && want_bid == last_bid_active_ &&
                                (!want_bid || (action.bid_px == last_bid_px_ &&
                                               action.bid_qty == last_bid_qty_));
    if (!bid_unchanged) {
        pending_bid_.push_back(PendingUpdate{eff, want_bid, action.bid_px, action.bid_qty});
        has_last_bid_ = true;
        last_bid_active_ = want_bid;
        last_bid_px_ = action.bid_px;
        last_bid_qty_ = action.bid_qty;
    }

    const bool want_ask = action.active && action.ask_qty > 0.0;
    const bool ask_unchanged = has_last_ask_ && want_ask == last_ask_active_ &&
                                (!want_ask || (action.ask_px == last_ask_px_ &&
                                               action.ask_qty == last_ask_qty_));
    if (!ask_unchanged) {
        pending_ask_.push_back(PendingUpdate{eff, want_ask, action.ask_px, action.ask_qty});
        has_last_ask_ = true;
        last_ask_active_ = want_ask;
        last_ask_px_ = action.ask_px;
        last_ask_qty_ = action.ask_qty;
    }
}

void FillModel::apply_pending(std::deque<PendingUpdate>& pending, Side& side, std::int64_t now_ns) {
    while (!pending.empty() && pending.front().effective_ts_ns <= now_ns) {
        const PendingUpdate u = pending.front();
        pending.pop_front();
        side.active = u.active;
        if (side.active) {
            side.px = u.px;
            side.remaining_qty = u.qty;
            side.activated_ts_ns = u.effective_ts_ns;
        } else {
            side.px = 0.0;
            side.remaining_qty = 0.0;
        }
        side.queue_ahead = 0.0;
        side.last_observed_qty = -1.0; // sentinel: (re-)seed on next queue update
        side.at_touch = false;
    }
}

void FillModel::update_queue_from_book(Side& side, const BookState& book, bool is_bid_side) {
    if (!side.active || !book.valid) {
        return;
    }
    const double touch_px = is_bid_side ? book.bid_px : book.ask_px;
    const double touch_qty = is_bid_side ? book.bid_qty : book.ask_qty;
    const bool better_than_touch = is_bid_side ? (side.px > touch_px) : (side.px < touch_px);
    const bool at_current_touch = (side.px == touch_px);

    if (better_than_touch) {
        // Strictly inside the observed touch: no one else is known to be
        // quoting here, so this is the new best price and the queue is
        // empty ahead of it.
        side.at_touch = true;
        side.queue_ahead = 0.0;
        side.last_observed_qty = 0.0;
    } else if (at_current_touch) {
        if (side.last_observed_qty < 0.0 || !side.at_touch) {
            // Just activated at this price, or the market just moved back
            // to meet it: join at the back of the currently observed queue.
            side.queue_ahead = touch_qty;
        } else if (side.last_observed_qty > 0.0 && touch_qty < side.last_observed_qty) {
            // Observed size shrank with no (yet-processed) trade to explain
            // it -- other participants cancelled. Decay the strategy's
            // queue position by the same proportion the visible queue
            // shrank, rather than assuming the cancellations happened
            // entirely ahead of (optimistic) or behind (pessimistic) it.
            const double ratio = touch_qty / side.last_observed_qty;
            side.queue_ahead *= ratio;
        }
        side.at_touch = true;
        side.last_observed_qty = touch_qty;
    } else {
        // Priced worse than the current touch: unobservable with L1-only
        // data, so treated as unfillable until the market comes to it.
        side.at_touch = false;
    }
}

std::vector<Fill> FillModel::on_event(const Event& event, const BookState& book) {
    apply_pending(pending_bid_, bid_, event.ts_ns);
    apply_pending(pending_ask_, ask_, event.ts_ns);
    update_queue_from_book(bid_, book, /*is_bid_side=*/true);
    update_queue_from_book(ask_, book, /*is_bid_side=*/false);

    std::vector<Fill> fills;
    if (event.type != EventType::Trade) {
        return fills;
    }

    // is_buyer_maker=true: the resting buyer was maker, so the aggressor
    // (taker) was the seller -- the trade hit the bid. false: the
    // aggressor was the buyer -- the trade lifted the ask.
    const bool hits_bid = event.is_buyer_maker;

    if (hits_bid && bid_.active && bid_.at_touch) {
        double fill_qty = 0.0;
        if (event.trade_qty > bid_.queue_ahead) {
            fill_qty = std::min(event.trade_qty - bid_.queue_ahead, bid_.remaining_qty);
            bid_.queue_ahead = 0.0;
        } else {
            bid_.queue_ahead -= event.trade_qty;
        }
        if (fill_qty > 0.0) {
            const double time_in_queue_s =
                static_cast<double>(event.ts_ns - bid_.activated_ts_ns) / 1e9;
            fills.push_back(
                Fill{event.ts_ns, /*is_buy=*/true, bid_.px, fill_qty, book.mid(), time_in_queue_s});
            bid_.remaining_qty -= fill_qty;
            if (bid_.remaining_qty <= 0.0) {
                bid_.active = false;
            }
        }
    } else if (!hits_bid && ask_.active && ask_.at_touch) {
        double fill_qty = 0.0;
        if (event.trade_qty > ask_.queue_ahead) {
            fill_qty = std::min(event.trade_qty - ask_.queue_ahead, ask_.remaining_qty);
            ask_.queue_ahead = 0.0;
        } else {
            ask_.queue_ahead -= event.trade_qty;
        }
        if (fill_qty > 0.0) {
            const double time_in_queue_s =
                static_cast<double>(event.ts_ns - ask_.activated_ts_ns) / 1e9;
            fills.push_back(
                Fill{event.ts_ns, /*is_buy=*/false, ask_.px, fill_qty, book.mid(), time_in_queue_s});
            ask_.remaining_qty -= fill_qty;
            if (ask_.remaining_qty <= 0.0) {
                ask_.active = false;
            }
        }
    }

    return fills;
}

void FillModel::cancel_all() {
    pending_bid_.clear();
    pending_ask_.clear();
    bid_ = Side{};
    ask_ = Side{};
    has_last_bid_ = false;
    has_last_ask_ = false;
}

} // namespace mm
