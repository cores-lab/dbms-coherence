#!/usr/bin/env python3
"""Plots the hash join legs. Usage: plot.py data/<time>/results.csv"""

import csv
import statistics
import sys
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

plt.rcParams.update({"font.size": 6, "pdf.fonttype": 42, "ps.fonttype": 42})

# Rows of R and S per query (SF 30) and overflow buckets the build uses.
ROWS = {"q3": (4379440, 97039649), "q14": (6000000, 2245483)}
OVERFLOW = {"q3": 3029, "q14": 19426}

# Bytes by region (layout in npj.hpp).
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


# The inputs differ in size, so the shares differ per query.
PLACEMENTS = {q: shares(q) for q in ROWS}
QUERIES = {"q3": "TPC-H Q3", "q14": "TPC-H Q14"}
COLORS = {"q3": "#D55E00", "q14": "#0072B2"}
MARKERS = {"q3": "o", "q14": "s"}
LABELS = [("P0–P1", 0.0), ("P3", 100.0)]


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
    print("| query | placement | CC_H % | mean ms | min–max ms | rel. to all-HW |")
    print("|---|---|---|---|---|---|")
    for q in QUERIES:
        if (3, q) not in runs:
            continue
        full = statistics.mean(runs[(3, q)])
        for p, x in PLACEMENTS[q].items():
            if (p, q) not in runs:
                continue
            ns = runs[(p, q)]
            avg = statistics.mean(ns)
            print(
                f"| {q} | {p} | {x:.2f} | {avg / 1e6:.1f} | "
                f"{min(ns) / 1e6:.1f}–"
                f"{max(ns) / 1e6:.1f} | {full / avg:.3f} |"
            )


def plot(runs):
    fig, ax = plt.subplots(figsize=(1.45, 1.35))
    for q, label in QUERIES.items():
        if (3, q) not in runs:
            continue
        full = statistics.mean(runs[(3, q)])
        ps = [p for p in PLACEMENTS[q] if (p, q) in runs]
        xs = [PLACEMENTS[q][p] for p in ps]
        ns = [runs[(p, q)] for p in ps]
        ys = [full / statistics.mean(n) for n in ns]
        ax.plot(
            xs,
            ys,
            color=COLORS[q],
            marker=MARKERS[q],
            markersize=2.5,
            linewidth=1.0,
            label=label,
        )
        ax.annotate(
            "P2",
            (PLACEMENTS[q][2], full / statistics.mean(runs[(2, q)])),
            xytext=(5, -5),
            textcoords="offset points",
            ha="left",
            va="top",
            fontsize=5,
            color=COLORS[q],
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
    fig.savefig("npj.pdf")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    path = Path(sys.argv[1])
    runs = load(path)
    print_table(runs)
    plot(runs)


if __name__ == "__main__":
    main()
