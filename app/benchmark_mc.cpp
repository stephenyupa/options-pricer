// Timing benchmark for the multi-threaded Monte Carlo pricer: prices a
// fixed contract at a fixed path count across several thread counts,
// verifying every run agrees exactly with the serial (n_threads=1) result
// before reporting wall time and speedup.

#include "optionspricer/monte_carlo.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace optionspricer;

int main() {
    const double S = 100.0, K = 100.0, r = 0.05, q = 0.0, sigma = 0.20, T = 1.0;
    const std::uint64_t n_paths = 10'000'000;
    const std::uint64_t seed = 42;

    std::printf("Monte Carlo threading benchmark: %llu paths, antithetic, seed=%llu\n",
                static_cast<unsigned long long>(n_paths),
                static_cast<unsigned long long>(seed));
    std::printf("Contract: European call, S=%.0f K=%.0f r=%.2f q=%.2f sigma=%.2f T=%.1f\n\n",
                S, K, r, q, sigma, T);

    const std::vector<unsigned int> thread_counts = {1, 2, 4, 8};

    std::printf("%8s %14s %14s %10s\n", "threads", "price", "wall time(s)", "speedup");
    double serial_seconds = 0.0;
    double serial_price = 0.0;

    for (unsigned int nt : thread_counts) {
        const auto t0 = std::chrono::steady_clock::now();
        const MCResult mc = monte_carlo_price(S, K, r, q, sigma, T, OptionType::Call,
                                               n_paths, /*antithetic=*/true, seed, nt);
        const auto t1 = std::chrono::steady_clock::now();
        const double seconds = std::chrono::duration<double>(t1 - t0).count();

        if (nt == 1) {
            serial_seconds = seconds;
            serial_price = mc.price;
        } else if (mc.price != serial_price) {
            std::fprintf(stderr,
                         "DETERMINISM FAILURE: threads=%u price=%.17g != serial price=%.17g\n",
                         nt, mc.price, serial_price);
            return 1;
        }

        std::printf("%8u %14.6f %14.4f %10.2f\n", nt, mc.price, seconds,
                    serial_seconds / seconds);
    }

    std::printf("\nAll thread counts reproduced the identical price %.6f (bit-for-bit).\n",
                serial_price);
    return 0;
}
