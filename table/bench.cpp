#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <numeric>
#include <string>
#include <unordered_map>
#include <vector>

#include "../ycsb/trace.hpp"
#include "table.hpp"

// 0: records in YCSB load order (a random choice of the CC_H records),
// 1: hottest first (the best choice, knowing both traces in advance).
#ifndef HOT_FIRST
#define HOT_FIRST 0
#endif

constexpr uint32_t RECORDS = Table::RECORDS;
constexpr char WORKLOAD = 'a';

struct Access
{
    uint32_t record;
    bool update;
};

using Traces = std::array<std::vector<Access>, 2>;

std::vector<uint32_t> hottest_first(Traces const &traces)
{
    std::vector<uint64_t> count(RECORDS, 0);
    for (auto const &trace : traces)
    {
        for (Access const &a : trace)
            ++count[a.record];
    }

    std::vector<uint32_t> order(RECORDS);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(),
                     [&](uint32_t a, uint32_t b)
                     { return count[a] > count[b]; });
    std::vector<uint32_t> rank(RECORDS);
    for (uint32_t i = 0; i < RECORDS; ++i)
        rank[order[i]] = i;
    return rank;
}

Traces to_records()
{
    std::vector<Op> load = read_trace("load.bin");
    BUG_ON(load.size() != RECORDS);
    std::unordered_map<uint64_t, uint32_t> index;
    index.reserve(RECORDS);
    for (uint32_t i = 0; i < RECORDS; ++i)
        index[load[i].key] = i;

    Traces traces;
    for (uint32_t host = 0; host < 2; ++host)
    {
        std::string name = std::string(1, WORKLOAD) + "_" +
                           std::to_string(host) + ".bin";
        for (Op const &op : read_trace(name))
        {
            BUG_ON(op.type == Insert);
            traces[host].push_back({index.at(op.key), op.type == Update});
        }
    }

    std::vector<uint32_t> rank;
    if constexpr (HOT_FIRST)
        rank = hottest_first(traces);

    for (uint32_t host = 0; host < 2; ++host)
    {
        for (Access &a : traces[host])
        {
            if constexpr (HOT_FIRST)
                a.record = rank[a.record];
            if (a.update)
                a.record = (a.record & ~1U) | host;
        }
    }
    return traces;
}

void run(Table &table, std::vector<Access> const &trace)
{
    for (Access const &a : trace)
    {
        if (a.update)
            table.update(a.record);
        else
            table.read(a.record);
    }
}

void verify(Table &table, Traces const &traces)
{
    std::vector<uint64_t> updates(RECORDS, 0);
    for (auto const &trace : traces)
    {
        for (Access const &a : trace)
            updates[a.record] += a.update;
    }

    for (uint32_t r = 0; r < RECORDS; ++r)
        BUG_ON(!table.check(r, updates[r]));
}

int main(int argc, char **argv)
{
    BUG_ON(argc != 2);
    BUG_ON((argv[1][0] != '0' && argv[1][0] != '1') || argv[1][1] != '\0');
    uint8_t id = argv[1][0] - '0';

    Traces traces = to_records();
    std::vector<Access> const &trace = traces[id];

    pin_cpu(id);
    void *base = map_memory(id, Table::footprint());
    Table table(base, id);
    barrier();

    table.init();
    barrier();

    for (Access const &a : trace)
        table.read(a.record);
    barrier();

    auto start = std::chrono::steady_clock::now();
    run(table, trace);
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - start);
    barrier();

    verify(table, traces);
    std::printf("%ld\n", ns.count());
    unmap_memory();
}
