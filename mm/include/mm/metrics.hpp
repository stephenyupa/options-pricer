#pragma once

#include "mm/event.hpp"
#include "mm/fill_model.hpp"
#include "mm/quoter.hpp"
#include "mm/replay.hpp"
#include "mm/risk.hpp"

#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>

namespace mm {

// Exactly the three components required by the brief, and no residual:
// spread_capture + adverse_selection + inventory_mtm == total P&L, always,
// by construction (see compute_pnl_breakdown's comment for the telescoping
// argument) -- not approximately, and mm/tests/test_invariants.cpp asserts
// this to machine precision on a real replay.
struct PnLBreakdown {
    double spread_capture = 0.0;
    double adverse_selection = 0.0;
    double inventory_mtm = 0.0;
    double total() const noexcept { return spread_capture + adverse_selection + inventory_mtm; }
};

// Summary statistics for one side's markout P&L distribution at one
// horizon (see compute_markouts).
struct MarkoutStats {
    std::size_t n = 0;
    double mean = 0.0;
    double median = 0.0;
    double stdev = 0.0;
};

// mm/README.md documents each horizon/side's definition; this just holds
// the six (3 horizons x 2 sides) results plus the buy+sell pooled figure
// per horizon.
struct MarkoutReport {
    MarkoutStats buy_1s, sell_1s, all_1s;
    MarkoutStats buy_5s, sell_5s, all_5s;
    MarkoutStats buy_30s, sell_30s, all_30s;
};

struct FillStats {
    std::size_t n_fills = 0;
    double fill_rate = 0.0;               // n_fills / n_market_trades_in_window
    double quoted_half_spread_mean = 0.0; // mean half-spread while actively quoting two-sided
    double effective_half_spread_mean = 0.0; // mean |fill_px - mid_at_fill| across fills
    double avg_time_in_queue_s = 0.0;
    double fills_per_hour = 0.0;
};

struct RiskStats {
    double max_abs_inventory = 0.0;
    double time_at_limit_s = 0.0;
    double pnl_sharpe_per_minute = 0.0; // mean/stdev of per-minute P&L changes, unannualized
    double max_drawdown = 0.0;
};

struct BacktestResult {
    std::string label;
    std::vector<Fill> fills;         // includes the end-of-session flatten, if any
    bool has_flatten_fill = false;
    double final_inventory_before_flatten = 0.0;
    double final_mid = 0.0;
    PnLBreakdown pnl;
    MarkoutReport markouts;
    FillStats fill_stats;
    RiskStats risk_stats;
};

// Runs one full backtest: replays `ef.events` through `quoter`, wrapped in
// a RiskManagedQuoter(risk_cfg), feeding a FillModel(fill_cfg); tracks the
// true running inventory and applies clamp_fill_to_limit to every fill
// before it is recorded (see risk.hpp for why this, not just the
// submission-time clamp, is what actually enforces the limit); flattens
// any remaining inventory at the final mid at the end of the session
// (risk.hpp's flatten_at_mid); and computes every metric above from the
// resulting fill history and the full replayed book.
BacktestResult run_backtest(const EventFile& ef, Quoter& quoter, FillModelConfig fill_cfg,
                             RiskConfig risk_cfg, const std::string& label);

// P&L decomposition alone, exposed separately so it can be tested (the
// exact-sum identity) without paying for a full backtest run.
PnLBreakdown compute_pnl_breakdown(const std::vector<Fill>& fills, const std::vector<Event>& events,
                                    std::int64_t session_end_ts_ns, double session_end_mid,
                                    double markout_horizon_s);

MarkoutReport compute_markouts(const std::vector<Fill>& fills, const std::vector<Event>& events);

void write_csv_header(std::ostream& out);
void write_csv_row(std::ostream& out, const BacktestResult& r);
void print_summary(std::ostream& out, const BacktestResult& r);

} // namespace mm
