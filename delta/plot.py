#!/usr/bin/env python3
"""Plots the delta merge leg. Usage: plot.py data/<time>/results.csv"""

import csv
import statistics
import sys
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

# Bytes by region (layout in delta.hpp).
CTRL = 11 * 64
PART = 2 * (1 << 20) * 4
DICT = 2 * (1 << 20) * 4
IDS = 2 * (1 << 25) * 4
TOTAL = CTRL + PART + DICT + IDS

# Percent of the bytes in CC_H memory per placement.
PLACEMENTS = {
    0: 0.0,
    1: 100 * CTRL / TOTAL,
    2: 100 * (CTRL + PART) / TOTAL,
    3: 100 * (CTRL + PART + DICT) / TOTAL,
    4: 100.0,
}
# P0 to P2 lie within 3% of the bytes: one label; P3 one row higher.
LABELS = [("P0–P2", PLACEMENTS[2] / 2, 8), ("P3", PLACEMENTS[3], 18), ("P4", 100.0, 8)]
COLOR = "#1071e5"


def load(path):
    with open(path) as f:
        rows = list(csv.DictReader(f))
    runs = defaultdict(list)
    for h0, h1 in zip(rows[::2], rows[1::2]):
        assert (h0["host"], h1["host"]) == ("0", "1")
        assert h0["placement"] == h1["placement"]
        runs[int(h0["placement"])].append(max(int(h0["ns"]), int(h1["ns"])))
    return runs


def print_table(runs):
    print("| placement | CC_H % | median ms | min–max ms | rel. to all-HW |")
    print("|---|---|---|---|---|")
    full = statistics.median(runs[4])
    for p in PLACEMENTS:
        if p not in runs:
            continue
        ns = runs[p]
        med = statistics.median(ns)
        print(
            f"| {p} | {PLACEMENTS[p]:.4f} | {med / 1e6:.1f} | "
            f"{min(ns) / 1e6:.1f}–{max(ns) / 1e6:.1f} | "
            f"{full / med:.3f} |"
        )


def plot(runs, out):
    fig, ax = plt.subplots(figsize=(4.6, 3.5))
    full = statistics.median(runs[4])
    ps = [p for p in PLACEMENTS if p in runs]
    xs = [PLACEMENTS[p] for p in ps]
    ys = [full / statistics.median(runs[p]) for p in ps]
    ax.plot(xs, ys, color=COLOR, marker="o", markersize=5, linewidth=2)

    for text, x, dy in LABELS:
        ax.annotate(
            text,
            (x, 1.0),
            xytext=(0, dy),
            textcoords="offset points",
            ha="center",
            fontsize=8,
            color="#52514e",
        )

    ax.set_xlabel("CC_H share of the column's bytes (%)")
    ax.set_xlim(-3, 103)
    ax.set_ylabel("speed relative to all-HW")
    ax.set_ylim(0, 1.2)
    ax.grid(color="#e4e3df", linewidth=0.6)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    fig.tight_layout()
    fig.savefig(out, dpi=200)
    print(f"\nwrote {out}")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    path = Path(sys.argv[1])
    runs = load(path)
    if 4 not in runs:
        sys.exit("no all-HW runs (placement 4) in the CSV")
    print_table(runs)
    plot(runs, path.parent / "leg.png")


if __name__ == "__main__":
    main()
