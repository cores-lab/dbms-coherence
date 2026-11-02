#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "../YCSB/trace.hpp"
#include "bptree.hpp"

uint64_t value_of(uint64_t key) { return ~key; }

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
            tree.lookup(op.key, &val);
            break;
        case Update:
            tree.update(op.key, value_of(op.key));
            break;
        case Insert:
            tree.insert(op.key, value_of(op.key));
            break;
        default:
            BUG_ON(true);
        }
    }
}

void verify(BpTree &tree, std::vector<Op> const &load)
{
    for (Op const &op : load)
    {
        uint64_t val;
        BUG_ON(!tree.lookup(op.key, &val));
        BUG_ON(val != value_of(op.key));
    }
}

int main(int argc, char **argv)
{
    BUG_ON(argc != 3);
    BUG_ON((argv[1][0] != '0' && argv[1][0] != '1') || argv[1][1] != '\0');
    uint8_t id = argv[1][0] - '0';
    std::string workload = argv[2];

    std::vector<Op> load = read_trace("load.bin");
    std::vector<Op> trace = read_trace(workload + "_" + argv[1] + ".bin");

    pin_cpu(id);
    void *base = map_memory(id, BpTree::footprint());
    BpTree tree(base, id);
    barrier();

    prefill(tree, load, id);
    barrier();

    uint64_t val;
    for (Op const &op : trace)
        tree.lookup(op.key, &val);
    barrier();

    auto start = std::chrono::steady_clock::now();
    run(tree, trace);
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - start);
    barrier();

    verify(tree, load);
    std::printf("%ld\n", ns.count());
    unmap_memory();
}
