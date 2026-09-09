// CLI entry point: runs one backtest over mm/data/events.bin and prints
// its metrics summary. mm/data/run_ablation.py and mm/data/run_latency_sweep.py
// (Section 6) shell out to this repeatedly to build the ablation table and
// latency sweep -- this binary is the single source of truth for what a
// backtest run actually computes; the experiment scripts never
// re-implement or hand-compute any metric themselves.

#include "mm/event.hpp"
#include "mm/metrics.hpp"
#include "mm/quoter.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>

using namespace mm;

namespace {

void print_usage(const char* argv0) {
    std::fprintf(stderr,
                  "usage: %s --events <path> --policy "
                  "{symmetric,inventory_skew,imbalance_tilt,vol_guard} "
                  "[--latency-ms N] [--max-inventory N] [--order-qty N] [--csv] [--label NAME]\n",
                  argv0);
}

std::unique_ptr<Quoter> make_quoter(const std::string& policy, const QuoterConfig& cfg) {
    if (policy == "symmetric") return std::make_unique<SymmetricQuoter>(cfg);
    if (policy == "inventory_skew") return std::make_unique<InventorySkewQuoter>(cfg);
    if (policy == "imbalance_tilt") return std::make_unique<ImbalanceTiltQuoter>(cfg);
    if (policy == "vol_guard") return std::make_unique<VolGuardQuoter>(cfg);
    return nullptr;
}

} // namespace

int main(int argc, char** argv) {
    std::string events_path = "mm/data/events.bin";
    std::string policy = "symmetric";
    std::string label;
    double latency_ms = 0.0;
    double max_inventory = 0.05;
    double order_qty = 0.01;
    bool csv = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                print_usage(argv[0]);
                std::exit(1);
            }
            return argv[++i];
        };
        if (arg == "--events") events_path = next();
        else if (arg == "--policy") policy = next();
        else if (arg == "--latency-ms") latency_ms = std::stod(next());
        else if (arg == "--max-inventory") max_inventory = std::stod(next());
        else if (arg == "--order-qty") order_qty = std::stod(next());
        else if (arg == "--label") label = next();
        else if (arg == "--csv") csv = true;
        else if (arg == "--help") { print_usage(argv[0]); return 0; }
        else { print_usage(argv[0]); return 1; }
    }

    QuoterConfig qcfg;
    qcfg.order_qty = order_qty;

    std::unique_ptr<Quoter> quoter = make_quoter(policy, qcfg);
    if (!quoter) {
        std::fprintf(stderr, "unknown --policy '%s'\n", policy.c_str());
        print_usage(argv[0]);
        return 1;
    }

    EventFile ef;
    try {
        ef = load_events(events_path);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "failed to load '%s': %s\n", events_path.c_str(), e.what());
        return 1;
    }

    FillModelConfig fcfg;
    fcfg.latency_ms = latency_ms;
    RiskConfig rcfg;
    rcfg.max_abs_inventory = max_inventory;
    rcfg.max_order_qty = order_qty;

    if (label.empty()) {
        label = policy + "_lat" + std::to_string(static_cast<int>(latency_ms)) + "ms";
    }

    BacktestResult result = run_backtest(ef, *quoter, fcfg, rcfg, label);

    if (csv) {
        write_csv_header(std::cout);
        write_csv_row(std::cout, result);
    } else {
        print_summary(std::cout, result);
    }

    return 0;
}
