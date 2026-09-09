#!/usr/bin/env julia
# Cross-checks the Avellaneda-Stoikov reservation price and optimal
# half-spread as specified in the brief and implemented in
# mm/include/mm/quoter.hpp / mm/src/quoter.cpp
# (mm::as_reservation_price / mm::as_optimal_half_spread):
#
#   r     = mid - q * gamma * sigma^2 * (T - t)
#   delta = gamma * sigma^2 * (T - t) + (2 / gamma) * log(1 + gamma / kappa)
#
# Both closed forms are reimplemented independently below in Julia, then
# checked against the actual C++ implementation -- ccall'd through
# mm/julia/csrc/as_reference_c_api.cpp, built from the real
# mm/src/quoter.cpp, not a value re-derived by hand -- across a parameter
# grid over gamma, sigma, kappa, inventory, and time remaining. This
# mirrors the top-level options-pricer/julia/ package's own cross-check
# pattern exactly (a C-linkage shim over the real implementation, ccall'd
# from Julia, compared to an independent reimplementation), just as a
# single self-contained script rather than a full package, since this is
# two closed-form scalar functions rather than a module worth publishing.
#
# Run with: julia mm/julia/as_reference.jl

using Test
using Libdl

const CSRC_DIR = normpath(joinpath(@__DIR__, "csrc"))
const LIB_PATH = joinpath(CSRC_DIR, Sys.isapple() ? "libas_reference_c_api.dylib" : "libas_reference_c_api.so")

function ensure_built()
    isfile(LIB_PATH) && return LIB_PATH
    run(`$(joinpath(CSRC_DIR, "build.sh"))`)
    isfile(LIB_PATH) || error("build.sh ran but $LIB_PATH was not produced")
    return LIB_PATH
end

# --- Independent Julia reimplementation of both closed forms -----------

reservation_price(mid, inventory, gamma, sigma, time_remaining_s) =
    mid - inventory * gamma * sigma^2 * time_remaining_s

optimal_half_spread(gamma, sigma, kappa, time_remaining_s) =
    gamma * sigma^2 * time_remaining_s + (2.0 / gamma) * log(1.0 + gamma / kappa)

# --- ccall wrappers around the real C++ implementation ------------------

cpp_reservation_price(mid, inventory, gamma, sigma, time_remaining_s) =
    ccall((:as_reservation_price_c, LIB_PATH), Float64,
          (Float64, Float64, Float64, Float64, Float64),
          mid, inventory, gamma, sigma, time_remaining_s)

cpp_optimal_half_spread(gamma, sigma, kappa, time_remaining_s) =
    ccall((:as_optimal_half_spread_c, LIB_PATH), Float64,
          (Float64, Float64, Float64, Float64),
          gamma, sigma, kappa, time_remaining_s)

function main()
    ensure_built()

    # Parameter grid over exactly what the brief names: gamma, sigma,
    # kappa, inventory, and time remaining. mid is fixed at a
    # representative price -- it enters the reservation price only as a
    # simple additive offset, so it doesn't need its own grid dimension
    # for this to be a rigorous cross-check.
    mid = 27_056.0 # this project's own dataset's mean mid (see mm/README.md)
    gammas = (1e-4, 1e-3, 1e-2)
    sigmas = (0.01, 0.1, 1.0, 5.0)
    kappas = (1.0, 5.0, 10.0, 50.0)
    inventories = (-0.05, -0.01, 0.0, 0.01, 0.05)
    times_remaining = (0.0, 5.0, 30.0, 900.0, 1800.0)

    n_checked = 0

    @testset "Avellaneda-Stoikov reservation price and half-spread vs. C++" begin
        for gamma in gammas, sigma in sigmas, kappa in kappas,
            inventory in inventories, t_rem in times_remaining

            jl_r = reservation_price(mid, inventory, gamma, sigma, t_rem)
            cpp_r = cpp_reservation_price(mid, inventory, gamma, sigma, t_rem)
            @test isapprox(jl_r, cpp_r; atol=1e-9, rtol=1e-12)

            jl_delta = optimal_half_spread(gamma, sigma, kappa, t_rem)
            cpp_delta = cpp_optimal_half_spread(gamma, sigma, kappa, t_rem)
            @test isapprox(jl_delta, cpp_delta; atol=1e-9, rtol=1e-12)

            n_checked += 1
        end
    end

    println("checked $(n_checked) grid points ($(length(gammas))×$(length(sigmas))×",
            "$(length(kappas))×$(length(inventories))×$(length(times_remaining))) -- ",
            "reservation price and half-spread both agree with the C++ implementation.")
end

main()
