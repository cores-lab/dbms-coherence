#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "../TPC-H/relation.hpp"
#include "prj.hpp"

constexpr uint32_t NONE = ~0U;

// The result of this host's partitions, from a row index over R's keys.
Result expected(std::vector<Tuple> const &r, std::vector<Tuple> const &s,
                uint8_t id)
{
    uint32_t max_key = 0;
    for (Tuple const &t : r)
        max_key = std::max(max_key, t.key);
    std::vector<uint32_t> row_of(uint64_t{max_key} + 1, NONE);
    for (Tuple const &t : r)
    {
        BUG_ON(row_of[t.key] != NONE); // R keys are unique
        row_of[t.key] = t.payload;
    }

    Result result;
    for (Tuple const &t : s)
    {
        if (RadixJoin::partition(t.key) / (RadixJoin::PARTS / 2) != id)
            continue;
        if (t.key > max_key || row_of[t.key] == NONE)
            continue;
        ++result.matches;
        result.checksum += uint64_t{row_of[t.key]} + t.payload;
    }
    return result;
}

int main(int argc, char **argv)
{
    BUG_ON(argc != 3);
    BUG_ON((argv[1][0] != '0' && argv[1][0] != '1') || argv[1][1] != '\0');
    uint8_t id = argv[1][0] - '0';
    std::string query = argv[2];
    BUG_ON(query != "q3" && query != "q14");

    pin_cpu(id);
    std::vector<Tuple> r = read_relation(query + "_build");
    std::vector<Tuple> s = read_relation(query + "_probe");
    Result want = expected(r, s, id);

    void *base = map_memory(id, RadixJoin::footprint(r.size(), s.size()));
    RadixJoin prj(base, id, r.size(), s.size());
    barrier();

    if (id == 0)
        prj.load(r, s);
    barrier();

    auto start = std::chrono::steady_clock::now();
    Result got = prj.join();
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - start);
    barrier();

    BUG_ON(got != want);
    std::printf("%ld\n", ns.count());
    unmap_memory();
}
