#include "mm/quoter.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace mm {

// ---------------------------------------------------------------------
// Avellaneda-Stoikov closed forms (see quoter.hpp for why these are
// pulled out as free functions rather than inlined into
// InventorySkewQuoter's methods)
// ---------------------------------------------------------------------

double as_reservation_price(double mid, double inventory, double gamma, double sigma,
                             double time_remaining_s) noexcept {
    return mid - inventory * gamma * sigma * sigma * time_remaining_s;
}

double as_optimal_half_spread(double gamma, double sigma, double kappa,
                               double time_remaining_s) noexcept {
    return gamma * sigma * sigma * time_remaining_s +
           (2.0 / gamma) * std::log(1.0 + gamma / kappa);
}

// ---------------------------------------------------------------------
// SymmetricQuoter
// ---------------------------------------------------------------------

QuoteAction SymmetricQuoter::make_quote(double bid_px, double ask_px, bool active) const {
    QuoteAction a;
    a.active = active;
    a.bid_px = bid_px;
    a.bid_qty = cfg_.order_qty;
    a.ask_px = ask_px;
    a.ask_qty = cfg_.order_qty;
    return a;
}

QuoteAction SymmetricQuoter::on_event(const MarketView& view, Event /*event*/, double /*inventory*/) {
    if (!view.book().valid) {
        return QuoteAction{};
    }
    const double mid = view.book().mid();
    return make_quote(mid - cfg_.half_spread, mid + cfg_.half_spread);
}

// ---------------------------------------------------------------------
// InventorySkewQuoter (Avellaneda-Stoikov)
// ---------------------------------------------------------------------

InventorySkewQuoter::InventorySkewQuoter(QuoterConfig cfg) : SymmetricQuoter(cfg) {
    const double max_window_s =
        std::max({cfg_.sigma_window_s, cfg_.kappa_window_s, cfg_.trade_flow_window_s,
                  cfg_.vol_guard_window_s});
    max_window_ns_ = static_cast<std::int64_t>(max_window_s * 1e9);
}

void InventorySkewQuoter::update_estimators(const MarketView& view, const Event& event) {
    if (!session_start_set_) {
        session_start_set_ = true;
        session_start_ns_ = event.ts_ns;
    }

    if (event.type == EventType::Quote && view.book().valid) {
        const double mid = view.book().mid();
        if (has_last_mid_) {
            mid_diff_history_.push_back({event.ts_ns, mid - last_mid_});
        }
        last_mid_ = mid;
        has_last_mid_ = true;
    } else if (event.type == EventType::Trade) {
        const double mid = view.book().valid ? view.book().mid() : event.trade_px;
        const double signed_qty = event.is_buyer_maker ? -event.trade_qty : event.trade_qty;
        const double dist = std::fabs(event.trade_px - mid);
        trade_history_.push_back(TradeSample{event.ts_ns, signed_qty, event.trade_qty, dist});
    }

    const std::int64_t cutoff = event.ts_ns - max_window_ns_;
    while (!mid_diff_history_.empty() && mid_diff_history_.front().first < cutoff) {
        mid_diff_history_.pop_front();
    }
    while (!trade_history_.empty() && trade_history_.front().ts_ns < cutoff) {
        trade_history_.pop_front();
    }
}

double InventorySkewQuoter::remaining_time_s(std::int64_t now_ns) const {
    const double elapsed_s = static_cast<double>(now_ns - session_start_ns_) / 1e9;
    return std::max(0.0, cfg_.session_length_s - elapsed_s);
}

double InventorySkewQuoter::realized_sigma(std::int64_t now_ns, double window_s) const {
    const std::int64_t cutoff = now_ns - static_cast<std::int64_t>(window_s * 1e9);
    double sumsq = 0.0;
    std::int64_t first_ts = -1, last_ts = -1;
    for (const auto& p : mid_diff_history_) {
        if (p.first < cutoff) {
            continue;
        }
        if (first_ts < 0) {
            first_ts = p.first;
        }
        last_ts = p.first;
        sumsq += p.second * p.second;
    }
    if (first_ts < 0 || last_ts <= first_ts) {
        return cfg_.sigma_floor;
    }
    const double span_s = static_cast<double>(last_ts - first_ts) / 1e9;
    return std::sqrt(sumsq / span_s);
}

double InventorySkewQuoter::median_trade_distance(std::int64_t now_ns, double window_s) const {
    const std::int64_t cutoff = now_ns - static_cast<std::int64_t>(window_s * 1e9);
    std::vector<double> dists;
    dists.reserve(trade_history_.size());
    for (const auto& t : trade_history_) {
        if (t.ts_ns >= cutoff) {
            dists.push_back(t.dist_from_mid);
        }
    }
    if (dists.empty()) {
        return -1.0; // sentinel: no data
    }
    const std::size_t mid_idx = dists.size() / 2;
    std::nth_element(dists.begin(), dists.begin() + static_cast<std::ptrdiff_t>(mid_idx), dists.end());
    return dists[mid_idx];
}

double InventorySkewQuoter::estimate_kappa(std::int64_t now_ns) const {
    // kappa is estimated as the reciprocal of the rolling *median*
    // observed trade-to-mid distance: treating that empirical distance
    // distribution as approximately exponential (the standard
    // fill-intensity decay assumption -- lambda(delta) = A*exp(-kappa*
    // delta)) and using the median, rather than the mean, as the location
    // estimate for its scale. The mean is heavily dragged by the
    // occasional large, aggressive print that walks well past the touch;
    // the median is not, and empirically on this dataset the mean
    // (~$0.44) and median (~$0.05) differ by almost 9x. This is a
    // simplification of the full log-linear intensity regression used in
    // the original literature -- see mm/README.md.
    const double median_dist = median_trade_distance(now_ns, cfg_.kappa_window_s);
    if (median_dist <= 0.0) {
        return cfg_.kappa_floor;
    }
    return 1.0 / median_dist;
}

double InventorySkewQuoter::order_flow_imbalance(const BookState& book) const {
    const double total = book.bid_qty + book.ask_qty;
    if (!book.valid || total <= 0.0) {
        return 0.0;
    }
    return (book.bid_qty - book.ask_qty) / total;
}

double InventorySkewQuoter::signed_trade_flow_ratio(std::int64_t now_ns, double window_s) const {
    const std::int64_t cutoff = now_ns - static_cast<std::int64_t>(window_s * 1e9);
    double signed_sum = 0.0, abs_sum = 0.0;
    for (const auto& t : trade_history_) {
        if (t.ts_ns < cutoff) {
            continue;
        }
        signed_sum += t.signed_qty;
        abs_sum += t.abs_qty;
    }
    if (abs_sum <= 0.0) {
        return 0.0;
    }
    return signed_sum / abs_sum;
}

double InventorySkewQuoter::trade_intensity(std::int64_t now_ns, double window_s) const {
    if (window_s <= 0.0) {
        return 0.0;
    }
    const std::int64_t cutoff = now_ns - static_cast<std::int64_t>(window_s * 1e9);
    std::int64_t count = 0;
    for (const auto& t : trade_history_) {
        if (t.ts_ns >= cutoff) {
            ++count;
        }
    }
    return static_cast<double>(count) / window_s;
}

double InventorySkewQuoter::reservation_price(const MarketView& view, const Event& /*event*/,
                                               double inventory) const {
    const double mid = view.book().mid();
    const double sigma = realized_sigma(view.now_ns(), cfg_.sigma_window_s);
    const double T_minus_t = remaining_time_s(view.now_ns());
    return as_reservation_price(mid, inventory, cfg_.gamma, sigma, T_minus_t);
}

double InventorySkewQuoter::half_spread_delta(const MarketView& view, const Event& /*event*/,
                                               double /*inventory*/) const {
    const double sigma = realized_sigma(view.now_ns(), cfg_.sigma_window_s);
    const double kappa = estimate_kappa(view.now_ns());
    const double T_minus_t = remaining_time_s(view.now_ns());
    return as_optimal_half_spread(cfg_.gamma, sigma, kappa, T_minus_t);
}

bool InventorySkewQuoter::should_withdraw(const MarketView& /*view*/, const Event& /*event*/,
                                           double /*inventory*/) const {
    return false;
}

QuoteAction InventorySkewQuoter::on_event(const MarketView& view, Event event, double inventory) {
    update_estimators(view, event);
    if (!view.book().valid) {
        return QuoteAction{};
    }
    if (should_withdraw(view, event, inventory)) {
        return QuoteAction{};
    }
    const double r = reservation_price(view, event, inventory);
    const double delta = half_spread_delta(view, event, inventory);
    return make_quote(r - delta, r + delta);
}

// ---------------------------------------------------------------------
// ImbalanceTiltQuoter
// ---------------------------------------------------------------------

double ImbalanceTiltQuoter::reservation_price(const MarketView& view, const Event& event,
                                               double inventory) const {
    const double base_r = InventorySkewQuoter::reservation_price(view, event, inventory);
    const double imbalance = order_flow_imbalance(view.book());
    const double flow = signed_trade_flow_ratio(view.now_ns(), cfg_.trade_flow_window_s);
    const double tilt = cfg_.imbalance_weight * imbalance + cfg_.trade_flow_weight * flow;
    return base_r + tilt;
}

// ---------------------------------------------------------------------
// VolGuardQuoter
// ---------------------------------------------------------------------

double VolGuardQuoter::half_spread_delta(const MarketView& view, const Event& event,
                                          double inventory) const {
    const double base_delta = ImbalanceTiltQuoter::half_spread_delta(view, event, inventory);
    const double short_sigma = realized_sigma(view.now_ns(), cfg_.vol_guard_window_s);
    const double baseline_sigma = realized_sigma(view.now_ns(), cfg_.sigma_window_s);
    const double excess = std::max(0.0, short_sigma - baseline_sigma);
    return base_delta + cfg_.vol_widen_coeff * excess;
}

bool VolGuardQuoter::should_withdraw(const MarketView& view, const Event& event,
                                      double inventory) const {
    if (ImbalanceTiltQuoter::should_withdraw(view, event, inventory)) {
        return true;
    }
    const double short_sigma = realized_sigma(view.now_ns(), cfg_.vol_guard_window_s);
    if (short_sigma > cfg_.vol_withdraw_threshold) {
        return true;
    }
    const double intensity = trade_intensity(view.now_ns(), cfg_.vol_guard_window_s);
    return intensity > cfg_.intensity_withdraw_threshold;
}

} // namespace mm
