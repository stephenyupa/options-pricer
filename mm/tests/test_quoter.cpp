#include "mm/quoter.hpp"
#include "mm/replay.hpp"
#include "test_utils.hpp"

using namespace mm;
using testutils::check;
using testutils::check_near;

namespace {

Event make_quote(std::int64_t ts_ns, double bid, double bid_qty, double ask, double ask_qty) {
    Event e;
    e.ts_ns = ts_ns;
    e.type = EventType::Quote;
    e.bid_px = bid;
    e.bid_qty = bid_qty;
    e.ask_px = ask;
    e.ask_qty = ask_qty;
    return e;
}

Event make_trade(std::int64_t ts_ns, double px, double qty, bool is_buyer_maker) {
    Event e;
    e.ts_ns = ts_ns;
    e.type = EventType::Trade;
    e.trade_px = px;
    e.trade_qty = qty;
    e.is_buyer_maker = is_buyer_maker;
    return e;
}

// Drives `quoter` through `events` using a real Replay (so MarketView is
// legitimately constructed) and returns the QuoteAction from the *last*
// event -- convenient for tests that just want the final quote after some
// history has accumulated.
QuoteAction run_and_get_last(Quoter& quoter, const std::vector<Event>& events, double inventory = 0.0) {
    struct Wrapper : Quoter {
        Quoter& inner;
        double inv;
        QuoteAction last;
        Wrapper(Quoter& q, double i) : inner(q), inv(i) {}
        QuoteAction on_event(const MarketView& view, Event event, double) override {
            last = inner.on_event(view, event, inv);
            return last;
        }
    } wrapper(quoter, inventory);

    Replay r(events);
    r.run(wrapper);
    return wrapper.last;
}

} // namespace

int main() {
    // --- SymmetricQuoter: fixed half-spread around mid, no inventory
    // response ------------------------------------------------------
    {
        QuoterConfig cfg;
        cfg.half_spread = 0.10;
        SymmetricQuoter q(cfg);

        std::vector<Event> events = {make_quote(0, 100.0, 5.0, 101.0, 5.0)};
        QuoteAction a_flat = run_and_get_last(q, events, /*inventory=*/0.0);
        QuoteAction a_long = run_and_get_last(q, events, /*inventory=*/10.0);

        check_near(a_flat.bid_px, 100.4, 1e-9, "symmetric bid = mid - half_spread");
        check_near(a_flat.ask_px, 100.6, 1e-9, "symmetric ask = mid + half_spread");
        check(a_flat.bid_px == a_long.bid_px && a_flat.ask_px == a_long.ask_px,
              "SymmetricQuoter does not respond to inventory");
    }

    // --- InventorySkewQuoter: positive (long) inventory skews the
    // reservation price down (the strategy wants to sell) -------------
    {
        QuoterConfig cfg;
        cfg.gamma = 0.001;
        cfg.sigma_floor = 1.0;
        cfg.kappa_floor = 5.0;
        cfg.session_length_s = 1800.0;
        InventorySkewQuoter q_flat(cfg);
        InventorySkewQuoter q_long(cfg);
        InventorySkewQuoter q_short(cfg);

        std::vector<Event> events = {make_quote(0, 100.0, 5.0, 101.0, 5.0)};
        QuoteAction flat = run_and_get_last(q_flat, events, 0.0);
        QuoteAction longp = run_and_get_last(q_long, events, 10.0);
        QuoteAction shortp = run_and_get_last(q_short, events, -10.0);

        const double mid_flat = 0.5 * (flat.bid_px + flat.ask_px);
        const double mid_long = 0.5 * (longp.bid_px + longp.ask_px);
        const double mid_short = 0.5 * (shortp.bid_px + shortp.ask_px);

        check(mid_long < mid_flat, "long inventory skews the reservation price down (wants to sell)");
        check(mid_short > mid_flat, "short inventory skews the reservation price up (wants to buy)");
        check_near((mid_flat - mid_long), (mid_short - mid_flat), 1e-9,
                   "the skew is symmetric in inventory sign at gamma/sigma/kappa held fixed");
        check(longp.ask_px - longp.bid_px > 0.0, "half-spread stays positive under inventory skew");
    }

    // --- ImbalanceTiltQuoter: strictly additive on InventorySkewQuoter --
    // heavier size on the bid than the ask should tilt quotes up (the
    // market looks like it's about to run through the ask).
    {
        QuoterConfig cfg;
        cfg.gamma = 0.001;
        cfg.sigma_floor = 1.0;
        cfg.kappa_floor = 5.0;
        cfg.imbalance_weight = 1.0; // exaggerated for a clearly-visible effect in this unit test
        cfg.trade_flow_weight = 0.0;

        InventorySkewQuoter base(cfg);
        ImbalanceTiltQuoter tilted(cfg);

        // bid_qty (8) >> ask_qty (2): imbalance = (8-2)/10 = +0.6
        std::vector<Event> events = {make_quote(0, 100.0, 8.0, 101.0, 2.0)};
        QuoteAction a_base = run_and_get_last(base, events, 0.0);
        QuoteAction a_tilt = run_and_get_last(tilted, events, 0.0);

        const double mid_base = 0.5 * (a_base.bid_px + a_base.ask_px);
        const double mid_tilt = 0.5 * (a_tilt.bid_px + a_tilt.ask_px);
        check(mid_tilt > mid_base,
              "heavier resting size on the bid tilts quotes up, away from the thin ask");
        check_near(mid_tilt - mid_base, 0.6, 1e-6,
                   "tilt magnitude matches imbalance_weight * order_flow_imbalance (1.0 * 0.6)");
    }

    // --- VolGuardQuoter: widens under a short-horizon vol spike, and
    // withdraws entirely once the spike crosses the threshold ----------
    {
        QuoterConfig cfg;
        cfg.gamma = 0.001;
        cfg.sigma_floor = 0.01;
        cfg.kappa_floor = 5.0;
        cfg.sigma_window_s = 30.0;
        cfg.vol_guard_window_s = 2.0;
        cfg.vol_widen_coeff = 2.0;
        cfg.vol_withdraw_threshold = 50.0; // high: the widen test must not trip it
        cfg.intensity_withdraw_threshold = 1e9;

        // A short, sharp run of large mid moves right before the final
        // event: short-horizon (2s) realized vol spikes well above the
        // longer 30s baseline, which is still mostly flat history.
        std::vector<Event> quiet_events;
        for (int i = 0; i < 20; ++i) {
            quiet_events.push_back(make_quote(i * 1'000'000'000LL, 100.0, 5.0, 101.0, 5.0));
        }
        std::vector<Event> spike_events = quiet_events;
        double px = 100.5;
        for (int i = 0; i < 5; ++i) {
            px += (i % 2 == 0) ? 3.0 : -2.5; // large, alternating swings
            spike_events.push_back(
                make_quote(20'000'000'000LL + i * 400'000'000LL, px - 0.5, 5.0, px + 0.5, 5.0));
        }

        ImbalanceTiltQuoter tilted(cfg);
        VolGuardQuoter guarded(cfg);
        QuoteAction a_tilt = run_and_get_last(tilted, spike_events, 0.0);
        QuoteAction a_guard = run_and_get_last(guarded, spike_events, 0.0);

        check(a_tilt.active, "ImbalanceTiltQuoter (no vol guard) keeps quoting through the spike");
        check(a_guard.active, "VolGuardQuoter keeps quoting when the spike is below the withdraw threshold");
        const double spread_tilt = a_tilt.ask_px - a_tilt.bid_px;
        const double spread_guard = a_guard.ask_px - a_guard.bid_px;
        check(spread_guard > spread_tilt,
              "VolGuardQuoter widens its spread under a short-horizon vol spike; "
              "ImbalanceTiltQuoter (its own base class) does not");

        cfg.vol_withdraw_threshold = 0.01; // trivially low: any spike trips it
        VolGuardQuoter withdrawn(cfg);
        QuoteAction a_withdraw = run_and_get_last(withdrawn, spike_events, 0.0);
        check(!a_withdraw.active, "VolGuardQuoter withdraws once short-horizon vol crosses the threshold");
    }

    // --- Trade flow (not just order-flow imbalance) also tilts --------
    {
        QuoterConfig cfg;
        cfg.gamma = 0.001;
        cfg.sigma_floor = 1.0;
        cfg.kappa_floor = 5.0;
        cfg.imbalance_weight = 0.0;
        cfg.trade_flow_weight = 1.0;
        cfg.trade_flow_window_s = 5.0;

        std::vector<Event> events = {
            make_quote(0, 100.0, 5.0, 101.0, 5.0),
            // All buyer-initiated (lifts the ask): positive signed flow.
            make_trade(1'000'000'000LL, 101.0, 1.0, /*is_buyer_maker=*/false),
            make_trade(1'500'000'000LL, 101.0, 1.0, /*is_buyer_maker=*/false),
            make_quote(2'000'000'000LL, 100.0, 5.0, 101.0, 5.0),
        };
        ImbalanceTiltQuoter q(cfg);
        QuoteAction a = run_and_get_last(q, events, 0.0);
        const double mid_q = 0.5 * (a.bid_px + a.ask_px);
        check(mid_q > 100.5, "a run of buyer-initiated trades tilts quotes up via signed trade flow");
    }

    return testutils::report("test_quoter");
}
