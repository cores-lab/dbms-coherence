#!/usr/bin/env python3
"""Writes the join inputs of TPC-H Q3 and Q14 to relations/.

For each query, <q>_build.bin (R) and <q>_probe.bin (S) hold the join keys
of the two inputs of its hash join after all filters below it, with the
build side DuckDB's optimizer picks. Substitution parameters are the
validation values of the spec.

q3, shipping priority: orders join lineitem on orderkey. The build side is
the orders before 1995-03-15 of BUILDING customers (the customer join is
applied first), the probe side the lineitems shipped after 1995-03-15.

    SELECT l_orderkey, sum(l_extendedprice * (1 - l_discount)) AS revenue,
           o_orderdate, o_shippriority
    FROM customer, orders, lineitem
    WHERE c_mktsegment = 'BUILDING' AND c_custkey = o_custkey
      AND l_orderkey = o_orderkey
      AND o_orderdate < DATE '1995-03-15'
      AND l_shipdate > DATE '1995-03-15'
    GROUP BY l_orderkey, o_orderdate, o_shippriority

q14, promotion effect: part join lineitem on partkey. The build side is all
parts, the probe side the lineitems shipped in September 1995.

    SELECT 100.00 * sum(CASE WHEN p_type LIKE 'PROMO%'
                        THEN l_extendedprice * (1 - l_discount) ELSE 0 END)
           / sum(l_extendedprice * (1 - l_discount)) AS promo_revenue
    FROM lineitem, part
    WHERE l_partkey = p_partkey
      AND l_shipdate >= DATE '1995-09-01' AND l_shipdate < DATE '1995-10-01'

Each file is little-endian uint32 in table order (orders and parts by key,
lineitems by orderkey and line number), no header. A tuple's payload is its
row number in the file. One scale factor for all queries; at SF 30 the
smaller join, q14, has 132 MB of shared data as radix join input and
partitions. Needs `pip install duckdb numpy`; duckdb's tpch extension runs
dbgen.
"""

from pathlib import Path

import duckdb

SF = 30

HERE = Path(__file__).resolve().parent
OUT = HERE / "relations"
DB = OUT / "tpch.duckdb"

QUERIES = {
    "q3": (
        """
        SELECT o_orderkey FROM customer, orders
        WHERE c_mktsegment = 'BUILDING' AND c_custkey = o_custkey
          AND o_orderdate < DATE '1995-03-15'
        ORDER BY o_orderkey""",
        """
        SELECT l_orderkey FROM lineitem
        WHERE l_shipdate > DATE '1995-03-15'
        ORDER BY l_orderkey, l_linenumber""",
    ),
    "q14": (
        """
        SELECT p_partkey FROM part
        ORDER BY p_partkey""",
        """
        SELECT l_partkey FROM lineitem
        WHERE l_shipdate >= DATE '1995-09-01'
          AND l_shipdate < DATE '1995-10-01'
        ORDER BY l_orderkey, l_linenumber""",
    ),
}


def write(con, name, query):
    keys = con.execute(query).fetchnumpy()
    keys = next(iter(keys.values())).astype("<u4")
    keys.tofile(OUT / f"{name}.bin")
    print(f"{name}.bin: {len(keys)} keys, max {keys.max()}", flush=True)


def main():
    OUT.mkdir(exist_ok=True)
    DB.unlink(missing_ok=True)
    con = duckdb.connect(str(DB))
    con.execute("INSTALL tpch")
    con.execute("LOAD tpch")
    con.execute(f"CALL dbgen(sf = {SF})")
    for q, (build, probe) in QUERIES.items():
        write(con, f"{q}_build", build)
        write(con, f"{q}_probe", probe)
        (matches,) = con.execute(f"""
            SELECT count(*) FROM ({build}) r(key), ({probe}) s(key)
            WHERE r.key = s.key""").fetchone()
        print(f"{q}: {matches} matches", flush=True)
    con.close()
    DB.unlink()


if __name__ == "__main__":
    main()
