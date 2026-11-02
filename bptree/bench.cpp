#include <cstdio>
#include <string>
#include <vector>

#include "../YCSB/trace.hpp"
#include "bptree.hpp"

uint64_t value_of(uint64_t key) { return ~key; }

// Each host inserts every other load key.
void prefill(BpTree &tree, std::vector<Op> const &load, uint8_t id)
{
    for (size_t i = id; i < load.size(); i += 2)
        tree.insert(load[i].key, value_of(load[i].key));
}

void run(BpTree &tree, std::vector<Op> const &trace)
{
    uint64_t val;
    for (Op const &op : trace)
    {
        switch (op.type)
        {
        case Read:
            BUG_ON(!tree.lookup(op.key, &val) || val != value_of(op.key));
            break;
        case Update:
            BUG_ON(!tree.update(op.key, value_of(op.key)));
            break;
        case Insert:
            tree.insert(op.key, value_of(op.key));
            break;
        default:
            BUG_ON(true);
        }
    }
}

// Checks the keys this host inserted.
void verify(BpTree &tree, std::vector<Op> const &load, uint8_t id)
{
    for (size_t i = id; i < load.size(); i += 2)
    {
        uint64_t val;
        BUG_ON(!tree.lookup(load[i].key, &val));
        BUG_ON(val != value_of(load[i].key));
    }
}

int main(int argc, char **argv)
{
    BUG_ON(argc != 3);
    uint8_t id = parse_id(argv[1]);
    std::string workload = argv[2];

    std::vector<Op> load = read_trace("load.bin");
    std::vector<Op> trace = read_trace(workload + "_" + argv[1] + ".bin");

    pin_cpu(id);
    void *base = map_memory(id, BpTree::footprint());
    BpTree tree(base, id);
    sync_hosts();

    prefill(tree, load, id);
    sync_hosts();

    // Warm-up: read every key of the own trace once.
    uint64_t val;
    for (Op const &op : trace)
        tree.lookup(op.key, &val);
    sync_hosts();

    int64_t ns = time_ns([&] { run(tree, trace); });
    sync_hosts();

    verify(tree, load, id);
    std::printf("%ld\n", ns);
    unmap_memory();
}
