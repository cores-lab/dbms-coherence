#!/usr/bin/env python3
"""Runs the radix join sweep: placements x TPC-H queries."""

import csv
import subprocess
import sys
import time
from pathlib import Path

PLACEMENTS = [0, 1, 2, 3]
QUERIES = ["q3", "q14"]
WARMUPS = 2
REPEATS = 10
TIMEOUT = 3600
DELAY = 5  # host 0 zeroes the shared memory before host 1 starts

HERE = Path(__file__).resolve().parent
BENCH = str(HERE / "bin" / "bench")


def build(placement):
    subprocess.run(
        ["make", "-B", "-C", str(HERE), f"PLACEMENT={placement}"], check=True
    )


def run_once(placement, query):
    hosts = []
    for host in (0, 1):
        hosts.append(
            subprocess.Popen(
                [BENCH, str(host), query],
                cwd=HERE,
                text=True,
                stdout=subprocess.PIPE,
            )
        )
        if host == 0:
            time.sleep(DELAY)

    ns = []
    for host, proc in enumerate(hosts):
        out, _ = proc.communicate(timeout=TIMEOUT)
        if proc.returncode != 0:
            sys.exit(
                f"placement {placement} query {query} "
                f"host {host} failed ({proc.returncode})"
            )
        ns.append(int(out))
    return ns


def main():
    out_dir = HERE / "data" / time.strftime("%Y%m%d_%H%M%S")
    out_dir.mkdir(parents=True)

    with open(out_dir / "results.csv", "w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["host", "placement", "query", "ns"])
        for placement in PLACEMENTS:
            build(placement)
            for query in QUERIES:
                for repeat in range(-WARMUPS, REPEATS):
                    ns = run_once(placement, query)
                    print(
                        f"placement={placement} query={query} "
                        f"rep={repeat:<3} ns={ns[0]},{ns[1]}",
                        flush=True,
                    )
                    if repeat < 0:
                        continue
                    for host in (0, 1):
                        writer.writerow([host, placement, query, ns[host]])
                    f.flush()
    print(f"results in {out_dir}")


if __name__ == "__main__":
    main()
