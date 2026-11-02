#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <immintrin.h>

#include "../common.hpp"

// 0 to 100: percent of the records in HW, starting with the first.
#ifndef PLACEMENT
#define PLACEMENT 100
#endif

// YCSB record table (Cooper et al., SoCC 2010) with seqlocked records.
class Table
{
public:
    static constexpr uint32_t RECORDS = 1U << 23;

    static constexpr size_t footprint()
    {
        size_t records = RECORDS * sizeof(Record);
        return records;
    }

    Table(void *base, uint8_t id)
        : _records(static_cast<Record *>(base)), _id(id)
    {
        BUG_ON(id > 1);
        BUG_ON(reinterpret_cast<uintptr_t>(base) % LINE != 0);
    }

    // Each host writes its own records: those with r % 2 == id.
    void init()
    {
        for (uint32_t r = _id; r < RECORDS; r += 2)
        {
            Record &rec = _records[r];
            rec.version = 0;
            rec.updates = 0;
            for (int w = 0; w < WORDS; ++w)
                rec.payload[w] = 0;
            if (!in_hw(r))
                clflushopt_range(&rec, sizeof(Record));
        }
        _mm_sfence();
    }

    // Seqlock read; the other host's SW records are invalidated first.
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
            BUG_ON(!intact(updates, payload));
            return;
        }
    }

    // Owner only: odd version while writing, then a flush if SW.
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
            rec.payload[w] = updates;
        write_now(&rec.version, ver + 2);
        if (!in_hw(r))
            flush(&rec, sizeof(Record));
    }

    // After the run: even version, expected updates, intact payload.
    bool check(uint32_t r, uint64_t updates)
    {
        Record &rec = _records[r];
        if (!in_hw(r))
            invalidate(&rec, sizeof(Record));
        return rec.version % 2 == 0 && rec.updates == updates &&
               intact(rec.updates, rec.payload);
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

    // Every payload word holds the update count; torn reads mix counts.
    static bool intact(uint64_t updates, uint64_t const *payload)
    {
        return std::all_of(payload, payload + WORDS,
                           [updates](uint64_t w) { return w == updates; });
    }
};
