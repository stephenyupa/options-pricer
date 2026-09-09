#include "mm/metrics.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <ostream>

namespace mm {

namespace {

constexpr std::int64_t kMinuteNs = 60'000'000'000LL;

// A sorted (ts_ns, mid) series built once from the full replay, so
// post-hoc markout/P&L computation can binary-search "what was the mid at
// time X" for X after a fill's own time -- legitimate here because this
// runs only after Replay::run has completed, over its complete recorded
// history; it is not something a strategy's on_event ever sees (see
// replay.hpp's no-lookahead guarantee, which this does not touch).
std::vector<std::pair<std::int64_t, double>> build_mid_series(const std::vector<Event>& events) {
    std::vector<std::pair<std::int64_t, double>> series;
    series.reserve(events.size());
    for (const Event& e : events) {
        if (e.type == EventType::Quote) {
            series.push_back({e.ts_ns, 0.5 * (e.bid_px + e.ask_px)});
        }
    }
    return series;
}

double mid_at_or_before(const std::vector<std::pair<std::int64_t, double>>& series, std::int64_t ts_ns) {
    if (series.empty()) {
        return 0.0;
    }
    auto it = std::upper_bound(
        series.begin(), series.end(), ts_ns,
        [](std::int64_t v, const std::pair<std::int64_t, double>& p) { return v < p.first; });
    if (it == series.begin()) {
        return series.front().second;
    }
    --it;
    return it->second;
}

MarkoutStats stats_of(std::vector<double> v) {
    MarkoutStats s;
    s.n = v.size();
    if (v.empty()) {
        return s;
    }
    const double sum = std::accumulate(v.begin(), v.end(), 0.0);
    s.mean = sum / static_cast<double>(v.size());
    double sumsq = 0.0;
    for (double x : v) {
        sumsq += (x - s.mean) * (x - s.mean);
    }
    s.stdev = v.size() > 1 ? std::sqrt(sumsq / static_cast<double>(v.size() - 1)) : 0.0;
    std::sort(v.begin(), v.end());
    const std::size_t mid_idx = v.size() / 2;
    s.median = (v.size() % 2 == 0) ? 0.5 * (v[mid_idx - 1] + v[mid_idx]) : v[mid_idx];
    return s;
}

std::vector<double> pooled(const std::vector<double>& a, const std::vector<double>& b) {
    std::vector<double> out = a;
    out.insert(out.end(), b.begin(), b.end());
    return out;
}

// Drives the replay: fetches each event's (risk-managed) quote, submits it
// to the fill model, applies clamp_fill_to_limit to every resulting fill
// against the *true* running inventory before recording it (see
// risk.hpp), and accumulates every running statistic run_backtest needs.
class Driver : public Quoter {
public:
    Driver(RiskManagedQuoter& quoter, FillModel& fm, double max_abs_inventory,
           std::int64_t session_start_ns)
        : quoter_(quoter), fm_(fm), max_abs_inventory_(max_abs_inventory),
          prev_ts_ns_(session_start_ns), next_minute_boundary_ns_(session_start_ns + kMinuteNs) {}

    QuoteAction on_event(const MarketView& view, Event event, double /*unused*/) override {
        if (event.type == EventType::Trade) {
            ++n_market_trades_;
        }

        QuoteAction a = quoter_.on_event(view, event, inventory_);
        fm_.submit(view.now_ns(), a);

        if (a.active && a.bid_qty > 0.0 && a.ask_qty > 0.0) {
            quoted_half_spread_sum_ += 0.5 * (a.ask_px - a.bid_px);
            ++quoted_count_;
        }

        for (const Fill& raw : fm_.on_event(event, view.book())) {
            const Fill f = clamp_fill_to_limit(raw, inventory_, max_abs_inventory_);
            if (f.qty > 0.0) {
                apply_fill(f);
                fills_.push_back(f);
            }
        }

        const bool at_limit = std::fabs(inventory_) >= max_abs_inventory_ - 1e-12;
        const std::int64_t dt_ns = event.ts_ns - prev_ts_ns_;
        if (prev_at_limit_ && dt_ns > 0) {
            time_at_limit_ns_ += dt_ns;
        }
        prev_at_limit_ = at_limit;
        prev_ts_ns_ = event.ts_ns;
        max_abs_inventory_seen_ = std::max(max_abs_inventory_seen_, std::fabs(inventory_));

        while (event.ts_ns >= next_minute_boundary_ns_ && view.book().valid) {
            minute_pnl_.push_back(cash_ + inventory_ * view.book().mid());
            next_minute_boundary_ns_ += kMinuteNs;
        }

        return a;
    }

    void apply_fill(const Fill& f) {
        const double signed_qty = f.is_buy ? f.qty : -f.qty;
        inventory_ += signed_qty;
        cash_ += f.is_buy ? -f.qty * f.px : f.qty * f.px;
    }
    void push_fill_for_flatten(const Fill& f) {
        apply_fill(f);
        fills_.push_back(f);
    }

    double inventory() const { return inventory_; }
    const std::vector<Fill>& fills() const { return fills_; }
    std::int64_t n_market_trades() const { return n_market_trades_; }
    double quoted_half_spread_sum() const { return quoted_half_spread_sum_; }
    std::int64_t quoted_count() const { return quoted_count_; }
    double max_abs_inventory_seen() const { return max_abs_inventory_seen_; }
    double time_at_limit_s() const { return static_cast<double>(time_at_limit_ns_) / 1e9; }
    const std::vector<double>& minute_pnl() const { return minute_pnl_; }

private:
    RiskManagedQuoter& quoter_;
    FillModel& fm_;
    double max_abs_inventory_;

    double inventory_ = 0.0;
    double cash_ = 0.0;
    std::vector<Fill> fills_;
    std::int64_t n_market_trades_ = 0;

    double quoted_half_spread_sum_ = 0.0;
    std::int64_t quoted_count_ = 0;

    double max_abs_inventory_seen_ = 0.0;
    std::int64_t time_at_limit_ns_ = 0;
    bool prev_at_limit_ = false;
    std::int64_t prev_ts_ns_;

    std::vector<double> minute_pnl_;
    std::int64_t next_minute_boundary_ns_;
};

} // namespace

PnLBreakdown compute_pnl_breakdown(const std::vector<Fill>& fills, const std::vector<Event>& events,
                                    std::int64_t session_end_ts_ns, double session_end_mid,
                                    double markout_horizon_s) {
    // Exact three-way telescoping decomposition. For fill i with signed
    // quantity q_i (+buy/-sell), price p_i, contemporaneous mid m_i, and
    // the mid at the (session-end-clamped) markout horizon h_i:
    //   spread_capture_i     = -q_i * (p_i - m_i)
    //   adverse_selection_i  =  q_i * (h_i - m_i)
    //   inventory_mtm_i      =  q_i * (M   - h_i)     [M = session_end_mid]
    // Summed, these telescope to q_i * (M - p_i) exactly -- precisely
    // fill i's true contribution to total mark-to-market P&L
    // (cash_i + inventory_i * M = -q_i*p_i + q_i*M). No residual, by
    // construction; mm/tests/test_invariants.cpp checks this to machine
    // precision.
    PnLBreakdown pnl;
    const auto mid_series = build_mid_series(events);
    const std::int64_t horizon_ns = static_cast<std::int64_t>(markout_horizon_s * 1e9);

    for (const Fill& f : fills) {
        const double signed_qty = f.is_buy ? f.qty : -f.qty;
        const double mid_i = f.mid_at_fill;

        pnl.spread_capture += -signed_qty * (f.px - mid_i);

        const std::int64_t horizon_ts = std::min(f.ts_ns + horizon_ns, session_end_ts_ns);
        const double mid_horizon = mid_at_or_before(mid_series, horizon_ts);
        pnl.adverse_selection += signed_qty * (mid_horizon - mid_i);
        pnl.inventory_mtm += signed_qty * (session_end_mid - mid_horizon);
    }
    return pnl;
}

MarkoutReport compute_markouts(const std::vector<Fill>& fills, const std::vector<Event>& events) {
    const auto mid_series = build_mid_series(events);
    const std::int64_t session_end_ts_ns = events.empty() ? 0 : events.back().ts_ns;

    struct Bucket {
        std::vector<double> buy, sell;
    };
    Bucket b1, b5, b30;

    auto add = [&](const Fill& f, double horizon_s, Bucket& b) {
        const std::int64_t horizon_ts =
            std::min(f.ts_ns + static_cast<std::int64_t>(horizon_s * 1e9), session_end_ts_ns);
        const double mid_h = mid_at_or_before(mid_series, horizon_ts);
        const double signed_qty = f.is_buy ? f.qty : -f.qty;
        const double markout = signed_qty * (mid_h - f.mid_at_fill);
        (f.is_buy ? b.buy : b.sell).push_back(markout);
    };

    for (const Fill& f : fills) {
        add(f, 1.0, b1);
        add(f, 5.0, b5);
        add(f, 30.0, b30);
    }

    MarkoutReport r;
    r.buy_1s = stats_of(b1.buy);
    r.sell_1s = stats_of(b1.sell);
    r.all_1s = stats_of(pooled(b1.buy, b1.sell));
    r.buy_5s = stats_of(b5.buy);
    r.sell_5s = stats_of(b5.sell);
    r.all_5s = stats_of(pooled(b5.buy, b5.sell));
    r.buy_30s = stats_of(b30.buy);
    r.sell_30s = stats_of(b30.sell);
    r.all_30s = stats_of(pooled(b30.buy, b30.sell));
    return r;
}

BacktestResult run_backtest(const EventFile& ef, Quoter& quoter, FillModelConfig fill_cfg,
                             RiskConfig risk_cfg, const std::string& label) {
    BacktestResult result;
    result.label = label;
    if (ef.events.empty()) {
        return result;
    }

    FillModel fm(fill_cfg);
    RiskManagedQuoter risked(quoter, risk_cfg);
    Driver driver(risked, fm, risk_cfg.max_abs_inventory, ef.events.front().ts_ns);

    Replay r(ef.events);
    r.run(driver);

    const std::int64_t session_end_ts_ns = ef.events.back().ts_ns;
    result.final_inventory_before_flatten = driver.inventory();
    result.final_mid = r.book().mid();

    result.fill_stats.n_fills = driver.fills().size();
    result.fill_stats.fill_rate = driver.n_market_trades() > 0
                                       ? static_cast<double>(driver.fills().size()) /
                                             static_cast<double>(driver.n_market_trades())
                                       : 0.0;
    result.fill_stats.quoted_half_spread_mean =
        driver.quoted_count() > 0
            ? driver.quoted_half_spread_sum() / static_cast<double>(driver.quoted_count())
            : 0.0;
    {
        double sum_abs = 0.0, sum_queue = 0.0;
        for (const Fill& f : driver.fills()) {
            sum_abs += std::fabs(f.px - f.mid_at_fill);
            sum_queue += f.time_in_queue_s;
        }
        if (!driver.fills().empty()) {
            result.fill_stats.effective_half_spread_mean =
                sum_abs / static_cast<double>(driver.fills().size());
            result.fill_stats.avg_time_in_queue_s =
                sum_queue / static_cast<double>(driver.fills().size());
        }
    }
    const double duration_hours =
        static_cast<double>(session_end_ts_ns - ef.events.front().ts_ns) / 1e9 / 3600.0;
    result.fill_stats.fills_per_hour =
        duration_hours > 0.0 ? static_cast<double>(driver.fills().size()) / duration_hours : 0.0;

    result.markouts = compute_markouts(driver.fills(), ef.events);

    result.risk_stats.max_abs_inventory = driver.max_abs_inventory_seen();
    result.risk_stats.time_at_limit_s = driver.time_at_limit_s();
    {
        const auto& mp = driver.minute_pnl();
        std::vector<double> diffs;
        for (std::size_t i = 1; i < mp.size(); ++i) {
            diffs.push_back(mp[i] - mp[i - 1]);
        }
        if (diffs.size() > 1) {
            const double mean =
                std::accumulate(diffs.begin(), diffs.end(), 0.0) / static_cast<double>(diffs.size());
            double sumsq = 0.0;
            for (double d : diffs) {
                sumsq += (d - mean) * (d - mean);
            }
            const double stdev = std::sqrt(sumsq / static_cast<double>(diffs.size() - 1));
            result.risk_stats.pnl_sharpe_per_minute = stdev > 0.0 ? mean / stdev : 0.0;
        }
        double peak = -std::numeric_limits<double>::infinity();
        double max_dd = 0.0;
        for (double v : mp) {
            peak = std::max(peak, v);
            max_dd = std::max(max_dd, peak - v);
        }
        result.risk_stats.max_drawdown = max_dd;
    }

    result.has_flatten_fill = std::fabs(driver.inventory()) > 0.0;
    if (result.has_flatten_fill) {
        driver.push_fill_for_flatten(
            flatten_at_mid(driver.inventory(), result.final_mid, session_end_ts_ns));
    }
    result.fills = driver.fills();

    result.pnl = compute_pnl_breakdown(result.fills, ef.events, session_end_ts_ns, result.final_mid,
                                        /*markout_horizon_s=*/5.0);

    return result;
}

void write_csv_header(std::ostream& out) {
    out << "label,n_fills,fill_rate,quoted_half_spread_mean,effective_half_spread_mean,"
           "avg_time_in_queue_s,fills_per_hour,spread_capture,adverse_selection,inventory_mtm,"
           "total_pnl,markout_all_1s_mean,markout_all_5s_mean,markout_all_30s_mean,"
           "max_abs_inventory,time_at_limit_s,pnl_sharpe_per_minute,max_drawdown\n";
}

void write_csv_row(std::ostream& out, const BacktestResult& r) {
    out << r.label << ',' << r.fill_stats.n_fills << ',' << r.fill_stats.fill_rate << ','
        << r.fill_stats.quoted_half_spread_mean << ',' << r.fill_stats.effective_half_spread_mean
        << ',' << r.fill_stats.avg_time_in_queue_s << ',' << r.fill_stats.fills_per_hour << ','
        << r.pnl.spread_capture << ',' << r.pnl.adverse_selection << ',' << r.pnl.inventory_mtm
        << ',' << r.pnl.total() << ',' << r.markouts.all_1s.mean << ',' << r.markouts.all_5s.mean
        << ',' << r.markouts.all_30s.mean << ',' << r.risk_stats.max_abs_inventory << ','
        << r.risk_stats.time_at_limit_s << ',' << r.risk_stats.pnl_sharpe_per_minute << ','
        << r.risk_stats.max_drawdown << '\n';
}

void print_summary(std::ostream& out, const BacktestResult& r) {
    out << "=== " << r.label << " ===\n";
    out << "  fills: " << r.fill_stats.n_fills << "  fill_rate: " << r.fill_stats.fill_rate
        << "  fills/hr: " << r.fill_stats.fills_per_hour << "\n";
    out << "  quoted half-spread: " << r.fill_stats.quoted_half_spread_mean
        << "  effective half-spread: " << r.fill_stats.effective_half_spread_mean
        << "  avg time in queue (s): " << r.fill_stats.avg_time_in_queue_s << "\n";
    out << "  P&L: spread_capture=" << r.pnl.spread_capture
        << " adverse_selection=" << r.pnl.adverse_selection
        << " inventory_mtm=" << r.pnl.inventory_mtm << " total=" << r.pnl.total() << "\n";
    out << "  markout (all, mean): 1s=" << r.markouts.all_1s.mean
        << " 5s=" << r.markouts.all_5s.mean << " 30s=" << r.markouts.all_30s.mean << "\n";
    out << "  risk: max|inv|=" << r.risk_stats.max_abs_inventory
        << " time_at_limit_s=" << r.risk_stats.time_at_limit_s
        << " sharpe/min=" << r.risk_stats.pnl_sharpe_per_minute
        << " max_drawdown=" << r.risk_stats.max_drawdown << "\n";
}

} // namespace mm
