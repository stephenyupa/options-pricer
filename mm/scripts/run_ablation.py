#!/usr/bin/env python3
"""Ablation: all four quoting policies over the same replay, same data,
same fill-model latency -- writes mm/results/ablation.csv and
mm/results/ablation.png.

Every number here comes straight out of mm_backtester's own --csv output;
this script only orchestrates the four subprocess runs and does the
percentage-reduction arithmetic and plotting on top of numbers the C++
backtester itself computed. It never recomputes a metric independently.

Note on "same seed": the brief's checklist item assumes a stochastic
backtester. This one is not -- Section 2's no-lookahead/determinism
guarantee means a given (events file, policy, config) always produces
bit-identical output with nothing to seed -- so "same seed" is satisfied
trivially rather than by passing one through.
"""

import argparse
import csv
import io
import subprocess
import sys
from pathlib import Path

POLICIES = ["symmetric", "inventory_skew", "imbalance_tilt", "vol_guard"]


def run_one(backtester: Path, events: Path, policy: str, latency_ms: float) -> dict:
    proc = subprocess.run(
        [str(backtester), "--events", str(events), "--policy", policy,
         "--latency-ms", str(latency_ms), "--csv"],
        capture_output=True, text=True, check=True,
    )
    reader = csv.DictReader(io.StringIO(proc.stdout))
    return next(reader)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--backtester", default="build/mm_backtester")
    p.add_argument("--events", default="mm/data/events.bin")
    p.add_argument("--latency-ms", type=float, default=5.0,
                    help="fixed quote-update latency used for the ablation (the latency "
                         "itself is what Section 6's other experiment, the latency sweep, "
                         "varies -- a nonzero value is used here so the adverse-selection "
                         "mechanism this whole module measures is actually active)")
    p.add_argument("--out-dir", default="mm/results")
    args = p.parse_args()

    backtester = Path(args.backtester)
    events = Path(args.events)
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    rows = [run_one(backtester, events, policy, args.latency_ms) for policy in POLICIES]

    fieldnames = list(rows[0].keys())
    with open(out_dir / "ablation.csv", "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fieldnames)
        writer.writeheader()
        writer.writerows(rows)

    # Adverse selection *cost* is the sign-flipped mean 5s markout (a
    # negative markout -- price moving against the newly-filled position --
    # is a cost, expressed here as a positive number so "% reduction"
    # reads in plain English: a larger reduction is better.
    baseline_cost = -float(rows[0]["markout_all_5s_mean"])
    print(f"{'policy':<16} {'mean AS cost/fill':>18} {'% reduction vs baseline':>24} {'total_pnl':>12}")
    print("-" * 74)
    for row in rows:
        cost = -float(row["markout_all_5s_mean"])
        reduction_pct = ((baseline_cost - cost) / baseline_cost * 100.0) if baseline_cost != 0 else 0.0
        print(f"{row['label']:<16} {cost:>18.6f} {reduction_pct:>23.1f}% {float(row['total_pnl']):>12.4f}")

    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt

        labels = [r["label"] for r in rows]
        costs = [-float(r["markout_all_5s_mean"]) for r in rows]
        pnls = [float(r["total_pnl"]) for r in rows]

        fig, axes = plt.subplots(1, 2, figsize=(11, 4.5))
        axes[0].bar(labels, costs, color="#c0392b")
        axes[0].set_title("Mean adverse selection cost per fill (5s markout)")
        axes[0].set_ylabel("cost per fill")
        axes[0].tick_params(axis="x", rotation=20)

        axes[1].bar(labels, pnls, color="#2980b9")
        axes[1].set_title("Total P&L")
        axes[1].set_ylabel("P&L")
        axes[1].tick_params(axis="x", rotation=20)

        fig.suptitle(f"Ablation: four quoting policies, latency={args.latency_ms}ms")
        fig.tight_layout()
        fig.savefig(out_dir / "ablation.png", dpi=150)
        print(f"\nwrote {out_dir / 'ablation.png'}")
    except ImportError:
        print("matplotlib not available -- skipped ablation.png", file=sys.stderr)

    print(f"wrote {out_dir / 'ablation.csv'}")


if __name__ == "__main__":
    main()
