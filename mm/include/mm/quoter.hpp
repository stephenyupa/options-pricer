#pragma once

#include "mm/book.hpp"
#include "mm/event.hpp"
#include "mm/replay.hpp"

#include <cstdint>
#include <deque>
#include <utility>

namespace mm {

// The two Avellaneda-Stoikov closed forms, as pure, stateless functions of
// exactly the inputs the brief names (mid/inventory/gamma/sigma/kappa/time
// remaining) -- extracted out of InventorySkewQuoter's reservation_price()
// and half_spread_delta() (which call these with their own rolling-window
// sigma/kappa estimates) specifically so they can be exposed unchanged
// through the C-linkage shim in mm/julia/csrc and cross-checked against an
// independent Julia reimplementation in mm/julia/as_reference.jl (Section
// 8) -- the same production code path, not a value re-derived by hand.
double as_reservation_price(double mid, double inventory, double gamma, double sigma,
                             double time_remaining_s) noexcept;
double as_optimal_half_spread(double gamma, double sigma, double kappa,
                               double time_remaining_s) noexcept;

// Every numeric knob used by any of the four policies below lives here --
// no magic numbers in the policy bodies themselves. Each policy only reads
// the subset relevant to it; see mm/README.md "Quoting policies" for how
// the defaults were chosen from this dataset's own statistics (mean
// spread, realized vol, trade-to-mid distance, trade intensity).
struct QuoterConfig {
    // SymmetricQuoter (baseline, used by every policy below it)
    double half_spread = 0.05; // fixed half-spread around mid, price units
    double order_qty = 0.01;   // quote size on each side

    // InventorySkewQuoter (Avellaneda-Stoikov)
    double gamma = 0.0001;            // risk aversion
    double session_length_s = 1800.0; // T: total session duration
    double sigma_window_s = 30.0;     // rolling window for realized vol (sigma)
    double sigma_floor = 0.05;        // fallback sigma (price units/sqrt-s) before the window fills
    double kappa_window_s = 60.0;     // rolling window for trade-distance kappa estimate
    double kappa_floor = 5.0;         // fallback kappa before enough trades are observed

    // ImbalanceTiltQuoter
    double imbalance_weight = 0.02;    // price tilt per unit order-flow imbalance, range [-1,1]
    double trade_flow_weight = 0.02;   // price tilt per unit short-horizon signed trade flow, range [-1,1]
    double trade_flow_window_s = 5.0;  // "short horizon" for signed trade flow

    // VolGuardQuoter
    double vol_guard_window_s = 5.0;        // short-horizon vol/intensity window
    double vol_widen_coeff = 1.0;           // extra half-spread per unit (short_sigma - baseline_sigma)
    double vol_withdraw_threshold = 3.0;    // withdraw when short-horizon sigma exceeds this
    double intensity_withdraw_threshold = 30.0; // withdraw when trades/sec exceeds this
};

// Baseline: fixed half-spread around the mid, no inventory response.
// Every other policy is measured against this one.
class SymmetricQuoter : public Quoter {
public:
    explicit SymmetricQuoter(QuoterConfig cfg) : cfg_(cfg) {}

    QuoteAction on_event(const MarketView& view, Event event, double inventory) override;

protected:
    QuoteAction make_quote(double bid_px, double ask_px, bool active = true) const;

    QuoterConfig cfg_;
};

// Avellaneda-Stoikov: quotes symmetrically around a reservation price that
// skews away from mid in proportion to inventory, with a half-spread that
// widens with risk aversion, volatility, and remaining time, and narrows
// with the market's own fill-intensity decay rate (kappa). See
// mm/README.md for the exact formulas and how sigma/kappa are estimated
// from rolling market data, and mm/julia/as_reference.jl for the
// independent cross-check of both closed forms (Section 8).
//
// Exposes reservation_price() / half_spread() / should_withdraw() as
// virtual hooks (a template-method pattern) specifically so
// ImbalanceTiltQuoter and VolGuardQuoter below can extend this policy by
// overriding only the piece they change, rather than duplicating the
// whole quoting formula -- this is what "strictly additive" means in
// practice here.
class InventorySkewQuoter : public SymmetricQuoter {
public:
    explicit InventorySkewQuoter(QuoterConfig cfg);

    QuoteAction on_event(const MarketView& view, Event event, double inventory) override;

protected:
    virtual double reservation_price(const MarketView& view, const Event& event,
                                      double inventory) const;
    virtual double half_spread_delta(const MarketView& view, const Event& event,
                                      double inventory) const;
    virtual bool should_withdraw(const MarketView& view, const Event& event, double inventory) const;

    // --- shared rolling-window market estimators, reused by the derived
    // policies below (ImbalanceTiltQuoter, VolGuardQuoter) -------------
    void update_estimators(const MarketView& view, const Event& event);
    double remaining_time_s(std::int64_t now_ns) const;
    double realized_sigma(std::int64_t now_ns, double window_s) const;
    double median_trade_distance(std::int64_t now_ns, double window_s) const; // linear scan + nth_element
    double estimate_kappa(std::int64_t now_ns) const;
    double order_flow_imbalance(const BookState& book) const;
    double signed_trade_flow_ratio(std::int64_t now_ns, double window_s) const;
    double trade_intensity(std::int64_t now_ns, double window_s) const;

private:
    struct TradeSample {
        std::int64_t ts_ns;
        double signed_qty;
        double abs_qty;
        double dist_from_mid;
    };

    bool session_start_set_ = false;
    std::int64_t session_start_ns_ = 0;

    bool has_last_mid_ = false;
    double last_mid_ = 0.0;
    std::deque<std::pair<std::int64_t, double>> mid_diff_history_; // (ts_ns, mid_i - mid_{i-1})

    std::deque<TradeSample> trade_history_; // trimmed to max_window_ns_; queried with std::nth_element

    std::int64_t max_window_ns_;
};

// Adds a tilt to the reservation price proportional to top-of-book order
// flow imbalance and short-horizon signed trade flow -- stepping away from
// the side that looks like it is about to run the strategy over. Strictly
// additive: reservation_price() calls the Avellaneda-Stoikov base price
// and adds the tilt; half_spread_delta() and should_withdraw() are
// inherited unchanged.
class ImbalanceTiltQuoter : public InventorySkewQuoter {
public:
    explicit ImbalanceTiltQuoter(QuoterConfig cfg) : InventorySkewQuoter(cfg) {}

protected:
    double reservation_price(const MarketView& view, const Event& event,
                              double inventory) const override;
};

// Adds short-horizon-volatility-driven spread widening and, past a
// threshold, full quote withdrawal. Strictly additive on
// ImbalanceTiltQuoter: reservation_price() is inherited unchanged;
// half_spread_delta() adds a widening term; should_withdraw() adds the
// vol/intensity trip conditions.
class VolGuardQuoter : public ImbalanceTiltQuoter {
public:
    explicit VolGuardQuoter(QuoterConfig cfg) : ImbalanceTiltQuoter(cfg) {}

protected:
    double half_spread_delta(const MarketView& view, const Event& event,
                              double inventory) const override;
    bool should_withdraw(const MarketView& view, const Event& event, double inventory) const override;
};

} // namespace mm
