#pragma once

#include "mm/fill_model.hpp"
#include "mm/replay.hpp"

#include <algorithm>
#include <cmath>

namespace mm {

struct RiskConfig {
    double max_abs_inventory = 0.05;

    // Upper bound on the quantity any single QuoteAction from the wrapped
    // quoter could ever offer on one side (i.e. >= every QuoterConfig::
    // order_qty in use). This is the safety margin that makes the "never
    // breached by even one unit" guarantee hold up against quote latency:
    // a quote is clamped against *current* inventory at submission time,
    // but (with latency > 0) does not take effect until later, during
    // which a fill on the *other* side could move inventory by up to one
    // more order. Reserving max_order_qty of headroom below the true cap
    // absorbs exactly that worst case. See mm/README.md "Risk".
    double max_order_qty = 0.01;
};

// Wraps any Quoter and enforces a hard maximum absolute inventory. Clamps
// each side's quoted quantity so that no single resulting fill can push
// |inventory| past max_abs_inventory -- which, at the limit, naturally
// reduces to one-sided quoting in the direction that reduces the
// position, since the increasing side's safe quantity clamps to exactly
// zero. This is a decorator, not a different code path: it composes with
// any of the four policies in quoter.hpp unchanged.
class RiskManagedQuoter : public Quoter {
public:
    RiskManagedQuoter(Quoter& inner, RiskConfig cfg) : inner_(inner), cfg_(cfg) {}

    QuoteAction on_event(const MarketView& view, Event event, double inventory) override {
        QuoteAction a = inner_.on_event(view, event, inventory);
        if (!a.active) {
            return a;
        }

        // Effective headroom already nets out the safety margin, so both
        // bounds below are the true worst-case-safe quantities, not just
        // the naive ones.
        const double headroom = cfg_.max_abs_inventory - cfg_.max_order_qty;
        const double max_safe_bid_qty = std::max(0.0, headroom - inventory);
        const double max_safe_ask_qty = std::max(0.0, headroom + inventory);

        a.bid_qty = std::min(a.bid_qty, max_safe_bid_qty);
        a.ask_qty = std::min(a.ask_qty, max_safe_ask_qty);
        return a;
    }

private:
    Quoter& inner_;
    RiskConfig cfg_;
};

// The actual, unconditional enforcement point for "inventory never
// breaches the limit by even one unit": clamps a fill's quantity so that
// applying it cannot push |inventory| past max_abs_inventory, given
// inventory exactly as it stood immediately before this fill.
//
// RiskManagedQuoter above clamps *quote sizes* at submission time, which
// is necessary (it is what produces the observable one-sided-at-the-limit
// quoting behavior) but not sufficient on its own: with latency > 0, a
// quote is sized against inventory as it stood up to `latency` in the
// past, and a resting order sized that way can still be live -- and get
// filled -- after inventory has since moved further from fills on other
// orders. Submission-time clamping cannot see that drift; only a check
// applied at the moment a fill actually happens, against inventory as it
// truly is *right then*, can be unconditional rather than a best effort.
// The driver (mm/src/main.cpp) must call this on every Fill, using the
// running true inventory, before applying it -- see mm/README.md "Risk"
// and mm/tests/test_invariants.cpp for the full-replay proof this holds.
inline Fill clamp_fill_to_limit(Fill fill, double inventory_before, double max_abs_inventory) {
    const double signed_qty = fill.is_buy ? fill.qty : -fill.qty;
    const double inventory_after = inventory_before + signed_qty;
    if (fill.is_buy && inventory_after > max_abs_inventory) {
        fill.qty = std::max(0.0, max_abs_inventory - inventory_before);
    } else if (!fill.is_buy && inventory_after < -max_abs_inventory) {
        fill.qty = std::max(0.0, inventory_before + max_abs_inventory);
    }
    return fill;
}

// Closes out any remaining inventory at a given (prevailing) mid price --
// used at the end of a replay session, when a strategy can no longer wait
// out the queue for a passive fill and must cross the spread to flatten.
// Returns the closing trade as an ordinary Fill (is_buy=true, i.e. buying
// back a short; is_buy=false, i.e. selling off a long) so it flows through
// the exact same P&L accounting as any other fill in metrics.hpp -- the
// cost of flattening is booked, never hidden or special-cased.
inline Fill flatten_at_mid(double inventory, double mid, std::int64_t ts_ns) {
    Fill f;
    f.ts_ns = ts_ns;
    f.is_buy = (inventory < 0.0);
    f.px = mid;
    f.qty = std::fabs(inventory);
    f.mid_at_fill = mid;
    return f;
}

} // namespace mm
