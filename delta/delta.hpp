#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <immintrin.h>
#include <utility>
#include <vector>

#include "../common.hpp"

// 0: nothing in HW, 1: ctrl, 2: ctrl + partitions,
// 3: ctrl + partitions + dictionaries, 4: everything.
#ifndef PLACEMENT
#define PLACEMENT 4
#endif

class DeltaMerge
{
public:
    static constexpr uint32_t MAIN_ROWS = 1U << 24;
    static constexpr uint32_t DOMAIN = 1U << 20;
    static constexpr uint32_t PART_ROWS = 1U << 20;
    static constexpr uint32_t MERGES = 16;
    static constexpr uint32_t FINAL_ROWS = MAIN_ROWS + MERGES * PART_ROWS;

    struct Query
    {
        uint64_t generation;
        uint64_t count;
    };

    static constexpr size_t footprint()
    {
        return page_round(sizeof(Ctrl)) + 2 * PART_BYTES + 2 * DICT_BYTES +
               2 * IDS_BYTES;
    }

    DeltaMerge(void *base, uint8_t id)
        : _id(id), _delta(PART_ROWS), _present(DOMAIN / 64),
          _value_to_new(DOMAIN), _old_to_new(DOMAIN)
    {
        BUG_ON(id > 1);
        BUG_ON(reinterpret_cast<uintptr_t>(base) % PAGE != 0);
        auto *p = static_cast<uint8_t *>(base);
        _ctrl = reinterpret_cast<Ctrl *>(p);
        p += page_round(sizeof(Ctrl));
        for (auto &part : _part)
        {
            part = reinterpret_cast<uint32_t *>(p);
            p += PART_BYTES;
        }
        for (auto &dict : _dict)
        {
            dict = reinterpret_cast<uint32_t *>(p);
            p += DICT_BYTES;
        }
        for (auto &ids : _ids)
        {
            ids = reinterpret_cast<uint32_t *>(p);
            p += IDS_BYTES;
        }
    }

    // The values of the query of generation g: [lo, hi).
    static std::pair<uint32_t, uint32_t> query_range(uint64_t g)
    {
        uint32_t lo = (value_hash(g) >> 40) % DOMAIN;
        return {lo, std::min(DOMAIN, lo + DOMAIN / 4)};
    }

    static uint64_t value_hash(uint64_t v)
    {
        return (v + 1) * 0x9E3779B97F4A7C15ULL;
    }

    // ---- host 0 ----

    // Fills partition m % 2 with values and seals it.
    void append(uint32_t m, std::vector<uint32_t> const &values)
    {
        BUG_ON(_id != 0 || values.size() != PART_ROWS);
        uint32_t part = m % 2;
        wait_for(_ctrl->state[part], FREE);
        std::copy(values.begin(), values.end(), _part[part]);
        if constexpr (PLACEMENT < 2)
            flush(_part[part], PART_BYTES);
        store_ctrl(_ctrl->state[part], SEALED);
    }

    // Counts the rows of the published main with values in query_range(g),
    // where g is the main's generation. Retries if host 1 rewrote the buffer
    // meanwhile; an older generation is still a consistent main.
    Query query()
    {
        while (true)
        {
            uint32_t b = load_ctrl(_ctrl->published) & 1;
            Meta &meta = _ctrl->main[b];
            uint64_t ver = load_ctrl(meta.version);
            if (ver & 1)
            {
                _mm_pause();
                continue;
            }
            // Clamped in case the metadata is torn; the version check
            // catches it.
            uint32_t rows = std::min<uint64_t>(load_ctrl(meta.rows),
                                               FINAL_ROWS);
            uint32_t n = std::min<uint64_t>(load_ctrl(meta.dict_size), DOMAIN);
            uint64_t g = load_ctrl(meta.generation);
            uint32_t const *dict = _dict[b];
            uint32_t const *ids = _ids[b];
            if (_last_seen[b] != ver)
            {
                if constexpr (PLACEMENT < 3)
                    invalidate(dict, n * sizeof(uint32_t));
                if constexpr (PLACEMENT < 4)
                    invalidate(ids, rows * sizeof(uint32_t));
            }

            // The dictionary is sorted: the value range is an id range.
            auto [lo, hi] = query_range(g);
            uint32_t id_lo = std::lower_bound(dict, dict + n, lo) - dict;
            uint32_t id_hi = std::lower_bound(dict, dict + n, hi) - dict;
            uint64_t count = 0;
            for (uint32_t row = 0; row < rows; ++row)
                count += ids[row] - id_lo < id_hi - id_lo;

            std::atomic_thread_fence(std::memory_order_acquire);
            if (load_ctrl(meta.version) == ver)
            {
                _last_seen[b] = ver;
                return {g, count};
            }
        }
    }

    // ---- host 1 ----

    // Builds the initial main from values in buffer 0 and publishes it.
    void prefill(std::vector<uint32_t> const &values)
    {
        BUG_ON(_id != 1 || values.size() != MAIN_ROWS);
        std::vector<uint32_t> dict(values);
        std::sort(dict.begin(), dict.end());
        dict.erase(std::unique(dict.begin(), dict.end()), dict.end());
        for (uint32_t k = 0; k < dict.size(); ++k)
        {
            _dict[0][k] = dict[k];
            _value_to_new[dict[k]] = k;
        }
        for (uint32_t row = 0; row < MAIN_ROWS; ++row)
            _ids[0][row] = _value_to_new[values[row]];

        _rows = MAIN_ROWS;
        _dict_size = dict.size();
        // Every placement starts with the main in memory, not in a cache.
        flush(_dict[0], _dict_size * sizeof(uint32_t));
        flush(_ids[0], _rows * sizeof(uint32_t));

        Meta &meta = _ctrl->main[0];
        store_ctrl(meta.rows, _rows);
        store_ctrl(meta.dict_size, _dict_size);
        store_ctrl(meta.generation, 0);
        store_ctrl(_ctrl->published, 0);
    }

    // Merges sealed partition m % 2 into the other main buffer, publishes it
    // and frees the partition.
    void merge(uint32_t m)
    {
        BUG_ON(_id != 1);
        uint32_t part = m % 2;
        wait_for(_ctrl->state[part], SEALED);
        uint32_t const *src = _part[part];
        if constexpr (PLACEMENT < 2)
            invalidate(src, PART_BYTES);
        std::fill(_present.begin(), _present.end(), 0);
        for (uint32_t k = 0; k < PART_ROWS; ++k)
        {
            uint32_t v = src[k];
            _delta[k] = v;
            _present[v / 64] |= 1ULL << (v % 64);
        }

        uint32_t next = 1 - _buffer;
        Meta &meta = _ctrl->main[next];
        store_ctrl(meta.version, ++_version[next]); // odd: readers retry

        std::atomic_signal_fence(std::memory_order_seq_cst);

        // Step 1: merge the main dictionary with the distinct delta values
        // (both ascending), recording the new id of every old and delta
        // value. DOMAIN marks an exhausted input.
        uint32_t const *old_dict = _dict[_buffer];
        uint32_t *new_dict = _dict[next];
        uint32_t i = 0;
        uint32_t n = 0;
        uint32_t old_value = old_dict[0];
        uint32_t delta_value = next_delta_value(0);
        while (old_value < DOMAIN || delta_value < DOMAIN)
        {
            uint32_t v = std::min(old_value, delta_value);
            new_dict[n] = v;
            if (delta_value == v)
            {
                _value_to_new[v] = n;
                delta_value = next_delta_value(v + 1);
            }
            if (old_value == v)
            {
                _old_to_new[i++] = n;
                old_value = i < _dict_size ? old_dict[i] : DOMAIN;
            }
            ++n;
        }

        // Step 2: rewrite the main's ids, then append the delta rows.
        uint32_t const *old_ids = _ids[_buffer];
        uint32_t *new_ids = _ids[next];
        for (uint32_t row = 0; row < _rows; ++row)
            new_ids[row] = _old_to_new[old_ids[row]];
        for (uint32_t k = 0; k < PART_ROWS; ++k)
            new_ids[_rows + k] = _value_to_new[_delta[k]];

        _buffer = next;
        _rows += PART_ROWS;
        _dict_size = n;
        ++_generation;
        if constexpr (PLACEMENT < 3)
            flush(new_dict, _dict_size * sizeof(uint32_t));
        if constexpr (PLACEMENT < 4)
            flush(new_ids, _rows * sizeof(uint32_t));
        store_ctrl(meta.rows, _rows);
        store_ctrl(meta.dict_size, _dict_size);
        store_ctrl(meta.generation, _generation);
        store_ctrl(meta.version, ++_version[next]); // even again
        store_ctrl(_ctrl->published, next);
        store_ctrl(_ctrl->state[part], FREE);
    }

    // After the run: the published main is the one host 1 built, its
    // dictionary is strictly ascending, every id is in range, and the decoded
    // rows have the given value sum and hash sum.
    void verify(uint64_t sum, uint64_t hash)
    {
        BUG_ON(_id != 1);
        Meta &meta = _ctrl->main[_buffer];
        BUG_ON(load_ctrl(_ctrl->published) != _buffer);
        BUG_ON(load_ctrl(meta.rows) != _rows || _rows != FINAL_ROWS);
        BUG_ON(load_ctrl(meta.dict_size) != _dict_size);
        BUG_ON(load_ctrl(meta.generation) != MERGES);

        uint32_t const *dict = _dict[_buffer];
        for (uint32_t k = 1; k < _dict_size; ++k)
            BUG_ON(dict[k] <= dict[k - 1]);
        BUG_ON(dict[_dict_size - 1] >= DOMAIN);

        uint64_t decoded_sum = 0;
        uint64_t decoded_hash = 0;
        for (uint32_t row = 0; row < _rows; ++row)
        {
            uint32_t id = _ids[_buffer][row];
            BUG_ON(id >= _dict_size);
            decoded_sum += dict[id];
            decoded_hash += value_hash(dict[id]);
        }
        BUG_ON(decoded_sum != sum || decoded_hash != hash);
    }

private:
    static constexpr size_t PAGE = 4096;
    static constexpr size_t PART_BYTES = PART_ROWS * sizeof(uint32_t);
    static constexpr size_t DICT_BYTES = DOMAIN * sizeof(uint32_t);
    static constexpr size_t IDS_BYTES = FINAL_ROWS * sizeof(uint32_t);

    enum : uint64_t
    {
        FREE = 0,
        SEALED = 1
    };

    struct alignas(LINE) Line
    {
        uint64_t word;
    };

    // Per main buffer.
    struct Meta
    {
        Line version; // odd while host 1 rewrites the buffer
        Line rows;
        Line dict_size;
        Line generation; // merges behind this main
    };

    // Single-writer handoff flags: a state is set by one host and reset by
    // the other only after it has seen it, so no lock and no atomic RMW.
    struct Ctrl
    {
        Line state[2];  // per partition: FREE or SEALED
        Line published; // index of the published main buffer
        Meta main[2];
    };

    static_assert(PART_BYTES % PAGE == 0 && DICT_BYTES % PAGE == 0);
    static_assert(IDS_BYTES % PAGE == 0);

    Ctrl *_ctrl;
    uint32_t *_part[2];
    uint32_t *_dict[2];
    uint32_t *_ids[2];
    uint8_t _id;

    // Host 0: the version of each buffer it last read completely.
    uint64_t _last_seen[2] = {~0ULL, ~0ULL};

    // Host 1: its copy of the published main, and the merge's scratch.
    uint32_t _buffer = 0;
    uint32_t _rows = 0;
    uint32_t _dict_size = 0;
    uint32_t _generation = 0;
    uint64_t _version[2] = {0, 0};
    std::vector<uint32_t> _delta;        // the sealed partition
    std::vector<uint64_t> _present;      // bitmap of its distinct values
    std::vector<uint32_t> _value_to_new; // their ids in the new dictionary
    std::vector<uint32_t> _old_to_new;   // the new id of every old id

    static constexpr size_t page_round(size_t bytes)
    {
        return (bytes + PAGE - 1) / PAGE * PAGE;
    }

    static uint64_t load_ctrl(Line &line)
    {
        if constexpr (PLACEMENT >= 1)
            return read_now(&line.word);
        else
            return invalidate_load(&line.word);
    }

    static void store_ctrl(Line &line, uint64_t val)
    {
        if constexpr (PLACEMENT >= 1)
            write_now(&line.word, val);
        else
            store_flush(&line.word, val);
    }

    static void wait_for(Line &line, uint64_t val)
    {
        while (load_ctrl(line) != val)
            _mm_pause();
    }

    // Smallest delta value >= from, or DOMAIN if there is none.
    uint32_t next_delta_value(uint32_t from) const
    {
        if (from >= DOMAIN)
            return DOMAIN;
        size_t w = from / 64;
        uint64_t bits = _present[w] & (~0ULL << (from % 64));
        while (bits == 0)
        {
            if (++w == _present.size())
                return DOMAIN;
            bits = _present[w];
        }
        return w * 64 + __builtin_ctzll(bits);
    }
};
