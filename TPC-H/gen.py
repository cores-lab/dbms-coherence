#!/usr/bin/env python3
"""Writes the build and probe keys of the TPC-H Q3 and Q14 joins to relations/."""

from pathlib import Path

import duckdb

SF = 30  # Q14's join is memory-resident from here on

HERE = Path(__file__).resolve().parent
OUT = HERE / "relations"
DB = OUT / "tpch.duckdb"

# TPC-H queries:
#
# Q3:
# SELECT
#     l_orderkey,
#     sum(l_extendedprice * (1 - l_discount)) AS revenue,
#     o_orderdate,
#     o_shippriority
# FROM
#     customer,
#     orders,
#     lineitem
# WHERE
#     c_mktsegment = 'BUILDING'
#     AND c_custkey = o_custkey
#     AND l_orderkey = o_orderkey
#     AND o_orderdate < CAST('1995-03-15' AS date)
#     AND l_shipdate > CAST('1995-03-15' AS date)
# GROUP BY
#     l_orderkey,
#     o_orderdate,
#     o_shippriority
# ORDER BY
#     revenue DESC,
#     o_orderdate
# LIMIT 10;
#
# Q14:
# SELECT
#     100.00 * sum(
#         CASE WHEN p_type LIKE 'PROMO%' THEN
#             l_extendedprice * (1 - l_discount)
#         ELSE
#             0
#         END) / sum(l_extendedprice * (1 - l_discount)) AS promo_revenue
# FROM
#     lineitem,
#     part
# WHERE
#     l_partkey = p_partkey
#     AND l_shipdate >= date '1995-09-01'
#     AND l_shipdate < CAST('1995-10-01' AS date);

# Build and probe keys of each query's join, after its filters.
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
