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

plt.rcParams.update({"font.size": 6, "pdf.fonttype": 42, "ps.fonttype": 42})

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
COLOR = "#1071e5"
LABELS = [("P0–P3", 0.0), ("P4", 100.0)]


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
    print("| placement | CC_H % | mean ms | min–max ms | rel. to all-HW |")
    print("|---|---|---|---|---|")
    full = statistics.mean(runs[4])
    for p in PLACEMENTS:
        if p not in runs:
            continue
        ns = runs[p]
        avg = statistics.mean(ns)
        print(
            f"| {p} | {PLACEMENTS[p]:.4f} | {avg / 1e6:.1f} | "
            f"{min(ns) / 1e6:.1f}–{max(ns) / 1e6:.1f} | "
            f"{full / avg:.3f} |"
        )


def plot(runs):
    fig, ax = plt.subplots(figsize=(1.45, 1.35))
    full = statistics.mean(runs[4])
    ps = [p for p in PLACEMENTS if p in runs]
    xs = [PLACEMENTS[p] for p in ps]
    ns = [runs[p] for p in ps]
    ys = [full / statistics.mean(n) for n in ns]
    ax.plot(
        xs,
        ys,
        color=COLOR,
        marker="o",
        markersize=2.5,
        linewidth=1.0,
        label="delta merge",
    )

    for text, x in LABELS:
        ax.annotate(
            text,
            (x, 1.06),
            ha="left" if x < 10 else "right" if x > 90 else "center",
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
    ax.legend(frameon=False, fontsize=5, loc="lower right")
    fig.tight_layout()
    fig.savefig("delta.pdf")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    path = Path(sys.argv[1])
    runs = load(path)
    if 4 not in runs:
        sys.exit("no all-HW runs (placement 4) in the CSV")
    print_table(runs)
    plot(runs)


if __name__ == "__main__":
    main()
