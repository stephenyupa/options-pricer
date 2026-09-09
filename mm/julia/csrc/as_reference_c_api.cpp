// C-linkage shim over mm::as_reservation_price / mm::as_optimal_half_spread
// (mm/include/mm/quoter.hpp, mm/src/quoter.cpp), following the exact same
// pattern as julia/csrc/binomial_c_api.cpp in the top-level options-pricer
// library: built into a shared library so mm/julia/as_reference.jl's
// tests ccall the *actual* C++ implementation directly, rather than
// re-deriving expected values by hand.
#include "mm/quoter.hpp"

extern "C" double as_reservation_price_c(double mid, double inventory, double gamma, double sigma,
                                          double time_remaining_s) {
    return mm::as_reservation_price(mid, inventory, gamma, sigma, time_remaining_s);
}

extern "C" double as_optimal_half_spread_c(double gamma, double sigma, double kappa,
                                            double time_remaining_s) {
    return mm::as_optimal_half_spread(gamma, sigma, kappa, time_remaining_s);
}
