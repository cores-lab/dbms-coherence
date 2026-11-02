#!/usr/bin/env python3
"""Plots the hash join's coherence legs from a run.py results.csv.

Usage: plot.py data/<time>/results.csv
"""

import csv
import statistics
import sys
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

# Rows of R and S per query (../TPC-H/gen.py at SF 30), and the overflow
# buckets the build uses (deterministic: chains fill each bucket first).
ROWS = {"q3": (4379440, 97039649), "q14": (6000000, 2245483)}
OVERFLOW = {"q3": 3029, "q14": 19426}

# Bytes by region (layout in npj.hpp): the sync lines (barrier, overflow
# counts, 1024 lock stripes of 4 lines), the used buckets, the input.
SYNC = 4 * 64 + 1024 * 4 * 64
BUCKETS = 1 << 21
TUPLE = 8


def shares(query):
    """Percent of the bytes in CC_H memory per placement."""
    table = (BUCKETS + OVERFLOW[query]) * 64
    total = SYNC + table + sum(ROWS[query]) * TUPLE
    return {
        0: 0.0,
        1: 100 * SYNC / total,
        2: 100 * (SYNC + table) / total,
        3: 100.0,
    }


# The input is 808 MB for Q3 but 66 MB for Q14, so the placements lie at
# different shares per query.
PLACEMENTS = {q: shares(q) for q in ROWS}
QUERIES = {"q3": "TPC-H Q3 (|R| : |S| = 1 : 22)", "q14": "TPC-H Q14 (1 : 0.37)"}
COLORS = {"q3": "#e81313", "q14": "#1071e5"}
MARKERS = {"q3": "o", "q14": "s"}


def load(path):
    with open(path) as f:
        rows = list(csv.DictReader(f))
    runs = defaultdict(list)
    for h0, h1 in zip(rows[::2], rows[1::2]):
        assert (h0["host"], h1["host"]) == ("0", "1")
        key = (int(h0["placement"]), h0["query"])
        assert key == (int(h1["placement"]), h1["query"])
        runs[key].append(max(int(h0["ns"]), int(h1["ns"])))
    return runs


def print_table(runs):
    print("| query | placement | CC_H % | median ms | min–max ms " "| rel. to all-HW |")
    print("|---|---|---|---|---|---|")
    for q in QUERIES:
        if (3, q) not in runs:
            continue
        full = statistics.median(runs[(3, q)])
        for p, x in PLACEMENTS[q].items():
            if (p, q) not in runs:
                continue
            ns = runs[(p, q)]
            med = statistics.median(ns)
            print(
                f"| {q} | {p} | {x:.2f} | {med / 1e6:.1f} | "
                f"{min(ns) / 1e6:.1f}–"
                f"{max(ns) / 1e6:.1f} | {full / med:.3f} |"
            )


def plot(runs, out):
    fig, ax = plt.subplots(figsize=(4.6, 3.5))
    for q, label in QUERIES.items():
        if (3, q) not in runs:
            continue
        full = statistics.median(runs[(3, q)])
        ps = [p for p in PLACEMENTS[q] if (p, q) in runs]
        xs = [PLACEMENTS[q][p] for p in ps]
        ys = [full / statistics.median(runs[(p, q)]) for p in ps]
        ax.plot(
            xs,
            ys,
            color=COLORS[q],
            marker=MARKERS[q],
            markersize=5,
            linewidth=2,
            label=label,
        )
        # Each query's points sit at its own shares: label them at the
        # markers. P3 (100%, 1.0) is shared and labelled once below.
        for p, x, y in zip(ps, xs, ys):
            if p == 3:
                continue
            ax.annotate(
                f"P{p}",
                (x, y),
                xytext=(6, -3),
                textcoords="offset points",
                fontsize=8,
                color=COLORS[q],
            )

    ax.annotate(
        "P3",
        (100.0, 1.0),
        xytext=(0, 8),
        textcoords="offset points",
        ha="center",
        fontsize=8,
        color="#52514e",
    )
    ax.set_xlabel("CC_H share of the join's bytes (%)")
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
