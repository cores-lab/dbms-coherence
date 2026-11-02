#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../common.hpp"
#include "../TPC-H/relation.hpp"

// 0: nothing in HW, 1: +ctrl, 2: +partitions, 3: +input.
#ifndef PLACEMENT
#define PLACEMENT 3
#endif

// Parallel radix join (Kim et al., VLDB 2009; Balkesen et al., ICDE 2013).
class RadixJoin
{
public:
    static constexpr uint32_t B1 = 4;
    static constexpr uint32_t B2 = 6;
    static constexpr uint32_t PARTS = 1U << B1;
    static constexpr uint32_t SUBS = 1U << B2;

    static uint32_t partition(uint32_t key)
    {
        return hash(key) % PARTS;
    }

    static constexpr size_t footprint(uint64_t r_rows, uint64_t s_rows)
    {
        size_t ctrl = page_round(sizeof(Ctrl));
        size_t r_in = page_round(r_rows * sizeof(Tuple));
        size_t s_in = page_round(s_rows * sizeof(Tuple));
        size_t r_part = page_round(capacity(r_rows) * sizeof(Tuple));
        size_t s_part = page_round(capacity(s_rows) * sizeof(Tuple));
        return ctrl + r_in + s_in + r_part + s_part;
    }

    RadixJoin(void *base, uint8_t id, uint64_t r_rows, uint64_t s_rows)
        : _id(id), _r_rows(r_rows), _s_rows(s_rows),
          _r_sub(2 * r_rows / PARTS + 4096), _s_sub(2 * s_rows / PARTS + 4096),
          _head(MAX_BUCKETS), _next(MAX_BUCKETS)
    {
        BUG_ON(id > 1);
        BUG_ON(reinterpret_cast<uintptr_t>(base) % PAGE != 0);
        auto *p = static_cast<uint8_t *>(base);
        _ctrl = reinterpret_cast<Ctrl *>(p);
        p += page_round(sizeof(Ctrl));
        _r_in = reinterpret_cast<Tuple *>(p);
        p += page_round(r_rows * sizeof(Tuple));
        _s_in = reinterpret_cast<Tuple *>(p);
        p += page_round(s_rows * sizeof(Tuple));
        _r_part = reinterpret_cast<Tuple *>(p);
        p += page_round(capacity(r_rows) * sizeof(Tuple));
        _s_part = reinterpret_cast<Tuple *>(p);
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

    // Joins this host's partitions; both hosts' results add up to the join.
    Result join()
    {
        Chunk r_in = own_half(_r_in, _r_rows);
        Chunk s_in = own_half(_s_in, _s_rows);
        if constexpr (!INPUT_HW)
        {
            invalidate(r_in.data, r_in.rows * sizeof(Tuple));
            invalidate(s_in.data, s_in.rows * sizeof(Tuple));
        }

        // Pass 1: publish the histograms of the own halves.
        Histogram mine{};
        for (uint64_t i = 0; i < r_in.rows; ++i)
            ++mine.r[partition(r_in.data[i].key)];
        for (uint64_t i = 0; i < s_in.rows; ++i)
            ++mine.s[partition(s_in.data[i].key)];
        _ctrl->hist[_id] = mine;
        if constexpr (!CTRL_HW)
            flush(&_ctrl->hist[_id], sizeof(Histogram));
        barrier<CTRL_HW>(_ctrl->arrived, _id, ++_epoch);

        uint8_t other = 1 - _id;
        if constexpr (!CTRL_HW)
            invalidate(&_ctrl->hist[other], sizeof(Histogram));
        Histogram hist[2];
        hist[_id] = mine;
        hist[other] = _ctrl->hist[other];

        // Chunk starts: per partition, host 0's then host 1's, line-aligned.
        uint64_t r_start[2][PARTS];
        uint64_t s_start[2][PARTS];
        uint64_t r_end = 0;
        uint64_t s_end = 0;
        for (uint32_t p = 0; p < PARTS; ++p)
        {
            for (uint8_t t = 0; t < 2; ++t)
            {
                r_start[t][p] = line_round(r_end);
                r_end = r_start[t][p] + hist[t].r[p];
                s_start[t][p] = line_round(s_end);
                s_end = s_start[t][p] + hist[t].s[p];
            }
        }

        // Pass 1: scatter the own halves into the own chunks, publish them.
        scatter(r_in, r_start[_id], _r_part);
        scatter(s_in, s_start[_id], _s_part);
        if constexpr (!PART_HW)
        {
            for (uint32_t p = 0; p < PARTS; ++p)
            {
                flush(_r_part + r_start[_id][p], mine.r[p] * sizeof(Tuple));
                flush(_s_part + s_start[_id][p], mine.s[p] * sizeof(Tuple));
            }
        }
        barrier<CTRL_HW>(_ctrl->arrived, _id, ++_epoch);

        // Pass 2: join the own partitions.
        Result result;
        for (uint32_t p = _id * PARTS / 2; p < (_id + 1) * PARTS / 2; ++p)
        {
            Chunk r[2];
            Chunk s[2];
            for (uint8_t t = 0; t < 2; ++t)
            {
                r[t] = {_r_part + r_start[t][p], hist[t].r[p]};
                s[t] = {_s_part + s_start[t][p], hist[t].s[p]};
            }
            if constexpr (!PART_HW)
            {
                invalidate(r[other].data, r[other].rows * sizeof(Tuple));
                invalidate(s[other].data, s[other].rows * sizeof(Tuple));
            }
            sub_partition(r, _r_sub, _r_sub_start);
            sub_partition(s, _s_sub, _s_sub_start);
            for (uint32_t sub = 0; sub < SUBS; ++sub)
            {
                Chunk r_sub = {_r_sub.data() + _r_sub_start[sub],
                               _r_sub_start[sub + 1] - _r_sub_start[sub]};
                Chunk s_sub = {_s_sub.data() + _s_sub_start[sub],
                               _s_sub_start[sub + 1] - _s_sub_start[sub]};
                join_sub(r_sub, s_sub, result);
            }
        }
        return result;
    }

private:
    static constexpr bool CTRL_HW = PLACEMENT >= 1;
    static constexpr bool PART_HW = PLACEMENT >= 2;
    static constexpr bool INPUT_HW = PLACEMENT >= 3;
    static constexpr uint32_t MAX_BUCKETS = 1U << 16;
    static constexpr uint32_t NONE = ~0U;

    struct alignas(LINE) Histogram
    {
        uint64_t r[PARTS];
        uint64_t s[PARTS];
    };

    // Each host writes only its own lines: no lock and no atomic RMW.
    struct Ctrl
    {
        Line arrived[2]; // per host: barriers arrived at
        Histogram hist[2];
    };

    struct Chunk
    {
        Tuple *data;
        uint64_t rows;
    };

    Ctrl *_ctrl;
    Tuple *_r_in;
    Tuple *_s_in;
    Tuple *_r_part;
    Tuple *_s_part;
    uint8_t _id;
    uint64_t _r_rows;
    uint64_t _s_rows;
    uint64_t _epoch = 0;

    // Private memory of pass 2, allocated before the run.
    std::vector<Tuple> _r_sub;
    std::vector<Tuple> _s_sub;
    uint64_t _r_sub_start[SUBS + 1];
    uint64_t _s_sub_start[SUBS + 1];
    std::vector<uint32_t> _head;
    std::vector<uint32_t> _next;

    // Partition buffer: the rows plus up to a line of padding per chunk.
    static constexpr uint64_t capacity(uint64_t rows)
    {
        return rows + 2 * PARTS * (LINE_TUPLES - 1);
    }

    Chunk own_half(Tuple *in, uint64_t rows) const
    {
        auto [begin, end] = half(rows, _id);
        return {in + begin, end - begin};
    }

    static void scatter(Chunk in, uint64_t const *start, Tuple *out)
    {
        uint64_t pos[PARTS];
        std::copy(start, start + PARTS, pos);
        for (uint64_t i = 0; i < in.rows; ++i)
            out[pos[partition(in.data[i].key)]++] = in.data[i];
    }

    // Splits a partition's two chunks on the next B2 hash bits.
    static void sub_partition(Chunk const (&in)[2], std::vector<Tuple> &out,
                              uint64_t (&start)[SUBS + 1])
    {
        BUG_ON(in[0].rows + in[1].rows > out.size());
        uint64_t count[SUBS] = {};
        for (Chunk c : in)
        {
            for (uint64_t i = 0; i < c.rows; ++i)
                ++count[(hash(c.data[i].key) >> B1) & (SUBS - 1)];
        }
        start[0] = 0;
        for (uint32_t sub = 0; sub < SUBS; ++sub)
            start[sub + 1] = start[sub] + count[sub];

        uint64_t pos[SUBS];
        std::copy(start, start + SUBS, pos);
        for (Chunk c : in)
        {
            for (uint64_t i = 0; i < c.rows; ++i)
            {
                uint32_t sub = (hash(c.data[i].key) >> B1) & (SUBS - 1);
                out[pos[sub]++] = c.data[i];
            }
        }
    }

    // Builds a bucket-chaining hash table on r and probes it with s.
    void join_sub(Chunk r, Chunk s, Result &result)
    {
        if (r.rows == 0 || s.rows == 0)
            return;
        BUG_ON(r.rows > MAX_BUCKETS);
        uint32_t buckets = std::bit_ceil(r.rows);
        auto bucket = [buckets](uint32_t key)
        { return (hash(key) >> (B1 + B2)) & (buckets - 1); };

        std::fill_n(_head.begin(), buckets, NONE);
        for (uint32_t i = 0; i < r.rows; ++i)
        {
            uint32_t b = bucket(r.data[i].key);
            _next[i] = _head[b];
            _head[b] = i;
        }
        for (uint64_t i = 0; i < s.rows; ++i)
        {
            Tuple const &t = s.data[i];
            for (uint32_t j = _head[bucket(t.key)]; j != NONE; j = _next[j])
            {
                if (r.data[j].key == t.key)
                {
                    ++result.matches;
                    result.checksum += uint64_t{r.data[j].payload} + t.payload;
                }
            }
        }
    }
};
