#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <immintrin.h>

#include "../common.hpp"

// Percent of the records (the first ones) in HW-coherent memory.
#ifndef PLACEMENT
#define PLACEMENT 100
#endif

class Table
{
public:
    static constexpr uint32_t RECORDS = 1U << 23;

    static constexpr size_t footprint() { return RECORDS * sizeof(Record); }

    Table(void *base, uint8_t id)
        : _records(static_cast<Record *>(base)), _id(id)
    {
        BUG_ON(id > 1);
        BUG_ON(reinterpret_cast<uintptr_t>(base) % LINE != 0);
    }

    void init()
    {
        for (uint32_t r = _id; r < RECORDS; r += 2)
        {
            Record &rec = _records[r];
            rec.version = 0;
            rec.updates = 0;
            for (int w = 0; w < WORDS; ++w)
                rec.payload[w] = pattern(r, 0, w);
            if (!in_hw(r))
                clflushopt_range(&rec, sizeof(Record));
        }
        _mm_sfence();
    }

    void read(uint32_t r)
    {
        Record &rec = _records[r];
        bool stale = !in_hw(r) && r % 2 != _id;
        while (true)
        {
            if (stale)
                invalidate(&rec, sizeof(Record));
            uint64_t ver = read_now(&rec.version);
            if (ver & 1)
            {
                _mm_pause();
                continue;
            }
            uint64_t updates = rec.updates;
            uint64_t payload[WORDS];
            std::copy(rec.payload, rec.payload + WORDS, payload);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (read_now(&rec.version) != ver)
                continue;
            BUG_ON(!intact(r, updates, payload));
            return;
        }
    }

    void update(uint32_t r)
    {
        BUG_ON(r % 2 != _id);
        Record &rec = _records[r];
        uint64_t ver = rec.version;
        write_now(&rec.version, ver + 1);
        std::atomic_signal_fence(std::memory_order_seq_cst);
        uint64_t updates = rec.updates + 1;
        rec.updates = updates;
        for (int w = 0; w < WORDS; ++w)
            rec.payload[w] = pattern(r, updates, w);
        write_now(&rec.version, ver + 2);
        if (!in_hw(r))
            flush(&rec, sizeof(Record));
    }

    bool check(uint32_t r, uint64_t updates)
    {
        Record &rec = _records[r];
        if (!in_hw(r))
            invalidate(&rec, sizeof(Record));
        return rec.version % 2 == 0 && rec.updates == updates &&
               intact(r, rec.updates, rec.payload);
    }

private:
    static constexpr int WORDS = 6;
    static constexpr uint32_t HW_RECORDS = uint64_t(RECORDS) * PLACEMENT / 100;

    struct alignas(LINE) Record
    {
        uint64_t version;
        uint64_t updates;
        uint64_t payload[WORDS];
    };

    static_assert(sizeof(Record) == LINE);
    static_assert(RECORDS % 2 == 0);
    static_assert(PLACEMENT >= 0 && PLACEMENT <= 100);

    Record *_records;
    uint8_t _id;

    static bool in_hw(uint32_t r) { return r < HW_RECORDS; }

    // Payload word w of record r after `updates` updates.
    static uint64_t pattern(uint32_t r, uint64_t updates, int w)
    {
        uint64_t x = (r + 1ULL) * 0x9E3779B97F4A7C15ULL ^
                     (updates + 1) * 0xC2B2AE3D27D4EB4FULL ^ uint64_t(w);
        return x ^ (x >> 29);
    }

    static bool intact(uint32_t r, uint64_t updates, uint64_t const *payload)
    {
        for (int w = 0; w < WORDS; ++w)
            if (payload[w] != pattern(r, updates, w))
                return false;
        return true;
    }
};
