#!/usr/bin/env python3
"""Plots the B+-tree legs. Usage: plot.py data/<time>/results.csv"""

import csv
import statistics
import sys
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

# Nodes the tree uses after the prefill with the 2^23 YCSB load keys.
LEAVES = 790700
INNERS = 82300

# Bytes of the used nodes, by region (layout in bptree.hpp).
ROOT = 64
SYNC = (LEAVES + INNERS) * 64
INNER = INNERS * 192
LEAF = LEAVES * 256
USED = ROOT + SYNC + INNER + LEAF

# Percent of the used bytes in CC_H memory per placement.
PLACEMENTS = {
    0: 0.0,
    1: 100 * (ROOT + SYNC) / USED,
    2: 100 * (ROOT + SYNC + LEAF) / USED,
    3: 100.0,
}
WORKLOADS = {
    "a": "YCSB-A (50% upd.)",
    "b": "YCSB-B (5% upd.)",
    "c": "YCSB-C (read only)",
}
COLORS = {"a": "#fc9432", "b": "#e81313", "c": "#1071e5"}
MARKERS = {"a": "s", "b": "o", "c": "^"}
LABELS = [(f"P{p}", x) for p, x in PLACEMENTS.items()]


def load(path):
    with open(path) as f:
        rows = list(csv.DictReader(f))
    runs = defaultdict(list)
    for h0, h1 in zip(rows[::2], rows[1::2]):
        assert (h0["host"], h1["host"]) == ("0", "1")
        key = (int(h0["placement"]), h0["workload"])
        assert key == (int(h1["placement"]), h1["workload"])
        runs[key].append(max(int(h0["ns"]), int(h1["ns"])))
    return runs


def print_table(runs):
    print(
        "| workload | placement | CC_H % | median ms | min–max ms | rel. to all-HW |"
    )
    print("|---|---|---|---|---|---|")
    for w in WORKLOADS:
        if (3, w) not in runs:
            continue
        full = statistics.median(runs[(3, w)])
        for p in PLACEMENTS:
            if (p, w) not in runs:
                continue
            ns = runs[(p, w)]
            med = statistics.median(ns)
            print(
                f"| {w} | {p} | {PLACEMENTS[p]:.1f} | {med / 1e6:.1f} | "
                f"{min(ns) / 1e6:.1f}–"
                f"{max(ns) / 1e6:.1f} | {full / med:.3f} |"
            )


def plot(runs, out):
    fig, ax = plt.subplots(figsize=(4.6, 3.5))
    for w, label in WORKLOADS.items():
        if (3, w) not in runs:
            continue
        full = statistics.median(runs[(3, w)])
        ps = [p for p in PLACEMENTS if (p, w) in runs]
        xs = [PLACEMENTS[p] for p in ps]
        ns = [runs[(p, w)] for p in ps]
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
            color=COLORS[w],
            marker=MARKERS[w],
            markersize=5,
            linewidth=2,
            label=label,
        )

    for text, x in LABELS:
        ax.annotate(
            text,
            (x, 1.06),
            ha="center",
            va="bottom",
            fontsize=8,
            color="#52514e",
        )

    ax.set_xlabel("CC_H share of the B+-tree's bytes (%)")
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
