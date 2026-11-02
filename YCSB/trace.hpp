#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../common.hpp"

constexpr char const *TRACES = "../YCSB/traces";

enum OpType : uint64_t
{
    Read,
    Update,
    Insert
};

struct Op
{
    uint64_t type;
    uint64_t key;
};

// Reads a trace of (type, key) operations from YCSB/traces.
inline std::vector<Op> read_trace(std::string const &name)
{
    std::string path = std::string(TRACES) + "/" + name;
    FILE *f = std::fopen(path.c_str(), "rb");
    BUG_ON(f == nullptr);
    std::fseek(f, 0, SEEK_END);
    long bytes = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    BUG_ON(bytes <= 0 || bytes % sizeof(Op) != 0);

    std::vector<Op> trace(bytes / sizeof(Op));
    size_t n = std::fread(trace.data(), sizeof(Op), trace.size(), f);
    BUG_ON(n != trace.size());
    std::fclose(f);
    return trace;
}
