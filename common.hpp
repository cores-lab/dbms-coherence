#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <immintrin.h>
#include <numaif.h>
#include <source_location>
#include <sched.h>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>

// ---- error handling ----

inline void bug_on(bool cond, std::string_view cond_str,
                   std::source_location loc = std::source_location::current())
{
    if (cond)
    {
        std::fprintf(stderr, "BUG_ON: %s:%u in %s(): `%s`\n",
                     loc.file_name(),
                     loc.line(),
                     loc.function_name(),
                     cond_str.data());
        std::abort();
    }
}

#define BUG_ON(cond) bug_on(static_cast<bool>(cond), #cond)

// ---- SW coherence helpers ----

constexpr size_t LINE = 64;

inline void write_now(uint64_t *p, uint64_t val)
{
    std::atomic_ref(*p).store(val, std::memory_order_release);
}

inline uint64_t read_now(uint64_t *p)
{
    return std::atomic_ref(*p).load(std::memory_order_acquire);
}

inline bool cas(uint64_t *p, uint64_t old_val, uint64_t new_val)
{
    return std::atomic_ref(*p).compare_exchange_strong(old_val, new_val,
                                                       std::memory_order_acquire, std::memory_order_relaxed);
}

inline void clflushopt_range(void const *p, size_t bytes)
{
    if (bytes == 0)
        return;
    auto first = reinterpret_cast<uintptr_t>(p) & ~(LINE - 1);
    auto last = (reinterpret_cast<uintptr_t>(p) + bytes - 1) & ~(LINE - 1);
    for (uintptr_t line = first; line <= last; line += LINE)
        _mm_clflushopt(reinterpret_cast<void *>(line));
}

inline void flush(void const *p, size_t bytes)
{
    clflushopt_range(p, bytes);
    _mm_sfence();
}

inline void invalidate(void const *p, size_t bytes)
{
    clflushopt_range(p, bytes);
    _mm_mfence();
}

inline void store_flush(uint64_t *p, uint64_t val)
{
    write_now(p, val);
    flush(p, sizeof(*p));
}

inline uint64_t invalidate_load(uint64_t *p)
{
    invalidate(p, sizeof(*p));
    return read_now(p);
}

inline void zero_flush(void *p, size_t bytes)
{
    std::memset(p, 0, bytes);
    flush(p, bytes);
}

// ---- memory ----

#ifdef USE_CXL
constexpr char const *DEVICE = "/dev/dax0.0";
#else
constexpr char const *DEVICE = "/dev/shm/mock_dax0.0";
#endif
constexpr size_t DEVICE_SIZE = 64ULL << 30;
constexpr size_t RESERVED = 4096;
constexpr int MEM_NODE = 1;
constexpr int CPUS[2] = {16, 24};

inline uint8_t *mapping = nullptr;
inline uint8_t mapping_id;

inline void unmap_memory()
{
    munmap(mapping, DEVICE_SIZE);
#ifndef USE_CXL
    if (mapping_id == 0)
        unlink(DEVICE);
#endif
}

inline void *map_memory(uint8_t id, size_t bytes)
{
    BUG_ON(RESERVED + bytes > DEVICE_SIZE);

#ifdef USE_CXL
    int fd = open(DEVICE, O_RDWR);
    BUG_ON(fd < 0);
#else
    int fd = open(DEVICE, O_RDWR | O_CREAT, 0666);
    BUG_ON(fd < 0);
    BUG_ON(ftruncate(fd, DEVICE_SIZE) != 0);
#endif
    int prot = PROT_READ | PROT_WRITE;
    int flags = MAP_SHARED;
    void *addr = mmap(nullptr, DEVICE_SIZE, prot, flags, fd, 0);
    BUG_ON(addr == MAP_FAILED);
    close(fd);

#ifndef USE_CXL
    unsigned long mask = 1UL << MEM_NODE;
    unsigned long max = 8 * sizeof(mask);
    BUG_ON(mbind(addr, DEVICE_SIZE, MPOL_BIND, &mask, max, 0) != 0);
#endif

    mapping = static_cast<uint8_t *>(addr);
    mapping_id = id;
    if (id == 0)
        zero_flush(mapping, RESERVED + bytes);
    return mapping + RESERVED;
}

inline void pin_cpu(uint8_t id)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(CPUS[id], &set);
    BUG_ON(sched_setaffinity(0, sizeof(set), &set) != 0);
}

// ---- barrier ----

inline void barrier()
{
    static uint64_t round = 0;
    BUG_ON(mapping == nullptr);
    auto *mine = reinterpret_cast<uint64_t *>(mapping + mapping_id * LINE);
    auto *other =
        reinterpret_cast<uint64_t *>(mapping + (1 - mapping_id) * LINE);

    ++round;
    store_flush(mine, round);
    while (invalidate_load(other) < round)
        _mm_pause();
}
