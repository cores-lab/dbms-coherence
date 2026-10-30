#include <chrono>
#include <cstdio>
#include <vector>

#include "delta.hpp"

constexpr uint32_t MAIN_ROWS = DeltaMerge::MAIN_ROWS;
constexpr uint32_t DOMAIN = DeltaMerge::DOMAIN;
constexpr uint32_t PART_ROWS = DeltaMerge::PART_ROWS;
constexpr uint32_t MERGES = DeltaMerge::MERGES;

// Both hosts generate both value streams, so each can check its results
// without the other's private state.
constexpr uint64_t PREFILL_SEED = 0x9E3779B97F4A7C15ULL;
constexpr uint64_t APPEND_SEED = 0x2545F4914F6CDD1DULL;

struct Rng
{
    uint64_t state;

    uint32_t value()
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state % DOMAIN;
    }
};

// The initial main's rows (host 1).
std::vector<uint32_t> prefill_values()
{
    Rng rng{PREFILL_SEED};
    std::vector<uint32_t> values(MAIN_ROWS);
    for (uint32_t &v : values)
        v = rng.value();
    return values;
}

// The rows host 0 appends, one vector per merge.
std::vector<std::vector<uint32_t>> append_values()
{
    Rng rng{APPEND_SEED};
    std::vector<std::vector<uint32_t>> parts(MERGES);
    for (auto &part : parts)
    {
        part.resize(PART_ROWS);
        for (uint32_t &v : part)
            v = rng.value();
    }
    return parts;
}

// Host 0: every query returned the count of its generation, i.e. of the
// prefill rows plus the first `generation` partitions.
void verify_queries(std::vector<DeltaMerge::Query> const &queries,
                    std::vector<uint32_t> const &prefill,
                    std::vector<std::vector<uint32_t>> const &parts)
{
    std::vector<uint64_t> histogram(DOMAIN, 0);
    for (uint32_t v : prefill)
        ++histogram[v];

    std::vector<uint64_t> expected(MERGES + 1);
    for (uint32_t g = 0; g <= MERGES; ++g)
    {
        auto [lo, hi] = DeltaMerge::query_range(g);
        for (uint32_t v = lo; v < hi; ++v)
            expected[g] += histogram[v];
        if (g < MERGES)
        {
            for (uint32_t v : parts[g])
                ++histogram[v];
        }
    }

    BUG_ON(queries.size() != MERGES);
    for (DeltaMerge::Query const &q : queries)
        BUG_ON(q.generation > MERGES || q.count != expected[q.generation]);
}

// Host 1: the final main holds exactly the prefill and appended rows.
void verify_main(DeltaMerge &column, std::vector<uint32_t> const &prefill,
                 std::vector<std::vector<uint32_t>> const &parts)
{
    uint64_t sum = 0;
    uint64_t hash = 0;
    for (uint32_t v : prefill)
    {
        sum += v;
        hash += DeltaMerge::value_hash(v);
    }
    for (auto const &part : parts)
    {
        for (uint32_t v : part)
        {
            sum += v;
            hash += DeltaMerge::value_hash(v);
        }
    }
    column.verify(sum, hash);
}

int main(int argc, char **argv)
{
    BUG_ON(argc != 2);
    BUG_ON((argv[1][0] != '0' && argv[1][0] != '1') || argv[1][1] != '\0');
    uint8_t id = argv[1][0] - '0';

    std::vector<uint32_t> prefill = prefill_values();
    std::vector<std::vector<uint32_t>> parts = append_values();

    pin_cpu(id);
    void *base = map_memory(id, DeltaMerge::footprint());
    DeltaMerge column(base, id);
    barrier();

    if (id == 1)
        column.prefill(prefill);
    barrier();

    std::vector<DeltaMerge::Query> queries;
    queries.reserve(MERGES);
    auto start = std::chrono::steady_clock::now();
    for (uint32_t m = 0; m < MERGES; ++m)
    {
        if (id == 0)
        {
            column.append(m, parts[m]);
            queries.push_back(column.query());
        }
        else
        {
            column.merge(m);
        }
    }
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - start);
    barrier();

    if (id == 0)
        verify_queries(queries, prefill, parts);
    else
        verify_main(column, prefill, parts);
    std::printf("%ld\n", ns.count());
    unmap_memory();
}
