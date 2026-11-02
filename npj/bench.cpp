#include <cstdio>
#include <string>
#include <vector>

#include "../TPC-H/relation.hpp"
#include "npj.hpp"

int main(int argc, char **argv)
{
    BUG_ON(argc != 3);
    uint8_t id = parse_id(argv[1]);
    std::string query = argv[2];
    BUG_ON(query != "q3" && query != "q14");

    pin_cpu(id);
    std::vector<Tuple> r = read_relation(query + "_build");
    std::vector<Tuple> s = read_relation(query + "_probe");
    // This host's share: its half of S.
    auto [begin, end] = half(s.size(), id);
    Result want =
        expected(r, s, [&](uint64_t i) { return i >= begin && i < end; });

    void *base = map_memory(id, HashJoin::footprint(r.size(), s.size()));
    HashJoin npj(base, id, r.size(), s.size());
    sync_hosts();

    if (id == 0)
        npj.load(r, s);
    sync_hosts();

    Result got;
    int64_t ns = time_ns([&] { got = npj.join(); });
    sync_hosts();

    BUG_ON(got != want);
    std::printf("%ld\n", ns);
    unmap_memory();
}
