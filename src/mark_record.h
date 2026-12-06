// One record for a mark of blood or damage, whatever carries it. Engine-free.
//
// Each store of marks holds entries that ARE this record (the entry type derives from it) plus what that store
// can build again: caches (pointers, texture places) and timers. So one set of rules serves all stores: where a
// new mark goes, when it joins an old one, and which marks a clean removes.
// docs/BLOOD-ARCHITECTURE-REVIEW.md section 4 gives the reason.
#pragma once
#include <algorithm>
#include <cstdint>

namespace fp::mark {

enum class Target : uint8_t {
    none = 0, // an empty slot
    body,     // a part of a character: owner + partIndex
    item,     // a weapon or a worn piece: owner is its mesh node; itemId when the game gave one
    world,    // a fixed place of the level
};

struct MarkRecord {
    // --- who carries it ---
    Target target = Target::none;
    int8_t partIndex = -1; // body: the struck part's index, 0..17
    int32_t itemId = 0;    // item: the game's id of the item when it is more than 0. Not yet proven as a key.
    // SESSION ONLY. body: the character. item: the mesh node. A pointer is not valid after a scene change, and
    // it is not an identity for a save. Today a wound on an item holds the item's root part here, and a wound on
    // the level holds the scene (docs/BLOOD-ARCHITECTURE-REVIEW.md lists this as open). The persistence work replaces it (docs/WOUND-PERSISTENCE-SCOPE.md, proof 1).
    uintptr_t owner = 0;
    // --- where, in the carrier's own frame (cm) ---
    float local[3]{}, along[3]{}, normal[3]{};
    // --- what ---
    float halfLength = 0.f, halfWidth = 0.f, severity = 0.f, seed = 0.f;
    uint8_t kind = 0;
    uint8_t material = 0; // the struck surface's material id, 0 bare or unknown
    // --- when, and how far it has healed or dried ---
    uint64_t born = 0; // ms tick of the hit, or of the last hit that joined it
    float fade = 1.f;  // 1 as struck; towards 0 while it mends
    float wet = 1.f;   // 1 fresh blood; 0 dried
    float scar = 0.f;  // 0 open; 1 a scar
    // --- facts of the hit ---
    bool fracture = false;      // a bruise over a bone that is broken
    bool openFlesh = false;     // the skin broke open (it bleeds); false on blocked gear and on props
    bool nonCharacter = false;  // on a rigid body with no character: shield, parried weapon, door, crate
    bool worldStatic = false;   // on the level's own walls, pillars, and masonry
    bool weaponSurface = false; // on a thin blade or weapon head (two-sided nicks and scratches)

    bool live() const noexcept { return target != Target::none; }
};

inline bool sameCarrier(const MarkRecord& a, const MarkRecord& b) noexcept {
    return a.target == b.target && a.owner == b.owner && a.partIndex == b.partIndex;
}

// Where a new mark goes in a store.
struct Place {
    unsigned slot = 0; // == count: the store has no place for it
    bool join = false; // true: the nearest old mark of its class is within joinCm; the new one joins it
};

// The rule for all stores. `same(e)` tells that an old mark is of the new mark's class (the same carrier, and
// the same sort of mark where a store holds several sorts). `evict(e)` tells that an old mark can give way to
// this one when the store is full. In this order:
//  1. The nearest old mark of the class is within joinCm: the new mark joins it.
//  2. The class already holds perClass marks: its oldest mark gives way.
//  3. A free slot.
//  4. The store is full: the oldest mark that `evict` accepts gives way. None: no place.
template <class Entry, class Same, class Evict>
Place placeNearest(const Entry* store, unsigned count, const MarkRecord& mark, float joinCm, unsigned perClass, Same&& same,
                   Evict&& evict) {
    unsigned inClass = 0, oldestInClass = count, nearest = count, freeSlot = count, oldest = count;
    float nearestSq = joinCm * joinCm;
    auto born = [&](unsigned i) { return static_cast<const MarkRecord&>(store[i]).born; };
    for (unsigned i = 0; i < count; ++i) {
        const MarkRecord& e = store[i];
        if (!e.live()) {
            if (freeSlot == count) freeSlot = i;
            continue;
        }
        if (evict(store[i]) && (oldest == count || e.born < born(oldest))) oldest = i;
        if (!same(store[i])) continue;
        ++inClass;
        if (oldestInClass == count || e.born < born(oldestInClass)) oldestInClass = i;
        const float dx = e.local[0] - mark.local[0], dy = e.local[1] - mark.local[1], dz = e.local[2] - mark.local[2];
        const float sq = dx * dx + dy * dy + dz * dz;
        if (sq < nearestSq) { nearestSq = sq; nearest = i; }
    }
    if (nearest != count) return {nearest, true};
    if (inClass >= perClass && oldestInClass != count) return {oldestInClass, false};
    return {freeSlot != count ? freeSlot : oldest, false};
}

// The rule for a store that holds one sort of mark: the class is the carrier, and any mark can give way.
template <class Entry>
Place placeFor(const Entry* store, unsigned count, const MarkRecord& mark, float joinCm, unsigned perCarrier) {
    return placeNearest(store, count, mark, joinCm, perCarrier, [&](const Entry& e) { return sameCarrier(e, mark); },
                        [](const Entry&) { return true; });
}

// A new hit on an old mark of blood: it is wet again, stronger, and at least as large.
inline void joinBlood(MarkRecord& old, const MarkRecord& hit) noexcept {
    old.severity = (std::min)(old.severity + 0.4f * hit.severity, 1.f);
    old.halfLength = (std::max)(old.halfLength, hit.halfLength);
    old.halfWidth = (std::max)(old.halfWidth, hit.halfWidth);
    old.born = hit.born;
}

// The one way to remove marks: each live entry that `gone` accepts becomes an empty slot. Returns how many.
template <class Entry, class Gone>
unsigned removeWhere(Entry* store, unsigned count, Gone&& gone) {
    unsigned removed = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (!static_cast<const MarkRecord&>(store[i]).live() || !gone(store[i])) continue;
        store[i] = Entry{};
        ++removed;
    }
    return removed;
}

} // namespace fp::mark
