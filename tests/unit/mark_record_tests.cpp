// The one record of a mark and the rules all stores share (mark_record.h).
#include "mark_record.h"
#include <cstdio>

namespace {
int failures = 0;

void check(bool ok, const char* msg, int line) {
    if (!ok) {
        std::fprintf(stderr, "FAIL (%d): %s\n", line, msg);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

using namespace fp::mark;

// A store entry: the record plus something the store can build again.
struct Entry : MarkRecord {
    unsigned cache = 0;
};

constexpr unsigned limit = 48, perNode = 10;

// The weapon mark store's own rule as it was before the record (item_bake.inl at commit eba2bb9), kept here as
// the reference, with one change: when two old marks are within 5 cm, the nearer one takes the hit (the old rule
// took the first one in the store). Returns the slot; `joined` tells a merge.
unsigned oldItemRule(const Entry* marks, const MarkRecord& mark, bool& joined) {
    joined = false;
    unsigned onNode = 0, oldest = limit, freeSlot = limit, nearest = limit;
    float nearestSq = 5.f * 5.f;
    for (unsigned i = 0; i < limit; ++i) {
        const Entry& e = marks[i];
        if (!e.owner) { if (freeSlot == limit) freeSlot = i; continue; }
        if (e.owner != mark.owner) continue;
        const float dx = e.local[0] - mark.local[0], dy = e.local[1] - mark.local[1], dz = e.local[2] - mark.local[2];
        const float sq = dx * dx + dy * dy + dz * dz;
        if (sq < nearestSq) { nearestSq = sq; nearest = i; }
        ++onNode;
        if (oldest == limit || e.born < marks[oldest].born) oldest = i;
    }
    if (nearest != limit) { joined = true; return nearest; }
    unsigned pick = (onNode >= perNode && oldest != limit) ? oldest : freeSlot;
    if (pick == limit) {
        pick = 0;
        for (unsigned i = 1; i < limit; ++i)
            if (marks[i].born < marks[pick].born) pick = i;
    }
    return pick;
}

void test_place_rule_equals_the_old_item_rule() {
    // 3,000 hits on 7 weapons, some cleaned in between: each pick must equal the old rule's pick.
    static Entry store[limit];
    uint32_t state = 12345u;
    auto next = [&] { state = state * 1664525u + 1013904223u; return state >> 8; };
    unsigned joins = 0, evictions = 0, different = 0, notFirst = 0;
    for (unsigned n = 0; n < 3000; ++n) {
        Entry mark{};
        mark.target = Target::item;
        mark.owner = 0x1000u + (next() % 7u) * 0x100u;
        mark.local[0] = float(next() % 5u);
        mark.local[1] = float(next() % 100u);
        mark.local[2] = float(next() % 5u);
        mark.severity = 0.5f;
        mark.born = 1000u + n * (1u + next() % 3u);
        bool oldJoin = false;
        const unsigned oldSlot = oldItemRule(store, mark, oldJoin);
        const Place place = placeFor(store, limit, mark, 5.f, perNode);
        if (place.slot != oldSlot || place.join != oldJoin) ++different;
        if (place.join) { // would the rule before the change (the first mark within 5 cm) pick another mark?
            for (unsigned i = 0; i < place.slot; ++i) {
                const Entry& e = store[i];
                const float dx = e.local[0] - mark.local[0], dy = e.local[1] - mark.local[1], dz = e.local[2] - mark.local[2];
                if (e.owner == mark.owner && dx * dx + dy * dy + dz * dz < 25.f) { ++notFirst; break; }
            }
        }
        if (place.join) { joinBlood(store[place.slot], mark); ++joins; }
        else { evictions += store[place.slot].live() ? 1u : 0u; store[place.slot] = mark; }
        if (n % 400u == 399u) { // a brush cleans one weapon
            const uintptr_t cleaned = 0x1000u + (next() % 7u) * 0x100u;
            removeWhere(store, limit, [&](const Entry& e) { return e.owner == cleaned; });
        }
    }
    CHECK(different == 0);
    CHECK(joins > 100 && evictions > 100); // the sequence did use each branch
    std::printf("mark record: of %u joins, %u went to a nearer mark than the first one in the store\n", joins, notFirst);
}

// The wound store's rule for a blood mark on a part, as it was at commit 8ad97c6 (wounds.inl, blood_contact.inl):
// the class is the spatters of one part, and only a spatter gives way when the store is full.
struct OldSpatter { unsigned slot; bool join; };
OldSpatter oldSpatterRule(const Entry* store, unsigned count, const Entry& w, float joinSq, unsigned cap) {
    unsigned onPart = 0, nearest = count, oldestPart = count, freeSlot = count, oldestGlobal = count;
    float nearestSq = 1e9f;
    for (unsigned i = 0; i < count; ++i) {
        const Entry& e = store[i];
        if (!e.live()) { if (freeSlot == count) freeSlot = i; continue; }
        if (e.kind == 4 && (oldestGlobal == count || e.born < store[oldestGlobal].born)) oldestGlobal = i;
        if (e.cache != w.cache || e.owner != w.owner || e.kind != 4) continue;
        ++onPart;
        if (oldestPart == count || e.born < store[oldestPart].born) oldestPart = i;
        const float dx = e.local[0] - w.local[0], dy = e.local[1] - w.local[1], dz = e.local[2] - w.local[2];
        const float sq = dx * dx + dy * dy + dz * dz;
        if (sq < nearestSq) { nearestSq = sq; nearest = i; }
    }
    if (nearest != count && nearestSq < joinSq) return {nearest, true};
    return {(onPart >= cap && oldestPart != count) ? oldestPart : (freeSlot != count ? freeSlot : oldestGlobal), false};
}

void test_place_rule_equals_the_old_spatter_rule() {
    // A small store of wounds (kind 1) and spatters (kind 4) on 3 characters with 6 parts each; `cache` stands for
    // the part. The store fills, so each branch runs: join, part limit, free slot, oldest spatter, and no place.
    constexpr unsigned count = 40;
    static Entry store[count];
    for (Entry& e : store) e = {};
    uint32_t state = 777u;
    auto next = [&] { state = state * 1664525u + 1013904223u; return state >> 8; };
    unsigned different = 0, joins = 0, noPlace = 0, evicted = 0, placed = 0;
    for (unsigned n = 0; n < 4000; ++n) {
        Entry w{};
        w.target = Target::body;
        w.owner = 0x500u + next() % 3u;
        w.cache = 1u + next() % 6u;
        w.kind = 4;
        for (float& v : w.local) v = float(next() % 16u);
        w.born = 10u + n;
        if (n % 9u == 0) { // a wound, not a spatter: it takes the first free slot; the store holds 10 wounds at most
            w.kind = 1;
            unsigned slot = count, wounds = 0;
            for (unsigned i = 0; i < count; ++i) {
                if (!store[i].live()) { if (slot == count) slot = i; }
                else if (store[i].kind == 1) ++wounds;
            }
            if (slot != count && wounds < 10) store[slot] = w;
            continue;
        }
        const float joinCm = (n & 1u) ? 5.f : 8.f;
        const OldSpatter old = oldSpatterRule(store, count, w, joinCm * joinCm, 8);
        const Place place = placeNearest(store, count, w, joinCm, 8,
            [&](const Entry& e) { return e.cache == w.cache && e.owner == w.owner && e.kind == 4; },
            [](const Entry& e) { return e.kind == 4; });
        if (place.slot != old.slot || place.join != old.join) ++different;
        if (place.join) { joinBlood(store[place.slot], w); ++joins; }
        else if (place.slot == count) ++noPlace;
        else { evicted += store[place.slot].live() ? 1u : 0u; store[place.slot] = w; ++placed; }
        if (n % 700u == 699u) removeWhere(store, count, [&](const Entry& e) { return e.kind == 4 && e.owner == 0x500u; });
    }
    CHECK(different == 0);
    if (!(joins > 100 && evicted > 100))
        std::fprintf(stderr, "spatter sequence: joins %u, evicted %u, placed %u, no place %u\n", joins, evicted, placed, noPlace);
    CHECK(joins > 100 && evicted > 100);
    // A store that holds no spatter and no free slot has no place for one.
    for (Entry& e : store) { e = {}; e.target = Target::body; e.kind = 1; e.born = 5; }
    Entry w{};
    w.target = Target::body; w.kind = 4;
    CHECK(placeNearest(store, count, w, 5.f, 8, [](const Entry&) { return false; }, [](const Entry& e) { return e.kind == 4; }).slot == count);
    (void)noPlace;
}

void test_place_rule_by_case() {
    static Entry store[8];
    for (Entry& e : store) e = {};
    Entry mark{};
    mark.target = Target::body;
    mark.owner = 0xA0;
    mark.partIndex = 3;
    mark.born = 10;
    // A free slot first.
    Place p = placeFor(store, 8, mark, 5.f, 2);
    CHECK(p.slot == 0 && !p.join);
    store[0] = mark;
    // The same place on the same part joins; the same place on another part does not.
    mark.born = 20;
    p = placeFor(store, 8, mark, 5.f, 2);
    CHECK(p.slot == 0 && p.join);
    mark.partIndex = 4;
    p = placeFor(store, 8, mark, 5.f, 2);
    CHECK(p.slot == 1 && !p.join);
    // A body mark and an item mark with the same owner value are different carriers.
    mark.partIndex = 3;
    mark.target = Target::item;
    CHECK(!placeFor(store, 8, mark, 5.f, 2).join);
    // A carrier at its limit loses its oldest mark, not a free slot.
    mark.target = Target::body;
    mark.local[1] = 30.f;
    store[1] = mark; // born 20
    mark.local[1] = 60.f;
    mark.born = 30;
    p = placeFor(store, 8, mark, 5.f, 2);
    CHECK(p.slot == 0 && !p.join);
    // A full store with no mark on this carrier: the oldest mark of all gives way.
    for (unsigned i = 0; i < 8; ++i) {
        store[i] = {};
        store[i].target = Target::world;
        store[i].born = 100 - i;
    }
    CHECK(placeFor(store, 8, mark, 5.f, 2).slot == 7);
}

void test_join_and_remove() {
    Entry old{}, hit{};
    old.target = hit.target = Target::item;
    old.severity = 0.8f; old.halfLength = 6.f; old.halfWidth = 2.f; old.born = 5;
    hit.severity = 0.9f; hit.halfLength = 4.f; hit.halfWidth = 3.f; hit.born = 9;
    joinBlood(old, hit);
    CHECK(old.severity == 1.f && old.halfLength == 6.f && old.halfWidth == 3.f && old.born == 9);
    // A removed entry is an empty slot with its cache cleared too; an empty slot is never offered to the test.
    static Entry store[4];
    for (Entry& e : store) e = {};
    store[1].target = Target::item; store[1].owner = 7; store[1].cache = 42;
    store[2].target = Target::item; store[2].owner = 8; store[2].cache = 43;
    unsigned asked = 0;
    CHECK(removeWhere(store, 4, [&](const Entry& e) { ++asked; return e.owner == 7; }) == 1);
    CHECK(asked == 2 && !store[1].live() && store[1].cache == 0 && store[2].live() && store[2].cache == 43);
}
} // namespace

int main() {
    test_place_rule_equals_the_old_item_rule();
    test_place_rule_equals_the_old_spatter_rule();
    test_place_rule_by_case();
    test_join_and_remove();
    if (failures) {
        std::fprintf(stderr, "%d mark record check(s) failed\n", failures);
        return 1;
    }
    std::printf("[PASS] mark record: one place rule, one join rule, one remove\n");
    return 0;
}
