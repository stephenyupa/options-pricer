#!/usr/bin/env python3
"""Latency sweep: the best policy from the ablation (mm/results/ablation.csv,
picked objectively as the highest total_pnl there -- never hand-picked) at
quote-update latency in {0, 1, 5, 25, 100}ms. Writes
mm/results/latency_sweep.csv and mm/results/latency_sweep.png.

This is the chart that connects directly to the MEV/latency-race thesis:
latency_ms is exactly the window during which a quote is known-stale but
still resting and fillable (see mm/README.md "Fill model"), so this sweep
is a direct measurement of how much adverse selection (and therefore total
P&L) one-way latency costs a passive quoter -- the same mechanism behind
why being fast matters in both traditional HFT and on-chain MEV.
"""

import argparse
import csv
import io
import subprocess
import sys
from pathlib import Path

LATENCIES_MS = [0, 1, 5, 25, 100]


def run_one(backtester: Path, events: Path, policy: str, latency_ms: float) -> dict:
    proc = subprocess.run(
        [str(backtester), "--events", str(events), "--policy", policy,
         "--latency-ms", str(latency_ms), "--csv"],
        capture_output=True, text=True, check=True,
    )
    reader = csv.DictReader(io.StringIO(proc.stdout))
    return next(reader)


def pick_best_policy(ablation_csv: Path) -> str:
    with open(ablation_csv) as f:
        rows = list(csv.DictReader(f))
    best = max(rows, key=lambda r: float(r["total_pnl"]))
    # label looks like "<policy>_lat5ms"; recover the bare policy name.
    return best["label"].rsplit("_lat", 1)[0]


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--backtester", default="build/mm_backtester")
    p.add_argument("--events", default="mm/data/events.bin")
    p.add_argument("--out-dir", default="mm/results")
    p.add_argument("--ablation-csv", default=None,
                    help="defaults to <out-dir>/ablation.csv")
    args = p.parse_args()

    backtester = Path(args.backtester)
    events = Path(args.events)
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    ablation_csv = Path(args.ablation_csv) if args.ablation_csv else out_dir / "ablation.csv"

    policy = pick_best_policy(ablation_csv)
    print(f"best policy from {ablation_csv}: {policy}")

    rows = [run_one(backtester, events, policy, lat) for lat in LATENCIES_MS]

    fieldnames = list(rows[0].keys())
    with open(out_dir / "latency_sweep.csv", "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fieldnames)
        writer.writeheader()
        writer.writerows(rows)

    print(f"\n{'latency_ms':>10} {'spread_capture':>16} {'total_pnl':>12} {'adverse_selection':>18}")
    print("-" * 60)
    for lat, row in zip(LATENCIES_MS, rows):
        print(f"{lat:>10} {float(row['spread_capture']):>16.4f} {float(row['total_pnl']):>12.4f} "
              f"{float(row['adverse_selection']):>18.4f}")

    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt

        spread_capture = [float(r["spread_capture"]) for r in rows]
        total_pnl = [float(r["total_pnl"]) for r in rows]

        fig, ax1 = plt.subplots(figsize=(7.5, 5))
        ax1.plot(LATENCIES_MS, spread_capture, marker="o", color="#2980b9", label="spread capture")
        ax1.plot(LATENCIES_MS, total_pnl, marker="s", color="#c0392b", label="total P&L")
        ax1.set_xlabel("one-way quote-update latency (ms)")
        ax1.set_ylabel("P&L")
        ax1.axhline(0, color="gray", linewidth=0.8, linestyle="--")
        ax1.legend()
        ax1.set_title(f"Latency sweep: {policy}")
        fig.tight_layout()
        fig.savefig(out_dir / "latency_sweep.png", dpi=150)
        print(f"\nwrote {out_dir / 'latency_sweep.png'}")
    except ImportError:
        print("matplotlib not available -- skipped latency_sweep.png", file=sys.stderr)

    print(f"wrote {out_dir / 'latency_sweep.csv'}")


if __name__ == "__main__":
    main()
