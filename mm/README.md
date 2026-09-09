# mm: market-making and quoting backtester

An event-driven market-making backtester built on top of the
`options-pricer` C++17 library's conventions (same CMake structure, same
`ctest` registration pattern, same namespace/header style, same Julia
cross-check pattern via a C-linkage shared library). It replays real
exchange order book and trade data, quotes two-sided markets against it
with a swappable policy, and measures adverse selection.

This document is written incrementally as the module is built; see git
history for the section-by-section build order. The final version covers
the fill model's assumptions, the four quoting policies, how to reproduce
the ablation and latency-sweep experiments, and an explicit statement of
limitations.

## Julia cross-check

`mm/julia/as_reference.jl` cross-checks the Avellaneda-Stoikov reservation
price and optimal half-spread against an independent Julia
reimplementation, following the exact same pattern as the top-level
`options-pricer/julia/` package: a C-linkage shim
(`mm/julia/csrc/as_reference_c_api.cpp`, built by `mm/julia/csrc/build.sh`
from the real `mm/src/quoter.cpp`, never a value re-derived by hand) that
Julia `ccall`s directly.

Getting there required a small, honest refactor: the two closed forms
were originally inlined inside `InventorySkewQuoter::reservation_price()`
and `half_spread_delta()`, mixed in with the rolling-window `sigma`/
`kappa` estimation those methods also do — there was nothing pure and
stateless to hand a C API. They're now pulled out as free functions,
`mm::as_reservation_price` and `mm::as_optimal_half_spread`
(`quoter.hpp`/`quoter.cpp`), which those two methods call with their own
estimated `sigma`/`kappa` — same production code path, same result,
verified by the full test suite still passing unchanged after the
refactor — but now something a C API can expose on its own.

Run with `julia mm/julia/as_reference.jl` (no `Project.toml`/package setup
needed — this is two closed-form scalar functions, not a module worth
publishing, so it's a single self-contained script using only Julia's
`Test` and `Libdl` stdlibs). It checks a grid over exactly what the brief
names — `gamma` (3 values), `sigma` (4), `kappa` (4), inventory (5), and
time remaining (5), `mid` fixed at this dataset's own mean price since it
only enters as a simple additive offset — 1,200 grid points, both
formulas each, agreeing with the C++ implementation to `atol=1e-9` /
`rtol=1e-12`. Actual run: **2400/2400 checks passed**.

## Testing

`mm/tests/` registers with the same `ctest` suite as the rest of this
repo: `mm_test_replay`, `mm_test_fills`, `mm_test_quoter`,
`mm_test_invariants`.

- `test_replay.cpp` (Section 2) — the no-lookahead guarantee, both a
  compile-time proof (`static_assert(!std::is_constructible<MarketView,
  ...>)`) and the runtime backstop (a corrupted, non-monotonic stream
  makes `Replay::run` throw); determinism of the bare replay loop; and a
  `CheatingQuoter` that demonstrates the realistic out-of-band attack
  surface this harness does not claim to close, while confirming the
  sanctioned `(view, event)` parameters never themselves leak it.
- `test_fills.cpp` (Section 3) — a quote strictly inside the spread fills
  against a trade printing through it; a quote outside the touch never
  fills, even against a trade far larger than its price would justify;
  the latency stale-quote mechanic; proportional queue decay and the
  `min(...)` fill-size rule.
- `test_quoter.cpp` (Section 4) — each policy's core behavior in
  isolation: `SymmetricQuoter` ignores inventory; `InventorySkewQuoter`
  skews symmetrically in inventory sign; `ImbalanceTiltQuoter`'s tilt
  magnitude matches `imbalance_weight * imbalance` exactly and reacts to
  signed trade flow; `VolGuardQuoter` widens under a synthetic
  short-horizon vol spike and withdraws past threshold.
- `test_invariants.cpp` (Section 7) — the full-backtest-level checks:
  determinism (`run_backtest` twice over identical input is bit-identical
  in P&L, every individual fill, and final inventory); no-lookahead at
  the `run_backtest` level (a corrupted stream still fails loudly, not
  just at the bare `Replay` level already covered above); the inventory
  limit never breached across a full replay at five different latencies;
  the P&L identity (components sum to `total()`, cross-checked against
  independently-tracked `cash + inventory*mid`); and accounting
  conservation at several event-boundary checkpoints throughout a replay,
  not just at the final one.

  These run against a small synthetic session generated in the test file
  itself (deterministic by construction — a closed-form function of the
  loop index, no RNG or seed anywhere), **not** `mm/data/events.bin`:
  that file is gitignored and only exists after running `fetch_data.py`
  against live network data, so `ctest` must never depend on it to pass
  in a fresh checkout. If `mm/data/events.bin` happens to be present, an
  additional block re-affirms determinism and the inventory limit against
  the real 246,198-event file too — not required for the test to pass,
  just extra confirmation when available.

  Getting the synthetic session's own quoter competitive enough to
  produce fills at all took an iteration worth recording: a
  constant-width synthetic book, at any `QuoterConfig` tried, produced
  **zero** `InventorySkewQuoter` fills. The reason is a real property of
  the calibration, not a bug in the test: this session's synthetic trades
  always print exactly at the book's own touch, and `kappa` is estimated
  from the median of exactly those distances (see "Quoting policies"
  above) — so `2/kappa` (the intensity-independent half of the AS
  half-spread formula) converges to roughly *twice* the book's own
  half-spread, structurally, regardless of `gamma`. A constant-width book
  can never be competitive with that; a book with occasional
  wider-than-usual bursts (added to the synthetic generator, mirroring
  the real dataset's own spread ranging up to 32x its minimum) gives the
  policy genuine windows where its calibrated half-spread fits inside a
  temporarily-widened touch. This is the same dynamic visible in the
  ablation table above, where every non-baseline policy's calibrated
  half-spread also exceeds the *typical* real market spread.

## Data

Market data comes from [Binance Data Vision](https://data.binance.vision),
which serves daily CSV archives over plain HTTPS with no API key required.
`mm/data/fetch_data.py` downloads, checksum-verifies, filters to a UTC time
window, and normalizes two streams into a single time-ordered binary event
file that the C++ replay engine reads directly.

**Why USD-M futures instead of spot**: the brief's default was BTCUSDT
spot, but Binance Data Vision does not publish a `bookTicker` (top-of-book)
daily archive for spot — only `aggTrades`, `klines`, and `trades` exist
under `data/spot/daily/` (verified directly against the bucket listing).
`bookTicker` daily archives do exist under `data/futures/um/daily/` (USD-M
perpetual futures), so this project quotes **BTCUSDT perpetual futures**
instead. This is a data-availability constraint, not a design choice — the
quoting logic, fill model, and metrics are identical either way.

**Streams pulled**, both for `BTCUSDT` on the USD-M futures market:

- `bookTicker` — best bid/ask price and size, with `transaction_time`
  (exchange-side matching-engine time, milliseconds). This is the top-of-book
  state the strategy quotes against.
- `aggTrades` — executed trades: price, quantity, `transact_time`, and
  `is_buyer_maker` (`true` means the resting/maker side was the buyer, i.e.
  the trade was **seller-initiated** — it hit the bid; `false` means the
  trade was **buyer-initiated** — it lifted the ask).

**Exact reproducible dataset**: see [`mm/data/MANIFEST.md`](data/MANIFEST.md)
(regenerated by `fetch_data.py` itself, never hand-edited) for the exact
date, UTC window, source archive SHA-256 hashes, per-stream event counts,
and the output file's own SHA-256. Regenerate with:

```sh
python3 mm/data/fetch_data.py --symbol BTCUSDT --date 2023-05-16 \
    --start-time 12:00:00 --end-time 12:30:00
```

`2023-05-16` is the first day Binance published the futures `bookTicker`
archive at all; that day's collection itself only starts mid-day (about
11:49:47 UTC), so the window starts at 12:00:00 UTC to stay safely inside
the covered range. 30 minutes was chosen to keep the committed replay and
experiments (Section 6) fast to regenerate while still containing enough
volume to be meaningful — 227,443 quote updates and 18,755 trades in this
particular window.

**Normalization**: both streams are parsed, restricted to the requested
window, tagged with a nanosecond timestamp (`transaction_time` in ms × 1e6),
and merged into one array sorted by `(timestamp_ns, stream, native exchange
sequence id)` — the native id is `update_id` for quotes and `agg_trade_id`
for trades, both of which are assigned by Binance in strictly increasing
order within their own stream. **Ties are never broken by the order rows
happened to be read off disk**: when a quote update and a trade share the
exact same nanosecond timestamp (common, since the source timestamps are
millisecond-resolution and quote updates alone average roughly 125/sec in
this window), the fixed convention is quote-before-trade, applied
uniformly. After sorting, a fresh monotonic `seq` field (0..N-1) is
assigned in that final order, and the loader asserts timestamps are
non-decreasing before writing the file — and the C++ replay engine
asserts it again on load (Section 2).

**Binary format** (`mm/data/events.bin`, not committed — see below): a
64-byte header (`MMEVENT1` magic, symbol, market, window start/end in ns,
event count) followed by fixed 72-byte records (`ts_ns`, `seq`, `etype`,
`is_buyer_maker`, then six `double`s: `bid_px`, `bid_qty`, `ask_px`,
`ask_qty`, `trade_px`, `trade_qty` — quote events populate the first four
and zero the last two, trade events the reverse). The exact layout is
defined once, as the `RECORD_STRUCT`/`HEADER_STRUCT` `struct.Struct`
formats in `fetch_data.py`, and mirrored by a `#pragma pack(1)` struct with
a `static_assert` on its size in the C++ reader — see Section 2.

**Not committed**: `mm/data/raw/*.zip` (the source archives, ~68 MB) and
`mm/data/events.bin` (~17.7 MB) are gitignored. They are fully and
byte-for-bit reproducible from the committed `fetch_data.py` plus the
hashes recorded in `MANIFEST.md` — re-running the command above reproduces
`events.bin` with SHA-256 `0f399ddade73d05fda397810b5a696ad544cc68261a5d13932bb0cf4cca0d934`,
exactly, every time.

## Fill model

The strategy is never actually resting in Binance's real book — it is a
hypothetical order simulated entirely from public L1 (top-of-book) data —
so `FillModel` (`mm/include/mm/fill_model.hpp`, `mm/src/fill_model.cpp`)
has to *model* the strategy's position in the queue rather than observe
it. **This is deliberately coarse, and the important design decision was
making it coarse in a conservative direction rather than an optimistic
one**:

- A quote that joins the current touch is assumed to join at the **back**
  of the observed queue — the worst position the data can justify, never a
  more favorable one.
- A quote priced worse than the current touch is treated as **unfillable**
  until the market moves to meet it, even against a very large trade —
  there is no depth data here to justify crediting a fill on a price level
  this model cannot see. (This is also where the top-of-book-only scope
  bites hardest: a real trade might well have walked through several price
  levels and reached that order. This model will never credit that fill.)
- When the observed size at the strategy's price shrinks between updates
  with no trade to explain the gap, the excess is attributed to other
  participants cancelling, and the strategy's queue position is decayed
  **proportionally** with the observed queue (a standard queue-reactive
  approximation — if the visible queue shrinks by 30%, the strategy's
  position within it is also assumed to improve by 30%). This is a genuine
  modeling assumption, not obviously conservative or optimistic on its
  own, but it only ever *helps* a resting order (queue position can only
  shrink, never grow, from decay) — it cannot manufacture a fill that
  trade flow didn't justify.
- When a trade does print through the strategy's price, the fill quantity
  is `min(trade size after consuming the queue ahead, remaining quote
  size)` — a partial fill can never exceed either the leftover trade size
  or what the strategy actually still had resting.

**Latency**: `FillModelConfig::latency_ms` (default `0`) is a first-class,
swept parameter (Section 6), not a constant. A quote revision issued at
event time `t` does not take effect until `t + latency_ms`; whatever was
resting before stays live — and fillable — for that entire window. This is
the one mechanism in this backtester that generates adverse selection: a
strategy that reacted to information at time `t` is still quoting its
*old* price against a market that has already moved, for exactly
`latency_ms`. Internally, quote revisions queue in per-side FIFOs and take
effect in the order they were issued as their individual effective times
arrive (a resubmission identical to what's already live/pending is a
no-op, so a strategy re-affirming an unchanged price doesn't lose queue
priority every tick).

See `mm/tests/test_fills.cpp` for the fill-model sanity tests: a quote
strictly inside the spread fills against a trade printing through it; a
quote outside the touch never fills, even against a trade far larger than
its price would justify; the stale-quote-during-latency mechanic is
exercised directly (a fill lands against a superseded price while its
replacement is still in flight); and the proportional queue-decay and
`min(...)` fill-size rules are checked with concrete numbers.

## Quoting policies

Four policies (`mm/include/mm/quoter.hpp`, `mm/src/quoter.cpp`), each
**strictly additive** on the one before it via a template-method pattern:
`InventorySkewQuoter` exposes `reservation_price()` / `half_spread_delta()`
/ `should_withdraw()` as virtual hooks, and each subclass overrides only
the one piece it changes, calling the parent's implementation and adding
to it rather than duplicating the quoting formula. Every numeric parameter
lives in one `QuoterConfig` struct — no magic numbers in a policy body.

1. **`SymmetricQuoter`** — the baseline every other policy is measured
   against. Fixed half-spread around the mid, no inventory response:
   `bid = mid - half_spread`, `ask = mid + half_spread`.

2. **`InventorySkewQuoter`** (Avellaneda-Stoikov) — quotes symmetrically
   around a reservation price `r` that skews away from mid in proportion
   to inventory `q`, with a half-spread `delta` that widens with risk
   aversion `gamma`, volatility, and time remaining, and narrows as the
   market's own fill-intensity decay rate `kappa` increases:

   ```
   r     = mid - q * gamma * sigma^2 * (T - t)
   delta = gamma * sigma^2 * (T - t) + (2 / gamma) * ln(1 + gamma / kappa)
   bid = r - delta,  ask = r + delta
   ```

   `T` is `session_length_s` (the replay window's own duration) and `t` is
   elapsed seconds since the first event this policy saw. **Estimation**:
   - `sigma` is the realized volatility of the mid over a rolling
     `sigma_window_s` window (default 30s), computed as the standard
     realized-variance estimator — sum of squared price *differences*
     (not log-returns; the formula above needs `sigma` in price units, not
     fractional units) divided by the window's actual elapsed span — which
     handles bookTicker's irregular tick spacing without assuming a fixed
     `dt`. Falls back to `sigma_floor` before the window has enough data.
   - `kappa` is the reciprocal of the rolling **median** trade-to-mid
     distance over `kappa_window_s` (default 60s), treating that empirical
     distance distribution as approximately exponential (the standard
     fill-intensity-decay assumption) and using the median rather than the
     mean as its location estimate. This matters: on this dataset the mean
     trade distance (~$0.44) and the median (~$0.05) differ by almost 9x,
     because a handful of large, aggressive prints that walk well past the
     touch drag the mean out — using it would make `kappa` (and therefore
     the quoted spread) far too wide. Both are simplifications of the full
     log-linear intensity regression from the original literature.

   **A note on the formula as specified**: the brief's formula names
   `delta` the "optimal half-spread" directly (`bid = r - delta`,
   `ask = r + delta`), whereas Avellaneda & Stoikov (2008)'s own paper
   defines that same expression as the optimal *total* spread (ask − bid),
   split symmetrically in half per side. This implementation follows the
   brief literally, since that's also what `mm/julia/as_reference.jl`
   independently reimplements for the Section 8 cross-check — but it's
   worth knowing this quotes a full spread of `2*delta`, twice the
   original paper's prescription for the same inputs, if you go compare
   against the paper directly.

3. **`ImbalanceTiltQuoter`** — adds a tilt to the reservation price:
   `tilt = imbalance_weight * (bid_qty - ask_qty)/(bid_qty + ask_qty) +
   trade_flow_weight * (signed trade volume) / (total trade volume)` over
   a rolling `trade_flow_window_s` (default 5s), where signed volume is
   `+qty` for buyer-initiated trades and `-qty` for seller-initiated ones.
   Both ratios are naturally bounded in `[-1, 1]`. The intent, per the
   brief: step away from the side that looks like it's about to run the
   strategy over — heavy resting size on the bid, or a run of
   buyer-initiated prints, both tilt quotes *up*, away from an ask that
   looks like it's about to get lifted.

4. **`VolGuardQuoter`** — adds spread widening,
   `extra_half_spread = vol_widen_coeff * max(0, short_sigma -
   baseline_sigma)`, comparing a short `vol_guard_window_s` (default 5s)
   realized-vol estimate against the same 30s baseline `sigma` above, so
   widening only kicks in on a genuine short-horizon spike, not the
   ordinary background level. Past `vol_withdraw_threshold` (on
   short-horizon sigma) or `intensity_withdraw_threshold` (trades/sec over
   the same short window), it withdraws entirely (`QuoteAction.active =
   false`) rather than quoting wider.

**Defaults were calibrated from this dataset's own statistics** (computed
directly from `events.bin`, not guessed): mean full spread ≈ $0.10, mean
mid-to-mid realized sigma ≈ $0.91/√s, mean trade-to-mid distance ≈ $0.44
but median ≈ $0.05, trade intensity ≈ 10.4/s. Sanity-run against the full
30-minute file: `SymmetricQuoter` quotes a constant $0.05 half-spread;
`InventorySkewQuoter` averages a $0.20 half-spread (min $0.10, max $1.53);
`ImbalanceTiltQuoter` has an identical spread distribution (confirming the
tilt only moves price, never width — the additive design working as
intended) with different bid/ask levels; `VolGuardQuoter` widens to a
$0.30 average and withdraws for about 7% of the session. None of the four
ever produced a `NaN`/`Inf` quote across the full replay.

Full quantitative comparison — fill rates, adverse-selection markouts, and
the percentage improvement of each policy over the baseline — is Section
6's ablation table, not hand-summarized here.

## Risk

`mm/include/mm/risk.hpp` (header-only) enforces a hard maximum absolute
inventory, `RiskConfig::max_abs_inventory`, via two mechanisms that work
together rather than either alone:

1. **`RiskManagedQuoter`** wraps any of the four policies and clamps each
   side's quoted quantity at submission time so that, in isolation, no
   single resulting fill could push `|inventory|` past the limit. At the
   limit this naturally collapses to one-sided quoting in the
   position-reducing direction — the increasing side's safe quantity
   clamps to exactly zero — which is what makes the required behavior
   ("quotes one-sided only... in the direction that reduces position")
   observable in the quotes themselves, not just in the fill bookkeeping.

2. **`clamp_fill_to_limit`** is the actual, unconditional enforcement
   point, applied by the driver at the moment a fill is about to be
   applied to the running true inventory. **This turned out to be
   necessary, not redundant**: submission-time clamping alone is
   insufficient once quote latency is greater than zero. A quote is sized
   against inventory as it stood at submission time, but does not take
   effect until `latency_ms` later, and can remain the live resting order
   for a while after that — during which fills on *other*, independently
   resting orders can move inventory further before this one is replaced.
   An ad hoc integration run surfaced exactly this: with `latency_ms=25`
   and a 1-`order_qty` submission-time safety margin, peak inventory
   reached `0.064` against a configured cap of `0.05`; at `latency_ms=100`
   it reached `0.101` — roughly double the cap. Adding the fill-time clamp
   — which uses the *true* inventory at the instant of the fill, not a
   stale submission-time estimate, and so cannot be fooled by any amount
   of latency — brought peak inventory back to exactly `0.05` at both
   latencies, with zero breaches. `mm/tests/test_invariants.cpp` (Section
   7) asserts this holds across the full replay at every latency in the
   sweep, not just the two spot-checked here.

**End-of-session flatten**: `flatten_at_mid(inventory, mid, ts_ns)`
returns a synthetic closing `Fill` — a buy if short, a sell if long, sized
to exactly zero out the remaining position — priced at the prevailing mid
rather than resting passively for a fill that the session has run out of
time to wait for. It flows through the exact same P&L accounting as any
other fill (Section 6): the cost of flattening is booked, never hidden.

## Metrics

`mm/include/mm/metrics.hpp` + `mm/src/metrics.cpp` own the orchestration
that everything before this section built toward: `run_backtest()` wraps a
policy in `RiskManagedQuoter`, drives it through `Replay`, feeds
`FillModel`, applies `clamp_fill_to_limit` to every fill against the true
running inventory, flattens at the end via `flatten_at_mid`, and computes
every metric below from the resulting fill history and the complete
replayed book. `mm/src/main.cpp` (`mm_backtester`) is the CLI over this —
one policy, one latency, one CSV row or printed summary per run — and is
the *only* place any of these numbers are computed; the experiment
scripts (below) shell out to it repeatedly and never recompute a metric
themselves.

**P&L decomposition** — three components that sum to total P&L *exactly*,
by construction, not approximately (`mm/tests/test_invariants.cpp` checks
this to machine precision). For fill `i` with signed quantity `q_i`
(+buy/−sell), execution price `p_i`, the contemporaneous mid `m_i`, and
the mid at a fixed markout horizon `h_i` (5s, clamped to session end):

```
spread_capture_i    = -q_i * (p_i - m_i)          // edge earned at execution
adverse_selection_i =  q_i * (h_i - m_i)           // P&L over the 5s after the fill
inventory_mtm_i      =  q_i * (M - h_i)             // P&L from 5s-after to session end, M = final mid
```

These three telescope to `q_i * (M - p_i)` — precisely fill `i`'s true
contribution to total mark-to-market P&L (`cash + inventory*M`) — for any
horizon, so the identity isn't a property of the specific 5s choice.
5s was picked as the "official" decomposition horizon because it's the
middle of the three markout horizons below, not because it's special.

**Markout curves**: for every genuine fill (the end-of-session flatten is
excluded — it is a forced unwind at the terminal mid, not a market
event to be adversely selected against, and would just add a
mechanically-always-zero data point), the same markout formula
(`signed_qty * (mid_at_horizon - mid_at_fill)`) is computed at +1s, +5s,
and +30s, and reported as mean/median/stdev, split by side (buy/sell) and
pooled.

**Fill statistics**: `fill_rate` = genuine fills / total market trades in
the window (what fraction of the market's own trades did this strategy
participate in); `quoted_half_spread_mean` / `effective_half_spread_mean`
= mean half-spread while actively two-sided-quoting vs. mean
`|fill_px - mid_at_fill|` across fills, in the same units for direct
comparison; `avg_time_in_queue_s` = mean time between a resting order
becoming active and the fill that consumed it (tracked by `FillModel`
itself via `Side::activated_ts_ns`, since it already owns queue
activation); `fills_per_hour`.

**Risk statistics**: `max_abs_inventory` and `time_at_limit_s` (seconds
spent with `|inventory|` at the configured cap); `pnl_sharpe_per_minute` =
mean/stdev of minute-over-minute mark-to-market P&L changes, deliberately
*not* annualized — a 30-minute session has no meaningful "per year" scale,
so annualizing would misrepresent rather than clarify; `max_drawdown` =
largest peak-to-trough decline in the cumulative mark-to-market P&L series.

### Ablation: all four policies

`mm/scripts/run_ablation.py` runs all four policies over the identical
replay at a fixed `latency_ms=5` (nonzero, so the adverse-selection
mechanism this whole module measures is actually active — at `latency=0`
there would be nothing to ablate against). Committed output:
[`mm/results/ablation.csv`](results/ablation.csv),
[`mm/results/ablation.png`](results/ablation.png).

| Policy | Mean adverse selection cost/fill | % reduction vs. baseline | Total P&L |
|---|---|---|---|
| SymmetricQuoter (baseline) | 0.010347 | — | −18.1987 |
| InventorySkewQuoter | 0.009416 | 9.0% | −10.3341 |
| ImbalanceTiltQuoter | 0.009179 | 11.3% | −9.6821 |
| VolGuardQuoter | 0.008710 | 15.8% | −5.6608 |

("Adverse selection cost" here is the sign-flipped mean 5s markout, so
"reduction" reads in plain English: a bigger number is a bigger
improvement.) Each policy strictly reduces mean adverse-selection cost
over the one before it, monotonically, exactly matching the additive
construction order. **All four policies still lose money in total** on
this particular 30-minute window — the baseline's own quoted half-spread
(`$0.05`) already exceeds the market's own realized (effective) spread
much of the time, and every policy from `InventorySkewQuoter` onward
quotes an even *wider* baseline half-spread (`~$0.17-0.30`, from `kappa`'s
realistic calibration — see "Quoting policies" above) than the prevailing
`~$0.10` market spread, so none of them are actually competitive with the
real order book most of the time. **This is reported as it is**: the
ablation's job is to isolate the effect of each additive mechanism on
adverse selection, and it does that cleanly and monotonically; it is not
evidence any of these four, as configured, is a strategy that should be
traded. A tighter default half-spread would very likely flip several of
these to profitable — that experiment is future work, not run here,
because changing `half_spread` isn't what Section 6 asked this experiment
to isolate.

### Latency sweep: best policy at 0/1/5/25/100ms

`mm/scripts/run_latency_sweep.py` picks the best policy from the ablation
*objectively* — the highest `total_pnl` row in `ablation.csv`, never
hand-picked — which was `VolGuardQuoter`, and sweeps
`FillModelConfig::latency_ms` over `{0, 1, 5, 25, 100}`. Committed output:
[`mm/results/latency_sweep.csv`](results/latency_sweep.csv),
[`mm/results/latency_sweep.png`](results/latency_sweep.png) — **the most
interesting chart in this repo**, and the one that connects directly to
the broader latency/MEV thesis: `latency_ms` is exactly the window during
which a quote is known-stale but still resting and fillable, so this is a
direct measurement of what one-way latency costs a passive quoter.

| latency (ms) | Spread capture | Total P&L | Adverse selection |
|---|---|---|---|
| 0 | 0.0061 | −0.1136 | −0.2489 |
| 1 | −0.4820 | −3.9351 | −4.2843 |
| 5 | −0.9138 | −5.6608 | −5.6181 |
| 25 | −2.1836 | −10.7486 | −10.6001 |
| 100 | −4.4958 | −17.3551 | −12.4221 |

At zero latency, total P&L is essentially flat (−0.11 on a session that
otherwise moves tens of dollars) — with no window during which a quote is
known-stale, there is almost nothing to be adversely selected on. By
100ms, total P&L has degraded to −17.36, over 150x worse, with adverse
selection alone accounting for the majority of the loss. **This is the
whole thesis in one number**: the same strategy, the same market data, the
same everything except how long a stale quote stays exposed — and the
difference between "fast" and "slow" is the difference between breakeven
and a substantial loss. This is exactly the mechanism behind why speed
matters in traditional HFT queue priority and in on-chain MEV races alike:
being slow to react doesn't just mean missing opportunities, it means
actively being the counterparty of last resort to everyone who reacted
first.
