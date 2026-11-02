#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <immintrin.h>
#include <vector>

#include "../common.hpp"

// 0: nothing in HW, 1: +sync, 2: +leaves, 3: +inner.
#ifndef PLACEMENT
#define PLACEMENT 3
#endif

// B+-tree with optimistic lock coupling (Leis et al., DaMoN 2016).
class BpTree
{
public:
    static constexpr size_t footprint()
    {
        size_t root = sizeof(Line);
        size_t sync = (MAX_LEAF + MAX_INNER) * sizeof(Sync);
        size_t inner = MAX_INNER * sizeof(Inner);
        size_t leaf = MAX_LEAF * sizeof(Leaf);
        return root + sync + inner + leaf;
    }

    // Each host allocates nodes from its own half; leaf 0 is the first root.
    BpTree(void *base, uint8_t id)
        : _last_seen((MAX_LEAF + MAX_INNER), ~0ULL), _id(id),
          _leaf_next(id == 0 ? 1 : MAX_LEAF / 2),
          _leaf_end((id + 1) * MAX_LEAF / 2),
          _inner_next(id * MAX_INNER / 2),
          _inner_end((id + 1) * MAX_INNER / 2)
    {
        BUG_ON(id > 1);
        BUG_ON(reinterpret_cast<uintptr_t>(base) % sizeof(Line) != 0);
        auto *p = static_cast<uint8_t *>(base);
        _root = reinterpret_cast<Line *>(p);
        p += sizeof(Line);
        _sync = reinterpret_cast<Sync *>(p);
        p += (MAX_LEAF + MAX_INNER) * sizeof(Sync);
        _inner = reinterpret_cast<Inner *>(p);
        p += MAX_INNER * sizeof(Inner);
        _leaf = reinterpret_cast<Leaf *>(p);
    }

    // Optimistic read: retries if the leaf changed meanwhile.
    bool lookup(uint64_t key, uint64_t *val)
    {
        while (true)
        {
            uint32_t ref;
            uint64_t ver;
            if (find_leaf(key, ref, ver))
            {
                Leaf const &l = leaf(ref);
                uint8_t n = l.count;
                uint32_t pos = lower_bound(l.keys, n, key);
                bool found = (pos < n && l.keys[pos] == key);
                uint64_t found_val = found ? l.values[pos] : 0;
                if (validate(ref, ver))
                {
                    if (found)
                        *val = found_val;
                    return found;
                }
            }
            _mm_pause();
        }
    }

    // Updates key in place under the leaf's lock; false if absent.
    bool update(uint64_t key, uint64_t val)
    {
        while (true)
        {
            uint32_t ref;
            uint64_t ver;
            if (find_leaf(key, ref, ver) && lock(ref, ver))
            {
                Leaf &l = leaf(ref);
                uint8_t n = l.count;
                uint32_t pos = lower_bound(l.keys, n, key);
                bool found = (pos < n && l.keys[pos] == key);
                if (found)
                {
                    l.values[pos] = val;
                    flush_node(ref, &l.values[pos], sizeof(uint64_t));
                }
                unlock(ref, ver);
                return found;
            }
            _mm_pause();
        }
    }

    void insert(uint64_t key, uint64_t val)
    {
        while (!try_insert(key, val))
            _mm_pause();
    }

private:
    static constexpr uint8_t MAX_KEYS = 15;
    static constexpr uint32_t MAX_INNER = 1U << 17;
    static constexpr uint32_t MAX_LEAF = 1U << 20;
    static constexpr uint32_t INNER = 1U << 31; // marks inner node refs
    static constexpr uint32_t NONE = ~0U;
    static constexpr bool SYNC_HW = PLACEMENT >= 1;
    static constexpr bool LEAF_HW = PLACEMENT >= 2;
    static constexpr bool INNER_HW = PLACEMENT >= 3;

    // Version lock of a node; flag and turn form a Peterson lock in SW.
    struct Sync
    {
        Line ver;
        Line flag[2];
        Line turn;
    };

    struct alignas(LINE) Inner
    {
        uint8_t count;
        uint64_t keys[MAX_KEYS];
        uint32_t children[MAX_KEYS + 1];
    };

    struct alignas(LINE) Leaf
    {
        uint8_t count;
        uint64_t keys[MAX_KEYS];
        uint64_t values[MAX_KEYS];
    };

    static_assert(sizeof(Line) == LINE);
    static_assert(sizeof(Inner) % sizeof(Line) == 0);
    static_assert(sizeof(Leaf) % sizeof(Line) == 0);

    Line *_root;
    Sync *_sync;
    Inner *_inner;
    Leaf *_leaf;
    std::vector<uint64_t> _last_seen; // node versions cached by this host
    uint8_t _id;
    bool _pending_flush = false;
    uint32_t _leaf_next;
    uint32_t _leaf_end;
    uint32_t _inner_next;
    uint32_t _inner_end;

    // ---- node access ----

    static bool is_inner(uint32_t ref) { return ref & INNER; }
    static uint32_t idx(uint32_t ref) { return ref & ~INNER; }

    static uint32_t sync_idx(uint32_t ref)
    {
        return is_inner(ref) ? MAX_LEAF + idx(ref) : ref;
    }

    static bool in_hw(uint32_t ref)
    {
        return is_inner(ref) ? INNER_HW : LEAF_HW;
    }

    static bool valid(uint32_t ref)
    {
        return is_inner(ref) ? idx(ref) < MAX_INNER : ref < MAX_LEAF;
    }

    Sync &sync(uint32_t ref) { return _sync[sync_idx(ref)]; }
    Inner &inner(uint32_t ref) { return _inner[idx(ref)]; }
    Leaf &leaf(uint32_t ref) { return _leaf[ref]; }

    void const *node(uint32_t ref)
    {
        if (is_inner(ref))
            return &inner(ref);
        return &leaf(ref);
    }

    static size_t node_bytes(uint32_t ref)
    {
        return is_inner(ref) ? sizeof(Inner) : sizeof(Leaf);
    }

    uint32_t count(uint32_t ref)
    {
        return is_inner(ref) ? inner(ref).count : leaf(ref).count;
    }

    static uint32_t lower_bound(uint64_t const *keys, uint32_t n,
                                uint64_t key)
    {
        uint32_t pos = 0;
        while (pos < n && keys[pos] < key)
            ++pos;
        return pos;
    }

    // ---- sync access (HW or SW) ----

    // Waits for an unlocked version; refreshes a SW node whose version changed.
    uint64_t begin_read(uint32_t ref)
    {
        uint64_t ver;
        while ((ver = load_line<SYNC_HW>(sync(ref).ver)) & 1)
            _mm_pause();

        if (!in_hw(ref) && _last_seen[sync_idx(ref)] != ver)
            invalidate(node(ref), node_bytes(ref));

        return ver;
    }

    // True if the node is unchanged since begin_read.
    bool validate(uint32_t ref, uint64_t ver)
    {
        std::atomic_thread_fence(std::memory_order_acquire);
        if (load_line<SYNC_HW>(sync(ref).ver) != ver)
            return false;
        if (!in_hw(ref))
            _last_seen[sync_idx(ref)] = ver;
        return true;
    }

    // HW: CAS on the version; SW: Peterson lock, then the version check.
    bool lock(uint32_t ref, uint64_t ver)
    {
        Sync &s = sync(ref);
        if constexpr (SYNC_HW)
            return cas(&s.ver.word, ver, ver + 1);
        peterson_lock(s.flag, s.turn, _id);
        if (load_line<SYNC_HW>(s.ver) != ver)
        {
            peterson_unlock(s.flag, _id);
            return false;
        }
        store_line<SYNC_HW>(s.ver, ver + 1);
        return true;
    }

    // Publishes the node's flushes with a new even version.
    void unlock(uint32_t ref, uint64_t ver)
    {
        complete_flushes();
        Sync &s = sync(ref);
        store_line<SYNC_HW>(s.ver, ver + 2);
        if constexpr (!SYNC_HW)
            peterson_unlock(s.flag, _id);
        if (!in_hw(ref))
            _last_seen[sync_idx(ref)] = ver + 2;
    }

    // SW nodes only; fenced by the next unlock.
    void flush_node(uint32_t ref, void const *p, size_t bytes)
    {
        if (in_hw(ref))
            return;
        clflushopt_range(p, bytes);
        _pending_flush = true;
    }

    void complete_flushes()
    {
        if (_pending_flush)
            _mm_sfence();
        _pending_flush = false;
    }

    // ---- traversal ----

    bool read_root(uint32_t &ref, uint64_t &ver)
    {
        ref = static_cast<uint32_t>(load_line<SYNC_HW>(*_root));
        if (!valid(ref))
            return false;
        ver = begin_read(ref);
        return load_line<SYNC_HW>(*_root) == ref;
    }

    // Lock coupling: reads the child's version before validating the parent.
    bool read_child(uint32_t ref, uint64_t ver, uint64_t key, uint32_t &child,
                    uint64_t &child_ver)
    {
        Inner const &n = inner(ref);
        child = n.children[lower_bound(n.keys, n.count, key)];
        if (!valid(child))
            return false;
        child_ver = begin_read(child);
        return validate(ref, ver);
    }

    bool find_leaf(uint64_t key, uint32_t &ref, uint64_t &ver)
    {
        if (!read_root(ref, ver))
            return false;
        while (is_inner(ref))
        {
            uint32_t child;
            uint64_t child_ver;
            if (!read_child(ref, ver, key, child, child_ver))
                return false;
            ref = child;
            ver = child_ver;
        }
        return true;
    }

    // ---- insert ----

    // Splits full nodes on the way down; false means retry.
    bool try_insert(uint64_t key, uint64_t val)
    {
        uint32_t ref;
        uint64_t ver;
        uint32_t parent = NONE;
        uint64_t parent_ver = 0;
        uint32_t child;
        uint64_t child_ver;

        if (!read_root(ref, ver))
            return false;

        while (true)
        {
            if (count(ref) == MAX_KEYS)
            {
                split(parent, parent_ver, ref, ver);
                return false;
            }
            if (!is_inner(ref))
                break;
            if (!read_child(ref, ver, key, child, child_ver))
                return false;
            parent = ref;
            parent_ver = ver;
            ref = child;
            ver = child_ver;
        }

        if (!lock(ref, ver))
            return false;

        Leaf &l = leaf(ref);
        uint32_t n = l.count;
        uint32_t pos = lower_bound(l.keys, n, key);
        if (pos < n && l.keys[pos] == key)
        {
            unlock(ref, ver);
            return true;
        }

        std::copy_backward(l.keys + pos, l.keys + n, l.keys + n + 1);
        std::copy_backward(l.values + pos, l.values + n, l.values + n + 1);

        l.keys[pos] = key;
        l.values[pos] = val;
        l.count = n + 1;

        flush_node(ref, &l, offsetof(Leaf, keys) + (n + 1) * sizeof(uint64_t));
        flush_node(ref, &l.values[pos], (n + 1 - pos) * sizeof(uint64_t));

        unlock(ref, ver);

        return true;
    }

    // Moves the upper half of a full node to a new right node.
    void split(uint32_t parent, uint64_t parent_ver, uint32_t ref, uint64_t ver)
    {
        if (parent != NONE && !lock(parent, parent_ver))
            return;

        if (!lock(ref, ver))
        {
            if (parent != NONE)
                unlock(parent, parent_ver);
            return;
        }

        uint32_t right;
        uint64_t separator;
        if (is_inner(ref))
        {
            right = alloc_inner();
            separator = split_inner(inner(ref), inner(right));
            flush_node(right, &inner(right), sizeof(Inner));
            flush_node(ref, &inner(ref).count, sizeof(uint64_t));
        }
        else
        {
            right = alloc_leaf();
            separator = split_leaf(leaf(ref), leaf(right));
            flush_node(right, &leaf(right), sizeof(Leaf));
            flush_node(ref, &leaf(ref).count, sizeof(uint64_t));
        }

        if (parent == NONE)
        {
            uint32_t root = alloc_inner();
            Inner &n = inner(root);
            n.count = 1;
            n.keys[0] = separator;
            n.children[0] = ref;
            n.children[1] = right;
            flush_node(root, &n, sizeof(Inner));
            complete_flushes();
            store_line<SYNC_HW>(*_root, root);
        }
        else
        {
            insert_child(parent, separator, right);
            unlock(parent, parent_ver);
        }

        unlock(ref, ver);
    }

    uint64_t split_leaf(Leaf &l, Leaf &r)
    {
        constexpr uint32_t keep = MAX_KEYS / 2;
        r.count = MAX_KEYS - keep;
        std::copy(l.keys + keep, l.keys + MAX_KEYS, r.keys);
        std::copy(l.values + keep, l.values + MAX_KEYS, r.values);
        l.count = keep;
        return l.keys[keep - 1];
    }

    uint64_t split_inner(Inner &l, Inner &r)
    {
        constexpr uint32_t keep = MAX_KEYS / 2;
        r.count = MAX_KEYS - keep - 1;
        std::copy(l.keys + keep + 1, l.keys + MAX_KEYS, r.keys);
        std::copy(l.children + keep + 1, l.children + MAX_KEYS + 1, r.children);
        l.count = keep;
        return l.keys[keep];
    }

    void insert_child(uint32_t ref, uint64_t separator, uint32_t right)
    {
        Inner &n = inner(ref);
        uint32_t c = n.count;
        uint32_t pos = lower_bound(n.keys, c, separator);
        std::copy_backward(n.keys + pos, n.keys + c, n.keys + c + 1);
        std::copy_backward(n.children + pos + 1, n.children + c + 1,
                           n.children + c + 2);
        n.keys[pos] = separator;
        n.children[pos + 1] = right;
        n.count = c + 1;
        flush_node(ref, &n, offsetof(Inner, keys) + (c + 1) * sizeof(uint64_t));
        flush_node(ref, &n.children[pos + 1], (c + 1 - pos) * sizeof(uint32_t));
    }

    uint32_t alloc_inner()
    {
        BUG_ON(_inner_next == _inner_end);
        return INNER | _inner_next++;
    }

    uint32_t alloc_leaf()
    {
        BUG_ON(_leaf_next == _leaf_end);
        return _leaf_next++;
    }
};
