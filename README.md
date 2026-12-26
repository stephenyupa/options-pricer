# options-pricer

A small C++17 options pricing library with no dependencies beyond the
standard library: a closed-form Black-Scholes pricer, a multi-threaded Monte
Carlo pricer under geometric Brownian motion, a Cox-Ross-Rubinstein binomial
tree, and a Crank-Nicolson finite-difference solver — plus a validation
harness that checks them against each other across a grid of market
parameters (including a negative rate) and prints the results.

The repository also holds two market-making studies: [`fx/`](fx/README.md), an FX
microstructure study in q and Python on real EUR/USD, GBP/USD, EUR/GBP and
USD/JPY quotes, and [`mm/`](mm/README.md), a C++ backtester on Binance futures
data.

## Layout

```
include/optionspricer/   public headers (black_scholes.hpp, monte_carlo.hpp, binomial_tree.hpp, fd_pricer.hpp, ...)
src/                      implementations
app/main.cpp              validation harness (the entry point that matters)
app/benchmark_mc.cpp      Monte Carlo threading benchmark
tests/                    unit tests, run via ctest
```

## Building

Requires CMake >= 3.15 and a C++17 compiler. No other dependencies.

```sh
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j
```

This produces `validation_harness`, `benchmark_mc`, plus five test
executables. Compiles clean under `-Wall -Wextra` (enabled by default for
every target). Threading uses `<thread>` from the standard library only
(linked via CMake's `Threads::Threads`) — no OpenMP or TBB.

Run the tests:

```sh
ctest --output-on-failure
```

Run the harness:

```sh
./validation_harness
```

Run the Monte Carlo threading benchmark:

```sh
./benchmark_mc
```

## Library usage

```cpp
#include "optionspricer/black_scholes.hpp"
#include "optionspricer/monte_carlo.hpp"
#include "optionspricer/binomial_tree.hpp"

using namespace optionspricer;

// S, K, r, q, sigma, T
BSResult bs = black_scholes(100.0, 100.0, 0.05, 0.0, 0.20, 1.0, OptionType::Call);
// bs.price, bs.delta, bs.gamma, bs.vega, bs.theta, bs.rho

MCResult mc = monte_carlo_price(100.0, 100.0, 0.05, 0.0, 0.20, 1.0,
                                 OptionType::Call, /*n_paths=*/100000,
                                 /*antithetic=*/true, /*seed=*/42,
                                 /*n_threads=*/0); // 0 = hardware_concurrency()
// mc.price, mc.std_error, mc.ci_lower, mc.ci_upper, mc.variance_reduction

double amer_put = binomial_price(100.0, 100.0, 0.05, 0.0, 0.20, 1.0,
                                  OptionType::Put, ExerciseStyle::American,
                                  /*steps=*/500);

BSResult fd = fd_price(100.0, 100.0, 0.05, 0.0, 0.20, 1.0, OptionType::Put,
                        ExerciseStyle::American, /*M=*/800, /*N=*/800);
// fd.price, fd.delta, fd.gamma (vega/theta/rho are not computed by this pricer)
```

**Conventions**: `vega` and `rho` are per unit change (per 1.00, i.e. per
100 volatility points / 100 rate points), not per 1%. `theta` is per year,
not per calendar day. All four pricers take a continuous dividend yield
`q` (pass `0.0` if none).

## Multi-threaded Monte Carlo

`monte_carlo_price` takes an `n_threads` parameter (default `0`, meaning
`std::thread::hardware_concurrency()`) that splits path generation across
`std::thread` workers — standard-library threading only, no OpenMP or TBB.

**Determinism guarantee**: for a fixed `(seed, n_paths)`, the result is
bit-identical no matter what `n_threads` is. This isn't "close enough" —
`price`, `std_error`, `ci_lower`, and `ci_upper` compare exactly equal
(`==`) across `n_threads` = 1, 2, 4, 8, and the auto-detected default. It's
achieved by three rules, all enforced in `src/monte_carlo.cpp`:

1. **Chunking depends only on `n_paths`, never on `n_threads`.** Paths are
   split into fixed-size chunks of 2²⁰ (1,048,576) paths each; the number
   and boundaries of chunks for a given `n_paths` are the same whether you
   ask for 1 thread or 100. Threads only change how those fixed chunks get
   *scheduled* — contiguous ranges of chunks are handed to however many
   workers are actually used (`min(n_threads, n_chunks)`) — never what gets
   computed.
2. **Each chunk seeds its own independent RNG stream**, derived from the
   master seed and the chunk index via `std::seed_seq` (chunk 0 reuses the
   raw master seed unchanged). Concurrent chunks can't safely share one
   mutable `std::mt19937_64`, so every chunk gets its own, and which chunk a
   given path falls into depends only on its index, not on scheduling.
   A consequence: `n_paths <= 2^20` always lands in a single chunk, so for
   every path count used by this repo's existing single-threaded tests
   (<= 500,000), `n_threads=1` reproduces the pre-threading implementation's
   output exactly, bit-for-bit.
3. **Partial sums are reduced in chunk-index order**, never completion
   order. Each chunk accumulates its own partial sum and sum-of-squares
   (for both the antithetic pair-average estimator and the underlying
   individual draws); the master thread adds them up `chunk[0] + chunk[1] +
   ...` regardless of which thread finished which chunk first or fastest.
   Floating-point addition isn't associative, so fixing the order is what
   makes the final `price`/`std_error`/CI bit-identical rather than merely
   statistically equivalent.

Antithetic variates and `variance_reduction` are unaffected: each chunk
runs the same paired-draw logic as before, just over its own sub-range and
its own RNG stream, and the pooled sums combine exactly as they did in the
single-threaded version.

### Measured speedup

`./benchmark_mc` prices a fixed ATM European call (`S=K=100, r=5%,
sigma=20%, T=1y`) at 10,000,000 antithetic paths across 1/2/4/8 threads, on
a 12-core Apple Silicon Mac, verifying every run's price against the serial
run before reporting timing:

| Threads | Price | Wall time (s) | Speedup |
|---|---|---|---|
| 1 | 10.450907 | 0.343 | 1.00× |
| 2 | 10.450907 | 0.170 | 2.01× |
| 4 | 10.450907 | 0.104 | 3.30× |
| 8 | 10.450907 | 0.069 | 4.97× |

Every thread count reproduces the exact same price, `10.450907`, to the
last bit. Speedup falls short of linear (4 threads gives 3.3×, not 4×; 8
gives 5.0×, not 8×) because this is only a 12-physical-core machine already
running other work, and because at ~1.05M paths per chunk there are only
10 chunks total for 10M paths — 8 workers split 10 chunks unevenly (some
get 2 chunks, some get 1), so the tail worker with 2 chunks caps the
speedup below what 8 perfectly-balanced workers would achieve.

## Validation harness

`validation_harness` runs a 48-scenario grid — moneyness `{0.8, 1.0, 1.2}` ×
volatility `{20%, 40%}` × maturity `{3mo, 1y}` × rate `{+3%, -2%}` ×
`{call, put}` — and prints four sections.

### Section 1: grid vs analytic benchmark

Every row prices the same contract three ways (Black-Scholes analytic,
Monte Carlo with antithetic variates and a 95% CI, and a 1000-step CRR
binomial tree) and reports each numerical method's absolute error against
the analytic price. Excerpt (ATM rows):

| Type | S/K | sigma | T | r | BS Price | MC Price | MC 95% CI | Binom Price | Binom Err |
|---|---|---|---|---|---|---|---|---|---|
| Call | 1.00 | 0.20 | 0.25 | 0.03 | 4.3576 | 4.3522 | [4.3315, 4.3730] | 4.3566 | 0.0010 |
| Put  | 1.00 | 0.20 | 0.25 | 0.03 | 3.6104 | 3.6215 | [3.6048, 3.6383] | 3.6094 | 0.0010 |
| Call | 1.00 | 0.20 | 1.00 | 0.03 | 9.4134 | 9.4321 | [9.3859, 9.4784] | 9.4114 | 0.0020 |
| Put  | 1.00 | 0.20 | 1.00 | -0.02 | 9.0962 | 9.1044 | [9.0759, 9.1329] | 9.0941 | 0.0020 |
| Call | 1.00 | 0.40 | 1.00 | 0.03 | 17.1387 | 17.2148 | [17.1026, 17.3269] | 17.1348 | 0.0039 |

Across all 48 scenarios, the binomial tree (1000 steps) matches the
analytic price to within ~0.004 absolute, and Monte Carlo (100k antithetic
pairs, i.e. 200k draws) matches to within its own standard error in the
large majority of scenarios — full table is printed by running the
harness.

**On the "assert MC is within its CI" requirement**: a correctly
calibrated 95% CI is *supposed* to miss the true value about 5% of the
time — that's what "95%" means. Asserting that every single one of 48
rows lands inside its own CI would be asserting a statistical
impossibility, and would make the harness flaky by design (fail ~1 in 4
runs on 48 independent 95%-CI trials). Instead, the harness checks the
**aggregate** miss rate against the ~5% expectation (asserting it stays
under a generous 20% ceiling) — that's the check that actually catches a
biased or broken Monte Carlo estimator. On the current run: 3/48 misses
(6.25%), consistent with correct calibration.

### Section 2: binomial convergence (O(1/N))

ATM European call, S=K=100, r=5%, sigma=20%, T=1y, Black-Scholes price =
**10.4506**:

| N | Binomial Price | Abs Error | N × Error |
|---|---|---|---|
| 10 | 10.2534 | 0.1972 | 1.97 |
| 50 | 10.4107 | 0.0399 | 1.99 |
| 100 | 10.4306 | 0.0200 | 2.00 |
| 500 | 10.4466 | 0.0040 | 2.00 |
| 1000 | 10.4486 | 0.0020 | 2.00 |
| 5000 | 10.4502 | 0.0004 | 2.00 |

`N × Error` staying essentially constant (~2.0) across two orders of
magnitude in `N` is the signature of `O(1/N)` convergence of the CRR tree
to the Black-Scholes limit.

### Section 3: put-call parity

Checked across all 24 call/put pairs in the grid:
`max |C - P - (S·e^(-qT) - K·e^(-rT))| = 1.78e-14` — machine precision, as
expected from a closed-form analytic pricer.

### Section 4: American vs. European exercise

- **American put ≥ European put**: verified across all 24 put scenarios.
  This dominance is model-free (an American holder can always choose not
  to exercise early and replicate the European payoff), so it's checked
  unconditionally.
- **American call = European call when `q = 0`**: verified across the 12
  call scenarios with `r ≥ 0` (max diff `0.0`, i.e. exact to machine
  precision — no early exercise node was ever selected).
- **Negative-rate subtlety**: the textbook "no early exercise for calls
  without dividends" result implicitly assumes `r ≥ 0` — the proof relies
  on `K·e^(-rT) ≤ K`, which flips when `r < 0`. With a negative rate,
  deferring payment of the strike is a net cost (holding cash decays under
  negative rates), so early exercise on an American call can become
  optimal even with zero dividends. This grid deliberately includes
  `r = -2%`, and all 12 of those call scenarios do show a real (>1e-6)
  early-exercise premium, confirming the effect rather than hiding it. The
  harness only asserts the equality where the textbook result actually
  applies (`r ≥ 0`) and separately asserts dominance (`American ≥
  European`) for the `r < 0` calls.
- **Dividend case**: with `S=100, K=90, r=3%, q=6%, T=1y`, European call =
  11.1516, American call = 12.0089 — a real 0.857 early-exercise premium
  from the dividend, as expected.

## Finite-difference (Crank-Nicolson) pricer

`fd_price` (`src/fd_pricer.cpp`) solves the Black-Scholes PDE directly on a
grid, rather than sampling paths or building a tree. In backward time
`tau = T - t`:

```
V_tau = 0.5*sigma^2*S^2*V_SS + (r-q)*S*V_S - r*V
```

Central differences on a uniform grid in `S` give a tridiagonal spatial
operator `L` at each interior node, and a theta-scheme

```
(I - th*dt*L) V^{n+1} = (I + (1-th)*dt*L) V^n
```

advances one time step, with `th = 0.5` giving Crank-Nicolson (second order
in both space and time — `test_fd_pricer` checks the error roughly
quarters each time `M` and `N` are doubled together).

- **Rannacher smoothing**: pure Crank-Nicolson rings badly against the kink
  in a vanilla payoff (the second derivative is discontinuous at the
  strike), producing oscillating gamma near `K`. The first
  `rannacher_steps` (default 2) run fully implicit (`th = 1.0`) instead,
  which damps the oscillation, before switching to Crank-Nicolson for the
  rest of the timeline.
- **Projected SOR for American exercise**: early exercise turns each time
  step into a linear complementarity problem (`V >= payoff` everywhere,
  with complementary slackness) rather than a plain linear solve. Instead
  of the direct Thomas algorithm used for European contracts, the American
  case solves that constrained system iteratively with projected
  successive over-relaxation (SOR with `omega = 1.2`, clamping each
  updated value to at least the immediate-exercise payoff on every sweep)
  until the update shrinks below `1e-12` or `20000` iterations pass.

The solver reuses `BSResult` for its output: `price`, `delta`, and `gamma`
come straight off the grid (central differences around the node `S0` is
pinned to, so no interpolation is needed for the price itself); `vega`,
`theta`, and `rho` aren't computed here and stay at `BSResult`'s default of
`0.0`.

## Testing

`tests/` has one executable per component, run via `ctest`:

- `test_black_scholes` — checks a known textbook price (Hull's ATM
  example), put-call parity, and every closed-form Greek against a central
  finite difference of the closed-form price itself (so the Greeks are
  checked for internal consistency, not just against hand-copied numbers).
- `test_binomial_tree` — checks convergence to the Black-Scholes price as
  step count grows, American call = European call with no dividend,
  American put ≥ European put, and a dividend case where the American call
  premium is strictly positive.
- `test_monte_carlo` — checks the analytic price falls inside the 95% CI
  for both plain and antithetic estimators, checks antithetic variates
  actually reduce variance (`variance_reduction > 1`), checks standard
  error shrinks as path count grows, and (multi-threading) checks that
  `price`/`std_error`/`ci_lower`/`ci_upper` are bit-identical across
  `n_threads` = 1/2/4/8/auto at a path count spanning multiple chunks, that
  the parallel CI still brackets the analytic price across several strikes
  and maturities, and that antithetic variance reduction still holds when
  running multi-threaded.
- `test_parity` — put-call parity across a 36-scenario grid spanning
  moneyness, volatility, maturity, and rate (including negative).
- `test_fd_pricer` — checks the Crank-Nicolson error ratio converges near
  the theoretical 4.0 (second-order in space and time) as `M`/`N` double,
  put-call parity on the grid, delta/gamma against the closed-form
  Black-Scholes Greeks, American put dominance over the European price on
  the same grid, and prints the gamma-ringing difference between
  Rannacher-smoothed and pure Crank-Nicolson runs near the strike.

## Implementation notes

- The normal CDF is computed as `N(x) = 0.5 * erfc(-x / sqrt(2))` using
  `std::erfc`, giving full double precision rather than a polynomial
  approximation.
- Monte Carlo draws `S_T` directly from the exact GBM solution (no
  discretization/Euler error): `S_T = S_0 * exp((r - q - sigma^2/2)T +
  sigma*sqrt(T)*Z)`, `Z ~ N(0,1)` via `std::mt19937_64` +
  `std::normal_distribution`.
- Antithetic variates pair each `Z` draw with `-Z`; the reported
  `variance_reduction` is the ratio of the naive estimator variance (same
  total number of normal draws, treated as independent) to the achieved
  paired-average estimator variance.
- Monte Carlo path generation parallelizes over fixed, `n_paths`-derived
  chunks (see "Multi-threaded Monte Carlo" above); this is the one place
  in the library where `std::thread` is used, and the only reason the
  library links `Threads::Threads`.
- The binomial tree is CRR: `u = exp(sigma*sqrt(dt))`, `d = 1/u`,
  `p = (exp((r-q)dt) - d) / (u - d)`, with backward induction comparing
  continuation value against intrinsic exercise value at each node for
  American exercise.
