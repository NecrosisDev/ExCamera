// Wounds: hits observed from createWoundHooks/recordNativeHit (or ScriptRuntime character_hits fallback) leave
// part-local cuts, thrusts, bruises, and blood runs drawn by view_effects.inl without writing native memory.
static std::atomic<float> woundMarks{1.f}; // the Wounds row: 0 off

#include "../settings_model.h" // panel::*MaterialDataDecoded (view_effects.inl)
#include "../blood_surface_sim.h"
// Unproven game-layout reads (held light-node fields, item wear/dirt) stay gated off until proven (render-assumptions.md).
constexpr bool unprovenRenderReads = false;

// The runtime's record, shared with ScriptRuntime's character_hits: version 2 (0x78 bytes); a version 1
// runtime writes the first 0x70 bytes only (no weapon, kind 0 or 3).
struct CharacterHitRecord {
    uint32_t size, serial;
    uint64_t victim, part; // the struck character and its struck body part (a rigid body)
    float point[3];        // contact point, in the space of the part's pose
    float direction[3];    // the weapon's motion at contact, same space; zero when unknown
    float pose[12];        // the part's achieved pose at the hit: three axes then the origin
    float permanent, recoverable; // the damage routine's third and second arguments (bodyDamageDetour)
    uint32_t kind;         // 0 unknown, 1 cut, 2 crush, 3 thrust
    uint32_t reserved;
    uint64_t weapon;       // version 2: the delivering weapon's rigid body; 0 from version 1
};
static_assert(sizeof(CharacterHitRecord) == 0x78, "character_hits record layout");
constexpr uint32_t characterHitsV1Size = 0x70;
static std::atomic<uint32_t> characterHitsVersion{0}; // 1 or 2 once the export is found
using CharacterHits = int (*)(uint32_t after, CharacterHitRecord* out, int capacity);
using CharacterHitsVersion = uint32_t (*)();

constexpr unsigned woundLimit = 256, woundsPerPart = 8;
constexpr unsigned woundShownLimit = 96; // the finishing program's arrays; the spatter share is the tuning value SpatterShown
constexpr float woundReachCm = 3000.f, woundMergeCm = 2.5f;
enum WoundKind : uint8_t { woundCut = 1, woundCrush = 2, woundThrust = 3, woundSpatter = 4 };
// The character's bleeding rate (character::bleed, 0..20), stepped by the bleed tick 0x168410: it rises with
// the wound inflow (+10D4), takes a share of itself off current health (+D58) and off the restorable ceiling
// (+D5C), falls once the inflow stops, and current health below 0 calls the death routine 0x156480.
// Injuries' "injuries.broken" mark: one bit per limb bone, the part indices (bodyPart::index) each covers.
// A fracture bruise spreads this much wider.
constexpr float woundFractureScale = 1.6f;
inline int woundBoneBit(int part) {
    switch (part) {
    case 1: return 0;           // right thigh
    case 2: case 3: return 1;   // right shin, foot
    case 4: return 2;           // left thigh
    case 5: case 6: return 3;   // left shin, foot
    case 10: case 11: return 4; // right shoulder, upper arm
    case 12: case 16: return 5; // right forearm, hand
    case 13: case 14: return 6; // left shoulder, upper arm
    case 15: case 17: return 7; // left forearm, hand
    default: return -1;
    }
}
constexpr float woundBleedFull = 6.f, woundDrySeconds = 180.f, woundBruiseSeconds = 180.f;
// ExCamera's own after-bleed, by Hunter's design decision (2026-11-05), NOT game data and the one approved
// assumption in the blood: the game stops its bleed tick for anyone down or dead (+DF4 & 0xA00), but a body on
// the floor should go on pooling and dripping for a short while. From the moment a character is first seen down,
// its blood runs at the last rate the game gave it while up (+10DC), falling on our own clock as
// rate x (1 - t / woundAfterBleedSeconds)^2 (eases out to nothing at the end). Someone not bleeding when they
// went down never starts; up again, the game's own rate takes over.
#define woundAfterBleedSeconds (4.f * fp::blood::tune(fp::blood::Tune::poolTauSec)) /* one clock with the pool's bleed-out: 4 minutes by default (owner, 2026-12-03) */
struct WoundAfterBleed { uintptr_t owner = 0; float rate = 0.f; ULONGLONG downSince = 0; };
static WoundAfterBleed woundAfterBleeds[64];
static unsigned woundAfterBleedNext = 0;
// Tracks native standing bleed and the exact timestamp when a wounded character first went down or died (+DF4 & 0xA00),
// even when killed instantaneously before Exanima's standing bleed counter ticked.
static float woundShownBleed(uintptr_t owner, float bleed, unsigned state, float* downElapsedSecOut = nullptr) {
    WoundAfterBleed* slot = nullptr;
    for (WoundAfterBleed& a : woundAfterBleeds) if (a.owner == owner) slot = &a;
    if (!(state & 0xA00)) {
        if (!slot && bleed > 0.f) {
            slot = &woundAfterBleeds[woundAfterBleedNext];
            woundAfterBleedNext = (woundAfterBleedNext + 1) % 64;
            *slot = {};
            slot->owner = owner;
        }
        if (slot) { slot->rate = bleed; slot->downSince = 0; }
        if (downElapsedSecOut) *downElapsedSecOut = -1.f;
        return bleed;
    }
    const ULONGLONG now = GetTickCount64();
    if (!slot) {
        slot = &woundAfterBleeds[woundAfterBleedNext];
        woundAfterBleedNext = (woundAfterBleedNext + 1) % 64;
        *slot = {};
        slot->owner = owner;
        slot->rate = bleed;
    }
    if (!slot->downSince) slot->downSince = now;
    const float t = float(now - slot->downSince) / 1000.f;
    if (downElapsedSecOut) *downElapsedSecOut = t;
    if (!(slot->rate > 0.f) || t >= woundAfterBleedSeconds) return 0.f;
    const float left = 1.f - t / woundAfterBleedSeconds;
    return slot->rate * left * left;
}
// A struck body part's character is its body's root (bodyPart::rootPart): the game's weapon impact
// (0x159A60) reads its victim there and hands the same pointer to the damage applier, so it equals the
// record's victim.

constexpr uint32_t woundThrustMotion = 0xB; // see recordNativeHit
// Dead: character::stateFlags (+DF4) has 0x800 set, the test the game itself makes (the death routine 0x156480
// tests it before writing 0x800; 0x167ED0 also writes 0x800, 0xF12C4 and 0x156E48 write 0xA00; witness
// characterDie::deadState). +DF8's 0x100, used here before, is set by 0x17B100 and not by any death path.
constexpr unsigned woundDeadState = 0x800;
// A wound is the record (mark_record.h: owner, partIndex, local, along, normal, sizes, severity, seed, kind,
// material, born, fade, wet, scar, the hit facts) plus two parts that the mod will build again from the record.
struct WoundCache { // today `part` is still what tells a live wound; a change of its owner retires the mark
    uintptr_t part = 0; // the part's address now: a cache of (owner, partIndex)
    // Its spot on the character's skin texture (wounds_bake.inl): UV, and UV per cm along the blade and across.
    uintptr_t skinNode = 0, actor = 0; // actor: the character's scene node, once mapped
    float uv[2]{}, uvAlong[2]{}, uvAcross[2]{};
    bool mapTried = false, mapped = false, bakedInSlot = false;
};
struct WoundFlow { // the bleeding in progress: lost with no harm when the mark is built again
    float run = 0.f;   // length of the blood runs below a cut (cm); grows while the character bleeds
    float drip = 0.f;  // counts up to the next drop of blood falling from a bleeding cut
    float pool = 0.f, poolTick = 0.f; // blood run out onto the floor; time to the next pool mark
    float pooledMl = 0.f; // the volume of its pool that is on the floor (in the floor field)
    float spurt = 0.f; // an artery's beat timer; spurts: beats left (set at the hit on a deep cut of a limb or neck)
    float bloodCarry = 0.f; // 0..1 blood wiped off an already-bloody weapon onto armour, shields, crates, or walls
    uint8_t spurts = 0;
};
struct Wound : fp::mark::MarkRecord, WoundCache, WoundFlow {
    Wound& carried() noexcept { // names the carrier in the record; call it when the entry goes into the store
        target = worldStatic ? fp::mark::Target::world : nonCharacter ? fp::mark::Target::item : fp::mark::Target::body;
        return *this;
    }
};
static std::atomic<unsigned> activeNonCharWounds{0};

// What the finishing pass takes: view-space marks, nearest first.
constexpr unsigned woundDripLimit = 128, woundDripShown = 48;
constexpr float woundDripSeconds = 1800.f, woundDripDrySeconds = 150.f;
// On the living: an open cut closes into a scar when magical regeneration (injuries.mend) runs;
// bare-skin bruises fade slowly over half an hour.
constexpr float woundScarSeconds = 300.f, woundBruiseHealSeconds = 1800.f;
// Marks for the floor blood layer (view_effects.inl bloodMap): laid down once where blood lands and kept.
// A drop (kind 0): a round splash. A flung or spurted drop (kind 1): a teardrop, its tail pointing the way
// it flew (dir). A pool mark (kind 2): a thin, wide layer under a bleeding wound, wider the more has run
// out, which the layer's additive thickness builds into a deepening, spreading pool.
constexpr unsigned woundSplatQueue = 256, woundSplatShown = 32;
// `at` is in the frame of view +0x60 as read (render-assumptions.md "Coordinate space of render positions").
struct WoundSplat {
    float at[3], dir[3];
    float across, along, thickness, seed;
    float ml; // its volume when the caller knows it; 0: the volume of its outline (blood_fluid.h stainVolumeMl)
    ULONGLONG readyAtMs;
    uint8_t kind;
    uint8_t active;
};
static WoundSplat woundSplats[woundSplatQueue]; // woundLock: flat slot pool (supports delayed airborne landing without FIFO head-of-line stalls)
static unsigned woundSplatCursor = 0;
static uint32_t bloodWorldGen = 1;
static uintptr_t bloodLastWorldPtr = 0;
static uintptr_t bloodLastScenePtr = 0;
static std::atomic<bool> floorBloodLive{false};
// A mark of blood that lands on the floor after `delaySec` (its flight). It lands in the floor field as a
// volume (blood_field.inl floorFieldLand): `ml` when the caller knows it, else the volume of its outline.
static void queueSplat(const float* at, const float* dir, float across, float along,
                       float thickness, float seed, uint8_t kind, float delaySec = 0.f, float ml = 0.f) {
    const ULONGLONG nowMs = GetTickCount64();
    const ULONGLONG delayMs = (std::isfinite(delaySec) && delaySec > 0.005f)
                                  ? ULONGLONG(std::clamp(delaySec, 0.f, 1.5f) * 1000.f)
                                  : 0ull;
    unsigned pick = woundSplatCursor % woundSplatQueue;
    for (unsigned n = 0; n < woundSplatQueue; ++n) {
        const unsigned idx = (woundSplatCursor + n) % woundSplatQueue;
        if (!woundSplats[idx].active) {
            pick = idx;
            break;
        }
    }
    woundSplatCursor = (pick + 1) % woundSplatQueue;
    WoundSplat& q = woundSplats[pick];
    memcpy(q.at, at, sizeof q.at);
    if (dir) memcpy(q.dir, dir, sizeof q.dir); else memset(q.dir, 0, sizeof q.dir);
    q.across = across; q.along = along; q.thickness = thickness; q.seed = seed;
    q.readyAtMs = nowMs + delayMs;
    q.ml = ml;
    q.kind = kind;
    q.active = 1;
}
static bool gameSkinBloodAt(uintptr_t owner, float pick, float* at); // wounds_bake.inl

struct WoundUniforms {
    uint32_t worldGen = 0;
    bool anchorValid = false;
    bool floorBlood = false;      // true while GPU bloodMap holds live blood so finish() stays active even with 0 active wounds
    float anchorWorld[3]{};       // player world anchor so overhead camera orbit/toggle never shifts or clears floor blood
    unsigned falls = 0;           // drops in the air this frame, view space
    float fA[16][4];              // position xyz; w: radius (cm)
    float fB[16][4];              // velocity xyz (cm/s), for its streak; w unused
    unsigned count = 0;
    unsigned drips = 0;      // blood drops on the floor, below
    bool burning = false;    // a character in view is burnt (the skin bake has work)
    float d[woundDripShown][4]; // a drop: view-space point it fell from; w: 256 x radius (tenths of a cm) + dryness (0..255)
    unsigned caps = 0;          // flesh caps on severed limbs: stump and end
    float capA[8][4], capB[8][4]; // centre (view space), radius (cm); facing (view space), 0 stump / 1 the severed end
    bool any() const { return floorBlood || count || drips || burning || caps || falls; }
    float a[woundShownLimit][4]; // centre; w: half length, cm (a bruise's radius)
    float b[woundShownLimit][4]; // the blade's path, unit; w: kind
    float c[woundShownLimit][4]; // severity 0..1, seed, half width (cm), blood run length (cm)
    float m[woundShownLimit][4]; // x: the struck surface's material id (factory 0x1EAEE0, 1..25), 0 unknown
};

static Wound woundStore[woundLimit];
// Where a blood mark on a part goes (mark_record.h: the one rule). Its class: the spatters on the same part.
static fp::mark::Place spatterPlaceFor(const Wound& w, float joinCm, unsigned perPart) {
    return fp::mark::placeNearest(woundStore, woundLimit, w, joinCm, perPart,
        [&](const Wound& e) { return e.part == w.part && e.owner == w.owner && e.kind == woundSpatter; },
        [](const Wound& e) { return e.kind == woundSpatter; });
}
static unsigned woundNext = 0;
static uint32_t woundSerial = 0; // the newest record taken
static SRWLOCK woundLock = SRWLOCK_INIT;
static std::atomic<CharacterHits> characterHits{nullptr};
using BodyDamageFn = unsigned char (*)(uintptr_t, float, float, char);
static BodyDamageFn originalBodyDamage = nullptr;
using PhysicalImpactFn = void (*)(uintptr_t);
static PhysicalImpactFn originalPhysicalImpact = nullptr;
static thread_local uintptr_t currentImpactAttacker = 0;
static std::atomic<int> characterHitsState{0}; // 0 unprobed, 1 ready, -1 absent
static std::atomic<unsigned> woundsTaken{0}, woundsRetired{0}, woundFaults{0};
static unsigned woundSkinVersion = 1; // woundLock: bumped when a baked (mapped) mark changes or goes
// Injuries' "injuries.burn" mark: a burn level (0..255) per character scene node, read each frame; woundLock.
struct WoundBurn { uintptr_t actor; uint32_t level; };
static WoundBurn woundBurns[64], woundBurnScars[64]; // "injuries.burn" and "injuries.burnscar"
static int woundBurnCount = 0, woundBurnScarCount = 0;
static float woundLevelOf(const WoundBurn* table, int count, uintptr_t actor) {
    for (int b = 0; b < count; ++b)
        if (table[b].actor == actor) return float(table[b].level) / 255.f;
    return 0.f;
}
static float woundBurnLevel(uintptr_t actor) { return woundLevelOf(woundBurns, woundBurnCount, actor); }
// Injuries' "injuries.severed": one bit per limb bone cut off (the "injuries.broken" bits); woundLock.
static WoundBurn woundSevered[64];
static int woundSeveredCount = 0;
static uint32_t woundSeveredBits(uintptr_t actor) {
    for (int b = 0; b < woundSeveredCount; ++b)
        if (woundSevered[b].actor == actor) return woundSevered[b].level;
    return 0;
}
static void woundSeveredCaps(const float* view, WoundUniforms& out); // wounds_bake.inl
static float woundBurnScar(uintptr_t actor) { return woundLevelOf(woundBurnScars, woundBurnScarCount, actor); }
// One mark's levels into its table; a change of 4/255 or more anywhere re-bakes the skins.
static void woundReadLevels(int (*marks)(const char*, uintptr_t*, uint32_t*, int), const char* name, WoundBurn* table,
                            int& count) {
    uintptr_t markNodes[64]{};
    uint32_t levels[64]{};
    int found = 0;
    __try { found = marks(name, markNodes, levels, 64); }
    __except (EXCEPTION_EXECUTE_HANDLER) { found = 0; woundFaults.fetch_add(1, std::memory_order_relaxed); }
    found = std::clamp(found, 0, 64);
    bool changed = found != count;
    for (int b = 0; b < found && !changed; ++b)
        changed = std::abs(woundLevelOf(table, count, markNodes[b]) * 255.f - float(levels[b])) >= 4.f;
    if (!changed) return;
    for (int b = 0; b < found; ++b) table[b] = {markNodes[b], (std::min)(levels[b], 255u)};
    count = found;
    ++woundSkinVersion;
}
// Drops of blood: passive vertical drips (state 0) fall and splat on floors; flung spatter/cast-off drops
// (state 1 pending ray, 2 ballistic arc, 3 level-wall hit) also stick to walls and non-floor props. woundLock.
struct WoundDrip {
    float from[3], radius;
    ULONGLONG born;
    float start[3];
    float flight;
    uint8_t state, seed6, streakClass;
    uint8_t meshTested; // the render thread tested its path against the static meshes (wound_scene_ray.inl)
};
static WoundDrip woundDrips[woundDripLimit];
static ULONGLONG woundDripShownBorn[woundDripLimit];
static unsigned woundDripNext = 0;
static std::atomic<uintptr_t> woundRecentChars[32]{};
static std::atomic<unsigned> woundRecentCharCursor{0};

static void woundObserveCharacter(uintptr_t root) {
    if (!root) return;
    for (unsigned i = 0; i < 32; ++i)
        if (woundRecentChars[i].load(std::memory_order_relaxed) == root) return;
    const unsigned slot = woundRecentCharCursor.fetch_add(1, std::memory_order_relaxed) & 31u;
    woundRecentChars[slot].store(root, std::memory_order_relaxed);
}

#include "wound_scene_ray.inl"
static void resolveFlungDrip(WoundDrip& d, uintptr_t sectorChar = 0) {
    if (d.state != 1) return;
    d.state = 2;
    const float dx = d.from[0] - d.start[0], dy = d.from[1] - d.start[1], dz = d.from[2] - d.start[2];
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(dist) || dist < 6.f) return;
    __try {
        const uintptr_t lvl = levelGrid();
        if (!lvl || !levelRay || !levelRay2) { wd::hit(wd::drop_ray_no_level); return; }
        float origin[3] = {d.start[0], d.start[1], d.start[2]};
        const uintptr_t playerPtr = gameAt(fp::sig::playerRoot);
        const uintptr_t root = (sectorChar && readable(sectorChar, 0x100))
                                   ? sectorChar
                                   : (playerPtr && readable(playerPtr, 8) ? *reinterpret_cast<const uintptr_t*>(playerPtr) : 0);
        const uintptr_t sec = root ? characterSector(root) : 0;
        if (sec && readable(sec, field::sector::origin + 12)) addSectorOrigin(d.start, sec, origin);
        const float dir[3] = {dx / dist, dy / dist, dz / dist};
        if (levelBlocked(lvl, origin, dir, dist) == 1) {
            float lo = 0.f, hi = dist;
            for (int step = 0; step < 8; ++step) {
                const float mid = (lo + hi) * 0.5f;
                const int blocked = levelBlocked(lvl, origin, dir, mid);
                if (blocked < 0) return;
                if (blocked == 1) hi = mid;
                else lo = mid;
            }
            const float hitAt = std::clamp(hi + 1.5f, 4.f, dist);
            for (int k = 0; k < 3; ++k) d.from[k] = d.start[k] + dir[k] * hitAt;
            d.flight *= (hitAt / dist);
            d.state = 3; wd::hit(wd::drop_hit_wall);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        woundFaults.fetch_add(1, std::memory_order_relaxed);
    }
}

// Prevents floor spray/mist fans from projecting through solid walls or closed doors: returns false if blocked right at source.
static bool clipSprayToLevelWall(const float startWorld[3], fp::blood::EmittedSplat& s, uintptr_t sectorChar) noexcept {
    const float dx = s.at[0] - startWorld[0], dz = s.at[2] - startWorld[2];
    const float horiz = std::sqrt(dx * dx + dz * dz);
    const float reach = horiz + s.along * 0.85f;
    if (!std::isfinite(reach) || reach < 6.f) return true;
    __try {
        const uintptr_t lvl = levelGrid();
        if (!lvl || !levelRay || !levelRay2) return true;
        float origin[3] = {startWorld[0], startWorld[1], startWorld[2]};
        const uintptr_t playerPtr = gameAt(fp::sig::playerRoot);
        const uintptr_t root = (sectorChar && readable(sectorChar, 0x100))
                                   ? sectorChar
                                   : (playerPtr && readable(playerPtr, 8) ? *reinterpret_cast<const uintptr_t*>(playerPtr) : 0);
        const uintptr_t sec = root ? characterSector(root) : 0;
        if (sec && readable(sec, field::sector::origin + 12)) addSectorOrigin(startWorld, sec, origin);
        const float dir[3] = {horiz > 1e-3f ? dx / horiz : s.dir[0], 0.f, horiz > 1e-3f ? dz / horiz : s.dir[2]};
        const float dirLen = std::sqrt(dir[0] * dir[0] + dir[2] * dir[2]);
        if (dirLen < 1e-3f) return true;
        const float uDir[3] = {dir[0] / dirLen, 0.f, dir[2] / dirLen};
        if (levelBlocked(lvl, origin, uDir, reach) == 1) {
            float lo = 0.f, hi = reach;
            for (int step = 0; step < 6; ++step) {
                const float mid = (lo + hi) * 0.5f;
                const int b = levelBlocked(lvl, origin, uDir, mid);
                if (b < 0) return true;
                if (b == 1) hi = mid;
                else lo = mid;
            }
            if (hi < 14.f) return false; // wall right in front of strike: suppress floor mist through wall!
            const float safeDist = (std::max)(4.f, hi - 6.f);
            if (horiz > safeDist) {
                s.at[0] = startWorld[0] + uDir[0] * safeDist;
                s.at[2] = startWorld[2] + uDir[2] * safeDist;
            }
            s.along = (std::min)(s.along, (std::max)(4.f, hi - horiz));
            s.across = (std::min)(s.across, s.along);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return true;
}
static bool woundSkinBaked(uintptr_t character);            // wounds_bake.inl
static void bakeWoundSkins(gl::Api& g, fp::CueResources& r); // wounds_bake.inl, from the view-effects pass
static void bakeItemBlood(gl::Api& g, fp::CueResources& r);  // item_bake.inl, from the view-effects pass
static void itemBakeComposedJob(uintptr_t composerJob);      // item_bake.inl, from the texture composer hook
static void createItemCleanHook();                           // item_bake.inl, with the wound hooks
static bool itemBloodAdd(uintptr_t weaponPart, const float pointWorld[3], const float alongWorld[3], float halfLength, float halfWidth, float severity); // item_bake.inl
static bool itemBloodFromFloor(uintptr_t node, const float local[3], float ml); // item_bake.inl
static bool initWoundBakeResources(gl::Api& g, fp::CueResources& r); // wounds_bake.inl, warm-up precompile

// Regeneration (the Injuries addon's "injuries.mend" mark, value = seconds to close a wound
// fully): ScriptRuntime.dll's character_mark_nodes export (marks version 1).
using WoundMarkNodes = int (*)(const char*, uintptr_t*, uint32_t*, int);
using WoundMarksVersion = uint32_t (*)();
constexpr unsigned woundMendLimit = 64;
static std::atomic<WoundMarkNodes> woundMarkNodes{nullptr};
static std::atomic<int> woundMarksState{0}; // 0 unprobed, 1 ready, -1 absent
static ULONGLONG woundFadeTick = 0; // woundLock

// Looked up once, when the runtime is first there (state.inl scriptRuntime: pinned, and it may load after this
// mod; until then this is one atomic read and stays unprobed). A runtime without the export is absent for good.
static WoundMarkNodes woundMarkExport() {
    const int state = woundMarksState.load(std::memory_order_acquire);
    if (state < 0) return nullptr;
    if (state > 0) return woundMarkNodes.load(std::memory_order_relaxed);
    const HMODULE runtime = scriptRuntime();
    if (!runtime) return nullptr;
    const auto version = reinterpret_cast<WoundMarksVersion>(GetProcAddress(runtime, "character_marks_version"));
    const auto fn = reinterpret_cast<WoundMarkNodes>(GetProcAddress(runtime, "character_mark_nodes"));
    if (!version || !fn || version() != 1) {
        woundMarksState.store(-1, std::memory_order_release);
        return nullptr;
    }
    woundMarkNodes.store(fn, std::memory_order_relaxed);
    woundMarksState.store(1, std::memory_order_release);
    return fn;
}

// Looked up once, when the runtime is first there (state.inl scriptRuntime); the module is pinned, so the cached
// entry stays valid for the life of the process. Only takeHits asks, and only without the mod's own damage hook.
static CharacterHits characterHitsExport() {
    const int state = characterHitsState.load(std::memory_order_acquire);
    if (state < 0) return nullptr;
    if (state > 0) return characterHits.load(std::memory_order_relaxed);
    const HMODULE runtime = scriptRuntime();
    if (!runtime) return nullptr;
    const auto version = reinterpret_cast<CharacterHitsVersion>(GetProcAddress(runtime, "character_hits_version"));
    const auto fn = reinterpret_cast<CharacterHits>(GetProcAddress(runtime, "character_hits"));
    const uint32_t found = version ? version() : 0;
    if (!fn || (found != 1 && found != 2)) {
        characterHitsState.store(-1, std::memory_order_release);
        return nullptr;
    }
    characterHitsVersion.store(found, std::memory_order_relaxed);
    characterHits.store(fn, std::memory_order_relaxed);
    characterHitsState.store(1, std::memory_order_release);
    return fn;
}

// A world point (or, with origin false, a direction) into the pose's own frame; false for a degenerate pose.
static bool intoPose(const float* pose, const float* v, bool origin, float* out) {
    float d[3];
    for (int i = 0; i < 3; ++i) d[i] = v[i] - (origin ? pose[9 + i] : 0.f);
    for (int a = 0; a < 3; ++a) {
        const float* axis = pose + a * 3;
        const float lengthSq = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2];
        if (!std::isfinite(lengthSq) || lengthSq < 1e-8f) return false;
        out[a] = (d[0] * axis[0] + d[1] * axis[1] + d[2] * axis[2]) / lengthSq;
    }
    return std::isfinite(out[0] + out[1] + out[2]);
}

static void outOfPose(const float* pose, const float* local, bool origin, float* out) {
    for (int i = 0; i < 3; ++i)
        out[i] = (origin ? pose[9 + i] : 0.f) + local[0] * pose[i] + local[1] * pose[3 + i] + local[2] * pose[6 + i];
}

static float weaponCarriedBloodLocked(uintptr_t weaponPart) noexcept;

// Checks whether a character body part has any worn garment/armour mesh hung on it (catches 0-protection shirts/trousers!).
static bool partHasApparelMesh(uintptr_t owner, uintptr_t part) noexcept {
    if (!owner || !part) return false;
    __try {
        if (!readable(owner, field::character::sceneNode + 8) || !readable(part, field::bodyPart::meshNode + 8)) return false;
        const uintptr_t actor = *reinterpret_cast<const uintptr_t*>(owner + field::character::sceneNode);
        const uintptr_t limbMesh = *reinterpret_cast<const uintptr_t*>(part + field::bodyPart::meshNode);
        if (!actor || !readable(actor, 0x2a0)) return false;
        const int last = *reinterpret_cast<const int*>(actor + field::sceneNode::lastChild);
        const uintptr_t list = *reinterpret_cast<const uintptr_t*>(actor + field::sceneNode::children);
        if (last < 0 || last >= 512 || !readable(list, size_t(last + 1) * 8)) return false;
        for (int i = 0; i <= last; ++i) {
            const uintptr_t child = *reinterpret_cast<const uintptr_t*>(list + size_t(i) * 8);
            if (!child || child == limbMesh || !readable(child, field::sceneNode::bodyPart + 8)) continue;
            if (*reinterpret_cast<const uintptr_t*>(child + field::sceneNode::bodyPart) != part) continue;
            if (!readable(child, field::sceneNode::name + 8)) continue;
            if (std::strncmp(reinterpret_cast<const char*>(child + field::sceneNode::name), "_SKIN", 5) == 0) continue;
            return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}

// Reads a rigid body's 4 physics tetrahedron vertices transformed into its `pose` frame for radial normal calculation.
static bool readPartLocalTetra(uintptr_t part, const float* pose, float tetraLocal[4][3]) noexcept {
    if (!part || !pose) return false;
    float worldPts[12]{};
    __try {
        if (!readable(part + field::bodyPart::points, 48)) return false;
        std::memcpy(worldPts, reinterpret_cast<const void*>(part + field::bodyPart::points), 48);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    for (int k = 0; k < 4; ++k) {
        if (!intoPose(pose, worldPts + k * 3, true, tetraLocal[k])) return false;
    }
    return true;
}

// Verifies the two-way TTetraRBD <-> TSceneNode handshake (`part->meshNode->bodyPart == part`), distinguishing real
// rigid-body props/doors/shields/weapons/limbs from static `TSceneNode` wall colliders passed to `0x1590D0`.
static bool isValidRigidBodyPart(uintptr_t part) noexcept {
    if (!part) return false;
    __try {
        if (!readable(part, field::bodyPart::character + 8)) return false;
        const uintptr_t mesh = *reinterpret_cast<const uintptr_t*>(part + field::bodyPart::meshNode);
        if (!mesh || !readable(mesh, field::sceneNode::bodyPart + 8)) return false;
        return *reinterpret_cast<const uintptr_t*>(mesh + field::sceneNode::bodyPart) == part;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// True when `part` is a weapon with active weaponData (`+0x6E0`), as opposed to a shield, door, crate, or limb.
static bool isWeaponBodyPart(uintptr_t part, uint8_t& outDefaultMatId) noexcept {
    outDefaultMatId = 17; // wood haft/club/shield default
    if (!part) return false;
    __try {
        if (!readable(part, 0x6E8)) return false;
        const unsigned flags = *reinterpret_cast<const unsigned*>(part + field::bodyPart::flags);
        if (!(flags & 1u)) return false;
        const uintptr_t wd = *reinterpret_cast<const uintptr_t*>(part + 0x6E0);
        if (!wd || !readable(wd, 0x38)) return false;
        const float sl = *reinterpret_cast<const float*>(wd + 0x2C);
        const float cr = *reinterpret_cast<const float*>(wd + 0x30);
        const float pi = *reinterpret_cast<const float*>(wd + 0x34);
        if (!std::isfinite(sl + cr + pi) || (sl + cr + pi) < 0.04f) return false;
        if (sl > 0.06f || pi > 0.06f || cr > 0.28f) outDefaultMatId = 16; // steel blade / iron mace head
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// True when the hit left a wound or surface impact mark (a new mark, or an existing one deepened).
static bool addWound(const CharacterHitRecord& h,
                     const float* types = nullptr,
                     float kineticStepSpeed = -1.f,
                     const float* strikerWorldOrigin = nullptr,
                     bool forceWeaponSelfMark = false) {
    const float permanent = std::isfinite(h.permanent) ? h.permanent : 0.f;
    const float recoverable = std::isfinite(h.recoverable) ? h.recoverable : 0.f;
    const float kinSeverity = fp::blood::computeKineticImpactSeverity(kineticStepSpeed);
    const bool hasDamage = (permanent >= 1e-3f || recoverable >= 1e-3f);
    wd::hit(wd::add_calls);
    if (!hasDamage && kinSeverity < 0.f) return wd::reject(wd::add_rej_no_damage_no_speed);

    Wound w;
    w.openFlesh = (permanent >= 1e-3f);
    w.bloodCarry = forceWeaponSelfMark ? 0.f : weaponCarriedBloodLocked(uintptr_t(h.weapon));

    // Static dungeon wall / masonry impact (`h.part == 0` with valid world `h.point`):
    if (!h.part) {
        uintptr_t scene = 0;
        __try {
            const uintptr_t scAt = gameAt(fp::sig::currentScene);
            if (scAt && readable(scAt, sizeof(uintptr_t))) scene = *reinterpret_cast<const uintptr_t*>(scAt);
        } __except (EXCEPTION_EXECUTE_HANDLER) { scene = 0; }
        if (!scene || !std::isfinite(h.point[0] + h.point[1] + h.point[2])) return wd::reject(wd::add_rej_no_scene);
        w.part = uintptr_t(1);
        w.owner = scene;
        w.worldStatic = true;
        w.nonCharacter = true;
        w.mapTried = true;
        w.material = 26; // stone / dungeon masonry
        std::memcpy(w.local, h.point, 12);
        std::memcpy(w.along, h.direction, 12);
        std::memset(w.normal, 0, sizeof w.normal);
        if (strikerWorldOrigin && std::isfinite(strikerWorldOrigin[0] + strikerWorldOrigin[1] + strikerWorldOrigin[2])) {
            const float hx = strikerWorldOrigin[0] - h.point[0], hz = strikerWorldOrigin[2] - h.point[2];
            const float hSq = hx * hx + hz * hz;
            if (std::isfinite(hSq) && hSq > 4.f) {
                const float invH = 1.f / std::sqrt(hSq);
                w.normal[0] = hx * invH;
                w.normal[1] = 0.f;
                w.normal[2] = hz * invH;
            }
        }
        if (fp::blood::strikeIsOnFloor(h.point, strikerWorldOrigin, h.direction)) { w.normal[0] = 0.f; w.normal[1] = 1.f; w.normal[2] = 0.f; }
        w.kind = (h.kind >= woundCut && h.kind <= woundThrust) ? uint8_t(h.kind) : woundCut;
        w.severity = kinSeverity > 0.f ? kinSeverity : 0.48f;
        w.wet = w.bloodCarry > 0.05f ? 0.85f : 0.f;
        w.born = GetTickCount64();
        w.seed = float((h.serial * 2654435761u) >> 8) / float(1u << 24);
        fp::blood::finalizeTangentBasis(w.normal, w.along, w.seed);
    } else {
        w.part = uintptr_t(h.part);
        float healthMax = 1.f;
        int32_t rawIdx = -1;
        unsigned partFlags = 0;
        uintptr_t partChar = 0;
        __try {
            if (!isValidRigidBodyPart(w.part) || !readable(w.part, field::bodyPart::index + 4)) return wd::reject(wd::add_rej_bad_part);
            w.owner = *(const uintptr_t*)(w.part + field::bodyPart::rootPart);
            partFlags = *(const unsigned*)(w.part + field::bodyPart::flags);
            partChar = *(const uintptr_t*)(w.part + field::bodyPart::character);
            rawIdx = *(const int32_t*)(w.part + field::bodyPart::index);
            if (h.victim && readable(uintptr_t(h.victim), field::character::healthMax + 4))
                healthMax = *(const float*)(uintptr_t(h.victim) + field::character::healthMax);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            woundFaults.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        if (!w.owner) w.owner = w.part;
        // True skeletal character limbs carry bodyPart::flags bit 0x2000 and non-null bodyPart::character == rootPart:
        const bool isCharLimb = !forceWeaponSelfMark && ((partFlags & 0x2000u) != 0) && partChar != 0 &&
                                w.owner == partChar && (rawIdx >= 0 && rawIdx < 18) &&
                                (!h.victim || w.owner == uintptr_t(h.victim));
        if (h.victim && !isCharLimb) return wd::reject(wd::add_rej_not_limb);
        if (!intoPose(h.pose, h.point, true, w.local)) return wd::reject(wd::add_rej_pose);
        if (!intoPose(h.pose, h.direction, false, w.along)) memset(w.along, 0, sizeof w.along);

        if (isCharLimb) {
            w.partIndex = int8_t(rawIdx);
            __try {
                if (readable(w.part, field::bodyPart::armourOuter + 24))
                    w.material = fp::blood::classifyPartGarmentMaterial(
                        reinterpret_cast<const float*>(w.part + field::bodyPart::armour),
                        reinterpret_cast<const float*>(w.part + field::bodyPart::armourOuter));
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
            if (w.material == 0 && partHasApparelMesh(w.owner, w.part)) w.material = 1;
        } else {
            // Non-character rigid body (held/parried weapon, shield, wooden door, crate, barrel, table, loose armour):
            w.nonCharacter = true;
            w.partIndex = -1;
            w.mapTried = true;
            uint8_t weapMat = 17;
            const bool isWeap = isWeaponBodyPart(w.part, weapMat);
            w.weaponSurface = forceWeaponSelfMark || isWeap;
            w.material = isWeap ? weapMat : 17; // overridden per-texel by woundMask (`s->heldNodes` / `s->objects`)!
        }

        // Preserve true weapon kind (`cut` scratch/slit/splinter, `thrust` puncture/pit, `crush` dent/scuff) whenever
        // hitting armour, clothing, shields, weapons, or props; only bare unarmoured skin with `permanent == 0` becomes a bruise!
        const uint8_t weaponKind = (h.kind >= woundCut && h.kind <= woundThrust) ? uint8_t(h.kind) : woundCut;
        w.kind = (!w.openFlesh && isCharLimb && w.material == 0) ? woundCrush : weaponKind;
        if (!w.openFlesh && w.material != 0) w.mapTried = true; // dry gear scratches never bake onto bare _SKIN underneath!

        uintptr_t player = 0;
        __try {
            const uintptr_t pr = gameAt(fp::sig::playerRoot);
            if (pr && readable(pr, sizeof(uintptr_t))) player = *reinterpret_cast<const uintptr_t*>(pr);
        } __except (EXCEPTION_EXECUTE_HANDLER) { player = 0; }
        if (player && isCharLimb && w.owner == player && hasDamage) {
            const float flash = std::clamp(0.4f + permanent * 3.0f, 0.4f, 1.0f);
            float curFlash = playerDamageFlash.load(std::memory_order_relaxed);
            while (flash > curFlash && !playerDamageFlash.compare_exchange_weak(curFlash, flash, std::memory_order_relaxed)) {}

            float dirWorld[3]{};
            outOfPose(h.pose, h.direction, false, dirWorld);
            float lenSq = dirWorld[0] * dirWorld[0] + dirWorld[1] * dirWorld[1] + dirWorld[2] * dirWorld[2];
            if (lenSq < 1e-4f) {
                dirWorld[0] = 0.f; dirWorld[1] = 0.4f; dirWorld[2] = 1.0f;
                lenSq = 1.16f;
            }
            const float invLen = 1.0f / std::sqrt(lenSq);
            dirWorld[0] *= invLen; dirWorld[1] *= invLen; dirWorld[2] *= invLen;

            const float reaction = stereoLive.load() ? 0.f : float(std::clamp(hitReactionPercent.load(), 0, 100)) / 100.f;
            const float impulse = std::clamp(permanent * 0.20f + recoverable * 0.10f, 0.02f, 0.08f) * reaction;
            fp::impactAdd(cameraImpactPendingPitch, (-dirWorld[1] * 0.6f + dirWorld[2] * 0.4f) * impulse, cameraImpactTurnLimit);
            fp::impactAdd(cameraImpactPendingYaw, dirWorld[0] * impulse * 0.8f, cameraImpactTurnLimit);
            fp::impactAdd(cameraImpactPendingRoll, -dirWorld[0] * impulse * 0.35f, cameraImpactRollLimit);
        }
        if (!std::isfinite(healthMax) || healthMax < 0.05f) healthMax = 1.f;
        w.severity = hasDamage ? fp::blood::computeHitSeverity(recoverable, permanent, healthMax)
                               : (kinSeverity > 0.f ? kinSeverity : 0.45f);
        if (kinSeverity > 0.f && !w.openFlesh) w.severity = (std::max)(w.severity, kinSeverity);
        w.wet = (w.openFlesh || w.bloodCarry > 0.05f) ? 1.f : 0.f;
        if (isCharLimb && fp::blood::shouldSplitHeadSkin(w.partIndex, w.material, w.kind, recoverable, permanent)) {
            w.run = 3.2f + 7.5f * w.severity;
            w.wet = 1.f;
            w.openFlesh = true;
        }
        w.born = GetTickCount64();
        w.seed = float((h.serial * 2654435761u) >> 8) / float(1u << 24);
        if (isCharLimb) {
            float tetraLocal[4][3]{};
            const bool hasTetra = readPartLocalTetra(w.part, h.pose, tetraLocal);
            fp::blood::computeLimbRadialBasis(w.local, hasTetra ? tetraLocal : nullptr, w.normal, w.along, w.seed);
        } else {
            float toStrikerLocal[3]{}, negDirLocal[3] = {-w.along[0], -w.along[1], -w.along[2]};
            bool hasToStriker = false;
            if (strikerWorldOrigin && std::isfinite(strikerWorldOrigin[0] + strikerWorldOrigin[1] + strikerWorldOrigin[2])) {
                const float toStrikerW[3] = {strikerWorldOrigin[0] - h.point[0],
                                             strikerWorldOrigin[1] - h.point[1],
                                             strikerWorldOrigin[2] - h.point[2]};
                hasToStriker = intoPose(h.pose, toStrikerW, false, toStrikerLocal);
            }
            fp::blood::computeSurfaceImpactBasis(hasToStriker ? toStrikerLocal : nullptr, negDirLocal,
                                                 w.weaponSurface, w.normal, w.along, w.seed);
        }
        if (w.openFlesh && w.kind != woundCrush && w.severity > 0.78f) {
            w.spurts = 8;
            w.spurt = 0.25f;
        }
    }
    const uint8_t kind = w.kind;
    if (w.weaponSurface) {
        // Compact, razor-sharp edge nicks, blade scratches, and impact scuffs tailored to narrow weapon geometry:
        switch (kind) {
        // Steel is not flesh. A hard contact leaves an edge nick 1 to 2 mm wide or a hairline scratch 1 to 4 cm long,
        // not a gash (these were 12 cm by 1 cm, drawn like a cut in a body).
        case woundCut: w.halfLength = 0.5f + 1.5f * w.severity; w.halfWidth = 0.05f + 0.07f * w.severity; break;
        case woundThrust: w.halfLength = 0.25f + 0.25f * w.severity; w.halfWidth = 0.10f + 0.10f * w.severity; break;
        default: w.halfLength = 0.6f + 1.0f * w.severity; w.halfWidth = 0.f; break;
        }
    } else if (w.worldStatic) {
        // Steel on stone: a pale scratch 3 to 11 cm long and 2 to 4 mm wide, or a chip. Not a gash (it was up to 1.7 cm wide).
        switch (kind) {
        case woundCut: w.halfLength = 1.5f + 4.f * w.severity; w.halfWidth = 0.08f + 0.12f * w.severity; break;
        case woundThrust: w.halfLength = 0.4f + 0.4f * w.severity; w.halfWidth = 0.25f + 0.2f * w.severity; break;
        default: w.halfLength = 2.f + 3.f * w.severity; w.halfWidth = 0.f; break;
        }
    } else {
        switch (kind) {
        case woundCut: w.halfLength = 4.f + 7.f * w.severity; w.halfWidth = 0.35f + 0.5f * w.severity; break;
        case woundThrust: w.halfLength = 1.f + 0.8f * w.severity; w.halfWidth = 0.6f + 0.4f * w.severity; break;
        default: w.halfLength = 3.f + 4.f * w.severity; w.halfWidth = 0.f; break;
        }
    }
    if (types && !w.weaponSurface) {
        const float value = types[kind == woundCut ? 0 : kind == woundCrush ? 1 : 2];
        if (value >= 0.f && std::isfinite(value)) {
            const float scale = 0.85f + 0.15f * std::clamp(value / 0.5f, 0.f, 1.6f);
            if (kind == woundCut) w.halfLength *= scale;
            else if (kind == woundThrust) w.halfWidth *= scale;
            else w.halfLength *= scale;
        }
    }
    // Merge nearby marks of the same kind (refreshing scar/fade/wet/blood/material) without letting spatters evict real cuts!
    unsigned onPart = 0, oldest = woundLimit;
    for (unsigned i = 0; i < woundLimit; ++i) {
        Wound& e = woundStore[i];
        if (e.part != w.part || e.owner != w.owner || e.kind == woundSpatter) continue;
        const float dx = e.local[0] - w.local[0], dy = e.local[1] - w.local[1], dz = e.local[2] - w.local[2];
        if (e.kind == w.kind && dx * dx + dy * dy + dz * dz < woundMergeCm * woundMergeCm) {
            if (e.mapped) ++woundSkinVersion;
            e.severity = (std::min)(e.severity + 0.5f * w.severity, 1.f);
            e.halfLength = (std::max)(e.halfLength, w.halfLength);
            e.halfWidth = (std::max)(e.halfWidth, w.halfWidth);
            e.run = (std::max)(e.run, w.run);
            e.scar = 0.f;
            e.fade = 1.f;
            e.openFlesh = e.openFlesh || w.openFlesh;
            e.bloodCarry = (std::max)(e.bloodCarry, w.bloodCarry);
            e.wet = (std::max)(e.wet, w.wet);
            e.material = w.material;
            if (w.spurts > e.spurts) { e.spurts = w.spurts; e.spurt = 0.25f; }
            if (e.openFlesh && e.material == 0 && !e.nonCharacter && !e.mapped) e.mapTried = false;
            e.born = w.born;
            wd::hit(wd::add_merged);
            return true;
        }
        ++onPart;
        if (oldest == woundLimit || e.born < woundStore[oldest].born) oldest = i;
    }
    const unsigned capOnPart = w.worldStatic ? 32u : (w.weaponSurface ? 6u : woundsPerPart);
    fp::blood::WoundSlotMeta slotMeta[woundLimit]{};
    for (unsigned i = 0; i < woundLimit; ++i) {
        const Wound& e = woundStore[i];
        slotMeta[i].occupied = (e.part != 0);
        slotMeta[i].born = e.born;
        slotMeta[i].isSpatter = (e.kind == woundSpatter);
        slotMeta[i].isSurfaceMark = (e.nonCharacter || e.worldStatic);
    }
    const unsigned pick = fp::blood::selectWoundReplacementSlot(
        slotMeta, woundLimit, onPart, capOnPart, oldest, woundNext);
    Wound& replaced = woundStore[pick];
    if (replaced.part && replaced.mapped) ++woundSkinVersion;
    replaced = w.carried();
    if (w.nonCharacter && !w.worldStatic) activeNonCharWounds.fetch_add(1, std::memory_order_relaxed);
    woundsTaken.fetch_add(1, std::memory_order_relaxed);
    const unsigned markClass = wd::markClass(w.worldStatic, w.weaponSurface, w.nonCharacter, false, w.openFlesh);
    wd::hit(markClass == 5 ? wd::add_new_static : markClass == 4 ? wd::add_new_weapon_self : markClass == 3 ? wd::add_new_rigid : wd::add_new_limb);
    wd::event("mark class=%s kind=%u mat=%u part=%d sev=%.2f half_len=%.1f half_w=%.2f blood_carry=%.2f step=%.2f cms=%.0f perm=%.3f rec=%.3f at=%.0f,%.0f,%.0f",
              wd::markClassNames[markClass], unsigned(w.kind), unsigned(w.material), int(w.partIndex), double(w.severity), double(w.halfLength),
              double(w.halfWidth), double(w.bloodCarry), double(kineticStepSpeed), double(fp::blood::stepSpeedToCmPerSec((std::max)(kineticStepSpeed, 0.f))),
              double(permanent), double(recoverable), double(h.point[0]), double(h.point[1]), double(h.point[2]));
    return true;
}

#include "game_blood.inl"
#include "blood_field.inl"
// Projects flung cast-off or arterial spray onto nearby character body parts (skin, cloth, or armour) in part-local space.
// Caller holds woundLock.
static bool tryAddCharacterSpatter(uintptr_t excludeOwner, const float start[3], const float end[3],
                                   const float dir3[3], float maxFraction, float acrossCm, float alongCm,
                                   uint32_t salt, uintptr_t priorityOwner = 0) {
    if (!(maxFraction > 0.04f)) return false;
    uintptr_t candidates[48]{};
    unsigned candCount = 0;
    auto addCand = [&](uintptr_t c) {
        if (!c || c == excludeOwner || candCount >= 48) return;
        for (unsigned i = 0; i < candCount; ++i)
            if (candidates[i] == c) return;
        candidates[candCount++] = c;
    };
    addCand(priorityOwner);
    __try {
        const uintptr_t pr = base ? gameAt(fp::sig::playerRoot) : 0;
        if (pr && readable(pr, sizeof(uintptr_t))) addCand(*reinterpret_cast<const uintptr_t*>(pr));
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    for (unsigned i = 0; i < 32; ++i) addCand(woundRecentChars[i].load(std::memory_order_relaxed));
    for (const Wound& w : woundStore)
        if (w.part && w.owner && !w.nonCharacter) addCand(w.owner);

    uintptr_t bestPart = 0, bestOwner = 0;
    float bestPose[12]{}, bestHit[3]{}, bestT = maxFraction;
    for (unsigned ci = 0; ci < candCount; ++ci) {
        const uintptr_t root = candidates[ci];
        __try {
            if (!readable(root, 0x1300)) continue;
            const int pCount = *reinterpret_cast<const int*>(root + field::character::partCount);
            const uintptr_t parts = *reinterpret_cast<const uintptr_t*>(root + field::character::parts);
            if (pCount < 1 || pCount > 32 || !readable(parts, size_t(pCount) * 8)) continue;
            for (int pi = 0; pi < pCount; ++pi) {
                const uintptr_t part = *reinterpret_cast<const uintptr_t*>(parts + size_t(pi) * 8);
                if (!part || !readable(part, field::bodyPart::rootPart + 8)) continue;
                if (*reinterpret_cast<const uintptr_t*>(part + field::bodyPart::rootPart) != root) continue;
                float pose[12];
                std::memcpy(pose, reinterpret_cast<const void*>(part + field::bodyPart::pose), sizeof pose);
                int pIdx = pi;
                if (readable(part, field::bodyPart::index + sizeof(int)))
                    pIdx = *reinterpret_cast<const int*>(part + field::bodyPart::index);
                const float radius = fp::blood::spatterSphereRadiusForPart(pIdx);
                float tHit = 0.f, hitPt[3]{};
                if (fp::blood::segmentHitsBodySphere(start, end, pose + 9, radius, bestT, tHit, hitPt)) {
                    bestT = tHit;
                    bestPart = part;
                    bestOwner = root;
                    std::memcpy(bestPose, pose, sizeof bestPose);
                    std::memcpy(bestHit, hitPt, sizeof bestHit);
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (!bestPart) return false;
    // On the mesh, by the game's own blood (game_blood.inl): a stain of 10 cm and more round where the drop landed.
    if (gameBloodOn()) { gameBloodQueue(bestOwner, bestPart, bestHit, 10.f + 2.f * acrossCm); return true; }

    Wound w{};
    w.part = bestPart;
    w.owner = bestOwner;
    if (!intoPose(bestPose, bestHit, true, w.local)) return false;
    if (!intoPose(bestPose, dir3, false, w.along)) std::memset(w.along, 0, sizeof w.along);
    w.kind = woundSpatter;
    w.openFlesh = false;
    w.bloodCarry = 1.f;
    w.mapped = false;
    w.born = GetTickCount64();
    w.wet = 1.f;
    w.fade = 1.f;
    w.seed = float(((salt * 2654435761u) >> 8) & 0xFFFFFFu) / float(1u << 24);
    w.severity = std::clamp(0.35f + acrossCm * 0.14f, 0.35f, 1.0f);
    w.halfWidth = std::clamp(acrossCm * 0.85f, 0.45f, 3.4f);
    w.halfLength = std::clamp(alongCm * 0.48f, w.halfWidth * 1.15f, 10.5f);
    w.run = acrossCm > 2.2f ? std::clamp((acrossCm - 2.0f) * 1.4f, 0.f, 4.5f) : 0.f;
    __try {
        const int idx = *reinterpret_cast<const int*>(w.part + field::bodyPart::index);
        w.partIndex = int8_t(idx >= 0 && idx < 18 ? idx : -1);
        if (readable(w.part, field::bodyPart::armourOuter + 24))
            w.material = fp::blood::classifyPartGarmentMaterial(
                reinterpret_cast<const float*>(w.part + field::bodyPart::armour),
                reinterpret_cast<const float*>(w.part + field::bodyPart::armourOuter));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        w.partIndex = -1;
    }
    if (w.material == 0 && partHasApparelMesh(w.owner, w.part)) w.material = 1;
    // Only bake spatters into `_SKIN` when the struck limb is actually bare skin (`w.material == 0`)!
    w.mapTried = (w.material != 0);
    {
        float tetraLocal[4][3]{};
        const bool hasTetra = readPartLocalTetra(w.part, bestPose, tetraLocal);
        fp::blood::computeLimbRadialBasis(w.local, hasTetra ? tetraLocal : nullptr, w.normal, w.along, w.seed);
    }

    // Only spatters that truly overlap (< 5 cm) join; a part with 8 spatters gives up its oldest one (mark_record.h).
    const fp::mark::Place place = spatterPlaceFor(w, 5.f, 8);
    if (place.join) {
        Wound& e = woundStore[place.slot];
        if (e.mapped) ++woundSkinVersion;
        e.severity = (std::min)(e.severity + 0.45f * w.severity, 1.f);
        e.halfLength = (std::max)(e.halfLength, w.halfLength);
        e.halfWidth = (std::max)(e.halfWidth, w.halfWidth);
        e.run = (std::max)(e.run, w.run);
        e.material = w.material;
        e.wet = 1.f;
        e.fade = 1.f;
        e.born = w.born;
        return true;
    }
    const unsigned pick = place.slot;
    if (pick == woundLimit) return false;
    Wound& replaced = woundStore[pick];
    if (replaced.part && replaced.mapped) ++woundSkinVersion;
    replaced = w.carried();
    return true;
}

// Weapon blood: TWeaponBlood (0x4F0870, AddBlood 0x1007C0, stain pass 0x100820) holds 0x18-byte records (+0 node,
// +8 amount 0..1); drips and cast-off drain [Wounds] BladeDrainPerDrop (default 0.01) from the mesh's blade box.
constexpr unsigned bloodWeaponLimit = 16, bloodSpotsPerWeapon = 4;
constexpr float weaponDropsPerAmount = 1.4f, weaponRunSpeed = 6.f, weaponDrainDefault = 0.01f;
static float weaponDrainPerDrop() {
    static float drain = weaponDrainDefault;
    static ULONGLONG readAt = 0;
    const ULONGLONG now = GetTickCount64();
    if (settingsPath[0] && now - readAt > 2000) {
        readAt = now;
        wchar_t text[32]{};
        GetPrivateProfileStringW(L"Wounds", L"BladeDrainPerDrop", L"", text, 32, settingsPath);
        const float value = text[0] ? float(_wtof(text)) : weaponDrainDefault;
        drain = std::isfinite(value) ? std::clamp(value, 0.f, 0.2f) : weaponDrainDefault;
    }
    return drain;
}
struct WeaponBlood {
    uintptr_t node = 0;
    float local[bloodSpotsPerWeapon][3]{};
    float amount[bloodSpotsPerWeapon]{};
    ULONGLONG born[bloodSpotsPerWeapon]{};
    float drip[bloodSpotsPerWeapon]{};
    float lastAt[3]{};        // the mesh origin at the last reading, for the swing's speed (cast-off)
    ULONGLONG lastTick = 0;
    float castCooldown = 0.f;
    uintptr_t holder = 0;     // the character whose attack put the blood there (physicalImpact's attacker)
    fp::blood::BladeFilm film; // the free liquid that can still drip or fly off (blood_fluid.h)
};
static WeaponBlood weaponBlood[bloodWeaponLimit];
static unsigned weaponBloodNext = 0;
static std::atomic<unsigned> weaponBloodTaken{0};

static bool meshPose(uintptr_t node, float* pose) {
    if (!readable(node, field::sceneNode::renderTransform + 64)) return false;
    const float* sampled = (const float*)(node + field::sceneNode::renderTransform);
    for (int row = 0; row < 4; ++row)
        for (int axis = 0; axis < 3; ++axis) pose[row * 3 + axis] = sampled[row * 4 + axis];
    return std::isfinite(pose[9] + pose[10] + pose[11]);
}

// A hit point in a weapon mesh's own frame. The hit point (character +0xC28) and the mesh's drawn pose
// (node +0xA0) are in one frame, the parts' (PROVEN, render-assumptions.md "Coordinate space of render
// positions"), so the point goes into the pose as it is.
static bool weaponLocal(const float* pose, const float* point, float* local) {
    return intoPose(pose, point, true, local);
}

// The game's blood amount for a weapon node: its TWeaponBlood record's +8, or null when it has none.
static float* gameWeaponBloodAmount(uintptr_t node) {
    if (!layout.optionalGroupAvailable("gameWeaponBlood")) return nullptr;
    const uintptr_t at = optionalGameAt(fp::sig::weaponBloodList);
    if (!at || !readable(at, 8)) return nullptr;
    const uintptr_t list = *(const uintptr_t*)at;
    if (!readable(list, 0x18)) return nullptr;
    const int count = *(const int*)(list + 8);
    const uintptr_t records = *(const uintptr_t*)(list + 0x10);
    if (count <= 0 || count > 1024 || !readable(records, size_t(count) * 0x18)) return nullptr;
    for (int i = 0; i < count; ++i)
        if (*(const uintptr_t*)(records + size_t(i) * 0x18) == node) return (float*)(records + size_t(i) * 0x18 + 8);
    return nullptr;
}

static bool nodeUnderWeapon(uintptr_t child, uintptr_t rootNode);
static float weaponCarriedBloodLocked(uintptr_t weaponPart) noexcept {
    if (!weaponPart) return 0.f;
    float best = 0.f;
    __try {
        if (!readable(weaponPart, field::bodyPart::meshNode + 8)) return 0.f;
        const uintptr_t node = *reinterpret_cast<const uintptr_t*>(weaponPart + field::bodyPart::meshNode);
        if (!node) return 0.f;
        // Only liquid blood wipes off onto what the weapon strikes: half a millilitre and more is a full smear.
        // It was the stain amount, which never goes below 0.26, so a blade with old dry blood put a red
        // smear on each wall, shield, and armour plate that it struck.
        for (const WeaponBlood& wb : weaponBlood)
            if (wb.node == node || nodeUnderWeapon(wb.node, node))
                best = (std::max)(best, std::clamp((wb.film.freeMl + wb.film.dripMl) / 0.5f, 0.f, 1.f));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0.f;
    }
    return std::clamp(best * 0.85f, 0.f, 0.90f);
}

// Every node the game's TWeaponBlood holds with blood (amount above the stain pass's 0.01), into our table.
static void takeGameWeaponBlood() {
    if (!layout.optionalGroupAvailable("gameWeaponBlood")) return;
    const uintptr_t at = optionalGameAt(fp::sig::weaponBloodList);
    if (!at || !readable(at, 8)) return;
    const uintptr_t list = *(const uintptr_t*)at;
    if (!readable(list, 0x18)) return;
    const int count = *(const int*)(list + 8);
    const uintptr_t records = *(const uintptr_t*)(list + 0x10);
    if (count <= 0 || count > 1024 || !readable(records, size_t(count) * 0x18)) return;
    for (int i = 0; i < count; ++i) {
        const uintptr_t node = *(const uintptr_t*)(records + size_t(i) * 0x18);
        const float amount = *(const float*)(records + size_t(i) * 0x18 + 8);
        if (!node || !(amount > 0.01f)) continue;
        bool known = false;
        for (const WeaponBlood& w : weaponBlood) known = known || w.node == node;
        if (known) continue;
        WeaponBlood& entry = weaponBlood[weaponBloodNext];
        weaponBloodNext = (weaponBloodNext + 1) % bloodWeaponLimit;
        entry = {};
        entry.node = node;
    }
}

static fp::blood::WeaponBox readWeaponBox(uintptr_t node) {
    if (!readable(node, 0x40)) return fp::blood::resolveWeaponBox(nullptr, nullptr);
    return fp::blood::resolveWeaponBox(reinterpret_cast<const float*>(node + 0x10),
                                       reinterpret_cast<const float*>(node + 0x30));
}
static bool nodeUnderWeapon(uintptr_t child, uintptr_t rootNode) {
    for (int depth = 0; child && rootNode && depth < 4; ++depth) {
        if (child == rootNode) return true;
        if (!readable(child, field::sceneNode::parent + 8)) break;
        const uintptr_t p = *(const uintptr_t*)(child + field::sceneNode::parent);
        if (p == child) break;
        child = p;
    }
    return false;
}
static uintptr_t bloodChildOfWeapon(uintptr_t rootNode) {
    if (!rootNode) return 0;
    for (const WeaponBlood& w : weaponBlood)
        if (w.node && nodeUnderWeapon(w.node, rootNode)) return w.node;
    return rootNode;
}
// The character carrying a weapon node (matching child blade nodes via sceneNode::parent), or 0.
static uintptr_t weaponHolderOf(uintptr_t node) {
    const uintptr_t world = *(const uintptr_t*)gameAt(fp::sig::world);
    if (!readable(world, field::worldObject::characters + 8)) return 0;
    const uintptr_t roster = *(const uintptr_t*)(world + field::worldObject::characters);
    if (!readable(roster, field::list::items + 8)) return 0;
    const int characters = *(const int*)(roster + field::list::count);
    const uintptr_t entries = *(const uintptr_t*)(roster + field::list::items);
    if (characters <= 0 || characters > 4096 || !readable(entries, size_t(characters) * 8)) return 0;
    for (int i = 0; i < characters; ++i) {
        const uintptr_t character = *(const uintptr_t*)(entries + size_t(i) * 8);
        if (!character || !readable(character, field::character::weapons + 16)) continue;
        const int count = std::clamp(*(const int*)(character + field::character::weaponCount), 0, 2);
        for (int k = 0; k < count; ++k) {
            const uintptr_t weapon = *(const uintptr_t*)(character + field::character::weapons + size_t(k) * 8);
            if (readable(weapon, field::bodyPart::meshNode + 8) &&
                nodeUnderWeapon(node, *(const uintptr_t*)(weapon + field::bodyPart::meshNode)))
                return character;
        }
    }
    return 0;
}

static uintptr_t strikingWeaponNode(const CharacterHitRecord& h) {
    if (h.weapon && readable(uintptr_t(h.weapon), field::bodyPart::meshNode + 8)) {
        const uintptr_t node = bloodChildOfWeapon(*(const uintptr_t*)(uintptr_t(h.weapon) + field::bodyPart::meshNode));
        if (node && readable(node, field::sceneNode::renderTransform + 64)) return node;
    }
    const uintptr_t world = *(const uintptr_t*)gameAt(fp::sig::world);
    if (!readable(world, field::worldObject::characters + 8)) return 0;
    const uintptr_t roster = *(const uintptr_t*)(world + field::worldObject::characters);
    if (!readable(roster, field::list::items + 8)) return 0;
    const int characters = *(const int*)(roster + field::list::count);
    const uintptr_t entries = *(const uintptr_t*)(roster + field::list::items);
    if (characters <= 0 || characters > 4096 || !readable(entries, size_t(characters) * 8)) return 0;
    uintptr_t best = 0;
    float bestDistance = 24.f;
    for (int i = 0; i < characters; ++i) {
        const uintptr_t character = *(const uintptr_t*)(entries + size_t(i) * 8);
        if (!character || character == uintptr_t(h.victim) || !readable(character, field::character::impactWeapon + 8) ||
            !readable(character, field::character::weapons + 16))
            continue;
        if (*(const int*)(character + field::character::impactKind) &&
            *(const uintptr_t*)(character + field::character::impactTarget) == uintptr_t(h.part)) {
            const uintptr_t weapon = *(const uintptr_t*)(character + field::character::impactWeapon);
            if (readable(weapon, field::bodyPart::meshNode + 8))
                return bloodChildOfWeapon(*(const uintptr_t*)(weapon + field::bodyPart::meshNode));
        }
        const int count = std::clamp(*(const int*)(character + field::character::weaponCount), 0, 2);
        for (int k = 0; k < count; ++k) {
            const uintptr_t weapon = *(const uintptr_t*)(character + field::character::weapons + size_t(k) * 8);
            if (!readable(weapon, field::bodyPart::meshNode + 8)) continue;
            const uintptr_t node = bloodChildOfWeapon(*(const uintptr_t*)(weapon + field::bodyPart::meshNode));
            float pose[12], local[3];
            if (!meshPose(node, pose) || !weaponLocal(pose, h.point, local)) continue;
            const fp::blood::WeaponBox box = readWeaponBox(node);
            const int L = box.longAxis, A = (L + 1) % 3, B = (L + 2) % 3;
            if (std::fabs(local[L] - box.centre[L]) > box.half[L] + 25.f) continue;
            const float da = local[A] - box.centre[A], db = local[B] - box.centre[B];
            const float off = std::sqrt(da * da + db * db);
            if (off < bestDistance) { bestDistance = off; best = node; }
        }
    }
    return best;
}

static void addWeaponBlood(const CharacterHitRecord& h) {
    const float permanent = std::isfinite(h.permanent) ? h.permanent : 0.f;
    if (permanent < 1e-3f) return; // any blow that drew permanent blood (including spiked clubs/maces)
    uintptr_t node = 0;
    float pose[12], local[3];
    __try {
        takeGameWeaponBlood();
        node = strikingWeaponNode(h);
        if (!node || !meshPose(node, pose) || !weaponLocal(pose, h.point, local)) return;
        fp::blood::clampSpotToWeaponBox(readWeaponBox(node), local);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        woundFaults.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    WeaponBlood* entry = nullptr;
    for (WeaponBlood& w : weaponBlood)
        if (w.node == node) entry = &w;
    if (!entry) {
        entry = &weaponBlood[weaponBloodNext];
        weaponBloodNext = (weaponBloodNext + 1) % bloodWeaponLimit;
        *entry = {};
        entry->node = node;
        entry->holder = currentImpactAttacker;
    }
    {   // This hit's blood as free liquid on the blade (blood_fluid.h): drips and cast-off come from it.
        const float wetMl = fp::blood::bladeFilmAddHit(entry->film, permanent, fp::blood::bladeFaceAreaCm2(readWeaponBox(node).half));
        wd::hit(wd::blade_blood_added);
        wd::event("blade_hit node=%llx perm=%.3f added_ml=%.3f free_ml=%.3f", (unsigned long long)node, double(permanent), double(wetMl), double(entry->film.freeMl));
    }
    const ULONGLONG now = GetTickCount64();
    // A new spot near an old one adds to it; else it takes the weakest slot.
    unsigned slot = 0;
    for (unsigned k = 0; k < bloodSpotsPerWeapon; ++k) {
        const float dx = entry->local[k][0] - local[0], dy = entry->local[k][1] - local[1], dz = entry->local[k][2] - local[2];
        if (entry->amount[k] > 0.f && dx * dx + dy * dy + dz * dz < 9.f) {
            slot = k;
            break;
        }
        if (entry->amount[k] < entry->amount[slot]) slot = k;
    }
    memcpy(entry->local[slot], local, sizeof local);
    entry->amount[slot] = (std::min)(entry->amount[slot] + 0.4f + 0.6f * (std::min)(permanent * 4.f, 1.f), 1.f);
    entry->born[slot] = now;
    weaponBloodTaken.fetch_add(1, std::memory_order_relaxed);
}

#include "blood_contact.inl"
static void emitImpactSpatter(const CharacterHitRecord& r, uintptr_t attacker = 0, bool splitHead = false);

// The fallback intake: hits from the runtime's character_hits export, for a game build where the mod's own
// damage hook could not be made (createWoundHooks: the "wounds" group withheld, or the damage routine's first
// bytes differ) and ScriptRuntime.dll is loaded. With the hook, or without the runtime, it does nothing.
static void takeHits() {
    if (originalBodyDamage) return;
    const CharacterHits fn = characterHitsExport();
    if (!fn) return;
    // Version 1 records are 0x70 bytes apart; they are read into raw space and widened.
    const bool v1 = characterHitsVersion.load(std::memory_order_relaxed) == 1;
    const uint32_t stride = v1 ? characterHitsV1Size : uint32_t(sizeof(CharacterHitRecord));
    alignas(8) unsigned char raw[16 * sizeof(CharacterHitRecord)];
    for (int round = 0; round < 4; ++round) { // at most 64 new hits a frame
        int count = 0;
        __try { count = fn(woundSerial, reinterpret_cast<CharacterHitRecord*>(raw), 16); }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            woundFaults.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        for (int k = 0; k < (std::min)(count, 16); ++k) {
            CharacterHitRecord hit{};
            memcpy(&hit, raw + size_t(k) * stride, stride);
            if (hit.size != stride) return;
            woundSerial = hit.serial; // oldest first
            hit.kind = woundCut; // the runtime's own kind is not shown by game code: one open wound
            if (addWound(hit)) {
                addWeaponBlood(hit);
                emitImpactSpatter(hit);
            }
        }
        if (count < 16) return;
    }
}

static fp::blood::ImpactPairCooldown surfaceContactCooldowns[32]{}; // woundLock
struct WeaponWallSweepEntry {
    uintptr_t weaponPart = 0;
    float lastTip[3]{};
    ULONGLONG lastMs = 0;
};
static WeaponWallSweepEntry weaponWallSweeps[16]{}; // woundLock
static void stepWeaponWallImpactsLocked(ULONGLONG nowMs) noexcept;
#include "wound_drops.inl"
#include "blood_body.inl"

// The marks for one view: each live mark's centre and path from its part's pose now, in the native view
// space (row-major view matrix), nearest first. The part pose (+0x2A0) is in the frame of view +0x60 as it
// is (PROVEN, render-assumptions.md "Coordinate space of render positions"); so are the pools, drops and
// floor marks made from it here.
static void woundViewUniforms(const float* view, WoundUniforms& out) {
    out.count = 0;
    if (woundMarks.load(std::memory_order_relaxed) <= 0.f) return;
    struct Shown { float distanceSq, effectiveSq; float centre[3], path[3], normal[3]; unsigned index; };
    static ULONGLONG woundShownBorn[woundLimit]{}; // sticky hysteresis so wound #12/#13 never swap every frame
    Shown shown[woundLimit];
    unsigned visible = 0;
    const ULONGLONG now = GetTickCount64();
    AcquireSRWLockExclusive(&woundLock);
    takeHits();
    stepWeaponWallImpactsLocked(now);
    // Marked characters' scene nodes (character +0x18), and the seconds since the last call.
    uintptr_t mendNodes[woundMendLimit]{};
    uint32_t mendSeconds[woundMendLimit]{};
    int mendCount = 0;
    uintptr_t brokenNodes[woundMendLimit]{};
    uint32_t brokenBits[woundMendLimit]{};
    int brokenCount = 0;
    if (const WoundMarkNodes marks = woundMarkExport()) {
        __try { mendCount = marks("injuries.mend", mendNodes, mendSeconds, int(woundMendLimit)); }
        __except (EXCEPTION_EXECUTE_HANDLER) { mendCount = 0; woundFaults.fetch_add(1, std::memory_order_relaxed); }
        mendCount = std::clamp(mendCount, 0, int(woundMendLimit));
        __try { brokenCount = marks("injuries.broken", brokenNodes, brokenBits, int(woundMendLimit)); }
        __except (EXCEPTION_EXECUTE_HANDLER) { brokenCount = 0; woundFaults.fetch_add(1, std::memory_order_relaxed); }
        brokenCount = std::clamp(brokenCount, 0, int(woundMendLimit));
        woundReadLevels(marks, "injuries.burn", woundBurns, woundBurnCount);
        woundReadLevels(marks, "injuries.burnscar", woundBurnScars, woundBurnScarCount);
        woundReadLevels(marks, "injuries.severed", woundSevered, woundSeveredCount);
    }
    out.burning = woundBurnCount > 0 || woundBurnScarCount > 0;
    const float fadeDt = woundFadeTick ? (std::min)(float(now - woundFadeTick) / 1000.f, 0.5f) : 0.f;
    woundFadeTick = now;
    // Each bleeding character's open wounds share its output by their depth (severity): the game keeps one bleed
    // rate per character (character::bleed), not one per wound.
    struct BleedShare { uintptr_t owner; float total; };
    BleedShare shares[woundLimit];
    unsigned shareCount = 0;
    for (const Wound& w : woundStore) {
        if (!w.part || !w.openFlesh || w.nonCharacter || w.kind == woundCrush || w.kind == woundSpatter || w.scar > 0.3f) continue;
        unsigned k = 0;
        while (k < shareCount && shares[k].owner != w.owner) ++k;
        if (k == shareCount) shares[shareCount++] = {w.owner, 0.f};
        shares[k].total += w.severity;
    }
    uintptr_t liveScene = 0;
    __try {
        const uintptr_t scAt = gameAt(fp::sig::currentScene);
        if (scAt && readable(scAt, sizeof(uintptr_t))) liveScene = *reinterpret_cast<const uintptr_t*>(scAt);
    } __except (EXCEPTION_EXECUTE_HANDLER) { liveScene = 0; }
    unsigned nonCharLive = 0, liveByClass[6]{}, shownByClass[6]{};
    for (unsigned i = 0; i < woundLimit; ++i) {
        Wound& w = woundStore[i];
        if (!w.part) continue;
        ++liveByClass[wd::markClass(w.worldStatic, w.weaponSurface, w.nonCharacter, w.kind == woundSpatter, w.openFlesh)];
        float pose[12]{};
        float world[3]{}, path[3]{}, nrmWorld[3]{};
        unsigned ownerStateFlags = 0;
        float rawNativeBleed = 0.f, flow = 0.f, share = 0.f, ownerTotalSev = 0.f, downElapsed = -1.f;
        bool alive = true;

        if (w.worldStatic) {
            if (!liveScene || liveScene != w.owner) {
                w = {};
                woundsRetired.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            if (fadeDt > 0.f) w.wet = (std::max)(w.wet - fadeDt / woundDrySeconds, 0.f);
            std::memcpy(world, w.local, sizeof world);
            std::memcpy(path, w.along, sizeof path);
            std::memcpy(nrmWorld, w.normal, sizeof nrmWorld);
        } else if (w.nonCharacter) {
            uintptr_t owner = 0;
            bool read = false;
            __try {
                if (readable(w.part, field::bodyPart::rootPart + 8) && readable(w.part, field::bodyPart::pose + 48)) {
                    const uintptr_t rp = *(const uintptr_t*)(w.part + field::bodyPart::rootPart);
                    owner = rp ? rp : w.part;
                    memcpy(pose, (const void*)(w.part + field::bodyPart::pose), sizeof pose);
                    read = true;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                woundFaults.fetch_add(1, std::memory_order_relaxed);
            }
            if (!read || owner != w.owner) {
                w = {};
                woundsRetired.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            ++nonCharLive;
            if (fadeDt > 0.f) w.wet = (std::max)(w.wet - fadeDt / woundDrySeconds, 0.f);
            if (fadeDt > 0.f && w.kind == woundSpatter && w.wet > 0.35f && w.pool > w.run) w.run = (std::min)(w.run + fadeDt * 1.5f * w.wet, w.pool); // blood on a blade runs while it is wet
            outOfPose(pose, w.local, true, world);
            outOfPose(pose, w.along, false, path);
            outOfPose(pose, w.normal, false, nrmWorld);
        } else {
            uintptr_t owner = 0;
            bool read = false;
            __try {
                if (readable(w.part, field::bodyPart::rootPart + 8)) {
                    owner = *(const uintptr_t*)(w.part + field::bodyPart::rootPart);
                    memcpy(pose, (const void*)(w.part + field::bodyPart::pose), sizeof pose);
                    read = true;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                woundFaults.fetch_add(1, std::memory_order_relaxed);
            }
            if (!read || owner != w.owner) { // the character is gone, or the part was freed or reused
                if (w.mapped) ++woundSkinVersion;
                w = {};
                woundsRetired.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            uintptr_t ownerNode = 0;
            bool ownerGone = false;
            __try {
                alive = !fp::deadState(*(const unsigned*)(owner + field::character::stateFlags));
                if (mendCount || brokenCount) ownerNode = *(const uintptr_t*)(owner + field::character::sceneNode);
                (void)*(const volatile float*)(owner + field::character::bleed);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                ownerGone = true;
            }
            if (ownerGone) { // the character was freed while its part's memory still reads: retire, once
                if (w.mapped) ++woundSkinVersion;
                w = {};
                woundsRetired.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            if (w.kind == woundCrush) {
                bool fracture = false;
                if constexpr (unprovenRenderReads) {
                    const int bit = woundBoneBit(w.partIndex);
                    for (int k = 0; ownerNode && bit >= 0 && k < brokenCount; ++k)
                        if (brokenNodes[k] == ownerNode) fracture = ((brokenBits[k] >> bit) & 1) != 0;
                }
                if (fracture != w.fracture) {
                    w.fracture = fracture;
                    if (w.mapped) ++woundSkinVersion;
                }
            }
            if (alive && fadeDt > 0.f) {
                float mend = 0.f;
                for (int k = 0; ownerNode && k < mendCount; ++k)
                    if (mendNodes[k] == ownerNode && mendSeconds[k]) mend = float(mendSeconds[k]);
                if (w.kind == woundCrush && w.material == 0) {
                    if (!w.fracture || mend > 0.f) w.fade -= fadeDt / (mend > 0.f ? mend : woundBruiseHealSeconds);
                } else if (mend > 0.f && (w.kind == woundSpatter || !w.openFlesh)) {
                    w.fade -= fadeDt / mend;
                } else if (mend > 0.f && w.openFlesh && w.scar < 1.f) {
                    const float before = w.scar;
                    w.scar = (std::min)(w.scar + fadeDt / mend, 1.f);
                    if (w.mapped && std::floor(before * 10.f) != std::floor(w.scar * 10.f)) ++woundSkinVersion;
                }
                if (w.fade <= 0.02f) {
                    if (w.mapped) ++woundSkinVersion;
                    w = {};
                    continue;
                }
            }
            if ((w.kind == woundSpatter || !w.openFlesh) && fadeDt > 0.f) {
                w.wet = (std::max)(w.wet - fadeDt / woundDrySeconds, 0.f);
                if (w.kind == woundSpatter && w.wet > 0.35f && w.severity > 0.52f)
                    w.run = (std::min)(w.run + fadeDt * 0.7f * w.wet, 2.5f + 5.5f * w.severity);
            } else if (w.kind != woundCrush && w.openFlesh && fadeDt > 0.f) {
                __try {
                    rawNativeBleed = *(const float*)(owner + field::character::bleed);
                    ownerStateFlags = *(const unsigned*)(owner + field::character::stateFlags);
                }
                __except (EXCEPTION_EXECUTE_HANDLER) { rawNativeBleed = 0.f; ownerStateFlags = 0xA00; }
                if (!std::isfinite(rawNativeBleed)) rawNativeBleed = 0.f;
                const float bleed = woundShownBleed(owner, rawNativeBleed, ownerStateFlags, &downElapsed);
                for (unsigned k = 0; k < shareCount; ++k)
                    if (shares[k].owner == w.owner && shares[k].total > 0.f) {
                        ownerTotalSev = shares[k].total;
                        share = w.severity / shares[k].total;
                    }
                // The game's own bleed count, or the wound's ooze while it clots (blood_fluid.h woundOozeFlow), whichever is more.
                flow = w.scar > 0.3f ? 0.f : (std::max)(std::clamp(bleed / woundBleedFull, 0.f, 1.f), w.openFlesh ? fp::blood::woundOozeFlow(w.severity, float(now - w.born) * 0.001f) : 0.f);
                if ((ownerStateFlags & 0xA00u) && w.scar <= 0.3f) {
                    const auto corpsePool = fp::blood::evaluateDownedPool(true, downElapsed, rawNativeBleed, ownerTotalSev, w.severity);
                    flow = (std::max)(flow, corpsePool.flow);
                }
                if (flow > 0.02f) w.run = (std::min)(w.run + fadeDt * (0.4f + 1.6f * flow), 4.f + 14.f * w.severity);
                if (flow > 0.12f) w.drip += fadeDt * flow * 2.2f * share;
                const bool wasDry = !(w.wet > 0.f);
                w.wet = flow >= w.wet ? flow : (std::max)(w.wet - fadeDt / woundDrySeconds, flow);
                if (w.mapped && wasDry && w.wet > 0.f) ++woundSkinVersion;
            }
            outOfPose(pose, w.local, true, world);
            outOfPose(pose, w.along, false, path);
            outOfPose(pose, w.normal, false, nrmWorld);
        }
        const uintptr_t owner = w.owner;
        // Wound-driven pooling: ONLY when downed or dead (+DF4 & 0xA00) with a low open flesh wound near the floor.
        if (!w.nonCharacter && w.openFlesh && (ownerStateFlags & 0xA00u) && w.kind != woundCrush && w.kind != woundSpatter && w.scar <= 0.3f && fadeDt > 0.f) {
            const auto corpsePool = fp::blood::evaluateDownedPool(true, downElapsed, rawNativeBleed, ownerTotalSev, w.severity);
            if (corpsePool.flow > 0.025f) {
                w.pool += fadeDt * corpsePool.flow * (std::max)(share, 0.35f) * (0.45f + 0.55f * w.severity);
                w.poolTick -= fadeDt;
                if (w.poolTick <= 0.f) {
                    w.poolTick = 0.45f;
                    float floorY = world[1] - 12.f;
                    __try {
                        const float* ch = reinterpret_cast<const float*>(owner + field::character::chestPosition);
                        estimateCharacterFloorY(owner, ch[1], true, floorY);
                    } __except (EXCEPTION_EXECUTE_HANDLER) {}
                    if (world[1] - floorY < 58.f && world[1] - floorY > -15.f) {
                        float at[3] = {world[0], floorY + 2.f, world[2]};
                        float posed[3];
                        bool found = false;
                        // Sample a fixed deterministic point (w.seed, never + w.pool) so expanding pools never jump every 0.45s!
                        __try { found = gameSkinBloodAt(w.owner, w.seed, posed); } __except (EXCEPTION_EXECUTE_HANDLER) { found = false; }
                        if (found) {
                            const float dx = posed[0] - world[0], dz = posed[2] - world[2];
                            if (std::isfinite(dx + dz) && (dx * dx + dz * dz) < 42.f * 42.f) {
                                at[0] = posed[0];
                                at[2] = posed[2];
                            }
                        }
                        // The blood that this wound lost since the last tick lands under it. The floor field makes the pool.
                        floorFieldBleed(at[0], at[1], at[2], corpsePool.volumeMl - w.pooledMl);
                        w.pooledMl = (std::max)(w.pooledMl, corpsePool.volumeMl);
                    }
                }
            }
        }
        if (w.spurts && alive && flow > 0.02f && fadeDt > 0.f) {
            w.spurt -= fadeDt;
            if (w.spurt <= 0.f) {
                w.spurt = 0.8f + 0.1f * float(w.spurts % 3);
                --w.spurts;
                const float turn = w.seed * 6.2831853f;
                const float dir[3] = {std::cos(turn), 0.f, std::sin(turn)};
                const float strength = (0.4f + 0.6f * float(w.spurts) / 8.f) * (0.5f + 0.5f * flow);
                for (int k = 0; k < 6; ++k) {
                    const uint32_t spSalt = uint32_t(w.seed * 16777215.f) + uint32_t(k) * 747796405u + uint32_t(w.spurts) * 2891336453u;
                    const float hash = std::fmod(w.seed * 131.f + float(k) * 17.17f + float(w.spurts) * 3.3f, 1.f);
                    const float reach = (45.f + 195.f * strength) * (0.30f + 0.70f * float(k) / 5.f) * (0.80f + 0.4f * hash);
                    const float side = (hash - 0.5f) * 22.f;
                    const float at[3] = {world[0] + dir[0] * reach - dir[2] * side, world[1] - 0.10f * reach,
                                         world[2] + dir[2] * reach + dir[0] * side};
                    float across = 1.f, along = 4.f, thick = 0.5f;
                    uint8_t streakCls = 3, seed6 = 0;
                    fp::blood::sampleStainInto(fp::blood::StainClass::arterial, spSalt, 350.f + 550.f * strength, 0.f, across, along, thick, streakCls, seed6);
                    wd::hit(wd::drop_spurt);
                    WoundDrip& d = woundDrips[woundDripNext];
                    woundDripNext = (woundDripNext + 1) % woundDripLimit;
                    memcpy(d.from, at, sizeof d.from);
                    memcpy(d.start, world, sizeof d.start);
                    d.radius = across;
                    d.flight = 0.20f + 0.22f * reach / 200.f;
                    d.born = now;
                    d.state = 1; d.meshTested = 0;
                    d.seed6 = seed6;
                    d.streakClass = streakCls;
                    resolveFlungDrip(d, w.owner);
                    const float wallFrac = d.state == 3 ? std::clamp(d.flight / (0.20f + 0.22f * reach / 200.f), 0.05f, 1.f) : 1.f;
                    const float dir3[3] = {dir[0], -0.10f, dir[2]};
                    if (tryAddCharacterSpatter(w.owner, world, at, dir3, wallFrac, across, along, spSalt)) {
                        wd::hit(wd::drop_hit_character);
                        d = {};
                    } else if (d.state != 3) {
                        wd::hit(wd::drop_to_floor);
                        float spurtFloorY = world[1] - 95.f;
                        __try {
                            const float* ch = reinterpret_cast<const float*>(owner + field::character::chestPosition);
                            estimateCharacterFloorY(owner, ch[1], (ownerStateFlags & 0xA00u) != 0, spurtFloorY);
                        } __except (EXCEPTION_EXECUTE_HANDLER) {}
                        const float landPt[3] = {d.from[0], spurtFloorY + 2.f, d.from[2]};
                        queueSplat(landPt, dir, across, along, thick, float(spSalt % 10000u) / 10000.f, 1, d.flight);
                    }
                }
            }
        }
        if (w.drip >= 1.f && !bodyBloodTake(w.nonCharacter ? 0 : owner, w.partIndex, w.drip, ownerStateFlags, now, world, uint32_t(w.born) ^ (i * 2654435761u))) { // (blood_body.inl: it runs down the body)
            w.drip -= 1.f;
            WoundDrip& d = woundDrips[woundDripNext];
            woundDripNext = (woundDripNext + 1) % woundDripLimit;
            const uint32_t salt = uint32_t(now) * 2654435761u + i * 40503u + woundDripNext * 524287u;
            float across = 1.f, along = 1.f, thick = 0.55f;
            uint8_t streakCls = 0, seed6 = 0;
            float dripFloorY = world[1] - 95.f;
            __try {
                const float* ch = reinterpret_cast<const float*>(owner + field::character::chestPosition);
                estimateCharacterFloorY(owner, ch[1], (ownerStateFlags & 0xA00u) != 0, dripFloorY);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
            const float fallH = std::clamp(world[1] - dripFloorY, 0.f, 240.f);
            const float fallSec = std::sqrt(2.f * fallH / 981.f);
            fp::blood::sampleStainInto(fp::blood::StainClass::passiveDrop, salt, 0.f, fallH, across, along, thick, streakCls, seed6);
            wd::hit(wd::drop_from_wound);
            d.from[0] = world[0] + float(int(salt % 7) - 3) * 0.55f;
            d.from[1] = world[1];
            d.from[2] = world[2] + float(int((salt >> 8) % 7) - 3) * 0.55f;
            d.radius = across;
            d.born = now;
            memcpy(d.start, d.from, sizeof d.start);
            d.flight = fallSec;
            d.state = 0;
            d.seed6 = seed6;
            d.streakClass = streakCls;
            const float ang = float((salt >> 12) & 255u) * (6.2831853f / 256.f);
            const float dirEcc[3] = {std::cos(ang), 0.f, std::sin(ang)};
            const float landPt[3] = {d.from[0], dripFloorY + 2.f, d.from[2]};
            queueSplat(landPt, along > across * 1.15f ? dirEcc : nullptr, across, along, thick, float(salt % 10000u) / 10000.f, 0, fallSec);
        }
        Shown s{};
        {
            float* const c = s.centre;
            for (int k = 0; k < 3; ++k) c[k] = world[0] * view[k] + world[1] * view[4 + k] + world[2] * view[8 + k] + view[12 + k];
            s.distanceSq = c[0] * c[0] + c[1] * c[1] + c[2] * c[2];
            if (!std::isfinite(s.distanceSq) || !(s.distanceSq < woundReachCm * woundReachCm) || !(c[2] < 20.f)) continue;
            // Far outside the picture (more than about 65 degrees off the view axis): it cannot be seen, so it takes no place in the 40.
            const float sideReach = 2.2f * (20.f - c[2]) + 40.f;
            if (std::fabs(c[0]) > sideReach || std::fabs(c[1]) > sideReach) continue;
        }
        for (int k = 0; k < 3; ++k) {
            s.path[k] = path[0] * view[k] + path[1] * view[4 + k] + path[2] * view[8 + k];
            s.normal[k] = nrmWorld[0] * view[k] + nrmWorld[1] * view[4 + k] + nrmWorld[2] * view[8 + k];
        }
        const float pathSq = s.path[0] * s.path[0] + s.path[1] * s.path[1] + s.path[2] * s.path[2];
        if (std::isfinite(pathSq) && pathSq > 1e-8f) {
            const float inv = 1.f / std::sqrt(pathSq);
            for (float& v : s.path) v *= inv;
        } else memset(s.path, 0, sizeof s.path);
        const float nrmSq = s.normal[0] * s.normal[0] + s.normal[1] * s.normal[1] + s.normal[2] * s.normal[2];
        if (std::isfinite(nrmSq) && nrmSq > 1e-8f) {
            const float inv = 1.f / std::sqrt(nrmSq);
            for (float& v : s.normal) v *= inv;
        } else memset(s.normal, 0, sizeof s.normal);
        const float typeWeight = (w.kind == woundSpatter && !w.weaponSurface) ? 2.25f : 1.0f; // blood on a blade ranks as a wound
        s.effectiveSq = ((woundShownBorn[i] && woundShownBorn[i] == w.born) ? s.distanceSq * 0.64f : s.distanceSq) * typeWeight;
        s.index = i;
        shown[visible++] = s;
    }
    activeNonCharWounds.store(nonCharLive, std::memory_order_relaxed);
    fp::blood::ShownWoundOrderItem orderItems[woundLimit]{};
    unsigned chosenShown[woundShownLimit]{};
    for (unsigned k = 0; k < visible; ++k) {
        orderItems[k].effectiveSq = shown[k].effectiveSq;
        orderItems[k].storeIndex = k;
        orderItems[k].isSpatter = (woundStore[shown[k].index].kind == woundSpatter) && !woundStore[shown[k].index].weaponSurface;
    }
    const unsigned count = fp::blood::selectShownWoundIndices(
        orderItems, visible, woundShownLimit, unsigned(fp::blood::tune(fp::blood::Tune::spatterShown)), chosenShown);
    memset(woundShownBorn, 0, sizeof woundShownBorn);
    for (unsigned k = 0; k < count; ++k) {
        const Shown& s = shown[chosenShown[k]];
        const Wound& w = woundStore[s.index];
        woundShownBorn[s.index] = w.born;
        ++shownByClass[wd::markClass(w.worldStatic, w.weaponSurface, w.nonCharacter, w.kind == woundSpatter, w.openFlesh)];
        const float age = float(now - w.born) / 1000.f;
        const bool isSpatter = (w.kind == woundSpatter);
        const bool scarring = w.openFlesh && w.kind != woundCrush && !isSpatter && w.scar > 0.001f;
        const float aux = scarring ? (std::min)(w.scar, 1.f)
                        : w.kind == woundCrush ? (std::min)(age / woundBruiseSeconds, 1.f) : std::clamp(w.wet, 0.f, 1.f);
        const float sizeFade = isSpatter ? 1.f : w.fade;
        const float a[4] = {s.centre[0], s.centre[1], s.centre[2], w.halfLength * sizeFade * (w.fracture ? woundFractureScale : 1.f)};
        const float b[4] = {s.path[0], s.path[1], s.path[2], float(w.kind + (scarring ? 4 : 0)) + 0.98f * aux};
        const bool baked = !w.nonCharacter && w.mapped && w.bakedInSlot && woundSkinBaked(w.owner);
        const float c[4] = {w.severity * w.fade + (w.fracture ? 1.5f : 0.f), baked ? -(w.seed + 0.001f) : w.seed,
                            w.halfWidth * sizeFade, w.run * w.fade * (1.f - w.scar) * bodyBloodOldRun(w.owner, w.nonCharacter || w.worldStatic || w.kind == woundSpatter || !w.openFlesh, now)};
        memcpy(out.a[k], a, sizeof a);
        memcpy(out.b[k], b, sizeof b);
        memcpy(out.c[k], c, sizeof c);
        const float bloodLoad = (w.openFlesh || isSpatter) ? 1.f : w.bloodCarry;
        const float matPacked = fp::blood::packWoundMaterialWord(
            w.material, !w.nonCharacter && fp::blood::isShallowBonePart(w.partIndex), bloodLoad);
        const float m[4] = {matPacked, s.normal[0], s.normal[1], s.normal[2]};
        memcpy(out.m[k], m, sizeof m);
    }
    out.count = count;
    wd::publishMarks(liveByClass, shownByClass, visible, count);
    activeWoundsCount.store(visible, std::memory_order_relaxed);
    stepWeaponBloodLocked(now, fadeDt);
    woundDropUniformsLocked(view, now, out);
    // Detect scene/world reload (including Arena "NEXT FIGHT" in the same room via currentScene!) and reset all stale blood tables:
    __try {
        const uintptr_t curWorld = gameAt(fp::sig::world) ? *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::world)) : 0;
        const uintptr_t curScene = gameAt(fp::sig::currentScene) ? *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::currentScene)) : 0;
        const bool worldChanged = curWorld && bloodLastWorldPtr && curWorld != bloodLastWorldPtr;
        const bool sceneChanged = curScene && bloodLastScenePtr && curScene != bloodLastScenePtr;
        if (worldChanged || sceneChanged) {
            ++bloodWorldGen;
            ++woundSkinVersion;
            floorBloodLive.store(false, std::memory_order_relaxed);
            floorFieldLeave(); // the area's blood is kept for the player's return (blood_field.inl)
            std::memset(woundStore, 0, sizeof woundStore);
            std::memset(woundShownBorn, 0, sizeof woundShownBorn);
            std::memset(woundAfterBleeds, 0, sizeof woundAfterBleeds);
            std::memset(woundDrips, 0, sizeof woundDrips);
            std::memset(woundWallMarks, 0, sizeof woundWallMarks);
            std::memset(woundDripShownBorn, 0, sizeof woundDripShownBorn);
            std::memset(woundSplats, 0, sizeof woundSplats);
            std::memset(weaponBlood, 0, sizeof weaponBlood);
            std::memset(bloodFighterContacts, 0, sizeof bloodFighterContacts);
            std::memset(bloodWeaponSlides, 0, sizeof bloodWeaponSlides);
            std::memset(surfaceContactCooldowns, 0, sizeof surfaceContactCooldowns);
            std::memset(weaponWallSweeps, 0, sizeof weaponWallSweeps);
        }
        if (curWorld) bloodLastWorldPtr = curWorld;
        if (curScene) bloodLastScenePtr = curScene;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    out.worldGen = bloodWorldGen;
    out.floorBlood = floorBloodLive.load(std::memory_order_relaxed) || floorField.tilesUsed() > 0; // the field holds blood: the pass must run

    // Step 50 Hz floor-wetness contacts (footprints, combat pivot scuffs, limb/corpse stains & drag trails, weapon pickup)
    // before draining woundSplats into this frame's GPU uniform batch.
    stepBloodSurfaceContacts(view, now, out);
    // The marks whose flight is over land in the floor field as their volume, all of them (there is no limit
    // for each frame now). Then the liquid runs and dries for this frame.
    for (WoundSplat& q : woundSplats) {
        if (!q.active || now < q.readyAtMs) continue;
        q.active = 0;
        floorFieldLand(q);
    }
    bodyBloodStep(now);
    floorFieldStep(now);
    woundSeveredCaps(view, out);
    ReleaseSRWLockExclusive(&woundLock);
}

// The hit point (character +0xC28) is in the parts' frame, which is view +0x60's (render-assumptions.md
// "Coordinate space of render positions"): the drops and marks start from it as read.
static void emitImpactSpatter(const CharacterHitRecord& r, uintptr_t attacker, bool splitHead) {
    const float effPerm = (std::max)(r.permanent, splitHead ? 0.035f : 0.f);
    if (r.kind == woundCrush && !splitHead && effPerm < 0.05f) return;
    if (effPerm < 1e-3f) return;
    const ULONGLONG now = GetTickCount64();
    const float speed = std::sqrt(r.direction[0] * r.direction[0] +
                                  r.direction[1] * r.direction[1] +
                                  r.direction[2] * r.direction[2]);
    const float dirNorm[3] = {
        speed > 1e-3f ? r.direction[0] / speed : 0.f,
        speed > 1e-3f ? r.direction[1] / speed : -0.3f,
        speed > 1e-3f ? r.direction[2] / speed : 0.f
    };

    // 1. Immediate floor mist fan (16-24 fine 2-6 mm crimson specks in 1 GPU quad) + 2-4 varied sub-cm/mid drops:
    float floorY = r.point[1] - 95.f;
    __try {
        const uintptr_t victim = uintptr_t(r.victim);
        if (victim && readable(victim, field::character::chestPosition + 12)) {
            const float* ch = reinterpret_cast<const float*>(victim + field::character::chestPosition);
            const unsigned st = *reinterpret_cast<const unsigned*>(victim + field::character::stateFlags);
            estimateCharacterFloorY(victim, ch[1], (st & 0xA00u) != 0, floorY);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    const uint32_t spraySalt = uint32_t(now) * 2654435761u + r.serial * 747796405u;
    fp::blood::EmittedSplat spray[6]{};
    const unsigned sprayCount = fp::blood::buildImpactSpraySplats(
        r.point, dirNorm, floorY, std::clamp(effPerm * 2.5f, 0.20f, 1.0f), spraySalt, spray);
    for (unsigned si = 0; si < sprayCount; ++si) {
        if (clipSprayToLevelWall(r.point, spray[si], uintptr_t(r.victim)))
            queueEmittedSplat(spray[si], now);
    }

    // 2. Airborne 3D flung droplets for wall spatters, prop hits, and nearby character staining:
    const int count = std::clamp(int(effPerm * 14.f + speed * 0.15f) + 2, 2, 6);
    for (int k = 0; k < count; ++k) {
        WoundDrip& d = woundDrips[woundDripNext];
        woundDripNext = (woundDripNext + 1) % woundDripLimit;
        const uint32_t salt = spraySalt + uint32_t(k + 1) * 1597334677u + woundDripNext * 131071u;
        const float spreadDist = 8.f + float(salt % 34);
        const float alongDist = 30.f + float((salt >> 4) % 95) + (std::min)(speed * 8.f, 190.f);
        const float lateralX = float(int((salt >> 8) % 17) - 8) / 8.f;
        const float lateralZ = float(int((salt >> 12) % 17) - 8) / 8.f;
        float across = 0.5f, along = 3.f, thick = 0.4f;
        uint8_t streakCls = 3, seed6 = 0;
        // `speed` is the weapon's motion in cm a physics step: the stain takes it in cm a second.
        fp::blood::sampleStainInto(fp::blood::StainClass::impact, salt, fp::blood::stepSpeedToCmPerSec(speed), 0.f, across, along, thick, streakCls, seed6);
        wd::hit(wd::drop_impact);
        const float at[3] = {
            r.point[0] + dirNorm[0] * alongDist + lateralX * spreadDist,
            r.point[1] + dirNorm[1] * alongDist * 0.45f,
            r.point[2] + dirNorm[2] * alongDist + lateralZ * spreadDist
        };
        std::memcpy(d.from, at, sizeof d.from);
        d.radius = across;
        d.born = now;
        std::memcpy(d.start, r.point, sizeof d.start);
        const float baseFlight = 0.14f + 0.16f * float((salt >> 20) % 10) / 10.f;
        d.flight = baseFlight;
        d.state = 1; d.meshTested = 0;
        d.seed6 = seed6;
        d.streakClass = streakCls;
        resolveFlungDrip(d, uintptr_t(r.victim));
        const float wallFrac = d.state == 3 ? std::clamp(d.flight / baseFlight, 0.05f, 1.f) : 1.f;
        if (tryAddCharacterSpatter(uintptr_t(r.victim), r.point, at, dirNorm, wallFrac, across, along, salt, attacker)) {
            wd::hit(wd::drop_hit_character);
            d = {};
        } else if (d.state != 3) {
            wd::hit(wd::drop_to_floor);
            const float flatLen = std::sqrt(dirNorm[0] * dirNorm[0] + dirNorm[2] * dirNorm[2]);
            const float flat[3] = {flatLen > 1e-3f ? dirNorm[0] / flatLen : 0.f, 0.f, flatLen > 1e-3f ? dirNorm[2] / flatLen : 0.f};
            float landPt[3] = {d.from[0], floorY + 2.f, d.from[2]};
            queueSplat(landPt, flatLen > 1e-3f ? flat : nullptr, across, along, thick, float(salt % 10000u) / 10000.f, 1, d.flight);
        }
    }

    // 3. Close-quarters melee back-spatter onto the striker's own weapon hand, forearm sleeve, chest, and face:
    if (attacker && attacker != uintptr_t(r.victim) && effPerm >= 0.015f) {
        float targetCenters[6][3]{};
        unsigned targetCount = 0;
        __try {
            if (readable(attacker, 0x1300)) {
                const int pCount = *reinterpret_cast<const int*>(attacker + field::character::partCount);
                const uintptr_t parts = *reinterpret_cast<const uintptr_t*>(attacker + field::character::parts);
                if (pCount >= 1 && pCount <= 32 && readable(parts, size_t(pCount) * 8)) {
                    for (int pi = 0; pi < pCount && targetCount < 6; ++pi) {
                        const uintptr_t part = *reinterpret_cast<const uintptr_t*>(parts + size_t(pi) * 8);
                        if (!part || !readable(part, field::bodyPart::rootPart + 8)) continue;
                        if (*reinterpret_cast<const uintptr_t*>(part + field::bodyPart::rootPart) != attacker) continue;
                        const int idx = *reinterpret_cast<const int*>(part + field::bodyPart::index);
                        // Hands (16,17), forearms (12,15), chest/ribcage (8), and head/face (9):
                        if (idx == 16 || idx == 17 || idx == 12 || idx == 15 || idx == 8 || idx == 9) {
                            std::memcpy(targetCenters[targetCount++],
                                        reinterpret_cast<const void*>(part + field::bodyPart::pose + 36), 12);
                        }
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            targetCount = 0;
        }
        if (targetCount > 0) {
            const int backCount = std::clamp(int(effPerm * 12.f) + 1, 1, 3);
            for (int bi = 0; bi < backCount; ++bi) {
                const uint32_t bSalt = spraySalt ^ (uint32_t(bi + 1) * 2654435761u);
                const unsigned pick = (bSalt >> 5) % targetCount;
                float backEnd[3]{}, backDir[3]{}, backAcross = 1.f, backAlong = 2.f;
                if (fp::blood::buildAttackerBackSpatterRay(
                        r.point, targetCenters[pick], effPerm, bSalt, bi, backEnd, backDir, backAcross, backAlong)) {
                    tryAddCharacterSpatter(
                        uintptr_t(r.victim), r.point, backEnd, backDir, 1.0f, backAcross, backAlong, bSalt, attacker);
                }
            }
        }
    }
}

// The kind of wound a hit leaves, from the game's own numbers. A thrust: the striker's motion is the one
// physicalImpact (0x159B28) measures along the weapon's own axis (witness physicalImpact::thrustMotion), so a
// puncture. Otherwise the striking weapon's largest damage type: its weapon data (part +6E0, found as 0x1531E0
// finds it, walking parent links +428; witness weaponDataOf::walk) holds slash +2C, crush +30 and pierce +34,
// which the builder 0x165AD0 makes from the item bytes the stats sheet labels Slash, Crush and Pierce for the
// current grip (witness weaponDataBuild::damageTypes). Slash makes a gash, crush a bruise, pierce a puncture.
// These are the weapon's values before armour; the split after armour exists only on physicalImpact's stack.
constexpr size_t woundWeaponData = 0x6E0, woundPartParent = 0x428;
constexpr size_t woundSlash = 0x2C, woundCrushValue = 0x30, woundPierce = 0x34;
static uint8_t woundKindOfHit(uintptr_t attacker, uintptr_t weapon, float* types) {
    types[0] = types[1] = types[2] = -1.f; // slash, crush, pierce: unread
    const bool thrust = readable(attacker + field::character::motion, sizeof(uint32_t)) &&
                        *reinterpret_cast<const uint32_t*>(attacker + field::character::motion) == woundThrustMotion;
    uintptr_t part = weapon, data = 0;
    for (int step = 0; part && step < 16; ++step) { // 0x1531E0's walk, bounded
        if (!readable(part, woundPartParent + 8) || !readable(part, woundWeaponData + 8)) return thrust ? woundThrust : woundCut;
        data = *reinterpret_cast<const uintptr_t*>(part + woundWeaponData);
        if (data) break;
        const uintptr_t parent = *reinterpret_cast<const uintptr_t*>(part + woundPartParent);
        if (parent == part) break;
        part = parent;
    }
    if (!data || !readable(data, woundPierce + 4)) return thrust ? woundThrust : woundCut;
    const float slash = *reinterpret_cast<const float*>(data + woundSlash);
    const float crush = *reinterpret_cast<const float*>(data + woundCrushValue);
    const float pierce = *reinterpret_cast<const float*>(data + woundPierce);
    if (!std::isfinite(slash + crush + pierce)) return thrust ? woundThrust : woundCut;
    types[0] = slash; types[1] = crush; types[2] = pierce;
    if (thrust) return woundThrust;
    if (crush > slash && crush >= pierce) return woundCrush;
    if (pierce > slash && pierce > crush) return woundThrust;
    return woundCut;
}

static thread_local unsigned hitRecordedInImpact = 0;

static float readWeaponStepMotion(uintptr_t attacker, uintptr_t weapon, float dirOut[3]) noexcept {
    dirOut[0] = dirOut[1] = dirOut[2] = 0.f;
    float stepSpeed = 0.f;
    if (weapon && readable(weapon + field::bodyPart::points, 48) && readable(weapon + field::bodyPart::history, 48)) {
        float now[12]{}, before[12]{};
        std::memcpy(now, reinterpret_cast<const void*>(weapon + field::bodyPart::points), 48);
        std::memcpy(before, reinterpret_cast<const void*>(weapon + field::bodyPart::history), 48);
        for (int axis = 0; axis < 3; ++axis) {
            float a = 0.f, b = 0.f;
            for (int k = 0; k < 4; ++k) {
                a += now[k * 3 + axis];
                b += before[k * 3 + axis];
            }
            dirOut[axis] = (a - b) * 0.25f;
        }
        stepSpeed = std::sqrt(dirOut[0] * dirOut[0] + dirOut[1] * dirOut[1] + dirOut[2] * dirOut[2]);
    }
    if (attacker && readable(attacker + field::character::impactVelocity, 16)) {
        const float* iv = reinterpret_cast<const float*>(attacker + field::character::impactVelocity);
        if (std::isfinite(iv[0] + iv[1] + iv[2])) {
            const float ivSpeed = std::sqrt(iv[0] * iv[0] + iv[1] * iv[1] + iv[2] * iv[2]);
            if (ivSpeed > stepSpeed) {
                stepSpeed = ivSpeed;
                if (dirOut[0] * dirOut[0] + dirOut[1] * dirOut[1] + dirOut[2] * dirOut[2] < 1e-4f) {
                    dirOut[0] = iv[0]; dirOut[1] = iv[1]; dirOut[2] = iv[2];
                }
            }
        }
    }
    return stepSpeed;
}

static bool readStrikerWorldOrigin(uintptr_t attacker, uintptr_t weaponPart, float outOrigin[3]) noexcept {
    __try {
        if (attacker && readable(attacker + field::character::chestPosition, 12)) {
            std::memcpy(outOrigin, reinterpret_cast<const void*>(attacker + field::character::chestPosition), 12);
            if (std::isfinite(outOrigin[0] + outOrigin[1] + outOrigin[2])) return true;
        }
        if (weaponPart && readable(weaponPart + field::bodyPart::pose + 36, 12)) {
            std::memcpy(outOrigin, reinterpret_cast<const void*>(weaponPart + field::bodyPart::pose + 36), 12);
            if (std::isfinite(outOrigin[0] + outOrigin[1] + outOrigin[2])) return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}

// Places a persistent 3D steel scratch, edge nick, or wood scuff directly on the striking weapon (`weaponPart`)
// when clashing with armour, shields, parried weapons, props, doors, or stone walls. Caller holds `woundLock`.
static void addWeaponBattleMarkLocked(uintptr_t weaponPart,
                                      const float point[3],
                                      const float direction[3],
                                      float stepSpeed,
                                      uint8_t hitKind,
                                      bool hardMetalOrStone) {
    if (!weaponPart || !point || !isValidRigidBodyPart(weaponPart)) return;
    CharacterHitRecord wr{};
    wr.size = sizeof(wr);
    wr.part = weaponPart;
    wr.weapon = weaponPart;
    __try {
        if (!readable(weaponPart + field::bodyPart::pose, 48)) return;
        std::memcpy(wr.pose, reinterpret_cast<const void*>(weaponPart + field::bodyPart::pose), 48);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    std::memcpy(wr.point, point, 12);
    snapPointToBlade(weaponPart, wr.point, nullptr); // a scratch must lie on the blade to be drawn
    if (direction) std::memcpy(wr.direction, direction, 12);
    // Preserve true weapon kind (`woundCut`/`woundThrust` scratches on blades, `woundCrush` scuffs on maces/warhammers):
    (void)hardMetalOrStone;
    wr.kind = (hitKind >= woundCut && hitKind <= woundThrust) ? hitKind : woundCut;
    wr.serial = ++woundSerial;
    addWound(wr, nullptr, (std::max)(stepSpeed, 4.5f), nullptr, /*forceWeaponSelfMark=*/true);
}

static bool rayHitsLevelWallExact(uintptr_t lvl,
                                  uintptr_t sec,
                                  const float startWorld[3],
                                  const float endWorld[3],
                                  float hitPointOut[3]) noexcept {
    const float dx = endWorld[0] - startWorld[0];
    const float dy = endWorld[1] - startWorld[1];
    const float dz = endWorld[2] - startWorld[2];
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(dist) || dist < 3.f || dist > 180.f) return false;
    float origin[3] = {startWorld[0], startWorld[1], startWorld[2]};
    if (sec && readable(sec, field::sector::origin + 12)) addSectorOrigin(startWorld, sec, origin);
    const float dir[3] = {dx / dist, dy / dist, dz / dist};
    // Reject start points already embedded inside wall geometry so binary search never collapses hi -> 0:
    if (levelBlocked(lvl, origin, dir, 0.5f) != 0) return false;
    if (levelBlocked(lvl, origin, dir, dist) != 1) return false;
    float lo = 0.5f, hi = dist;
    for (int step = 0; step < 6; ++step) {
        const float mid = (lo + hi) * 0.5f;
        const int blocked = levelBlocked(lvl, origin, dir, mid);
        if (blocked < 0) return false;
        if (blocked == 1) hi = mid;
        else lo = mid;
    }
    const float hitAt = std::clamp(hi, 1.f, dist);
    for (int k = 0; k < 3; ++k) hitPointOut[k] = startWorld[k] + dir[k] * hitAt;
    return true;
}

// Sweeps actively swung held weapons against `levelGrid()` so dungeon/arena stone walls that collide in the world
// grid pass (without invoking 0x84FF0 / 0x1590D0) receive exact 3D wall gouges and nick the weapon blade.
static void stepWeaponWallImpactsLocked(ULONGLONG nowMs) noexcept {
    __try {
        const uintptr_t lvl = levelGrid();
        if (!lvl || !levelRay || !levelRay2) { wd::hit(wd::sweep_no_level); return; }
        uintptr_t chars[24]{};
        unsigned charCount = 0;
        auto addChar = [&](uintptr_t c) {
            if (!c || charCount >= 24) return;
            for (unsigned i = 0; i < charCount; ++i)
                if (chars[i] == c) return;
            chars[charCount++] = c;
        };
        const uintptr_t pr = gameAt(fp::sig::playerRoot);
        if (pr && readable(pr, 8)) addChar(*reinterpret_cast<const uintptr_t*>(pr));
        for (unsigned i = 0; i < 32; ++i) addChar(woundRecentChars[i].load(std::memory_order_relaxed));

        for (unsigned ci = 0; ci < charCount; ++ci) {
            const uintptr_t ch = chars[ci];
            if (!readable(ch, field::character::weapons + 16) || !readable(ch, field::character::motionProgress + 4)) continue;
            const uint32_t motion = *reinterpret_cast<const uint32_t*>(ch + field::character::motion);
            const float progress = *reinterpret_cast<const float*>(ch + field::character::motionProgress);
            const bool attacking = (motion >= 5 && motion <= 12 && progress >= 0.14f);
            const uintptr_t sec = characterSector(ch);
            uintptr_t heldList[5]{};
            int heldN = 0;
            auto pushHeld = [&](uintptr_t cand) {
                if (!cand || heldN >= 5) return;
                for (int j = 0; j < heldN; ++j)
                    if (heldList[j] == cand) return;
                heldList[heldN++] = cand;
            };
            const int wCount = std::clamp(*reinterpret_cast<const int*>(ch + field::character::weaponCount), 0, 2);
            for (int k = 0; k < wCount; ++k)
                pushHeld(*reinterpret_cast<const uintptr_t*>(ch + field::character::weapons + size_t(k) * 8));
            if (readable(ch, field::character::heldItems + 16)) {
                pushHeld(*reinterpret_cast<const uintptr_t*>(ch + field::character::heldItems));
                pushHeld(*reinterpret_cast<const uintptr_t*>(ch + field::character::heldItems + 8));
            }
            if (readable(ch, field::character::shieldPart + 8))
                pushHeld(*reinterpret_cast<const uintptr_t*>(ch + field::character::shieldPart));
            for (int wi = 0; wi < heldN; ++wi) {
                const uintptr_t wPart = heldList[wi];
                if (!wPart || !isValidRigidBodyPart(wPart)) continue;
                if (!(*reinterpret_cast<const unsigned*>(wPart + field::bodyPart::flags) & 1u)) continue;
                uint8_t weapMat = 17;
                const bool isWeap = isWeaponBodyPart(wPart, weapMat);
                const uintptr_t mesh = *reinterpret_cast<const uintptr_t*>(wPart + field::bodyPart::meshNode);
                float wpose[12]{};
                if (!mesh || !meshPose(mesh, wpose)) continue;
                const fp::blood::WeaponBox wbox = readWeaponBox(mesh);
                float tipNow[3]{};
                fp::blood::weaponTipWorld(wbox, wpose, tipNow);

                size_t slot = 0;
                bool found = false;
                for (size_t s = 0; s < 16; ++s) {
                    if (weaponWallSweeps[s].weaponPart == wPart) { slot = s; found = true; break; }
                    if (weaponWallSweeps[s].lastMs < weaponWallSweeps[slot].lastMs) slot = s;
                }
                WeaponWallSweepEntry& entry = weaponWallSweeps[slot];
                const bool hadPrev = found && entry.lastMs != 0 && nowMs > entry.lastMs && (nowMs - entry.lastMs) <= 160ull;
                const float dt = hadPrev ? float(nowMs - entry.lastMs) / 1000.f : 0.f;
                const float prevTip[3] = {entry.lastTip[0], entry.lastTip[1], entry.lastTip[2]};
                entry.weaponPart = wPart;
                std::memcpy(entry.lastTip, tipNow, 12);
                entry.lastMs = nowMs;
                if (!hadPrev || dt < 0.002f) continue;
                wd::hit(wd::sweep_weapons);

                const float vel[3] = {(tipNow[0] - prevTip[0]) / dt, (tipNow[1] - prevTip[1]) / dt, (tipNow[2] - prevTip[2]) / dt};
                const float speed = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
                if (!(attacking ? (speed >= 220.f) : (speed >= 390.f))) continue;

                wd::hit(wd::sweep_fast_enough);
                const float vDir[3] = {vel[0] / speed, vel[1] / speed, vel[2] / speed};
                const float probe = fp::blood::tune(fp::blood::Tune::sweepProbeCm);
                const float probeEnd[3] = {tipNow[0] + vDir[0] * probe, tipNow[1] + vDir[1] * probe, tipNow[2] + vDir[2] * probe};
                float midLocal[3] = {wbox.centre[0], wbox.centre[1], wbox.centre[2]};
                midLocal[wbox.longAxis] += 0.25f * wbox.half[wbox.longAxis];
                float midWorld[3]{};
                outOfPose(wpose, midLocal, true, midWorld);

                float hitPt[3]{};
                if (!rayHitsLevelWallExact(lvl, sec, prevTip, probeEnd, hitPt) &&
                    !rayHitsLevelWallExact(lvl, sec, midWorld, probeEnd, hitPt)) {
                    // The level grid does not hold the wall meshes: the game's own mesh ray does.
                    const float meshAt = sceneRayHit(ch, midWorld, probeEnd);
                    if (meshAt < 0.f) continue;
                    for (int k = 0; k < 3; ++k) hitPt[k] = midWorld[k] + (probeEnd[k] - midWorld[k]) * meshAt;
                    wd::hit(wd::sweep_mesh_found);
                }

                wd::hit(wd::sweep_wall_found);
                if (!fp::blood::acceptSurfaceContactPair(surfaceContactCooldowns, wPart, uintptr_t(1), nowMs, 220ull)) {
                    wd::hit(wd::sweep_cooldown);
                    continue;
                }
                // The tip speed (cm a second) as cm a physics step. It was divided by 60; the game steps 83 times a second.
                const float eqStepSpeed = std::clamp(fp::blood::cmPerSecToStepSpeed(speed), 4.0f, 22.0f);
                float types[3]{};
                const uint8_t hitKind = isWeap ? woundKindOfHit(ch, wPart, types) : woundCrush;
                float strikerOrigin[3]{};
                const bool hasStriker = readStrikerWorldOrigin(ch, wPart, strikerOrigin);
                CharacterHitRecord wr{};
                wr.size = sizeof(wr);
                wr.part = 0; // worldStatic stone/masonry gouge
                wr.weapon = wPart;
                wr.kind = hitKind;
                std::memcpy(wr.point, hitPt, 12);
                std::memcpy(wr.direction, vel, 12);
                wr.serial = ++woundSerial;
                if (addWound(wr, isWeap ? types : nullptr, eqStepSpeed, hasStriker ? strikerOrigin : nullptr)) wd::hit(wd::sweep_mark_added);
                wd::event("sweep_wall tip_cms=%.0f step=%.2f attacking=%d weapon=%d at=%.0f,%.0f,%.0f", double(speed), double(eqStepSpeed),
                          attacking ? 1 : 0, isWeap ? 1 : 0, double(hitPt[0]), double(hitPt[1]), double(hitPt[2]));
                if (isWeap) addWeaponBattleMarkLocked(wPart, hitPt, vel, eqStepSpeed, hitKind, /*hardMetalOrStone=*/true);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        woundFaults.fetch_add(1, std::memory_order_relaxed);
    }
}

static void recordNativeHit(uintptr_t victim, uintptr_t attacker, float permanent, float recoverable) {
    wd::hit(wd::hit_calls);
    if (!attacker || !victim) { wd::hit(wd::hit_no_attacker); return; }
    if (woundMarks.load(std::memory_order_relaxed) <= 0.f) return;

    CharacterHitRecord r{};
    r.size = sizeof(r);
    r.victim = victim;
    r.permanent = permanent;
    r.recoverable = recoverable;

    uintptr_t part = 0;
    int32_t index = -1;
    if (!readable(attacker + field::character::impactTarget, sizeof(uintptr_t))) return;
    part = *reinterpret_cast<const uintptr_t*>(attacker + field::character::impactTarget);
    if (!part || !readable(part + field::bodyPart::index, sizeof(int32_t))) { wd::hit(wd::hit_no_target_part); return; }
    index = *reinterpret_cast<const int32_t*>(part + field::bodyPart::index);
    if (index < 0 || index >= 18) { wd::hit(wd::hit_no_target_part); return; }
    r.part = part;

    if (!readable(attacker + field::character::impactPoint, 12) || !readable(part + field::bodyPart::pose, 48)) return;
    std::memcpy(r.point, reinterpret_cast<const void*>(attacker + field::character::impactPoint), 12);
    std::memcpy(r.pose, reinterpret_cast<const void*>(part + field::bodyPart::pose), 48);

    uintptr_t weapon = 0;
    if (readable(attacker + field::character::impactWeapon, sizeof(uintptr_t)))
        weapon = *reinterpret_cast<const uintptr_t*>(attacker + field::character::impactWeapon);
    const float stepSpeed = readWeaponStepMotion(attacker, weapon, r.direction);
    r.weapon = weapon;

    float types[3];
    r.kind = woundKindOfHit(attacker, weapon, types);

    uint8_t outerMat = 0;
    if (readable(part, field::bodyPart::armourOuter + 24))
        outerMat = fp::blood::classifyPartGarmentMaterial(
            reinterpret_cast<const float*>(part + field::bodyPart::armour),
            reinterpret_cast<const float*>(part + field::bodyPart::armourOuter));
    if (outerMat == 0 && partHasApparelMesh(victim, part)) outerMat = 1;
    const uint8_t resolvedKind = (r.permanent < 1e-3f && outerMat == 0) ? woundCrush : uint8_t(r.kind);
    const bool splitHead = fp::blood::shouldSplitHeadSkin(index, outerMat, resolvedKind, recoverable, permanent);

    float strikerOrigin[3]{};
    const bool hasStriker = readStrikerWorldOrigin(attacker, weapon, strikerOrigin);

    AcquireSRWLockExclusive(&woundLock);
    r.serial = ++woundSerial;
    if (addWound(r, types, stepSpeed, hasStriker ? strikerOrigin : nullptr)) {
        ++hitRecordedInImpact;
        wd::hit(wd::hit_wound_added);
        wd::event("hit part=%d kind=%u perm=%.3f rec=%.3f step=%.2f cms=%.0f outer_mat=%u split_head=%d", int(index), unsigned(r.kind),
                  double(permanent), double(recoverable), double(stepSpeed), double(fp::blood::stepSpeedToCmPerSec(stepSpeed)),
                  unsigned(outerMat), splitHead ? 1 : 0);
        if (r.permanent >= 1e-3f || splitHead) {
            wd::hit(wd::hit_open_flesh);
            addWeaponBlood(r);
            addBladeBloodMarkLocked(weapon, r.point, (std::max)(permanent, splitHead ? 0.035f : 0.f));
            emitImpactSpatter(r, attacker, splitHead);
        }
        if (weapon && outerMat >= 11 && // metal armour only: leather and cloth do not mark steel
            fp::blood::acceptSurfaceContactPair(surfaceContactCooldowns, weapon, victim, GetTickCount64(), 160ull)) {
            wd::hit(wd::hit_blade_scratch);
            addWeaponBattleMarkLocked(weapon, r.point, r.direction, stepSpeed, uint8_t(r.kind), outerMat >= 11);
        }
    }
    ReleaseSRWLockExclusive(&woundLock);
}

struct PendingSurfaceImpact {
    int kind = 0;
    uintptr_t targetPart = 0;
    uintptr_t weaponPart = 0;
    float point[3]{};
    float direction[3]{};
    float stepSpeed = 0.f;
};

static void recordBlockedOrSurfaceImpact(uintptr_t attacker, const PendingSurfaceImpact& snap) {
    if (!attacker || snap.kind <= 0 || snap.kind > 3) return;
    if (woundMarks.load(std::memory_order_relaxed) <= 0.f) return;
    if (fp::blood::computeKineticImpactSeverity(snap.stepSpeed) < 0.f) {
        wd::hit(wd::impact_surface_too_slow);
        wd::event("impact_too_slow kind=%d step=%.2f cms=%.0f need_step=%.2f", snap.kind, double(snap.stepSpeed),
                  double(fp::blood::stepSpeedToCmPerSec(snap.stepSpeed)), double(fp::blood::tune(fp::blood::Tune::impactMinStep)));
        return;
    }

    CharacterHitRecord r{};
    r.size = sizeof(r);
    r.permanent = 0.f;
    r.recoverable = 0.f;
    r.weapon = snap.weaponPart;
    std::memcpy(r.point, snap.point, 12);
    std::memcpy(r.direction, snap.direction, 12);

    // In 0x1590D0, impactKind == 3 is body-against-mesh (static wall/pillar TSceneNode, NOT a TBodyPart with +0x2A0 pose!).
    const bool staticWall = (snap.kind == 3 || snap.targetPart == 0 || !isValidRigidBodyPart(snap.targetPart));
    uintptr_t targetKey = uintptr_t(1);
    if (!staticWall) {
        if (!readable(snap.targetPart + field::bodyPart::pose, 48)) return;
        r.part = snap.targetPart;
        std::memcpy(r.pose, reinterpret_cast<const void*>(snap.targetPart + field::bodyPart::pose), 48);
        uintptr_t rp = 0;
        if (readable(snap.targetPart + field::bodyPart::rootPart, 8))
            rp = *reinterpret_cast<const uintptr_t*>(snap.targetPart + field::bodyPart::rootPart);
        targetKey = rp ? rp : snap.targetPart;
    } else {
        r.part = 0;
    }

    float types[3];
    r.kind = woundKindOfHit(attacker, snap.weaponPart, types);
    float strikerOrigin[3]{};
    const bool hasStriker = readStrikerWorldOrigin(attacker, snap.weaponPart, strikerOrigin);

    AcquireSRWLockExclusive(&woundLock);
    const ULONGLONG nowMs = GetTickCount64();
    if (snap.weaponPart &&
        !fp::blood::acceptSurfaceContactPair(surfaceContactCooldowns, snap.weaponPart, targetKey, nowMs, 185ull)) {
        wd::hit(wd::impact_surface_cooldown);
        ReleaseSRWLockExclusive(&woundLock);
        return;
    }
    r.serial = ++woundSerial;
    const bool surfaceMarked = addWound(r, types, snap.stepSpeed, hasStriker ? strikerOrigin : nullptr);
    if (surfaceMarked) wd::hit(wd::impact_surface_mark_added);
    wd::event("impact_surface kind=%d static=%d step=%.2f cms=%.0f marked=%d", snap.kind, staticWall ? 1 : 0, double(snap.stepSpeed),
              double(fp::blood::stepSpeedToCmPerSec(snap.stepSpeed)), surfaceMarked ? 1 : 0);
    if (surfaceMarked && snap.weaponPart) {
        addWeaponBattleMarkLocked(snap.weaponPart, snap.point, snap.direction, snap.stepSpeed,
                                  uint8_t(r.kind), staticWall || snap.kind == 2);
    }
    ReleaseSRWLockExclusive(&woundLock);
}

// Direct 0x1590D0 weapon-contact observer (called from bladeContactHook and trackedPhysicalContact):
// Exanima's 0x1590D0 collector drops all non-character rigid bodies (doors, crates, barrels, tables, chairs, chests,
// loose props) before 0x159A60 ever runs, and skips shields/walls when 0x10000 swing-window bit is inactive.
static inline void observeWeaponSurfaceContactBody(uintptr_t part, uintptr_t other, const float* point) noexcept {
    wd::hit(wd::contact_calls);
    if (woundMarks.load(std::memory_order_relaxed) <= 0.f || !part || !other || !point) return;
    if (!readable(reinterpret_cast<uintptr_t>(point), 12)) return;

    auto checkStriker = [](uintptr_t p, uintptr_t& outAttacker, bool& outIsWeap) noexcept -> bool {
        outAttacker = 0;
        outIsWeap = false;
        if (!p || !isValidRigidBodyPart(p)) return false;
        const unsigned fl = *reinterpret_cast<const unsigned*>(p + field::bodyPart::flags);
        if (!(fl & 1u)) return false;
        outAttacker = *reinterpret_cast<const uintptr_t*>(p + field::bodyPart::character);
        uint8_t dummyMat = 17;
        outIsWeap = isWeaponBodyPart(p, dummyMat);
        // Must be an actual weapon (held or thrown) OR a shield actively held by a character (`outAttacker != 0`),
        // never an unheld door, barrel, or crate that happens to carry bit 0!
        return outIsWeap || (outAttacker != 0);
    };

    uintptr_t attackerA = 0, attackerB = 0;
    bool weapA = false, weapB = false;
    const bool aStrikes = checkStriker(part, attackerA, weapA);
    const bool bStrikes = checkStriker(other, attackerB, weapB);
    if (!aStrikes && !bStrikes) { wd::hit(wd::contact_no_striker); return; }

    uintptr_t strikePart = part, surfObj = other, attacker = attackerA;
    bool strikerIsWeap = weapA;
    float direction[3]{};
    float stepSpeed = 0.f;
    if (aStrikes && !bStrikes) {
        stepSpeed = readWeaponStepMotion(attackerA, part, direction);
    } else if (bStrikes && !aStrikes) {
        strikePart = other;
        surfObj = part;
        attacker = attackerB;
        strikerIsWeap = weapB;
        stepSpeed = readWeaponStepMotion(attackerB, other, direction);
    } else {
        // Weapon-vs-weapon parry or weapon-vs-held-shield clash: pick the faster-moving weapon (preferring true weapon over shield)
        float dirA[3]{}, dirB[3]{};
        const float spdA = readWeaponStepMotion(attackerA, part, dirA);
        const float spdB = readWeaponStepMotion(attackerB, other, dirB);
        if ((weapB && !weapA && spdB >= 2.8f) || (weapA == weapB && spdB > spdA)) {
            strikePart = other;
            surfObj = part;
            attacker = attackerB;
            strikerIsWeap = weapB;
            stepSpeed = spdB;
            std::memcpy(direction, dirB, 12);
        } else {
            stepSpeed = spdA;
            std::memcpy(direction, dirA, 12);
        }
    }
    if (fp::blood::computeKineticImpactSeverity(stepSpeed) < 0.f) { wd::hit(wd::contact_too_slow); return; }
    const uintptr_t strikeRoot = *reinterpret_cast<const uintptr_t*>(strikePart + field::bodyPart::rootPart);

    CharacterHitRecord r{};
    r.size = sizeof(r);
    r.weapon = strikePart;
    std::memcpy(r.point, point, 12);
    std::memcpy(r.direction, direction, 12);
    if (!std::isfinite(r.point[0] + r.point[1] + r.point[2])) return;

    uintptr_t targetKey = 0;
    bool hardTarget = false;
    if (isValidRigidBodyPart(surfObj)) {
        const unsigned otherFlags = *reinterpret_cast<const unsigned*>(surfObj + field::bodyPart::flags);
        const uintptr_t otherRoot = *reinterpret_cast<const uintptr_t*>(surfObj + field::bodyPart::rootPart);
        const uintptr_t otherChar = *reinterpret_cast<const uintptr_t*>(surfObj + field::bodyPart::character);
        if ((otherRoot && otherRoot == (strikeRoot ? strikeRoot : strikePart)) || (attacker && otherChar == attacker)) { wd::hit(wd::contact_own_body); return; }
        // Skeletal character limbs (0x2000) are handled by 0x159A60 with exact post-armour damage & parry state.
        if ((otherFlags & 0x2000u) && otherChar != 0) { wd::hit(wd::contact_limb_left_to_hit_path); return; }
        if (!readable(surfObj + field::bodyPart::pose, 48)) return;
        r.part = surfObj;
        std::memcpy(r.pose, reinterpret_cast<const void*>(surfObj + field::bodyPart::pose), 48);
        targetKey = otherRoot ? otherRoot : surfObj;
        wd::hit(wd::contact_target_rigid);
        uint8_t otherWeapMat = 17;
        hardTarget = isWeaponBodyPart(surfObj, otherWeapMat) && otherWeapMat == 16;
    } else if (readable(surfObj, 0x10) && (*reinterpret_cast<const unsigned*>(surfObj + 0xC) & 2u) != 0) {
        // 0x84FF0 static level mesh / pillar / archway collider:
        r.part = 0;
        targetKey = uintptr_t(1);
        hardTarget = true;
        wd::hit(wd::contact_target_static);
        wd::target(true, surfObj, stepSpeed);
    } else {
        wd::hit(wd::contact_target_unknown);
        wd::target(false, surfObj, stepSpeed);
        return;
    }

    float types[3]{};
    r.kind = strikerIsWeap ? woundKindOfHit(attacker, strikePart, types) : woundCrush;
    float strikerOrigin[3]{};
    const bool hasStriker = readStrikerWorldOrigin(attacker, strikePart, strikerOrigin);

    AcquireSRWLockExclusive(&woundLock);
    const ULONGLONG nowMs = GetTickCount64();
    if (!fp::blood::acceptSurfaceContactPair(surfaceContactCooldowns, strikePart, targetKey, nowMs,
                                             r.part == 0 ? 210ull : 185ull)) {
        wd::hit(wd::contact_cooldown);
    } else {
        r.serial = ++woundSerial;
        const bool marked = addWound(r, strikerIsWeap ? types : nullptr, stepSpeed, hasStriker ? strikerOrigin : nullptr);
        if (marked) wd::hit(wd::contact_mark_added);
        wd::event("contact_surface static=%d weapon=%d step=%.2f cms=%.0f marked=%d", r.part == 0 ? 1 : 0, strikerIsWeap ? 1 : 0,
                  double(stepSpeed), double(fp::blood::stepSpeedToCmPerSec(stepSpeed)), marked ? 1 : 0);
        if (marked && strikerIsWeap) addWeaponBattleMarkLocked(strikePart, r.point, r.direction, stepSpeed, uint8_t(r.kind), hardTarget);
    }
    ReleaseSRWLockExclusive(&woundLock);
}

static inline void observeWeaponSurfaceContactGuarded(uintptr_t part, uintptr_t other, const float* point) noexcept {
    __try {
        observeWeaponSurfaceContactBody(part, other, point);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        woundFaults.fetch_add(1, std::memory_order_relaxed);
    }
}

// The damage routine 0x159700: it lowers +D58 by 0.1 times its second argument (0.05 times when +DF8 has
// 0x800000) and +D5C by 0.2 times its third (0x15972E-0x1597C5). The names below are the record's; what the
// two values mean beyond that arithmetic is not established here.
// Which thread does what (dev builds, first-person-status.json): the damage routine 0x159700's (the hit handler
// 0x15C680-0x15C8F5 calls it at 0x15C735, on its own thread) and the blood job 0x158A90's (run by whichever thread
// drains the deferred-call queue 0x499990), each the first seen; set once.
static std::atomic<unsigned> hitThread{0}, bloodJobThread{0};
#if FP_DEV_TOOLS
using BloodJobFn = unsigned char (*)(uintptr_t);
static BloodJobFn originalBloodJob = nullptr;
static unsigned char bloodJobDetour(uintptr_t job) {
    unsigned none = 0;
    bloodJobThread.compare_exchange_strong(none, unsigned(GetCurrentThreadId()), std::memory_order_relaxed);
    return originalBloodJob(job);
}
#endif

static unsigned char bodyDamageDetour(uintptr_t character, float recoverable, float permanent, char mayKill) {
#if FP_DEV_TOOLS
    {
        unsigned none = 0;
        hitThread.compare_exchange_strong(none, unsigned(GetCurrentThreadId()), std::memory_order_relaxed);
    }
#endif
    const auto result = originalBodyDamage(character, recoverable, permanent, mayKill);
    __try {
        recordNativeHit(character, currentImpactAttacker, permanent, recoverable);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        woundFaults.fetch_add(1, std::memory_order_relaxed);
    }
    return result;
}

static void physicalImpactDetour(uintptr_t attacker) {
    const auto outer = currentImpactAttacker;
    const unsigned beforeHits = hitRecordedInImpact;
    currentImpactAttacker = attacker;
    PendingSurfaceImpact snap{};
    __try {
        if (attacker && readable(attacker, field::character::impactWeapon + 8)) {
            snap.kind = *reinterpret_cast<const int*>(attacker + field::character::impactKind);
            if (snap.kind >= 1 && snap.kind <= 3) {
                snap.targetPart = *reinterpret_cast<const uintptr_t*>(attacker + field::character::impactTarget);
                snap.weaponPart = *reinterpret_cast<const uintptr_t*>(attacker + field::character::impactWeapon);
                std::memcpy(snap.point, reinterpret_cast<const void*>(attacker + field::character::impactPoint), 12);
                snap.stepSpeed = readWeaponStepMotion(attacker, snap.weaponPart, snap.direction);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        snap = {};
    }
    __try {
        originalPhysicalImpact(attacker);
        wd::hit(wd::impact_calls);
        wd::hit(snap.kind == 1 ? wd::impact_kind_1 : snap.kind == 2 ? wd::impact_kind_2 : snap.kind == 3 ? wd::impact_kind_3 : wd::impact_kind_other);
        if (hitRecordedInImpact != beforeHits) wd::hit(wd::impact_made_hit);
        if (hitRecordedInImpact == beforeHits && snap.kind >= 1 && snap.kind <= 3) {
            __try {
                recordBlockedOrSurfaceImpact(attacker, snap);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                woundFaults.fetch_add(1, std::memory_order_relaxed);
            }
        }
    } __finally {
        currentImpactAttacker = outer;
    }
}

// The game's skin assignment, observed (skinShare, 0x207240, witnesses skinShare::skinTest/skinWrites): for a
// skinned node it gives every material whose definition has a 38-character name (byte [mat+D0]+208 == 0x26,
// 0x2072F7) the character's shared skin set and definition: mat+100 = [S+10], mat+D0 = [S+18] with S =
// [rcx+20] (0x20742E-0x207458). After it returns, the materials holding [S+18] are those it marked skin, and
// their set is recorded here. A material is skin iff its set is in this table: exactly the value the game wrote.
constexpr unsigned woundSkinSetLimit = 64;
static uintptr_t woundSkinSets[woundSkinSetLimit];
static unsigned woundSkinSetNext = 0;
static SRWLOCK woundSkinSetLock = SRWLOCK_INIT;
static std::atomic<bool> skinShareHooked{false};
static std::atomic<unsigned> woundSkinSetsSeen{0};
using SkinShareFn = void (*)(uintptr_t, uintptr_t);
static SkinShareFn originalSkinShare = nullptr;
static void skinShareDetour(uintptr_t owner, uintptr_t node) {
    originalSkinShare(owner, node);
    __try {
        if (!readable(owner, 0x28) || !readable(node, 0x1d8)) return;
        const uintptr_t shared = *(const uintptr_t*)(owner + 0x20);
        if (!readable(shared, 0x20)) return;
        const uintptr_t definition = *(const uintptr_t*)(shared + 0x18), set = *(const uintptr_t*)(shared + 0x10);
        if (!definition || !set) return;
        const int last = *(const int*)(node + 0x1c8);
        const uintptr_t table = *(const uintptr_t*)(node + 0x1d0);
        if (last < 0 || last >= 256 || !readable(table, size_t(last + 1) * 8)) return;
        bool marked = false;
        for (int i = 0; i <= last && !marked; ++i) {
            const uintptr_t material = *(const uintptr_t*)(table + size_t(i) * 8);
            marked = material && readable(material, 0x108) && *(const uintptr_t*)(material + 0xd0) == definition &&
                     *(const uintptr_t*)(material + 0x100) == set;
        }
        if (!marked) return;
        AcquireSRWLockExclusive(&woundSkinSetLock);
        bool known = false;
        for (uintptr_t s : woundSkinSets) known = known || s == set;
        if (!known) {
            woundSkinSets[woundSkinSetNext] = set;
            woundSkinSetNext = (woundSkinSetNext + 1) % woundSkinSetLimit;
            woundSkinSetsSeen.fetch_add(1, std::memory_order_relaxed);
        }
        ReleaseSRWLockExclusive(&woundSkinSetLock);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        woundFaults.fetch_add(1, std::memory_order_relaxed);
    }
}
static bool woundSkinMaterial(uintptr_t material) {
    if (!material || !readable(material, 0x108)) return false;
    const uintptr_t set = *(const uintptr_t*)(material + 0x100);
    if (!set) return false;
    AcquireSRWLockShared(&woundSkinSetLock);
    bool skin = false;
    for (uintptr_t s : woundSkinSets) skin = skin || s == set;
    ReleaseSRWLockShared(&woundSkinSetLock);
    return skin;
}

// The lights the game drew a mesh with, copied at its material draw (wounds_bake.inl captureMeshLights, render
// thread). The submit 0x200770 writes [node+130] to renderer state +A0 (0x20078D), then packs the node's lights
// (0x1FF430 at 0x2007AD) into the state: per slot i, +B0+16i the light, +B8+16i its tag (0x200 when the light's
// +C & 0x300 is 0, else 0x100; 0x1FF76C/0x1FF776), count +A8, and three vec4 at +170+30i (A, B, C; uploaded at
// 0x200BBD). The shaders' Light[i].Direct is the template callback 0x1FB040: slot tag & 0x300 == 0x200.
// Each capture keeps [state+A0] and is used only when it equals the drawn node's +130 (else it counts a mismatch).
struct MeshLights {
    uintptr_t node = 0;
    ULONGLONG tick = 0;
    unsigned count = 0;
    uintptr_t source[6]{}; // the light in each slot
    bool direct[6]{};      // the slot is a Direct light (A.xyz a direction, no range falloff or shaping)
    float light[18][4]{};  // A, B, C per slot, as the game packed them
    float origin[3]{};     // the node's drawn origin (render transform row 3), in the view frame as it is
};
constexpr unsigned meshLightsLimit = 64;
constexpr ULONGLONG meshLightsKeepMs = 3000; // a character's last good set stands this long without a new capture
static MeshLights meshLights[meshLightsLimit];
static unsigned meshLightsNext = 0;
static SRWLOCK meshLightsLock = SRWLOCK_INIT;
static std::atomic<unsigned> meshLightsCaptured{0}, meshLightsMismatched{0}, gameLightsUsed{0};
// Per-frame stability of the blood's light set: frames on the fixed light (nothing captured), and how often
// the chosen set changed.
static std::atomic<unsigned> gameLightsFallbackFrames{0}, gameLightsSetChanges{0};

static void createWoundHooks() {
    if (!layout.optionalGroupAvailable("wounds")) return;
    gameBloodResolve();
    createItemCleanHook(); // the brush (item_bake.inl)
    const uintptr_t impactTarget = optionalGameAt(fp::sig::woundImpact);
    const uintptr_t damageTarget = optionalGameAt(fp::sig::bodyDamage);

    static const unsigned char applySig[] = {0x53, 0x56, 0x48, 0x8d, 0x64, 0x24, 0xd8, 0x48, 0x89, 0xcb, 0x40, 0x30, 0xf6};
    static const unsigned char impactSig[] = {0x55, 0x48, 0x89, 0xe5, 0x48, 0x8d, 0xa4, 0x24, 0x90, 0xfe, 0xff, 0xff};

    if (damageTarget && readable(damageTarget, sizeof(applySig)) && std::memcmp(reinterpret_cast<const void*>(damageTarget), applySig, sizeof(applySig)) == 0) {
        MH_CreateHook(reinterpret_cast<void*>(damageTarget),
                      reinterpret_cast<void*>(bodyDamageDetour),
                      reinterpret_cast<void**>(&originalBodyDamage));
    }

    if (impactTarget && readable(impactTarget, sizeof(impactSig)) && std::memcmp(reinterpret_cast<const void*>(impactTarget), impactSig, sizeof(impactSig)) == 0) {
        MH_CreateHook(reinterpret_cast<void*>(impactTarget),
                      reinterpret_cast<void*>(physicalImpactDetour),
                      reinterpret_cast<void**>(&originalPhysicalImpact));
    }

    const uintptr_t skinTarget = optionalGameAt(fp::sig::skinShare);
    if (skinTarget && MH_CreateHook(reinterpret_cast<void*>(skinTarget), reinterpret_cast<void*>(skinShareDetour),
                                    reinterpret_cast<void**>(&originalSkinShare)) == MH_OK)
        skinShareHooked.store(true, std::memory_order_release);
#if FP_DEV_TOOLS
    if (const uintptr_t jobTarget = layout.optionalGroupAvailable("gameBloodJob") ? optionalGameAt(fp::sig::bloodJob) : 0)
        MH_CreateHook(reinterpret_cast<void*>(jobTarget), reinterpret_cast<void*>(bloodJobDetour),
                      reinterpret_cast<void**>(&originalBloodJob));
#endif
}

