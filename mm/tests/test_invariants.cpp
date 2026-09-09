// Section 7 invariants not already covered elsewhere:
//   - determinism (full backtest, not just the bare replay loop)
//   - no-lookahead, at the full-backtest level (the bare-replay-level
//     compile-time and runtime checks live in test_replay.cpp)
//   - inventory limit never breached, across a full replay, at several
//     latencies
//   - accounting conservation at multiple event-boundary checkpoints
//   - P&L identity (spread_capture + adverse_selection + inventory_mtm
//     == total), cross-checked against independently-tracked cash
// Fill-model sanity (a quote inside the spread fills; a quote outside the
// touch never fills) is covered in test_fills.cpp.
//
// These run against a small synthetic session generated in this file,
// not mm/data/events.bin: that file is gitignored and only exists after
// running fetch_data.py against live network data (see mm/README.md), so
// ctest must not depend on it to pass in a fresh checkout. If events.bin
// happens to be present, an additional bonus block re-affirms determinism
// and the inventory limit against the real 246k-event file too, but
// nothing here requires it.

#include "mm/metrics.hpp"
#include "test_utils.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <stdexcept>

using namespace mm;
using testutils::check;
using testutils::check_near;

namespace {

// Deterministic by construction (pure functions of the loop index, no
// RNG, no seed to manage): a synthetic ~60s session with a drifting mid,
// varying quoted sizes, and trades on both sides, long enough to exercise
// queue dynamics, inventory limits at realistic latencies, and the full
// 30s markout horizon with room to spare.
std::vector<Event> make_synthetic_session(int n_quotes, double dt_ms) {
    std::vector<Event> events;
    double mid = 100.0;
    std::int64_t ts_ns = 0;
    std::int64_t seq = 0;

    for (int i = 0; i < n_quotes; ++i) {
        mid += 0.01 * std::sin(0.05 * i) + 0.002 * static_cast<double>((i % 7) - 3);
        // A base spread plus a periodic wide-market burst: real order
        // books occasionally widen out well past their typical spread
        // (see mm/data/MANIFEST.md-adjacent stats -- the real dataset's
        // spread ranges 10x-32x its own minimum), which is exactly what
        // gives a non-trivial quoting policy like InventorySkewQuoter
        // (whose own half-spread is set by this session's calibrated
        // kappa, not a tunable constant) genuine windows to be
        // competitive at the touch. A constant-width synthetic book
        // never produces a single fill for it, at any reasonable config.
        const double half_spread =
            0.05 + 0.02 * std::fabs(std::sin(0.1 * i)) + ((i % 50) < 5 ? 0.15 : 0.0);
        const double bid_qty = 3.0 + 2.0 * std::fabs(std::sin(0.3 * i));
        const double ask_qty = 3.0 + 2.0 * std::fabs(std::cos(0.3 * i));

        Event q;
        q.ts_ns = ts_ns;
        q.seq = seq++;
        q.type = EventType::Quote;
        q.bid_px = mid - half_spread;
        q.bid_qty = bid_qty;
        q.ask_px = mid + half_spread;
        q.ask_qty = ask_qty;
        events.push_back(q);
        ts_ns += static_cast<std::int64_t>(dt_ms * 1e6);

        if (i % 3 == 0) {
            const bool is_buyer_maker = (i % 6 == 0);
            Event t;
            t.ts_ns = ts_ns;
            t.seq = seq++;
            t.type = EventType::Trade;
            t.trade_px = is_buyer_maker ? q.bid_px : q.ask_px;
            t.trade_qty = 0.3 + 0.2 * std::fabs(std::sin(0.7 * i));
            t.is_buyer_maker = is_buyer_maker;
            events.push_back(t);
            ts_ns += static_cast<std::int64_t>(dt_ms * 1e6 * 0.3);
        }
    }
    return events;
}

EventFile make_event_file(std::vector<Event> events) {
    EventFile ef;
    ef.header.symbol = "SYNTH";
    ef.header.market = "test";
    ef.header.n_events = static_cast<std::int64_t>(events.size());
    ef.header.start_ts_ns = events.empty() ? 0 : events.front().ts_ns;
    ef.header.end_ts_ns = events.empty() ? 0 : events.back().ts_ns;
    ef.events = std::move(events);
    return ef;
}

bool nearly_equal(double a, double b, double tol = 1e-9) { return std::fabs(a - b) <= tol; }

} // namespace

int main() {
    const EventFile ef = make_event_file(make_synthetic_session(/*n_quotes=*/6000, /*dt_ms=*/10.0));

    QuoterConfig qcfg;
    // gamma small enough that the inventory/vol-driven term of the AS
    // half-spread stays negligible on this session's short (60s) time
    // scale and small (price ~100) scale, leaving kappa's own empirical
    // calibration (from this synthetic book's actual trade-to-mid
    // distances, not kappa_floor -- which stops applying the instant the
    // first trade is observed) to set the quoted half-spread.
    qcfg.gamma = 0.001;
    qcfg.sigma_floor = 0.05;
    qcfg.session_length_s = 60.0;
    RiskConfig rcfg;
    rcfg.max_abs_inventory = 0.03; // deliberately tight, to force hitting the limit
    rcfg.max_order_qty = qcfg.order_qty;

    // --- Determinism: two full-backtest runs over identical input are
    // bit-identical in P&L, fill count, and final inventory. -----------
    {
        InventorySkewQuoter q1(qcfg), q2(qcfg);
        FillModelConfig fcfg;
        fcfg.latency_ms = 25.0;
        const BacktestResult r1 = run_backtest(ef, q1, fcfg, rcfg, "det1");
        const BacktestResult r2 = run_backtest(ef, q2, fcfg, rcfg, "det2");

        check(r1.fills.size() == r2.fills.size(), "determinism: identical fill count");
        check(r1.pnl.total() == r2.pnl.total(), "determinism: bit-identical total P&L");
        check(r1.pnl.spread_capture == r2.pnl.spread_capture &&
                  r1.pnl.adverse_selection == r2.pnl.adverse_selection &&
                  r1.pnl.inventory_mtm == r2.pnl.inventory_mtm,
              "determinism: bit-identical P&L decomposition");
        check(r1.final_inventory_before_flatten == r2.final_inventory_before_flatten,
              "determinism: bit-identical final inventory");

        bool fills_identical = true;
        for (std::size_t i = 0; i < r1.fills.size() && i < r2.fills.size(); ++i) {
            fills_identical = fills_identical && r1.fills[i].ts_ns == r2.fills[i].ts_ns &&
                               r1.fills[i].px == r2.fills[i].px && r1.fills[i].qty == r2.fills[i].qty &&
                               r1.fills[i].is_buy == r2.fills[i].is_buy;
        }
        check(fills_identical, "determinism: every individual fill is bit-identical");
    }

    // --- No lookahead, at the full-backtest level: a non-monotonic event
    // stream must make run_backtest fail loudly, not silently produce a
    // result. (Compile-time and bare-Replay-level checks are in
    // test_replay.cpp.) --------------------------------------------------
    {
        std::vector<Event> corrupted = ef.events;
        std::swap(corrupted[10], corrupted[11]);
        const EventFile bad_ef = make_event_file(std::move(corrupted));

        InventorySkewQuoter q(qcfg);
        FillModelConfig fcfg;
        bool threw = false;
        try {
            run_backtest(bad_ef, q, fcfg, rcfg, "corrupted");
        } catch (const std::runtime_error&) {
            threw = true;
        }
        check(threw, "run_backtest rejects a non-monotonic event stream (fails loudly)");
    }

    // --- Inventory limit never breached, across the full replay, at
    // several latencies. ------------------------------------------------
    {
        for (double latency_ms : {0.0, 1.0, 5.0, 25.0, 100.0}) {
            InventorySkewQuoter q(qcfg);
            FillModelConfig fcfg;
            fcfg.latency_ms = latency_ms;
            const BacktestResult r = run_backtest(ef, q, fcfg, rcfg, "risk");
            check(r.risk_stats.max_abs_inventory <= rcfg.max_abs_inventory + 1e-12,
                  "inventory limit never breached at latency_ms=" + std::to_string(latency_ms));
        }
    }

    // --- P&L identity: the three components sum to total, cross-checked
    // against cash + inventory*mid tracked independently of
    // compute_pnl_breakdown. ---------------------------------------------
    {
        InventorySkewQuoter q(qcfg);
        FillModelConfig fcfg;
        fcfg.latency_ms = 10.0;
        const BacktestResult r = run_backtest(ef, q, fcfg, rcfg, "identity");

        check_near(r.pnl.total(), r.pnl.spread_capture + r.pnl.adverse_selection + r.pnl.inventory_mtm,
                   1e-9, "P&L identity: components sum to total()");

        double cash = 0.0, inventory = 0.0;
        for (const Fill& f : r.fills) {
            const double signed_qty = f.is_buy ? f.qty : -f.qty;
            inventory += signed_qty;
            cash += f.is_buy ? -f.qty * f.px : f.qty * f.px;
        }
        const double independent_total = cash + inventory * r.final_mid;
        check_near(r.pnl.total(), independent_total, 1e-6,
                   "P&L identity: total() matches independently-tracked cash + inventory*final_mid");
        check(r.fills.size() > 0, "sanity: this scenario produced at least one fill to check");
    }

    // --- Accounting conservation at multiple event-boundary checkpoints:
    // cash + inventory*mid (independently tracked) equals
    // compute_pnl_breakdown(...).total() evaluated as of *that* checkpoint
    // (not just at the final session end), for several different cutoffs.
    // -----------------------------------------------------------------
    {
        InventorySkewQuoter q(qcfg);
        FillModelConfig fcfg;
        fcfg.latency_ms = 10.0;
        const BacktestResult r = run_backtest(ef, q, fcfg, rcfg, "conservation");
        check(r.fills.size() >= 6, "sanity: enough fills to check several checkpoints");

        double cash = 0.0, inventory = 0.0;
        bool all_conserved = true;
        const std::size_t n_checkpoints = std::min<std::size_t>(6, r.fills.size());
        const std::size_t step = r.fills.size() / n_checkpoints;

        for (std::size_t i = 0; i < r.fills.size(); ++i) {
            const Fill& f = r.fills[i];
            const double signed_qty = f.is_buy ? f.qty : -f.qty;
            inventory += signed_qty;
            cash += f.is_buy ? -f.qty * f.px : f.qty * f.px;

            if (step > 0 && (i + 1) % step == 0) {
                const std::int64_t checkpoint_ts = f.ts_ns;
                const std::vector<Fill> fills_so_far(r.fills.begin(), r.fills.begin() + static_cast<long>(i) + 1);
                const double mid_now = f.mid_at_fill; // mid as of this fill's own event
                const PnLBreakdown pnl_so_far =
                    compute_pnl_breakdown(fills_so_far, ef.events, checkpoint_ts, mid_now,
                                           /*markout_horizon_s=*/5.0);
                const double direct_mtm = cash + inventory * mid_now;
                all_conserved = all_conserved && nearly_equal(pnl_so_far.total(), direct_mtm, 1e-6);
            }
        }
        check(all_conserved,
              "accounting conservation: cash + inventory*mid == cumulative P&L at every checkpoint, "
              "not just at the final session end");
    }

    // --- Bonus: if the real fetched dataset happens to be present,
    // re-affirm determinism and the inventory limit against it too. Not
    // required for the test to pass. -------------------------------------
    {
        std::ifstream probe("mm/data/events.bin", std::ios::binary);
        if (probe.good()) {
            probe.close();
            EventFile real_ef = load_events("mm/data/events.bin");
            InventorySkewQuoter q1(qcfg), q2(qcfg);
            FillModelConfig fcfg;
            fcfg.latency_ms = 25.0;
            RiskConfig real_rcfg;
            real_rcfg.max_abs_inventory = 0.05;
            real_rcfg.max_order_qty = qcfg.order_qty;
            const BacktestResult rr1 = run_backtest(real_ef, q1, fcfg, real_rcfg, "real1");
            const BacktestResult rr2 = run_backtest(real_ef, q2, fcfg, real_rcfg, "real2");
            check(rr1.pnl.total() == rr2.pnl.total(),
                  "[bonus, real data] determinism holds on the actual fetched dataset too");
            check(rr1.risk_stats.max_abs_inventory <= real_rcfg.max_abs_inventory + 1e-12,
                  "[bonus, real data] inventory limit holds on the actual fetched dataset too");
        } else {
            std::printf("  (mm/data/events.bin not present -- skipping bonus real-data checks; "
                         "run mm/data/fetch_data.py to enable them)\n");
        }
    }

    return testutils::report("test_invariants");
}
