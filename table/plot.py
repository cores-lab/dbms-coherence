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

plt.rcParams.update({"font.size": 6, "pdf.fonttype": 42, "ps.fonttype": 42})

ORDERS = {
    "load": "uninformed",
    "hot": "hottest first",
}
COLORS = {"load": "#0072B2", "hot": "#D55E00"}
MARKERS = {"load": "o", "hot": "s"}
ALL_HW = 100
# Percent of the records in CC_H memory, as in run.py: labelled P0 to P7.
PLACEMENTS = [0, 1, 5, 10, 25, 50, 75, 100]
LABELS = [("P0–P3", 0.0)] + [(f"P{i}", x) for i, x in enumerate(PLACEMENTS) if i >= 4]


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
    print("| order | CC_H % | mean ms | min–max ms | rel. to all-HW |")
    print("|---|---|---|---|---|")
    for order in ORDERS:
        if (order, ALL_HW) not in runs:
            continue
        full = statistics.mean(runs[(order, ALL_HW)])
        for p in placements(runs, order):
            ns = runs[(order, p)]
            avg = statistics.mean(ns)
            print(
                f"| {order} | {p} | {avg / 1e6:.1f} | "
                f"{min(ns) / 1e6:.1f}–{max(ns) / 1e6:.1f} | "
                f"{full / avg:.3f} |"
            )


def plot(runs):
    fig, ax = plt.subplots(figsize=(1.45, 1.35))
    for order, label in ORDERS.items():
        if (order, ALL_HW) not in runs:
            continue
        full = statistics.mean(runs[(order, ALL_HW)])
        xs = placements(runs, order)
        ns = [runs[(order, p)] for p in xs]
        ys = [full / statistics.mean(n) for n in ns]
        ax.plot(
            xs,
            ys,
            color=COLORS[order],
            marker=MARKERS[order],
            markersize=2.5,
            linewidth=1.0,
            label=label,
        )

    for text, x in LABELS:
        ax.annotate(
            text,
            (x, 1.10),
            ha="left" if x < 30 else "right" if x > 90 else "center",
            va="bottom",
            fontsize=5,
            color="#52514e",
        )

    ax.set_xlabel("$CC_H$ share of bytes (%)")
    ax.set_xlim(-3, 103)
    # The y-label is on the first panel (bptree) only.
    ax.set_ylim(0, 1.15)
    ax.set_yticks([0, 0.2, 0.4, 0.6, 0.8, 1.0])
    ax.grid(color="#e4e3df", linewidth=0.6)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    ax.legend(frameon=False, fontsize=5, loc="center", bbox_to_anchor=(0.48, 0.6), handlelength=1.5)
    fig.tight_layout()
    fig.savefig("table.pdf")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    path = Path(sys.argv[1])
    runs = load(path)
    print_table(runs)
    plot(runs)


if __name__ == "__main__":
    main()
