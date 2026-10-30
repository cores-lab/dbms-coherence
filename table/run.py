#!/usr/bin/env python3

import csv
import subprocess
import sys
import time
from pathlib import Path

ORDERS = ["load", "hot"]
PLACEMENTS = [0, 1, 5, 10, 25, 50, 75, 100]
WARMUPS = 2
REPEATS = 10
TIMEOUT = 3600

HERE = Path(__file__).resolve().parent
BENCH = str(HERE / "bin" / "bench")
TRACES = HERE.parent / "ycsb" / "traces"


def build(order, placement):
    hot_first = int(order == "hot")
    subprocess.run(
        [
            "make",
            "-B",
            "-C",
            str(HERE),
            f"HOT_FIRST={hot_first}",
            f"PLACEMENT={placement}",
        ],
        check=True,
    )


def run_once(order, placement):
    hosts = []
    for host in (0, 1):
        hosts.append(
            subprocess.Popen(
                [BENCH, str(host)], cwd=HERE, text=True, stdout=subprocess.PIPE
            )
        )
        if host == 0:
            time.sleep(5)

    ns = []
    for host, proc in enumerate(hosts):
        out, _ = proc.communicate(timeout=TIMEOUT)
        if proc.returncode != 0:
            sys.exit(
                f"order {order} placement {placement} "
                f"host {host} failed ({proc.returncode})"
            )
        ns.append(int(out))
    return ns


def main():
    if not (TRACES / "load.bin").exists():
        sys.exit(f"no traces in {TRACES}, run ../ycsb/traces.py first")
    out_dir = HERE / "data" / time.strftime("%Y%m%d_%H%M%S")
    out_dir.mkdir(parents=True)

    with open(out_dir / "results.csv", "w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["host", "placement", "order", "ns"])
        for order in ORDERS:
            for placement in PLACEMENTS:
                build(order, placement)
                for repeat in range(-WARMUPS, REPEATS):
                    ns = run_once(order, placement)
                    print(
                        f"order={order} placement={placement} "
                        f"rep={repeat:<3} ns={ns[0]},{ns[1]}",
                        flush=True,
                    )
                    if repeat < 0:
                        continue
                    for host in (0, 1):
                        writer.writerow([host, placement, order, ns[host]])
                    f.flush()
    print(f"results in {out_dir}")


if __name__ == "__main__":
    main()
