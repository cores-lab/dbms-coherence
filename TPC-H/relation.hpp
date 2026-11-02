#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../common.hpp"

constexpr char const *RELATIONS = "../TPC-H/relations";

struct Tuple
{
    uint32_t key;
    uint32_t payload;
};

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
