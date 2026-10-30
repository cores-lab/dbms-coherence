#!/usr/bin/env python3
"""Writes YCSB A/B/C traces with the official YCSB client.

Downloads YCSB into this directory first if it is not there yet.

Every trace file is a list of operations, each two little-endian uint64:
type (0 read, 1 update, 2 insert) and key. No header.

traces/load.bin: the load phase (all inserts), shared by all workloads.
traces/<w>_<host>.bin: the run phase of workload w for host 0 / 1.
"""

import struct
import subprocess
import tarfile
import urllib.request
from pathlib import Path

WORKLOADS = ["a", "b", "c"]
RECORDS = 1 << 23
OPS = 500000

HERE = Path(__file__).resolve().parent
VERSION = "0.17.0"
URL = ("https://github.com/brianfrankcooper/YCSB/releases/download/"
       f"{VERSION}/ycsb-{VERSION}.tar.gz")
YCSB = HERE / f"ycsb-{VERSION}"
OUT = HERE / "traces"
TYPES = {"READ": 0, "UPDATE": 1, "INSERT": 2}


def fetch():
    if YCSB.exists():
        return
    print(f"downloading {URL}", flush=True)
    archive, _ = urllib.request.urlretrieve(URL)
    with tarfile.open(archive) as tar:
        tar.extractall(HERE, filter="data")
    Path(archive).unlink()


def ycsb(phase, workload):
    cmd = [str(YCSB / "bin" / "ycsb.sh"), phase, "basic",
           "-P", str(YCSB / "workloads" / f"workload{workload}"),
           "-p", f"recordcount={RECORDS}", "-p", f"operationcount={OPS}",
           "-p", "fieldcount=1", "-p", "fieldlength=1",
           "-p", "basicdb.verbose=true", "-threads", "1"]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL, text=True)
    for line in proc.stdout:
        words = line.split()
        if words and words[0] in TYPES:
            key = int(words[2].removeprefix("user"))
            assert 0 <= key < 1 << 64
            yield TYPES[words[0]], key
    assert proc.wait() == 0


def write(name, phase, workload):
    counts = [0, 0, 0]
    with open(OUT / name, "wb") as f:
        for type, key in ycsb(phase, workload):
            f.write(struct.pack("<QQ", type, key))
            counts[type] += 1
    print(f"{name}: {counts[0]} reads, {counts[1]} updates, "
          f"{counts[2]} inserts", flush=True)


def main():
    fetch()
    OUT.mkdir(exist_ok=True)
    write("load.bin", "load", "a")
    for w in WORKLOADS:
        for host in (0, 1):
            write(f"{w}_{host}.bin", "run", w)


if __name__ == "__main__":
    main()
