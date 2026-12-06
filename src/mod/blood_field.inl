// Blood on the floor as a liquid with a volume: the mod's side of fp::floorfield::Field (blood_floor_field.h,
// docs/BLOOD-FLUID-SCOPE.md). Included inside wounds.inl, after game_blood.inl.
//
// Rules:
//  - Only the render thread touches the field. Each function here checks that; a call from another thread
//    does nothing and is counted (floor_wrong_thread).
//  - Nothing here draws. Blood lands as millilitres (floorFieldLand, floorFieldBleed), and a part or a foot
//    on the floor only moves it (floorFieldTouch). The view pass uploads the changed tiles (view_effects.inl).
//  - The floor's height that goes to atFloor() is the same value that the old stamps had: the floor + 1.5 to 2.
#include "../blood_floor_feed.h"
#include "../blood_floor_memory.h"

static fp::floorfield::Field floorField; // render thread only
static fp::floorfield::Keeper floorKeeper; // render thread only: the blood of the areas that the player left
static ULONGLONG floorAreaReadMs = 0;
static void floorSaveDrain(ULONGLONG now) noexcept; // blood_save.inl
static std::atomic<bool> floorAreaAdmitted{false}; // the game's fields of saved blood agree with this game build (blood_save.inl)
static std::atomic<DWORD> floorFieldThread{0};
static double floorFieldInMl = 0.0;      // render thread: millilitres that landed since the last clear
static ULONGLONG floorFieldSteppedMs = 0, floorFieldDriedMs = 0;
static std::atomic<unsigned> floorFieldClears{0}; // counts the clears: a map that saw another count is old
static std::atomic<unsigned> floorFieldStops{0};  // counts the stops of the mod (session.inl, the worker thread)
static unsigned floorFieldStopsSeen = 0;          // render thread

static bool floorFieldMine() noexcept {
    const DWORD me = GetCurrentThreadId();
    DWORD owner = floorFieldThread.load(std::memory_order_relaxed);
    if (!owner && floorFieldThread.compare_exchange_strong(owner, me, std::memory_order_relaxed)) return true;
    if (owner == me) return true;
    wd::hit(wd::floor_wrong_thread);
    return false;
}

// The things that touch the floor, for each character: its 18 parts and its two feet. A loose weapon is a
// "character" of one part (its mesh node). A slot that was not used for 5 s goes to a new owner.
struct FloorContacts {
    uintptr_t owner = 0;
    ULONGLONG seen = 0;
    fp::floorfield::Contact part[20];
};
static FloorContacts floorContacts[32]; // render thread only
constexpr unsigned floorFootSlot = 18;  // + 0 left, + 1 right

static FloorContacts* floorContactsFor(uintptr_t owner, ULONGLONG now) noexcept {
    FloorContacts* pick = &floorContacts[0];
    for (FloorContacts& c : floorContacts) {
        if (c.owner == owner) { c.seen = now; return &c; }
        if (c.seen < pick->seen) pick = &c;
    }
    if (pick->owner && now - pick->seen < 5000) return nullptr; // each slot is in use: this one waits
    *pick = {};
    pick->owner = owner;
    pick->seen = now;
    return pick;
}

// A new scene, Wounds off, or a stop of the mod: no blood, no contacts. The maps clear themselves when they
// see the new count.
static void floorFieldClear() noexcept {
    if (!floorFieldMine()) return;
    floorField.clear();
    for (FloorContacts& c : floorContacts) c = {};
    floorFieldInMl = 0.0;
    floorFieldSteppedMs = floorFieldDriedMs = 0;
    floorFieldClears.fetch_add(1, std::memory_order_relaxed);
}

// A share of the blood that a contact carries stays on the thing itself (a weapon's surface): up to `ml` leaves
// the contact's load. Returns the millilitres that left (the caller puts them on the thing).
static float floorFieldKeep(uintptr_t owner, unsigned slot, float ml, ULONGLONG now) noexcept {
    if (slot >= 20 || !(ml > 0.f) || !floorFieldMine()) return 0.f;
    FloorContacts* contacts = floorContactsFor(owner, now);
    if (!contacts) return 0.f;
    fp::floorfield::Contact& c = contacts->part[slot];
    if (!(c.loadMl > 0.f)) return 0.f;
    const float share = (std::min)(ml / c.loadMl, 1.f);
    float left = 0.f;
    for (float& lane : c.lane) { left += lane * share; lane -= lane * share; }
    c.loadMl = (std::max)(c.loadMl - left, 0.f);
    return left;
}

// Wounds is off (the view pass calls this each frame then): the blood of before must not come back with Wounds on.
static void floorFieldOff() noexcept {
    if (floorField.tilesUsed() || floorFieldInMl > 0.0) floorFieldClear();
    // The blood of the areas that the player left stays in the memory: it belongs to the game's save
    // (blood_save.inl), and a save with Wounds off must not lose it.
}

// ---- Saved blood (docs/BLOOD-FLUID-SCOPE.md): the floor blood of an area stays while the game runs ----
// The area that the player is in, as the game names it: the 16 bytes of the level's name in the world scene
// (`world` +0x140; the game finds the level's file and the level's saved state by these bytes; read in the game
// file 2026-12-04, not yet seen in a play session). 0: no area. `name` gets the text for the log.
static uint64_t floorAreaKey(char name[17]) noexcept {
    name[0] = 0;
    if (!floorAreaAdmitted.load(std::memory_order_relaxed)) return 0;
    const uintptr_t at = gameAt(fp::sig::world);
    if (!at || !readable(at, sizeof(uintptr_t))) return 0;
    const uintptr_t world = *reinterpret_cast<const uintptr_t*>(at);
    if (!world || !readable(world + fp::game::scene::areaName, 16)) return 0;
    char bytes[16];
    std::memcpy(bytes, reinterpret_cast<const void*>(world + fp::game::scene::areaName), 16);
    return fp::floorfield::areaKeyOf(bytes, name);
}

// The game loaded a scene (wounds.inl sees the change): the blood of the area that the player was in is kept,
// and the field is clear for the scene that comes.
static void floorFieldLeave() noexcept {
    if (!floorFieldMine()) return;
    char name[17];
    const uint64_t key = floorAreaKey(name); // for the log only: the name that the game gives at the scene change
    const bool known = floorKeeper.area() != 0;
    const unsigned kept = floorKeeper.left(floorField, double(GetTickCount64()) * 0.001);
    if (kept) wd::hit(wd::floor_area_kept);
    wd::event("floor_area scene_change name_now=%s name_readable=%d area_was_known=%d tiles_kept=%u areas=%u tiles_in_memory=%u", name,
              key ? 1 : 0, known ? 1 : 0, kept, floorKeeper.memory.areas(), floorKeeper.memory.tiles());
    floorFieldClear();
}

// Four times each second: which area is this, and does the memory hold its blood?
static void floorFieldArea(ULONGLONG now) noexcept {
    char name[17];
    const uint64_t key = floorAreaKey(name);
    const fp::floorfield::Keeper::Arrival a = floorKeeper.step(floorField, key, double(now) * 0.001);
    if (a.swapped) { // the area changed with no scene change: the field's blood was another area's
        for (FloorContacts& c : floorContacts) c = {};
        floorFieldClears.fetch_add(1, std::memory_order_relaxed);
    }
    if (!a.arrived) return;
    floorFieldInMl = floorField.totalMl();
    floorFieldSteppedMs = floorFieldDriedMs = now; // the time away is dried already
    if (a.tiles) wd::hit(wd::floor_area_back);
    wd::event("floor_area in name=%s tiles_back=%u away_s=%.0f swapped=%d areas=%u evicted=%u refused=%u", name, a.tiles, a.awaySec,
              a.swapped ? 1 : 0, floorKeeper.memory.areas(), floorKeeper.memory.evicted(), floorKeeper.memory.refused());
}

// A floor mark that was queued has landed (the drain of woundSplats). `ml` is its volume when the caller knew
// it; a mark with a size only gets the volume of its outline (blood_fluid.h stainVolumeMl). A mist fan lands
// as its specks.
static void floorFieldLand(const WoundSplat& q) noexcept {
    if (!floorFieldMine() || !std::isfinite(q.at[0] + q.at[1] + q.at[2])) return;
    floorField.atFloor(q.at[1]);
    if (q.kind == fp::blood::splatMistFan) {
        floorFieldInMl += double(fp::floorfield::depositMist(floorField, q.at[0], q.at[2], q.dir[0], q.dir[2], q.across, q.along, q.seed));
    } else {
        fp::blood::Stain stain;
        stain.across = q.across;
        stain.along = (std::max)(q.along, q.across);
        stain.volumeMl = q.ml > 0.f ? q.ml : fp::blood::stainVolumeMl(stain.across, stain.along);
        fp::floorfield::depositStain(floorField, q.at[0], q.at[2], q.dir[0], q.dir[2], stain);
        floorFieldInMl += double(stain.volumeMl);
    }
    wd::hit(wd::floor_landed);
}

// A wound loses `ml` onto the floor at (x, z).
static void floorFieldBleed(float x, float floorY, float z, float ml) noexcept {
    if (!(ml > 0.f) || !std::isfinite(x + floorY + z) || !floorFieldMine()) return;
    floorField.atFloor(floorY);
    floorField.deposit(x, z, ml);
    floorFieldInMl += double(ml);
}

// A part of `owner` is at `pos`. When it is within `reachUp` above the floor (and not more than 10 cm under
// it), it touches the floor with a footprint of `radius`; if not, it is lifted. Returns the millilitres that
// it took from the floor in this step (a body in a pool gets its stain from that). `cameFrom`, when given,
// gets the unit direction from the part back along its slide.
static float floorFieldTouch(uintptr_t owner, unsigned slot, const float pos[3], float floorY, float reachUp, float radius,
                             ULONGLONG now, float* cameFrom = nullptr) noexcept {
    if (slot >= 20 || !floorFieldMine()) return 0.f;
    FloorContacts* contacts = floorContactsFor(owner, now);
    if (!contacts) { wd::hit(wd::floor_no_contact_slot); return 0.f; }
    fp::floorfield::Contact& c = contacts->part[slot];
    const float above = pos[1] - floorY;
    if (!std::isfinite(pos[0] + above + pos[2]) || above < -10.f || above > reachUp) {
        fp::floorfield::Field::lift(c);
        return 0.f;
    }
    floorField.atFloor(floorY + 1.5f);
    const float took = floorField.sweep(c, pos[0], pos[2], radius);
    if (cameFrom) { cameFrom[0] = -c.dirX; cameFrom[1] = 0.f; cameFrom[2] = -c.dirZ; }
    return took;
}
// True when a part of `owner` carries blood.
static bool floorFieldCarries(uintptr_t owner) noexcept {
    for (const FloorContacts& c : floorContacts)
        if (c.owner == owner)
            for (const fp::floorfield::Contact& part : c.part)
                if (part.loadMl > 0.01f) return true;
    return false;
}

// One time for each frame: the liquid runs (100 passes each second, 4 at most in one frame) and dries. Then
// the numbers for the status file.
static void floorFieldStep(ULONGLONG now) noexcept {
    if (!floorFieldMine()) return;
    if (const unsigned stops = floorFieldStops.load(std::memory_order_relaxed); stops != floorFieldStopsSeen) {
        floorFieldStopsSeen = stops; // the mod stopped (F7) and runs again: the floor starts clean
        floorFieldClear(); // (the memory of the other areas stays, as with Wounds off)
    }
    floorSaveDrain(now); // the game loaded a save or started a new game: that save's blood (blood_save.inl)
    if (now - floorAreaReadMs >= 250) {
        floorAreaReadMs = now;
        floorFieldArea(now);
        wd::gauge(wd::g_floor_area_known, floorKeeper.area() ? 1u : 0u); // 0 for long: the game's name of the area is not readable
        wd::gauge(wd::g_floor_areas_kept, floorKeeper.memory.areas());
        wd::gauge(wd::g_floor_tiles_kept, floorKeeper.memory.tiles());
    }
    if (!floorFieldSteppedMs) floorFieldSteppedMs = floorFieldDriedMs = now;
    const int passes = int((std::min)((now - floorFieldSteppedMs) / 10ull, 4ull));
    if (passes > 0) {
        LARGE_INTEGER ticksPerSec{}, t0{}, t1{};
        QueryPerformanceFrequency(&ticksPerSec);
        QueryPerformanceCounter(&t0);
        const unsigned stepped = floorField.relax(passes);
        QueryPerformanceCounter(&t1);
        floorFieldSteppedMs = passes == 4 ? now : floorFieldSteppedMs + ULONGLONG(passes) * 10ull; // keep the remainder: 100 passes each second
        wd::gauge(wd::g_floor_relax_us, unsigned((t1.QuadPart - t0.QuadPart) * 1000000ll / (std::max)(ticksPerSec.QuadPart, 1ll)));
        wd::gauge(wd::g_floor_tiles_stepped, stepped);
    }
    // Drying is slow: one step each 4 s is enough. Each step changes each wet tile, and a changed tile goes to
    // the floor maps again (a step each second sent 200,000 tiles in one play session).
    if (now - floorFieldDriedMs >= 4000) {
        floorField.dry(float(now - floorFieldDriedMs) * 0.001f);
        floorFieldDriedMs = now;
        double carried = 0.0;
        for (const FloorContacts& c : floorContacts)
            for (const fp::floorfield::Contact& part : c.part) carried += double(part.loadMl);
        wd::gauge(wd::g_floor_tiles, floorField.tilesUsed());
        wd::gauge(wd::g_floor_in_ml10, unsigned(floorFieldInMl * 10.0));
        wd::gauge(wd::g_floor_wet_ml10, unsigned(floorField.wetMl() * 10.0));
        wd::gauge(wd::g_floor_dry_ml10, unsigned(floorField.dryMl() * 10.0));
        wd::gauge(wd::g_floor_carried_ml10, unsigned(carried * 10.0));
        wd::gauge(wd::g_floor_lost_ml10, unsigned(floorField.lostMl() * 10.0));
        wd::gauge(wd::g_floor_recycled_ml10, unsigned(floorField.recycledMl() * 10.0));
    }
}
