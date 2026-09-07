#include "optionspricer/black_scholes.hpp"
#include "optionspricer/monte_carlo.hpp"
#include "test_utils.hpp"

#include <cstdint>
#include <initializer_list>
#include <string>

using namespace optionspricer;
using testutils::check;

int main() {
    const double S = 100.0, K = 105.0, r = 0.04, q = 0.0, sigma = 0.25,
                 T = 0.5;
    const double bs_price =
        black_scholes(S, K, r, q, sigma, T, OptionType::Call).price;

    // Plain Monte Carlo: the analytic price should fall inside the reported
    // 95% confidence interval.
    {
        const MCResult mc = monte_carlo_price(S, K, r, q, sigma, T,
                                               OptionType::Call, 300000,
                                               /*antithetic=*/false, 42);
        check(mc.ci_lower <= bs_price && bs_price <= mc.ci_upper,
              "plain MC confidence interval contains the analytic price");
        check(mc.ci_upper > mc.ci_lower, "confidence interval is non-degenerate");
    }

    // Antithetic Monte Carlo: CI should still contain the analytic price,
    // and variance reduction should be reported as an improvement (>1).
    {
        const MCResult mc = monte_carlo_price(S, K, r, q, sigma, T,
                                               OptionType::Call, 150000,
                                               /*antithetic=*/true, 42);
        check(mc.ci_lower <= bs_price && bs_price <= mc.ci_upper,
              "antithetic MC confidence interval contains the analytic price");
        check(mc.variance_reduction > 1.0,
              "antithetic variates reduce estimator variance");
    }

    // More paths should shrink the standard error.
    {
        const MCResult mc_small = monte_carlo_price(
            S, K, r, q, sigma, T, OptionType::Call, 5000, false, 7);
        const MCResult mc_large = monte_carlo_price(
            S, K, r, q, sigma, T, OptionType::Call, 500000, false, 7);
        check(mc_large.std_error < mc_small.std_error,
              "standard error shrinks as path count grows");
    }

    // Multi-threading determinism: 3,000,000 paths spans 3 of the pricer's
    // fixed 2^20-path chunks, so this actually exercises multiple threads
    // computing multiple independently-seeded chunks (unlike the small path
    // counts above, which all fit in a single chunk). Chunk boundaries are
    // fixed by n_paths alone, so every thread count must reduce to the same
    // set of chunk sums in the same order -- the result must be exactly
    // equal, not just close, for any n_threads.
    {
        const std::uint64_t n_paths = 3'000'000;
        const std::uint64_t seed = 123;

        const MCResult mc1 = monte_carlo_price(S, K, r, q, sigma, T, OptionType::Call,
                                                n_paths, /*antithetic=*/true, seed, 1);
        const MCResult mc2 = monte_carlo_price(S, K, r, q, sigma, T, OptionType::Call,
                                                n_paths, /*antithetic=*/true, seed, 2);
        const MCResult mc4 = monte_carlo_price(S, K, r, q, sigma, T, OptionType::Call,
                                                n_paths, /*antithetic=*/true, seed, 4);
        const MCResult mc8 = monte_carlo_price(S, K, r, q, sigma, T, OptionType::Call,
                                                n_paths, /*antithetic=*/true, seed, 8);
        // n_threads=0 (auto-detect hardware_concurrency) must be no different
        // from any explicit thread count: the chunk set never depends on it.
        const MCResult mc_auto = monte_carlo_price(S, K, r, q, sigma, T, OptionType::Call,
                                                    n_paths, /*antithetic=*/true, seed, 0);

        for (const MCResult* mc : {&mc2, &mc4, &mc8, &mc_auto}) {
            check(mc->price == mc1.price, "price is bit-identical across thread counts");
            check(mc->std_error == mc1.std_error,
                  "std_error is bit-identical across thread counts");
            check(mc->ci_lower == mc1.ci_lower,
                  "ci_lower is bit-identical across thread counts");
            check(mc->ci_upper == mc1.ci_upper,
                  "ci_upper is bit-identical across thread counts");
        }
    }

    // Parallel result still brackets the analytic Black-Scholes price, across
    // a few strikes and maturities, at a path count (2,000,000, i.e. 2
    // chunks) large enough to actually run on multiple threads.
    {
        const struct { double K; double T; } cases[] = {
            {90.0, 0.5}, {100.0, 0.5}, {110.0, 0.5}, {100.0, 2.0},
        };
        for (const auto& c : cases) {
            const double bs = black_scholes(S, c.K, r, q, sigma, c.T, OptionType::Call).price;
            const MCResult mc = monte_carlo_price(S, c.K, r, q, sigma, c.T, OptionType::Call,
                                                   2'000'000, /*antithetic=*/true,
                                                   /*seed=*/99, /*n_threads=*/4);
            check(mc.ci_lower <= bs && bs <= mc.ci_upper,
                  "multi-threaded MC confidence interval contains the analytic price (K=" +
                      std::to_string(c.K) + ", T=" + std::to_string(c.T) + ")");
        }
    }

    // Antithetic variates still reduce variance relative to plain MC at the
    // same n_paths when running multi-threaded.
    {
        const MCResult mc_plain = monte_carlo_price(S, K, r, q, sigma, T, OptionType::Call,
                                                     2'000'000, /*antithetic=*/false,
                                                     /*seed=*/55, /*n_threads=*/4);
        const MCResult mc_anti = monte_carlo_price(S, K, r, q, sigma, T, OptionType::Call,
                                                    2'000'000, /*antithetic=*/true,
                                                    /*seed=*/55, /*n_threads=*/4);
        check(mc_anti.std_error < mc_plain.std_error,
              "antithetic variates reduce standard error at equal paths (multi-threaded)");
        check(mc_anti.variance_reduction > 1.0,
              "antithetic variates report variance_reduction > 1 (multi-threaded)");
    }

    return testutils::report("test_monte_carlo");
}
