#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "../common.hpp"

constexpr char const *RELATIONS = "../TPC-H/relations";

struct Tuple
{
    uint32_t key;
    uint32_t payload;
};

struct Result
{
    uint64_t matches = 0;
    uint64_t checksum = 0; // sum of r.payload + s.payload over the matches

    bool operator==(Result const &) const = default;
};

constexpr uint64_t LINE_TUPLES = LINE / sizeof(Tuple);

constexpr uint64_t line_round(uint64_t rows)
{
    return (rows + LINE_TUPLES - 1) / LINE_TUPLES * LINE_TUPLES;
}

// Host id's rows [begin, end) of a relation, split on a line.
inline std::pair<uint64_t, uint64_t> half(uint64_t rows, uint8_t id)
{
    uint64_t split = std::min(rows, line_round(rows / 2));
    if (id == 0)
        return {0, split};
    return {split, rows};
}

// murmur3's finalizer
inline uint32_t hash(uint32_t key)
{
    key ^= key >> 16;
    key *= 0x85EBCA6BU;
    key ^= key >> 13;
    key *= 0xC2B2AE35U;
    key ^= key >> 16;
    return key;
}

// Reads the keys of <name>.bin; a tuple's payload is its row number.
inline std::vector<Tuple> read_relation(std::string const &name)
{
    std::string path = std::string(RELATIONS) + "/" + name + ".bin";
    FILE *f = std::fopen(path.c_str(), "rb");
    BUG_ON(f == nullptr);
    std::fseek(f, 0, SEEK_END);
    long bytes = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    BUG_ON(bytes <= 0 || bytes % sizeof(uint32_t) != 0);

    std::vector<uint32_t> keys(bytes / sizeof(uint32_t));
    size_t n = std::fread(keys.data(), sizeof(uint32_t), keys.size(), f);
    BUG_ON(n != keys.size());
    std::fclose(f);

    std::vector<Tuple> tuples(keys.size());
    for (uint32_t i = 0; i < keys.size(); ++i)
        tuples[i] = {keys[i], i};
    return tuples;
}

// The join result over the S rows i with keep(i), from a row index over R's
// keys. R's keys must be unique.
template <typename Keep>
Result expected(std::vector<Tuple> const &r, std::vector<Tuple> const &s,
                Keep keep)
{
    constexpr uint32_t NONE = ~0U;
    uint32_t max_key = 0;
    for (Tuple const &t : r)
        max_key = std::max(max_key, t.key);
    std::vector<uint32_t> row_of(uint64_t{max_key} + 1, NONE);
    for (Tuple const &t : r)
    {
        BUG_ON(row_of[t.key] != NONE);
        row_of[t.key] = t.payload;
    }

    Result result;
    for (uint64_t i = 0; i < s.size(); ++i)
    {
        Tuple const &t = s[i];
        if (!keep(i) || t.key > max_key || row_of[t.key] == NONE)
            continue;
        ++result.matches;
        result.checksum += uint64_t{row_of[t.key]} + t.payload;
    }
    return result;
}
