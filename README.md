# Rethinking DBMS Architecture for CXL: What Coherence Do We Actually Need?

This repository contains the artifact accompanying the VLDB 2027 submission "[Rethinking DBMS Architecture for CXL: What Coherence Do We Actually Need?](https://vldb.org/2027/)".

## Structure

Each workload runs as two processes (hosts) that share one memory region.
A compile-time `PLACEMENT` treats a growing part of it as hardware-coherent.
The rest is kept coherent in software, with flushes and invalidations:

- `bptree/`: B+-tree with optimistic lock coupling, YCSB A/B/C
- `table/`: YCSB record table with seqlocked records, YCSB A
- `delta/`: delta merge of a dictionary-encoded column
- `prj/`: parallel radix join, TPC-H Q3 and Q14
- `npj/`: non-partitioned hash join, TPC-H Q3 and Q14
- `YCSB/`, `TPC-H/`: input generators
- `common.hpp`: memory mapping, CPU pinning and software-coherence primitives

Each workload directory holds the workload (`*.hpp`), its benchmark (`bench.cpp`), a `Makefile`, a sweep script (`run.py`) and a plot script (`plot.py`).

## Requirements

To build the artifact, you will need:

- gcc
- GNU make
- libnuma

We have verified compatibility with the following versions of these tools:

```bash
$ gcc --version
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0
$ make --version
GNU Make 4.3
```

To generate the inputs and plot the results, you will need:

- Java
- Python 3 with `duckdb`, `numpy` and `matplotlib`

We have verified compatibility with the following versions of these tools:

```bash
$ java -version
openjdk version "17.0.20.1" 2026-08-18
$ python3 --version
Python 3.10.12
$ pip list | grep -E "^(duckdb|numpy|matplotlib) "
duckdb          1.5.6
matplotlib      3.10.9
numpy           2.2.6
```

To run the artifact, you will need:

- 1 machine with 2 NUMA nodes

The two hosts run on two cores, and the shared region lies in `/dev/shm` on the remote node.
Set the two cores (`CPUS`) and the memory NUMA node (`MEM_NODE`) in `common.hpp`.
Pick two cores on the same socket that share no cache (e.g., in different core complexes), ideally the pair with the maximum core-to-core latency.
Set `MEM_NODE` to the other socket's node, so that both cores reach the shared region over the same, longest path.

## Reproduction

### Minimum Working Example

To run a minimum working example, perform the following steps:

```bash
cd delta
make PLACEMENT=0          # everything software-coherent
bin/bench 0 & sleep 5     # host 0
bin/bench 1; wait         # host 1
```

Both hosts check their results and abort on a mismatch.
The all-SW versions (`PLACEMENT=0`) also run on two machines sharing a real non-coherent CXL memory pool (`/dev/dax0.0`).
Build with `make CXL=1 PLACEMENT=0` on both machines and start `sudo bin/bench 0` on the first and `sudo bin/bench 1` on the second.

### Paper Results

To reproduce the results from the paper, perform the following steps:

```bash
python3 -m venv .venv && source .venv/bin/activate
pip install duckdb numpy matplotlib
./run.sh                  # generates the inputs, then sweeps all workloads (~3 h)
python3 <workload>/plot.py <workload>/data/<time>/results.csv
```

## Citation

If you use this artifact, please cite the paper.

```bibtex
@inproceedings{dbms-coherence-2027,
author    = {Lumme, Moritz and Hu, Hang and Daglis, Alexandros and Ritter, Daniel and Wang, Tianzheng and
             Willhalm, Thomas and Friedman, Michal},
title     = {Rethinking DBMS Architecture for CXL: What Coherence Do We Actually Need?},
booktitle = {TBD},
pages     = {TBD},
publisher = {TBD},
year      = {2027},
url       = {TBD},
doi       = {TBD},
}
```
