#!/usr/bin/env python3
"""Plots the record table legs. Usage: plot.py data/<time>/results.csv"""

import csv
import statistics
import sys
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

ORDERS = {
    "load": "YCSB load order (random choice)",
    "hot": "hottest first (best choice)",
}
COLORS = {"load": "#1071e5", "hot": "#e81313"}
MARKERS = {"load": "o", "hot": "s"}
ALL_HW = 100
# Percent of the records in CC_H memory, as in run.py: labelled P0 to P7.
PLACEMENTS = [0, 1, 5, 10, 25, 50, 75, 100]
LABELS = [("P0–P2", PLACEMENTS[2] / 2)] + [
    (f"P{i}", x) for i, x in enumerate(PLACEMENTS) if i >= 3
]


def load(path):
    with open(path) as f:
        rows = list(csv.DictReader(f))
    runs = defaultdict(list)
    for h0, h1 in zip(rows[::2], rows[1::2]):
        assert (h0["host"], h1["host"]) == ("0", "1")
        key = (h0["order"], int(h0["placement"]))
        assert key == (h1["order"], int(h1["placement"]))
        runs[key].append(max(int(h0["ns"]), int(h1["ns"])))
    return runs


def placements(runs, order):
    return sorted(p for o, p in runs if o == order)


def print_table(runs):
    print("| order | CC_H % | median ms | min–max ms | rel. to all-HW |")
    print("|---|---|---|---|---|")
    for order in ORDERS:
        if (order, ALL_HW) not in runs:
            continue
        full = statistics.median(runs[(order, ALL_HW)])
        for p in placements(runs, order):
            ns = runs[(order, p)]
            med = statistics.median(ns)
            print(
                f"| {order} | {p} | {med / 1e6:.1f} | "
                f"{min(ns) / 1e6:.1f}–{max(ns) / 1e6:.1f} | "
                f"{full / med:.3f} |"
            )


def plot(runs, out):
    fig, ax = plt.subplots(figsize=(4.6, 3.5))
    for order, label in ORDERS.items():
        if (order, ALL_HW) not in runs:
            continue
        full = statistics.median(runs[(order, ALL_HW)])
        xs = placements(runs, order)
        ns = [runs[(order, p)] for p in xs]
        ys = [full / statistics.median(n) for n in ns]
        # Error bars: the slowest and the fastest run.
        err = [
            [y - full / max(n) for y, n in zip(ys, ns)],
            [full / min(n) - y for y, n in zip(ys, ns)],
        ]
        ax.errorbar(
            xs,
            ys,
            yerr=err,
            capsize=2,
            elinewidth=1,
            color=COLORS[order],
            marker=MARKERS[order],
            markersize=5,
            linewidth=2,
            label=label,
        )

    for text, x in LABELS:
        ax.annotate(
            text,
            (x, 1.10),
            ha="center",
            va="bottom",
            fontsize=8,
            color="#52514e",
        )

    ax.set_xlabel("CC_H share of the table's bytes (%)")
    ax.set_xlim(-3, 103)
    ax.set_ylabel("speed relative to all-HW")
    ax.set_ylim(0, 1.15)
    ax.grid(color="#e4e3df", linewidth=0.6)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    ax.legend(frameon=False, fontsize=7.5, loc="lower right")
    fig.tight_layout()
    fig.savefig(out, dpi=200)
    print(f"\nwrote {out}")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    path = Path(sys.argv[1])
    runs = load(path)
    print_table(runs)
    plot(runs, path.parent / "leg.png")


if __name__ == "__main__":
    main()
