// Blood on an item as a liquid: the mod's side of fp::itemfield::Field (blood_item_field.h,
// docs/BLOOD-FLUID-SCOPE.md section 6c, stage 5C). Included inside item_bake.inl, after itemTextures.
//
// Rules:
//  - Render thread only, with woundLock held. A hit arrives on any thread as an ItemMark (itemBloodAdd); the paint
//    step pours it into the item's liquid here and the mark is gone. So the liquid is the one store of the blood.
//  - The liquid steps at a fixed rate from stepWeaponBloodLocked (wound_drops.inl), which also sends its drops to
//    the floor with their volume. Nothing here draws.

constexpr float itemLiquidStepSec = 1.f / 60.f;
constexpr int itemLiquidStepsMost = 4;          // steps in one frame at most: a slow frame does not make a long stall
constexpr float itemLiquidFlungAt = 3.f * fp::itemfield::gravityCmS2;   // a push above this throws the drops (a swing)

// The item's entry that has a liquid; null when it has none.
static ItemTexture* itemLiquidEntry(uintptr_t node) noexcept {
    for (ItemTexture& t : itemTextures)
        if (t.node == node && t.liquid && t.liquid->built()) return &t;
    return nullptr;
}

static void itemLiquidFree(ItemTexture& t) noexcept {
    delete t.liquid;
    t.liquid = nullptr;
    if (t.feed.tex && t.feed.context == wglGetCurrentContext()) glDeleteTextures(1, &t.feed.tex); // item_surface.inl
    t.feed = {};
}
// True while the game's own shader draws this item's liquid (item_surface.inl): the paint of its maps then paints no blood.
static bool surfaceDrawsItem(const ItemTexture& t, ULONGLONG now) { return t.feed.fedAt && now - t.feed.fedAt < 1000; }

// Makes the entry's liquid from its mesh (one time), then pours each waiting hit of this item into it. A hit with
// no place on the item is counted and logged. Its volume: 0.1 mL for a nick to 1.1 mL for the heaviest hit (an
// ASSUMPTION: no source says how much blood one hit leaves on a blade; BLOOD-TUNING.md).
static void itemLiquidPour(ItemTexture& t) {
    if (!t.vertices || t.vertices->empty()) return;
    if (!t.liquid) {
        t.liquid = new (std::nothrow) fp::itemfield::Field();
        if (t.liquid && !t.liquid->build(t.vertices->data(), t.vertices->size() / 5, readWeaponBox(t.node).longAxis)) itemLiquidFree(t);
        if (t.liquid)
            wd::event("item_liquid node=%llx cells=%dx%d cell_cm=%.2f long=%d wide=%d", (unsigned long long)t.node, t.liquid->along(),
                      t.liquid->across(), double(t.liquid->cellCm()), t.liquid->longAxis(), t.liquid->wideAxis());
    }
    for (ItemMark& mark : itemMarks) {
        if (!mark.live() || mark.owner != t.node) continue;
        const float ml = mark.volumeMl > 0.f ? mark.volumeMl : 0.1f + mark.severity * mark.severity;
        const float landed = t.liquid ? t.liquid->deposit(mark.local, mark.halfLength, mark.halfWidth, ml) : 0.f;
        wd::event("item_pour node=%llx hit=%.1f,%.1f,%.1f ml=%.2f landed=%.2f", (unsigned long long)t.node, double(mark.local[0]),
                  double(mark.local[1]), double(mark.local[2]), double(ml), double(landed));
        if (!(landed > 0.f)) wd::hit(wd::item_mark_off_mesh);
        mark = {};
    }
}

// The drops that left an item's liquid in one frame. Drops under gravity keep their places (4 at most; more join
// the last one). Drops that a swing threw are one volume: the caller makes a few stains of it.
struct ItemDrops {
    unsigned gravity = 0, flung = 0;
    float gravityAt[4][3]{}; // in the world
    float gravityMl[4]{};
    float flungMl = 0.f;
};

// Steps the liquid of `node`. `wpose` is the item's drawn pose and `tipWorld` its tip in the world; the push on the
// liquid comes from the tip's motion (blood_item_field.h pushFromMotion), timed with the fine clock. `run` false:
// the game's time stands still (a pause), so nothing runs or dries, and the motion starts again after it.
// False: the item has no liquid.
static bool itemLiquidStep(uintptr_t node, const float wpose[12], const float tipWorld[3], ULONGLONG now, bool run, ItemDrops& out) {
    ItemTexture* const entry = itemLiquidEntry(node);
    if (!entry) return false;
    fp::itemfield::Field& liquid = *entry->liquid;
    ItemLiquidMotion& m = entry->motion;
    LARGE_INTEGER ticks{}, perSec{};
    QueryPerformanceCounter(&ticks);
    QueryPerformanceFrequency(&perSec);
    const float dt = m.ticks ? float(double(ticks.QuadPart - m.ticks) / double((std::max)(perSec.QuadPart, 1ll))) : 0.f;
    m.ticks = ticks.QuadPart;
    if (!run) { m.motion.known = false; m.driedAt = now; return true; }
    if (!m.driedAt) m.driedAt = now;
    float pushWorld[3], push[3]{};
    const float accelSize = fp::itemfield::pushFromMotion(m.motion, tipWorld, dt, pushWorld);
    for (int k = 0; k < 3; ++k) { // into the mesh's frame: along each axis of the pose
        const float* axis = wpose + k * 3;
        const float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
        push[k] = length > 1e-4f ? (pushWorld[0] * axis[0] + pushWorld[1] * axis[1] + pushWorld[2] * axis[2]) / length : 0.f;
    }
    const bool thrown = accelSize > itemLiquidFlungAt;
    if (dt > 0.f && dt <= fp::itemfield::pushPauseSec) m.carry += dt;
    int steps = int(m.carry / itemLiquidStepSec);
    if (steps > itemLiquidStepsMost) { steps = itemLiquidStepsMost; m.carry = 0.f; }
    else m.carry -= float(steps) * itemLiquidStepSec;
    LARGE_INTEGER before{}, after{};
    QueryPerformanceCounter(&before);
    for (int s = 0; s < steps; ++s)
        liquid.step(itemLiquidStepSec, push, [&](const fp::itemfield::Drop& drop) {
            if (thrown) { out.flungMl += drop.ml; ++out.flung; return; }
            const unsigned slot = out.gravity < 4 ? out.gravity++ : 3u;
            if (out.gravityMl[slot] <= 0.f) outOfPose(wpose, drop.local, true, out.gravityAt[slot]);
            out.gravityMl[slot] += drop.ml;
        });
    QueryPerformanceCounter(&after);
    if (steps) wd::gauge(wd::g_item_step_us, unsigned((after.QuadPart - before.QuadPart) * 1000000ll / (std::max)(perSec.QuadPart, 1ll)));
    if (now - m.driedAt >= 1000) {
        liquid.dry(float(now - m.driedAt) * 0.001f);
        m.driedAt = now;
    }
    return true;
}

// A clean of the item `id` (the brush): the liquid of each of its entries goes. The next paint puts the clean texture back.
static unsigned itemLiquidCleaned(int id, uintptr_t object) {
    unsigned cleaned = 0;
    for (ItemTexture& t : itemTextures)
        if (t.node && t.liquid && itemNodeCleaned(t.node, id, object)) { t.liquid->clear(); ++cleaned; }
    return cleaned;
}

// The numbers of all item liquids, for the status file (one time each second, from markRecordGauges).
static void itemLiquidGauges() {
    double in = 0.0, wet = 0.0, dry = 0.0, dropped = 0.0;
    unsigned count = 0;
    for (const ItemTexture& t : itemTextures) {
        if (!t.node || !t.liquid || !t.liquid->built()) continue;
        ++count;
        in += t.liquid->inMl(); wet += t.liquid->wetMl() + t.liquid->hangMl(); dry += t.liquid->dryMl(); dropped += t.liquid->droppedMl();
    }
    wd::gauge(wd::g_item_liquids, count);
    wd::gauge(wd::g_item_in_ml100, unsigned(in * 100.0)); wd::gauge(wd::g_item_wet_ml100, unsigned(wet * 100.0));
    wd::gauge(wd::g_item_dry_ml100, unsigned(dry * 100.0)); wd::gauge(wd::g_item_dropped_ml100, unsigned(dropped * 100.0));
}

// The same step for wound_drops.inl, which is earlier in the file order and does not know ItemDrops.
static bool itemLiquidStepFor(uintptr_t node, const float wpose[12], const float tipWorld[3], ULONGLONG now, bool run, unsigned& gravity,
                              float gravityAt[4][3], float gravityMl[4], unsigned& flung, float& flungMl, float& wetMl) {
    ItemDrops drops;
    if (!itemLiquidStep(node, wpose, tipWorld, now, run, drops)) return false;
    gravity = drops.gravity;
    flung = drops.flung;
    flungMl = drops.flungMl;
    std::memcpy(gravityAt, drops.gravityAt, sizeof drops.gravityAt);
    std::memcpy(gravityMl, drops.gravityMl, sizeof drops.gravityMl);
    const ItemTexture* const entry = itemLiquidEntry(node);
    wetMl = entry ? float(entry->liquid->wetMl()) : 0.f;
    return true;
}
