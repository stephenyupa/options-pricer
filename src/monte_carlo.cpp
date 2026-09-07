#include "optionspricer/monte_carlo.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <thread>
#include <vector>

namespace optionspricer {

namespace {

inline double payoff(double S_T, double K, OptionType type) {
    if (type == OptionType::Call) {
        return std::max(S_T - K, 0.0);
    }
    return std::max(K - S_T, 0.0);
}

// Sample mean and (unbiased) sample variance from running sums.
struct MeanVar {
    double mean = 0.0;
    double variance = 0.0;
};

MeanVar mean_and_variance(double sum, double sumsq, std::uint64_t n) {
    MeanVar mv;
    mv.mean = sum / static_cast<double>(n);
    if (n > 1) {
        const double sumsq_over_n = sumsq / static_cast<double>(n);
        mv.variance = (sumsq_over_n - mv.mean * mv.mean) *
                      static_cast<double>(n) / static_cast<double>(n - 1);
        mv.variance = std::max(mv.variance, 0.0);
    }
    return mv;
}

// Paths are partitioned into fixed-size chunks, independent of thread count,
// so the same (seed, n_paths) always yields the same chunk boundaries no
// matter how many threads are used to compute them. Chosen large enough
// that every n_paths value in this repo's existing single-threaded test
// suite (<= 500,000) lands in a single chunk.
constexpr std::uint64_t kChunkSize = 1ULL << 20;

struct ChunkAccum {
    double sum_individual = 0.0;
    double sumsq_individual = 0.0;
    std::uint64_t n_individual = 0;
    double sum_sample = 0.0;
    double sumsq_sample = 0.0;
};

// Chunk 0 always reuses the raw master seed unchanged, so whenever n_paths
// fits in a single chunk, this is bit-for-bit the same
// std::mt19937_64(seed) stream the pre-parallel implementation used --
// n_threads=1 (or any n_threads) then reproduces today's serial output
// exactly. Later chunks derive an independent stream from (seed, chunk)
// via std::seed_seq, since concurrently-running chunks cannot share one
// engine.
std::mt19937_64 make_chunk_rng(std::uint64_t seed, std::uint64_t chunk) {
    if (chunk == 0) {
        return std::mt19937_64(seed);
    }
    std::seed_seq seq{static_cast<std::uint32_t>(seed),
                       static_cast<std::uint32_t>(seed >> 32),
                       static_cast<std::uint32_t>(chunk),
                       static_cast<std::uint32_t>(chunk >> 32)};
    return std::mt19937_64(seq);
}

ChunkAccum accumulate_chunk(double S, double K, double drift, double vol_sqrtT,
                             double discount, OptionType type, bool antithetic,
                             std::uint64_t seed, std::uint64_t chunk,
                             std::uint64_t chunk_paths) {
    std::mt19937_64 rng = make_chunk_rng(seed, chunk);
    std::normal_distribution<double> normal(0.0, 1.0);

    ChunkAccum acc;
    for (std::uint64_t i = 0; i < chunk_paths; ++i) {
        const double z = normal(rng);
        const double ST1 = S * std::exp(drift + vol_sqrtT * z);
        const double pay1 = discount * payoff(ST1, K, type);

        acc.sum_individual += pay1;
        acc.sumsq_individual += pay1 * pay1;
        ++acc.n_individual;

        if (antithetic) {
            const double ST2 = S * std::exp(drift - vol_sqrtT * z);
            const double pay2 = discount * payoff(ST2, K, type);

            acc.sum_individual += pay2;
            acc.sumsq_individual += pay2 * pay2;
            ++acc.n_individual;

            const double pair_avg = 0.5 * (pay1 + pay2);
            acc.sum_sample += pair_avg;
            acc.sumsq_sample += pair_avg * pair_avg;
        } else {
            acc.sum_sample += pay1;
            acc.sumsq_sample += pay1 * pay1;
        }
    }
    return acc;
}

} // namespace

MCResult monte_carlo_price(double S, double K, double r, double q,
                            double sigma, double T, OptionType type,
                            std::uint64_t n_paths, bool antithetic,
                            std::uint64_t seed, unsigned int n_threads) {
    const double drift = (r - q - 0.5 * sigma * sigma) * T;
    const double vol_sqrtT = sigma * std::sqrt(T);
    const double discount = std::exp(-r * T);

    const std::uint64_t n_chunks = (n_paths + kChunkSize - 1) / kChunkSize;
    std::vector<ChunkAccum> partials(n_chunks);

    auto run_chunk_range = [&](std::uint64_t first, std::uint64_t last) {
        for (std::uint64_t c = first; c < last; ++c) {
            const std::uint64_t start = c * kChunkSize;
            const std::uint64_t chunk_paths = std::min(kChunkSize, n_paths - start);
            partials[c] = accumulate_chunk(S, K, drift, vol_sqrtT, discount, type,
                                            antithetic, seed, c, chunk_paths);
        }
    };

    unsigned int requested = (n_threads == 0) ? std::thread::hardware_concurrency() : n_threads;
    requested = std::max(1u, requested); // hardware_concurrency() may return 0
    const unsigned int workers = static_cast<unsigned int>(
        std::max<std::uint64_t>(1, std::min<std::uint64_t>(requested, n_chunks)));

    if (workers <= 1) {
        run_chunk_range(0, n_chunks);
    } else {
        std::vector<std::thread> pool;
        pool.reserve(workers);
        std::uint64_t next = 0;
        for (unsigned int t = 0; t < workers; ++t) {
            const std::uint64_t remaining_workers = workers - t;
            const std::uint64_t remaining_chunks = n_chunks - next;
            const std::uint64_t take =
                (remaining_chunks + remaining_workers - 1) / remaining_workers;
            const std::uint64_t first = next;
            const std::uint64_t last = next + take;
            pool.emplace_back(run_chunk_range, first, last);
            next = last;
        }
        for (std::thread& th : pool) {
            th.join();
        }
    }

    // Reduced in chunk-index order -- fixed regardless of completion order or
    // thread count -- so floating-point summation order, and therefore the
    // result, is identical for any n_threads.
    double sum_individual = 0.0, sumsq_individual = 0.0;
    double sum_sample = 0.0, sumsq_sample = 0.0;
    std::uint64_t n_individual = 0;
    for (const ChunkAccum& acc : partials) {
        sum_individual += acc.sum_individual;
        sumsq_individual += acc.sumsq_individual;
        n_individual += acc.n_individual;
        sum_sample += acc.sum_sample;
        sumsq_sample += acc.sumsq_sample;
    }

    const MeanVar sample_mv = mean_and_variance(sum_sample, sumsq_sample, n_paths);

    MCResult res;
    res.price = sample_mv.mean;
    const double var_of_mean = sample_mv.variance / static_cast<double>(n_paths);
    res.std_error = std::sqrt(var_of_mean);
    res.ci_lower = res.price - 1.96 * res.std_error;
    res.ci_upper = res.price + 1.96 * res.std_error;

    if (antithetic) {
        const MeanVar indiv_mv =
            mean_and_variance(sum_individual, sumsq_individual, n_individual);
        const double naive_var_of_mean =
            indiv_mv.variance / static_cast<double>(n_individual);
        res.variance_reduction =
            (var_of_mean > 0.0) ? naive_var_of_mean / var_of_mean : 1.0;
    } else {
        res.variance_reduction = 1.0;
    }

    return res;
}

} // namespace optionspricer
