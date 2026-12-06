// Blood on a character's body and gear through the game's own routine. Included inside wounds.inl.
//
// The game puts blood on a mesh by lowering the alpha of its vertex colours; its shaders (skin, hair, and the
// standard material with the blood mode) grow a stain along a pattern texture where the alpha is low
// (docs/BLOOD-RENDER-STUDY.md). A hit calls the routine matched in game_blood_pattern.h; the character's own
// step then applies the blood to every mesh of that character, skinned and rigid. This file calls that same
// routine for the mod's own events: a body part that lies or slides in a pool, a foot that steps in one, and
// flung blood that lands on a character. So that blood is on the mesh, follows it, is lit by the game, and
// needs no list of marks in the screen pass.
//
// Rules:
//  - The routine is called only on the simulation thread, from the combat update hook (combat.inl), which the
//    game runs for each character each step, corpses too. Its consumer runs inside that same update.
//  - Other threads only queue a request.
//  - The list on a character holds 7 records. A request waits while the list is full.
//  - One fault stops all further calls for the session.
#include "../game_blood_pattern.h"

struct GameBloodRequest { uintptr_t root, part; float point[3], amount; ULONGLONG at; };
static SRWLOCK gameBloodLock = SRWLOCK_INIT;
static GameBloodRequest gameBloodRequests[96];
static unsigned gameBloodNext = 0;
using GameAddBlood = void (*)(uintptr_t character, const float* point, uintptr_t part, float amount);
static GameAddBlood gameAddBlood = nullptr;
static std::atomic<bool> gameBloodReady{false}, gameBloodFault{false};
static std::atomic<int> gameBloodFound{0}; // 1 found once, -1 not found, -2 found more than once, 0 not looked for

// Session start, with the hooks: finds the routine near the damage routine (they are parts of one unit of the
// game's code). No address is assumed.
static void gameBloodResolve() {
    if (!layout.optionalGroupAvailable("wounds")) return;
    const uintptr_t anchor = optionalGameAt(fp::sig::bodyDamage);
    constexpr size_t span = 0x4000;
    if (!anchor || anchor < base + layout.textBegin + span || !readable(anchor - span, span)) { gameBloodFound = -1; return; }
    const ptrdiff_t at = fp::gameblood::findOnly(reinterpret_cast<const uint8_t*>(anchor - span), span,
                                                 fp::gameblood::addBloodPattern, fp::gameblood::addBloodPatternSize);
    gameBloodFound = at >= 0 ? 1 : int(at);
    if (at < 0) return;
    gameAddBlood = reinterpret_cast<GameAddBlood>(anchor - span + size_t(at));
    gameBloodReady.store(true, std::memory_order_release);
}

// True when blood on characters goes through the game (and the screen pass must not draw it too).
static bool gameBloodOn() noexcept {
    return gameBloodReady.load(std::memory_order_acquire) && !gameBloodFault.load(std::memory_order_relaxed);
}

// The last stain asked for on each part. The game's routine has no "a little more": each call stamps a full
// stain with a random edge, and a second call at the same place makes it darker at once. A play session made
// 14,460 calls, and each one showed as a jump. So a part takes a new stain only when the place has moved by
// 8 cm, or after 5 s at one place.
// Each entry is the last stain that the mod ASKED for on one part (mark_record.h): target body, owner = the
// character, local = the point as it was given (the frame of the part poses), halfWidth = the stain's radius.
// It is written before the game applies the stain, and a request that is dropped stays in it. So it is a
// filter for repeats, not yet a record of the blood that is in the vertex colours.
// A character's part with this value in its index field, from the character's own table; 0 when there is none.
// This is how a record finds its part again. The place in the table is NOT the index field (the floor contact
// code reads the field for each entry, and a session of 2026-12-03 gave part_refind_same 0 of 7 with the place
// as the key). So the table is searched for the field. The gauges part_refind_same / part_refind_differs of the
// next session are the proof; build nothing on this until part_refind_differs is 0.
static uintptr_t bodyPartAt(uintptr_t root, int index) noexcept {
    __try {
        if (index < 0 || !readable(root, field::character::parts + 8)) return 0;
        const int count = *reinterpret_cast<const int*>(root + field::character::partCount);
        const uintptr_t parts = *reinterpret_cast<const uintptr_t*>(root + field::character::parts);
        if (count <= 0 || count > 24 || !readable(parts, size_t(count) * 8)) return 0;
        for (int i = 0; i < count; ++i) {
            const uintptr_t part = reinterpret_cast<const uintptr_t*>(parts)[i];
            if (readable(part, field::bodyPart::index + 4) && *reinterpret_cast<const int32_t*>(part + field::bodyPart::index) == index)
                return part;
        }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int8_t bodyPartIndexOf(uintptr_t part) noexcept {
    __try {
        if (!readable(part, field::bodyPart::index + 4)) return -1;
        const int index = *reinterpret_cast<const int32_t*>(part + field::bodyPart::index);
        return index >= 0 && index < 24 ? int8_t(index) : int8_t(-1);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
struct GameBloodLast : fp::mark::MarkRecord {
    uintptr_t part = 0; // a cache of (owner, partIndex)
};
static GameBloodLast gameBloodLast[64];

// Any thread. `point` is in the frame of the part poses. `radiusCm` is the size of the stain (10 to 40 cm).
static void gameBloodQueue(uintptr_t root, uintptr_t part, const float point[3], float radiusCm) noexcept {
    if (!gameBloodOn() || !root || !part || !point || !std::isfinite(point[0] + point[1] + point[2])) return;
    GameBloodRequest request{root, part, {point[0], point[1], point[2]}, fp::gameblood::amountForRadiusCm(radiusCm), GetTickCount64()};
    AcquireSRWLockExclusive(&gameBloodLock);
    GameBloodLast mark{};
    mark.target = fp::mark::Target::body;
    mark.owner = root;
    mark.part = part;
    mark.partIndex = bodyPartIndexOf(part);
    for (int k = 0; k < 3; ++k) mark.local[k] = point[k];
    mark.halfWidth = mark.halfLength = radiusCm;
    mark.born = request.at;
    // One entry for each part (mark_record.h: the one rule, no join, a class of one). A full store gives up its oldest.
    const unsigned pick = fp::mark::placeNearest(gameBloodLast, unsigned(std::size(gameBloodLast)), mark, 0.f, 1,
        [&](const GameBloodLast& e) { return e.part == part; }, [](const GameBloodLast&) { return true; }).slot;
    GameBloodLast& last = gameBloodLast[pick];
    if (last.live() && last.part == part && !fp::gameblood::stainIsNew(last.local, point, float(request.at - last.born) * 0.001f)) {
        ReleaseSRWLockExclusive(&gameBloodLock);
        wd::hit(wd::game_blood_same_place);
        return;
    }
    last = mark;
    GameBloodRequest& slot = gameBloodRequests[gameBloodNext];
    if (slot.root) wd::hit(wd::game_blood_dropped); // the ring is full: the oldest request is lost
    slot = request;
    gameBloodNext = (gameBloodNext + 1) % std::size(gameBloodRequests);
    ReleaseSRWLockExclusive(&gameBloodLock);
    wd::hit(wd::game_blood_queued);
}

static void gameBloodCall(const GameBloodRequest& r) { // SEH-only frame
    __try {
        gameAddBlood(r.root, r.point, r.part, r.amount);
        wd::hit(wd::game_blood_applied);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        gameBloodFault.store(true, std::memory_order_relaxed);
        wd::hit(wd::game_blood_faults);
        woundFaults.fetch_add(1, std::memory_order_relaxed);
    }
}

// Simulation thread: the combat update hook, before the game's own update of `root`.
static void gameBloodStep(uintptr_t root) {
    if (!gameBloodOn() || !root) return;
    GameBloodRequest take[fp::gameblood::pendingLimit];
    int count = 0;
    __try {
        if (!readable(root, fp::gameblood::pendingCountOffset + 4)) return;
        const int pending = *reinterpret_cast<const int*>(root + fp::gameblood::pendingCountOffset);
        if (pending < 0 || pending >= fp::gameblood::pendingModShare) { wd::hit(wd::game_blood_list_full); return; }
        const int room = fp::gameblood::pendingModShare - pending;
        const ULONGLONG now = GetTickCount64();
        if (!TryAcquireSRWLockExclusive(&gameBloodLock)) return;
        for (GameBloodRequest& r : gameBloodRequests) {
            if (!r.root) continue;
            if (now - r.at > 2000) { r = {}; continue; } // its character never stepped: gone, or another scene
            if (r.root != root || count >= room) continue;
            take[count++] = r;
            r = {};
        }
        ReleaseSRWLockExclusive(&gameBloodLock);
        for (int i = 0; i < count; ++i) {
            // The part must still be a part of this character.
            if (!readable(take[i].part, field::bodyPart::rootPart + 8) ||
                *reinterpret_cast<const uintptr_t*>(take[i].part + field::bodyPart::rootPart) != root)
                continue;
            gameBloodCall(take[i]);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        gameBloodFault.store(true, std::memory_order_relaxed);
        wd::hit(wd::game_blood_faults);
    }
}
