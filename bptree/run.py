#!/usr/bin/env python3
"""Runs all placements and YCSB workloads of the B+-tree.

Writes data/<time>/results.csv. The traces come from ../ycsb/traces.py.

Each run starts host 0 and, 5 seconds later, host 1. The delay must
cover host 0's zeroing of the tree memory, or the first barrier deadlocks.
"""

import csv
import subprocess
import sys
import time
from pathlib import Path

PLACEMENTS = [0, 1, 2, 3]
WORKLOADS = ["a", "b", "c"]
WARMUPS = 2
REPEATS = 10
TIMEOUT = 3600

HERE = Path(__file__).resolve().parent
BENCH = str(HERE / "bin" / "bench")
TRACES = HERE.parent / "ycsb" / "traces"


def build(placement):
    subprocess.run(["make", "-B", "-C", str(HERE), f"PLACEMENT={placement}"],
                   check=True)


def run_once(placement, workload):
    hosts = []
    for host in (0, 1):
        hosts.append(subprocess.Popen([BENCH, str(host), workload],
                                      cwd=HERE, text=True,
                                      stdout=subprocess.PIPE))
        if host == 0:
            time.sleep(5)

    ns = []
    for host, proc in enumerate(hosts):
        out, _ = proc.communicate(timeout=TIMEOUT)
        if proc.returncode != 0:
            sys.exit(f"placement {placement} workload {workload} "
                     f"host {host} failed ({proc.returncode})")
        ns.append(int(out))
    return ns


def main():
    if not (TRACES / "load.bin").exists():
        sys.exit(f"no traces in {TRACES}, run ../ycsb/traces.py first")
    out_dir = HERE / "data" / time.strftime("%Y%m%d_%H%M%S")
    out_dir.mkdir(parents=True)

    with open(out_dir / "results.csv", "w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["host", "placement", "workload", "ns"])
        for placement in PLACEMENTS:
            build(placement)
            for workload in WORKLOADS:
                for repeat in range(-WARMUPS, REPEATS):
                    ns = run_once(placement, workload)
                    print(f"placement={placement} workload={workload} "
                          f"rep={repeat:<3} ns={ns[0]},{ns[1]}", flush=True)
                    if repeat < 0:
                        continue
                    for host in (0, 1):
                        writer.writerow([host, placement, workload,
                                         ns[host]])
                    f.flush()
    print(f"results in {out_dir}")


if __name__ == "__main__":
    main()
