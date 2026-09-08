#pragma once

#include "mm/event.hpp"

namespace mm {

// Top-of-book (L1) state: this project replays Binance's bookTicker
// stream, which only ever gives best bid/ask -- there is no depth beyond
// the touch, so BookState deliberately models nothing beyond it.
struct BookState {
    double bid_px = 0.0, bid_qty = 0.0, ask_px = 0.0, ask_qty = 0.0;
    bool valid = false; // false until the first Quote event has been seen

    double mid() const noexcept { return 0.5 * (bid_px + ask_px); }
    double spread() const noexcept { return ask_px - bid_px; }

    void apply_quote(const Event& e) noexcept {
        bid_px = e.bid_px;
        bid_qty = e.bid_qty;
        ask_px = e.ask_px;
        ask_qty = e.ask_qty;
        valid = true;
    }
};

} // namespace mm
