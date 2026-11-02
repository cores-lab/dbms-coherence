#!/usr/bin/env bash
# Generates the YCSB traces and the TPC-H relations, then runs all sweeps.

set -euo pipefail
cd "$(dirname "$0")"

python3 YCSB/gen.py
python3 TPC-H/gen.py

for w in bptree table delta prj npj; do
    python3 "$w/run.py"
done
