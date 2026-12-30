#include "../src/queue_index.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <memory>
#include <random>
#include <vector>
using namespace v3mac::queue_index;
using B = unsigned char;
struct Row {
    B data[72];
};
struct Country {
    B raw[0xc80]{};
    std::vector<Row> govt, priv;
    void bind() {
        store_pod(raw + 0xb50, govt.data());
        store_pod<int>(raw + 0xb5c, govt.size());
        store_pod(raw + 0xbb8, priv.data());
        store_pod<int>(raw + 0xbc4, priv.size());
    }
};
static uint8_t valid(const void *) { return 1; }
static uint8_t invalid(const void *) { return 0; }
int main() {
    auto q = std::make_unique<QueueCountIndex>();
    auto a = std::make_unique<MultiOwnerCountIndex>();
    auto f = std::make_unique<ForeignBucketIndex>();
    std::mt19937 random(1324);
    Country c, d;
    B types[10][128]{}, state[0xe78]{};
    const void *vf[8]{};
    vf[2] = vf[7] = (const void *)valid;
    store_pod(state, vf);
    for (auto &t : types)
        store_pod(t, vf);
    c.govt.resize(407);
    c.priv.resize(250);
    d.govt.resize(960);
    auto init = [&](auto &x) {
        for (auto &r : x) {
            store_pod<unsigned>(r.data, random() % 31);
            store_pod(r.data + 8, types[random() % 10] + 0);
            r.data[64] = random() % 2;
        }
    };
    init(c.govt);
    init(c.priv);
    init(d.govt);
    c.bind();
    d.bind();
    uint32_t investors[] = {2, 2}; // duplicate owner references must also update twice
    store_pod(c.raw + 0x2d0, investors + 0);
    store_pod<int>(c.raw + 0x2dc, 2);
    store_pod<int>(c.raw + 0x18, 1);
    store_pod<int>(d.raw + 0x18, 2);
    store_pod<int>(state + 0xe68, 1);
    auto lookup = [&](const uint32_t *id) -> const B * { return *id == 1 ? c.raw : d.raw; };
    B buckets[120]{};
    std::vector<const B *> entries;
    for (auto &r : d.govt)
        entries.push_back(r.data);
    buckets[4] = 1;
    store_pod<unsigned>(buckets + 8, 1);
    store_pod(buckets + 16, entries.data());
    store_pod<int>(buckets + 28, entries.size());
    store_pod(d.raw + 0x270, buckets + 0);
    store_pod<int>(d.raw + 0x27c, 0);
    d.raw[0x280] = 1;
    uint64_t ep = 1, fepoch = 1;
    unsigned scans = 0;
    for (unsigned j = 0; j < 20000; ++j) {
        if (j % 1000 == 0)
            ++ep;
        unsigned sid = random() % 31;
        store_pod(state + 8, sid);
        auto t = types[random() % 10] + 0;
        auto slow = [&](auto &rows) {
            unsigned n = 0;
            for (auto &r : rows)
                n += r.data[64] && load_pod<unsigned>(r.data) == sid &&
                     load_pod<B *>(r.data + 8) == t;
            return n;
        };
        unsigned g = slow(c.govt), p = slow(c.priv), foreign = slow(d.govt);
        bool built = false;
        uint32_t out = 0, num = 0;
        assert(a->ensure_owner(ep, ep, c.raw, lookup, built));
        scans += built;
        assert(a->lookup_count(c.raw, sid, t) == g + p + 2 * foreign);
        assert(countQueue(c.raw + 0xb00, t, state, ep, ep, *q, out, built) && out == g);
        assert(countInvestor(c.raw, t, state, ep, ep, fepoch, *q, *f, lookup, out, num, built) &&
               out == g + p);
        assert(countInvestor(d.raw, t, state, ep, ep, fepoch, *q, *f, lookup, out, num, built) &&
               out == foreign);
        auto &vec = (j % 3 == 0 ? c.govt : j % 3 == 1 ? c.priv : d.govt);
        auto ptr = vec[random() % vec.size()].data;
        bool next = !ptr[64];
        assert(a->apply_entry_flip(ep, ep, ptr, next));
        assert(q->apply_entry_flip(ep, ep, ptr, next));
        ptr[64] = next;
        if (j % 3 == 2)
            ++fepoch;
    }
    assert(scans == 20);
    bool built = false;
    uint32_t out = 9;
    vf[7] = (void *)invalid;
    assert(countQueue(c.raw + 0xb00, types[0], state, 1, 1, *q, out, built) && out == 0);
    vf[7] = (void *)valid;
    store_pod<int>(c.raw + 0xb5c, -1);
    ++ep;
    assert(!q->ensure_queue(ep, ep, c.raw + 0xb00, built));
    auto memo = std::make_unique<PotentialCache<128>>();
    Potential p{1, 4, 10000}, got{};
    memo->store(1, state, types[0], 0x100000001ULL, p);
    assert(memo->lookup(1, state, types[0], 0x100000001ULL, got) && !memcmp(&got, &p, sizeof p));
    assert(!memo->lookup(1, state, types[0], 0x100000002ULL, got));
    assert(!memo->lookup(2, state, types[0], 0x100000001ULL, got));
    puts("80,000 comparisons passed; 20 epochs; incremental updates and invalidity checked");
}
