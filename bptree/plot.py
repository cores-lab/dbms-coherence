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

plt.rcParams.update({"font.size": 6, "pdf.fonttype": 42, "ps.fonttype": 42})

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
    "a": "YCSB-A",
    "b": "YCSB-B",
    "c": "YCSB-C",
}
COLORS = {"a": "#fc9432", "b": "#e81313", "c": "#1071e5"}
MARKERS = {"a": "s", "b": "o", "c": "^"}
LABELS = [("P0", 0.0), ("P1", PLACEMENTS[1]), ("P2–P3", 100.0)]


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
        "| workload | placement | CC_H % | mean ms | min–max ms | rel. to all-HW |"
    )
    print("|---|---|---|---|---|---|")
    for w in WORKLOADS:
        if (3, w) not in runs:
            continue
        full = statistics.mean(runs[(3, w)])
        for p in PLACEMENTS:
            if (p, w) not in runs:
                continue
            ns = runs[(p, w)]
            avg = statistics.mean(ns)
            print(
                f"| {w} | {p} | {PLACEMENTS[p]:.1f} | {avg / 1e6:.1f} | "
                f"{min(ns) / 1e6:.1f}–"
                f"{max(ns) / 1e6:.1f} | {full / avg:.3f} |"
            )


def plot(runs):
    fig, ax = plt.subplots(figsize=(1.45, 1.35))
    for w, label in WORKLOADS.items():
        if (3, w) not in runs:
            continue
        full = statistics.mean(runs[(3, w)])
        ps = [p for p in PLACEMENTS if (p, w) in runs]
        xs = [PLACEMENTS[p] for p in ps]
        ns = [runs[(p, w)] for p in ps]
        ys = [full / statistics.mean(n) for n in ns]
        ax.plot(
            xs,
            ys,
            color=COLORS[w],
            marker=MARKERS[w],
            markersize=2.5,
            linewidth=1.0,
            label=label,
        )

    for text, x in LABELS:
        ax.annotate(
            text,
            (x, 1.06),
            ha="left" if x < 30 else "right" if x > 90 else "center",
            va="bottom",
            fontsize=5,
            color="#52514e",
        )

    ax.set_xlabel("$CC_H$ share of bytes (%)")
    ax.set_xlim(-3, 103)
    ax.set_ylabel("speed rel. to full $CC_H$")
    ax.set_ylim(0, 1.15)
    ax.set_yticks([0, 0.2, 0.4, 0.6, 0.8, 1.0])
    ax.grid(color="#e4e3df", linewidth=0.6)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    ax.legend(frameon=False, fontsize=5, loc="lower right")
    fig.tight_layout()
    fig.savefig("bptree.pdf")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    path = Path(sys.argv[1])
    runs = load(path)
    print_table(runs)
    plot(runs)


if __name__ == "__main__":
    main()
