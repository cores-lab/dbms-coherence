#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <immintrin.h>
#include <utility>
#include <vector>

#include "../common.hpp"
#include "../tpch/relation.hpp"

// 0: nothing in HW, 1: sync, 2: sync + table, 3: everything.
#ifndef PLACEMENT
#define PLACEMENT 3
#endif

struct Result
{
    uint64_t matches = 0;
    uint64_t checksum = 0; // sum of r.payload + s.payload over the matches

    bool operator==(Result const &) const = default;
};

class HashJoin
{
public:
    static constexpr uint32_t STRIPES = 1024;
    static constexpr uint32_t BUCKET_TUPLES = 7;

    static constexpr uint64_t buckets(uint64_t r_rows)
    {
        return std::bit_ceil(std::max<uint64_t>(r_rows / 4, 2));
    }

    static constexpr size_t footprint(uint64_t r_rows, uint64_t s_rows)
    {
        uint64_t n = buckets(r_rows);
        size_t sync = page_round(sizeof(Sync));
        size_t table = n * sizeof(Bucket);
        size_t pool = 2 * (n / POOL_DIV) * sizeof(Bucket);
        size_t r_in = page_round(r_rows * sizeof(Tuple));
        size_t s_in = page_round(s_rows * sizeof(Tuple));
        return sync + table + pool + r_in + s_in;
    }

    // The own rows [begin, end) of an input, split on a line.
    static std::pair<uint64_t, uint64_t> half(uint64_t rows, uint8_t id)
    {
        uint64_t split = std::min(rows, line_round(rows / 2));
        if (id == 0)
            return {0, split};
        return {split, rows};
    }

    HashJoin(void *base, uint8_t id, uint64_t r_rows, uint64_t s_rows)
        : _id(id), _r_rows(r_rows), _s_rows(s_rows),
          _buckets(buckets(r_rows)), _pool_size(_buckets / POOL_DIV),
          _shift(32 - std::countr_zero(_buckets))
    {
        BUG_ON(id > 1);
        BUG_ON(reinterpret_cast<uintptr_t>(base) % PAGE != 0);
        auto *p = static_cast<uint8_t *>(base);
        _sync = reinterpret_cast<Sync *>(p);
        p += page_round(sizeof(Sync));
        _table = reinterpret_cast<Bucket *>(p);
        p += _buckets * sizeof(Bucket);
        _pool = reinterpret_cast<Bucket *>(p);
        p += 2 * _pool_size * sizeof(Bucket);
        _r_in = reinterpret_cast<Tuple *>(p);
        p += page_round(r_rows * sizeof(Tuple));
        _s_in = reinterpret_cast<Tuple *>(p);
    }

    // Host 0, before the run: writes both inputs to memory.
    void load(std::vector<Tuple> const &r, std::vector<Tuple> const &s)
    {
        BUG_ON(_id != 0 || r.size() != _r_rows || s.size() != _s_rows);
        std::copy(r.begin(), r.end(), _r_in);
        std::copy(s.begin(), s.end(), _s_in);
        flush(_r_in, _r_rows * sizeof(Tuple));
        flush(_s_in, _s_rows * sizeof(Tuple));
    }

    // Joins the own S half with the table of all of R; both hosts' results
    // add up to the join.
    Result join()
    {
        auto [r_begin, r_end] = half(_r_rows, _id);
        auto [s_begin, s_end] = half(_s_rows, _id);
        if constexpr (PLACEMENT < 3)
        {
            invalidate(_r_in + r_begin, (r_end - r_begin) * sizeof(Tuple));
            invalidate(_s_in + s_begin, (s_end - s_begin) * sizeof(Tuple));
        }

        // Build: insert the own R tuples, publish the own overflow count.
        for (uint64_t i = r_begin; i < r_end; ++i)
            insert(_r_in[i]);
        store_sync(_sync->overflow[_id], _used);
        barrier();

        // Probe: the whole table changed during the build, so invalidate it
        // once, then read it freely.
        if constexpr (PLACEMENT < 2)
        {
            invalidate(_table, _buckets * sizeof(Bucket));
            for (uint8_t t = 0; t < 2; ++t)
            {
                uint64_t used = load_sync(_sync->overflow[t]);
                invalidate(_pool + t * _pool_size, used * sizeof(Bucket));
            }
        }
        Result result;
        for (uint64_t i = s_begin; i < s_end; ++i)
        {
            Tuple const &s = _s_in[i];
            Bucket const *b = &_table[bucket(s.key)];
            while (true)
            {
                for (uint32_t k = 0; k < b->count; ++k)
                {
                    if (b->tuples[k].key == s.key)
                    {
                        ++result.matches;
                        result.checksum +=
                            uint64_t{b->tuples[k].payload} + s.payload;
                    }
                }
                if (b->next == 0)
                    break;
                b = &_pool[b->next - 1];
            }
        }
        return result;
    }

private:
    static constexpr size_t PAGE = 4096;
    static constexpr uint64_t LINE_TUPLES = LINE / sizeof(Tuple);
    static constexpr uint64_t POOL_DIV = 16; // overflow buckets per host

    struct alignas(LINE) Line
    {
        uint64_t word;
    };

    struct alignas(LINE) Bucket
    {
        uint32_t count;
        uint32_t next; // 1 + index of the overflow bucket, 0: none
        Tuple tuples[BUCKET_TUPLES];
    };

    // lock is used at PLACEMENT >= 1, flag and turn (a Peterson lock)
    // at PLACEMENT 0.
    struct Stripe
    {
        Line lock;
        Line flag[2];
        Line turn;
    };

    // Single-writer lines except the stripes: no atomic RMW in SW.
    struct Sync
    {
        Line arrived[2];  // per host: barriers arrived at
        Line overflow[2]; // per host: overflow buckets used
        Stripe stripes[STRIPES];
    };

    static_assert(sizeof(Bucket) == LINE);

    Sync *_sync;
    Bucket *_table;
    Bucket *_pool; // host t allocates from [t, t + 1) * _pool_size
    Tuple *_r_in;
    Tuple *_s_in;
    uint8_t _id;
    uint64_t _r_rows;
    uint64_t _s_rows;
    uint64_t _buckets;
    uint64_t _pool_size;
    uint32_t _shift;
    uint64_t _used = 0; // own overflow buckets
    uint64_t _epoch = 0;

    static constexpr size_t page_round(size_t bytes)
    {
        return (bytes + PAGE - 1) / PAGE * PAGE;
    }

    static constexpr uint64_t line_round(uint64_t rows)
    {
        return (rows + LINE_TUPLES - 1) / LINE_TUPLES * LINE_TUPLES;
    }

    uint32_t bucket(uint32_t key) const
    {
        return (key * 0x9E3779B1U) >> _shift;
    }

    // Appends t to its bucket's chain under the stripe lock. Each line of the
    // chain is invalidated before it is read and flushed after it is written.
    void insert(Tuple t)
    {
        uint32_t b = bucket(t.key);
        Stripe &stripe = _sync->stripes[b % STRIPES];
        lock(stripe);
        Bucket *line = &_table[b];
        while (true)
        {
            if constexpr (PLACEMENT < 2)
                invalidate(line, sizeof(Bucket));
            if (line->count < BUCKET_TUPLES)
            {
                line->tuples[line->count++] = t;
                flush_bucket(line);
                break;
            }
            if (line->next != 0)
            {
                line = &_pool[line->next - 1];
                continue;
            }
            uint64_t idx = alloc_overflow();
            Bucket &fresh = _pool[idx];
            fresh.count = 1;
            fresh.next = 0;
            fresh.tuples[0] = t;
            flush_bucket(&fresh);
            line->next = idx + 1;
            flush_bucket(line);
            break;
        }
        unlock(stripe);
    }

    uint64_t alloc_overflow()
    {
        BUG_ON(_used == _pool_size);
        return _id * _pool_size + _used++;
    }

    void flush_bucket(Bucket const *line)
    {
        if constexpr (PLACEMENT < 2)
            flush(line, sizeof(Bucket));
    }

    void peterson_lock(Stripe &s)
    {
        uint64_t other = 1 - _id;
        store_sync(s.flag[_id], 1);
        store_sync(s.turn, other);
        _mm_mfence();
        while (load_sync(s.flag[other]) == 1 && load_sync(s.turn) == other)
            _mm_pause();
    }

    void lock(Stripe &s)
    {
        if constexpr (PLACEMENT >= 1)
        {
            while (read_now(&s.lock.word) != 0 || !cas(&s.lock.word, 0, 1))
                _mm_pause();
        }
        else
        {
            peterson_lock(s);
        }
    }

    // The bucket flushes are complete (flush fences), so unlocking publishes
    // them.
    void unlock(Stripe &s)
    {
        if constexpr (PLACEMENT >= 1)
            write_now(&s.lock.word, 0);
        else
            store_sync(s.flag[_id], 0);
    }

    // Arrives and waits for the other host.
    void barrier()
    {
        ++_epoch;
        store_sync(_sync->arrived[_id], _epoch);
        while (load_sync(_sync->arrived[1 - _id]) < _epoch)
            _mm_pause();
    }

    static uint64_t load_sync(Line &line)
    {
        if constexpr (PLACEMENT >= 1)
            return read_now(&line.word);
        else
            return invalidate_load(&line.word);
    }

    static void store_sync(Line &line, uint64_t val)
    {
        if constexpr (PLACEMENT >= 1)
            write_now(&line.word, val);
        else
            store_flush(&line.word, val);
    }
};
