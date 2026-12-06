// Drops of blood in the air, marks of flung drops on walls, and the blood on weapons. Included inside wounds.inl
// (after blood_contact.inl); every function here runs under woundLock on the render thread.
//
// Two stores, on purpose. `woundDrips` is a ring for drops in the air: a slot lives for the flight only.
// `woundWallMarks` holds the drops that hit a wall. Before this split one ring held both, and each new drop in
// the air overwrote a wall mark (measured in a play session: 123 of 128 slots in use).

constexpr unsigned woundWallMarkLimit = 96;
// A wall mark is the record (mark_record.h): target world, local = the place in the level, halfWidth = its radius.
struct WallMark : fp::mark::MarkRecord {
    float flight = 0.f; // the drop's time in the air (s): the mark starts to dry when it lands
    uint8_t seed6 = 0, streakClass = 0;
};
static WallMark woundWallMarks[woundWallMarkLimit];
static ULONGLONG woundWallMarkShownBorn[woundWallMarkLimit];

// Keeps a flung drop that hit a wall. A full store gives up its oldest mark.
static void keepWallMark(const WoundDrip& d) noexcept {
    WallMark mark{};
    mark.target = fp::mark::Target::world;
    for (int k = 0; k < 3; ++k) mark.local[k] = d.from[k];
    mark.halfWidth = mark.halfLength = d.radius * fp::blood::tune(fp::blood::Tune::wallMarkScale); // one mark stands for a group of stains
    mark.born = d.born;
    mark.flight = d.flight;
    mark.seed6 = d.seed6;
    mark.streakClass = d.streakClass;
    // No join: each drop keeps its place. A full store gives up its oldest mark (mark_record.h: the one rule).
    const unsigned pick = fp::mark::placeFor(woundWallMarks, woundWallMarkLimit, mark, 0.f, woundWallMarkLimit).slot;
    const bool free = !woundWallMarks[pick].live();
    wd::hit(free ? wd::wall_mark_kept : wd::wall_mark_evicted);
    woundWallMarks[pick] = mark;
    woundWallMarkShownBorn[pick] = 0;
    wd::event("wall_mark at=%.0f,%.0f,%.0f radius=%.2f streak=%u dry_s=%.0f evicted=%d", double(d.from[0]), double(d.from[1]),
              double(d.from[2]), double(d.radius), unsigned(d.streakClass), double(fp::blood::dryingSeconds(d.radius)), free ? 0 : 1);
}

// A flung drop that the level grid let through: its straight path against the static meshes (walls, pillars,
// steps). A hit makes it a wall drop that ends there, and takes back the floor stain that was queued for the
// place behind the wall. The path's last 6 cm is not tested: there the drop meets the floor, which has its stain.
static void stopDropAtMesh(WoundDrip& d) noexcept {
    d.meshTested = 1;
    const float seg[3] = {d.from[0] - d.start[0], d.from[1] - d.start[1], d.from[2] - d.start[2]};
    const float length = std::sqrt(seg[0] * seg[0] + seg[1] * seg[1] + seg[2] * seg[2]);
    if (!(length > 8.f)) return;
    const float keep = (length - 6.f) / length;
    const float end[3] = {d.start[0] + seg[0] * keep, d.start[1] + seg[1] * keep, d.start[2] + seg[2] * keep};
    const float at = sceneRayHit(0, d.start, end);
    if (at < 0.f) return;
    const float share = at * keep;
    for (WoundSplat& q : woundSplats) // the stain queued for where the drop would have landed
        if (q.active && std::fabs(q.at[0] - d.from[0]) < 0.01f && std::fabs(q.at[2] - d.from[2]) < 0.01f) q.active = 0;
    for (int k = 0; k < 3; ++k) d.from[k] = d.start[k] + seg[k] * share;
    d.flight *= (std::max)(share, 0.05f);
    d.state = 3;
    wd::hit(wd::drop_hit_mesh);
}

// The falling drops and the wall marks of one view, nearest first.
static void woundDropUniformsLocked(const float* view, ULONGLONG now, WoundUniforms& out) {
    struct ShownDrip { float distanceSq, centre[3], w; unsigned index; bool kept; };
    struct FallCandidate { float sq, a[4], b[4]; };
    ShownDrip drops[woundWallMarkLimit];
    FallCandidate falls[woundDripLimit];
    unsigned dropCount = 0, fallTotal = 0, inAir = 0, marks = 0;
    sceneRayThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    for (unsigned di = 0; di < woundDripLimit; ++di) {
        WoundDrip& d = woundDrips[di];
        if (!d.born) continue;
        if (d.state == 1) resolveFlungDrip(d, 0);
        if (d.state == 2 && !d.meshTested) stopDropAtMesh(d);
        const float airAge = float(now - d.born) / 1000.f;
        const float maxAir = d.flight > 0.f ? (std::min)(d.flight + 0.020f, 1.2f) : 1.2f;
        if (airAge < maxAir) {
            ++inAir;
            const float g981 = 981.f;
            const float span = d.flight > 0.f ? (std::min)(airAge / d.flight, 1.f) : 0.f;
            float at[3], vel[3];
            for (int k = 0; k < 3; ++k) {
                at[k] = d.start[k] + (d.from[k] - d.start[k]) * span;
                vel[k] = d.flight > 0.f && span < 1.f ? (d.from[k] - d.start[k]) / d.flight : 0.f;
            }
            if (d.state == 0) {
                // A passive drip (start == from): free fall from start[1].
                at[1] -= 0.5f * g981 * airAge * airAge;
                vel[1] -= g981 * airAge;
            } else {
                // A ballistic arc whose end at span 1 is exactly `from`.
                const float arc = 0.5f * g981 * d.flight * d.flight;
                at[1] += arc * span * (1.f - span);
                vel[1] += d.flight > 1e-3f ? (arc * (1.f - 2.f * span) / d.flight) : 0.f;
            }
            float c[3];
            for (int k = 0; k < 3; ++k) c[k] = at[0] * view[k] + at[1] * view[4 + k] + at[2] * view[8 + k] + view[12 + k];
            const float sq = c[0] * c[0] + c[1] * c[1] + c[2] * c[2];
            if (std::isfinite(sq) && sq < woundReachCm * woundReachCm && c[2] < -12.f) {
                FallCandidate& fc = falls[fallTotal++];
                fc.sq = sq;
                fc.a[0] = c[0]; fc.a[1] = c[1]; fc.a[2] = c[2]; fc.a[3] = (std::max)(0.25f * d.radius + 0.12f, 0.28f);
                fc.b[0] = vel[0] * view[0] + vel[1] * view[4] + vel[2] * view[8];
                fc.b[1] = vel[0] * view[1] + vel[1] * view[5] + vel[2] * view[9];
                fc.b[2] = vel[0] * view[2] + vel[1] * view[6] + vel[2] * view[10];
                fc.b[3] = 0.f;
            }
        }
        // The flight is over. A drop that hit a wall becomes a wall mark. A drop that went to the floor is in the
        // floor layer already (queueSplat), so its slot is free: it must not show as a mark at a point in the air.
        if (d.state == 3 && airAge >= d.flight) { keepWallMark(d); d = {}; }
        else if (airAge >= maxAir) d = {};
    }
    for (unsigned mi = 0; mi < woundWallMarkLimit; ++mi) {
        WallMark& d = woundWallMarks[mi];
        if (!d.live()) continue;
        const float age = float(now - d.born) / 1000.f;
        if (age > woundDripSeconds) { d = {}; woundWallMarkShownBorn[mi] = 0; continue; }
        ++marks;
        ShownDrip s{0.f, {}, 0.f, mi, woundWallMarkShownBorn[mi] == d.born};
        for (int k = 0; k < 3; ++k)
            s.centre[k] = d.local[0] * view[k] + d.local[1] * view[4 + k] + d.local[2] * view[8 + k] + view[12 + k];
        s.distanceSq = s.centre[0] * s.centre[0] + s.centre[1] * s.centre[1] + s.centre[2] * s.centre[2];
        if (!std::isfinite(s.distanceSq) || !(s.distanceSq < woundReachCm * woundReachCm)) continue;
        const float dry = std::clamp((age - d.flight) / fp::blood::dryingSeconds(d.halfWidth), 0.f, 1.f);
        s.w = fp::blood::packDripWord(d.halfWidth, dry, d.seed6, d.streakClass, true);
        drops[dropCount++] = s;
    }
    out.falls = (std::min)(fallTotal, 16u);
    std::partial_sort(falls, falls + out.falls, falls + fallTotal,
                      [](const FallCandidate& l, const FallCandidate& r) { return l.sq < r.sq; });
    for (unsigned k = 0; k < out.falls; ++k) {
        memcpy(out.fA[k], falls[k].a, sizeof out.fA[k]);
        memcpy(out.fB[k], falls[k].b, sizeof out.fB[k]);
    }
    activeDripsCount.store(marks + inAir, std::memory_order_relaxed);
    // A mark that was shown in the last frame keeps its place before a new one at a similar distance.
    std::sort(drops, drops + dropCount, [](const ShownDrip& l, const ShownDrip& r) {
        const float effL = l.kept ? l.distanceSq * 0.65f : l.distanceSq;
        const float effR = r.kept ? r.distanceSq * 0.65f : r.distanceSq;
        return effL < effR;
    });
    memset(woundWallMarkShownBorn, 0, sizeof woundWallMarkShownBorn);
    const unsigned dripCount = (std::min)(dropCount, woundDripShown);
    for (unsigned k = 0; k < dripCount; ++k) {
        woundWallMarkShownBorn[drops[k].index] = woundWallMarks[drops[k].index].born;
        const float v[4] = {drops[k].centre[0], drops[k].centre[1], drops[k].centre[2], drops[k].w};
        memcpy(out.d[k], v, sizeof v);
    }
    out.drips = dripCount;
    wd::gauge(wd::g_drops_in_air, inAir);
    wd::gauge(wd::g_wall_marks, marks);
    wd::gauge(wd::g_wall_marks_shown, dripCount);
}

// The floor height below a weapon: from its holder, or from the player for a loose weapon.
static float weaponFloorY(const WeaponBlood& wb, float fallbackY) noexcept {
    float floorY = fallbackY;
    __try {
        const uintptr_t refChar = wb.holder ? wb.holder
                                            : (gameAt(fp::sig::playerRoot) ? *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)) : 0);
        if (refChar && readable(refChar, field::character::chestPosition + 12)) {
            const float* ch = reinterpret_cast<const float*>(refChar + field::character::chestPosition);
            const unsigned st = *reinterpret_cast<const unsigned*>(refChar + field::character::stateFlags);
            estimateCharacterFloorY(refChar, ch[1], (st & 0xA00u) != 0, floorY);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return floorY;
}

// Blood on weapons, once a frame.
// The game's amount (TWeaponBlood +8, 0 to 1) is the picture of the stain. It does not say how much liquid is
// left. The liquid is `WeaponBlood::film` (fp::blood::BladeFilm, blood_fluid.h): the game adding blood puts free
// liquid on the blade; drips and cast-off take it off; with none left, nothing falls and a swing throws nothing.
// Before this, drips and cast-off ran while the amount was above 0.01, and the stain drain stops at 0.26, so a
// blade dripped without end (measured in a play session: amount 0.26000008 with the drop store full).
static bool itemLiquidStepFor(uintptr_t node, const float wpose[12], const float tipWorld[3], ULONGLONG now, bool run, unsigned& gravity,
                              float gravityAt[4][3], float gravityMl[4], unsigned& flung, float& flungMl, float& wetMl); // item_bake.inl
static void stepWeaponBloodLocked(ULONGLONG now, float fadeDt) {
    float maxAmount = 0.f, maxFreeMl = 0.f;
    unsigned tracked = 0, wetBlades = 0;
    __try { takeGameWeaponBlood(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    for (WeaponBlood& wb : weaponBlood) {
        if (!wb.node) continue;
        float wpose[12];
        if (!meshPose(wb.node, wpose)) continue;
        ++tracked;
        const fp::blood::WeaponBox wbox = readWeaponBox(wb.node);
        const int L = wbox.longAxis;
        const float* const longAxis = wpose + L * 3;
        const float axisLength = std::sqrt(longAxis[0] * longAxis[0] + longAxis[1] * longAxis[1] + longAxis[2] * longAxis[2]);
        const float downAlong = axisLength > 1e-4f ? -longAxis[1] / axisLength : 0.f;
        float* gameAmount = nullptr;
        __try { gameAmount = gameWeaponBloodAmount(wb.node); } __except (EXCEPTION_EXECUTE_HANDLER) { gameAmount = nullptr; }
        const float amount = gameAmount && std::isfinite(*gameAmount) ? std::clamp(*gameAmount, 0.f, 1.f) : 0.f;
        if (amount > maxAmount) maxAmount = amount;
        const float mass = std::sqrt(amount);
        const float drain = weaponDrainPerDrop();
        const float faceArea = fp::blood::bladeFaceAreaCm2(wbox.half);
        // A weapon first seen with blood on it: only the part above the dry stain level counts as fresh.
        if (wb.film.lastAmount < 0.f) wb.film.lastAmount = (std::min)(amount, fp::blood::castOffResidualFloor);
        const float added = fp::blood::bladeFilmObserve(wb.film, amount, faceArea);
        if (added > 0.f) {
            wd::event("blade_blood_unseen_hit node=%llx amount=%.3f added_ml=%.3f free_ml=%.3f face_cm2=%.0f", (unsigned long long)wb.node,
                      double(amount), double(added), double(wb.film.freeMl), double(faceArea));
        }
        bool drawn = true;
        __try {
            if (readable(wb.node, field::sceneNode::passMask + 4))
                drawn = (*(const unsigned*)(wb.node + field::sceneNode::passMask) & 0x1000001u) != 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        int lowest = -1;
        float lowestY = 0.f;
        for (unsigned k = 0; k < bloodSpotsPerWeapon; ++k) {
            if (!(wb.amount[k] > 0.f)) continue;
            if (fadeDt > 0.f) wb.local[k][L] += downAlong * weaponRunSpeed * mass * fadeDt;
            fp::blood::clampSpotToWeaponBox(wbox, wb.local[k]);
            float world[3];
            outOfPose(wpose, wb.local[k], true, world);
            if (lowest < 0 || world[1] < lowestY) { lowest = int(k); lowestY = world[1]; }
        }
        float seeded[3]{};
        if (lowest < 0) fp::blood::seedWeaponStainSpot(wbox, wpose, mass, seeded);
        const float* from = lowest >= 0 ? wb.local[lowest] : seeded;
        // The item's liquid (item_liquid.inl) gives the drops: where each one leaves and its volume. An item with no
        // liquid (its mesh could not be read) keeps the film number below.
        unsigned liquidDrops = 0, liquidFlung = 0;
        float liquidAt[4][3]{}, liquidMl[4]{}, liquidFlungMl = 0.f, liquidWetMl = 0.f, liquidTip[3]{};
        bool flungOut = false; // the thrown volume of this frame went out as stains
        fp::blood::weaponTipWorld(wbox, wpose, liquidTip);
        const bool liquid = drawn && itemLiquidStepFor(wb.node, wpose, liquidTip, now, fadeDt > 0.f, liquidDrops, liquidAt, liquidMl, liquidFlung, liquidFlungMl, liquidWetMl);
        if (liquid) { wb.film.freeMl = liquidWetMl; wb.film.dripMl = 0.f; } // the wet blood that a touch can take from this blade
        const bool wasWet = wb.film.freeMl > 0.f;
        const int fallen = liquid ? int(liquidDrops) : (drawn && fadeDt > 0.f) ? fp::blood::bladeFilmDrip(wb.film, fadeDt, downAlong) : 0;
        if (wasWet && !(wb.film.freeMl > 0.f))
            wd::event("blade_drip_end node=%llx amount=%.3f", (unsigned long long)wb.node, double(amount));
        for (int n = 0; n < fallen; ++n) {
            wd::hit(wd::drop_from_blade);
            if (drain > 0.f && gameAmount) __try { *gameAmount = fp::blood::drainWeaponAmount(*gameAmount, drain, 1, false); } __except (EXCEPTION_EXECUTE_HANDLER) {}
            float world[3];
            if (liquid) std::memcpy(world, liquidAt[n], sizeof world);
            else outOfPose(wpose, from, true, world);
            WoundDrip& d = woundDrips[woundDripNext];
            woundDripNext = (woundDripNext + 1) % woundDripLimit;
            const uint32_t salt = uint32_t(now) * 2654435761u + woundDripNext * 524287u;
            const float dripFloorY = weaponFloorY(wb, world[1] - 85.f);
            const float fallH = std::clamp(world[1] - dripFloorY, 0.f, 240.f);
            const float fallSec = std::sqrt(2.f * fallH / 981.f);
            const fp::blood::Stain stain = fp::blood::sampleStain(fp::blood::StainClass::passiveDrop, salt, 0.f, fallH);
            d.from[0] = world[0] + float(int(salt % 7) - 3) * 0.45f;
            d.from[1] = world[1];
            d.from[2] = world[2] + float(int((salt >> 8) % 7) - 3) * 0.45f;
            d.radius = stain.across;
            d.born = now;
            memcpy(d.start, d.from, sizeof d.start);
            d.flight = fallSec;
            d.state = 0;
            d.seed6 = stain.seed6;
            d.streakClass = stain.streakClass;
            const float ang = float((salt >> 12) & 255u) * (6.2831853f / 256.f);
            const float dirEcc[3] = {std::cos(ang), 0.f, std::sin(ang)};
            const float landPt[3] = {d.from[0], dripFloorY + 2.f, d.from[2]};
            queueSplat(landPt, stain.along > stain.across * 1.15f ? dirEcc : nullptr, stain.across, stain.along, stain.thickness,
                       float(salt % 10000u) / 10000.f, 0, fallSec, liquid ? liquidMl[n] : stain.volumeMl);
        }
        // Cast-off: the speed of the blade tip (not of the grip), so swings, flourishes, and thrown weapons count.
        if (fadeDt > 0.f) {
            float tipNow[3];
            fp::blood::weaponTipWorld(wbox, wpose, tipNow);
            float v[3] = {tipNow[0] - wb.lastAt[0], tipNow[1] - wb.lastAt[1], tipNow[2] - wb.lastAt[2]};
            const bool had = wb.lastTick != 0;
            const float dt = had ? float(now - wb.lastTick) / 1000.f : 0.f;
            memcpy(wb.lastAt, tipNow, sizeof wb.lastAt);
            wb.lastTick = now;
            wb.castCooldown = (std::max)(wb.castCooldown - fadeDt, 0.f);
            wb.holder = amount > 0.01f ? weaponHolderOf(wb.node) : 0;
            const bool fling = liquid && liquidFlungMl > 0.f; // a swing threw this volume off the item's liquid
            if (drawn && had && dt > 0.004f && dt < 0.2f && (amount > 0.01f || fling)) {
                for (float& c : v) c /= dt;
                const float speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                const float flat = std::sqrt(v[0] * v[0] + v[2] * v[2]);
                bool attacking = false;
                if (wb.holder && readable(wb.holder, field::character::motionProgress + 4) &&
                    readable(wb.holder, field::character::motion + 4)) {
                    const uint32_t motion = *(const uint32_t*)(wb.holder + field::character::motion);
                    const float progress = *(const float*)(wb.holder + field::character::motionProgress);
                    attacking = motion >= 5 && motion <= 12 && progress >= (motion == woundThrustMotion ? 0.28f : 0.16f);
                }
                if (liquid ? fling && speed > 1.f && flat > 1e-3f
                           : fp::blood::shouldEmitWeaponCastOff(attacking, wb.holder != 0, speed, flat, wb.castCooldown)) {
                    wb.castCooldown = 0.22f;
                    // The liquid's many small drops of this frame land as 3 stains at most, with all of their volume.
                    const int drops = liquid ? std::clamp(int(liquidFlung), 1, 3) : fp::blood::bladeFilmCastOff(wb.film, speed);
                    flungOut = liquid;
                    wd::hit(drops > 0 ? wd::blade_cast_off_swings : wd::blade_swings_dry);
                    if (drops > 0)
                        wd::event("cast_off node=%llx drops=%d tip_cms=%.0f free_ml_left=%.3f amount=%.3f", (unsigned long long)wb.node,
                                  drops, double(speed), double(wb.film.freeMl + wb.film.dripMl), double(amount));
                    const float dir3[3] = {v[0] / speed, v[1] / speed, v[2] / speed};
                    const float dirFlat[3] = {v[0] / flat, 0.f, v[2] / flat};
                    const uint32_t salt = uint32_t(now) * 2654435761u + uint32_t(uintptr_t(wb.node) >> 4) * 40503u;
                    for (int j = 0; j < drops; ++j) {
                        wd::hit(wd::drop_cast_off);
                        const uint32_t dSalt = salt + uint32_t(j) * 747796405u;
                        float at[3]{}, baseFlight = 0.2f;
                        fp::blood::buildCastOffTrajectory(tipNow, v, speed, salt, j, at, baseFlight);
                        const fp::blood::Stain stain = fp::blood::sampleStain(fp::blood::StainClass::castOff, dSalt, speed, 0.f);
                        WoundDrip& d = woundDrips[woundDripNext];
                        woundDripNext = (woundDripNext + 1) % woundDripLimit;
                        memcpy(d.from, at, sizeof d.from);
                        memcpy(d.start, tipNow, sizeof d.start);
                        d.radius = stain.across;
                        d.flight = baseFlight;
                        d.born = now;
                        d.state = 1; d.meshTested = 0;
                        d.seed6 = stain.seed6;
                        d.streakClass = stain.streakClass;
                        resolveFlungDrip(d, wb.holder);
                        const float wallFrac = d.state == 3 && baseFlight > 1e-4f ? std::clamp(d.flight / baseFlight, 0.05f, 1.f) : 1.f;
                        if (tryAddCharacterSpatter(wb.holder, tipNow, at, dir3, wallFrac, stain.across, stain.along, dSalt)) {
                            wd::hit(wd::drop_hit_character);
                            d = {};
                        } else if (d.state != 3) {
                            wd::hit(wd::drop_to_floor);
                            const float landPt[3] = {d.from[0], weaponFloorY(wb, tipNow[1] - 90.f) + 2.f, d.from[2]};
                            queueSplat(landPt, dirFlat, stain.across, stain.along, stain.thickness, float(dSalt % 10000u) / 10000.f, 1, d.flight,
                                       liquid ? liquidFlungMl / float(drops) : stain.volumeMl);
                        }
                    }
                    if (drops > 0 && drain > 0.f && gameAmount)
                        __try { *gameAmount = fp::blood::drainWeaponAmount(*gameAmount, drain, drops, true); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                }
            }
        }
        if (liquid && liquidFlungMl > 0.f && !flungOut) {
            // The thrown volume had no flight (the item did not move in the picture): it falls below the tip.
            const float landPt[3] = {liquidTip[0], weaponFloorY(wb, liquidTip[1] - 90.f) + 2.f, liquidTip[2]};
            const fp::blood::Stain stain = fp::blood::sampleStain(fp::blood::StainClass::passiveDrop, uint32_t(now) * 2654435761u, 0.f, 90.f);
            queueSplat(landPt, nullptr, stain.across, stain.along, stain.thickness, 0.5f, 0, 0.3f, liquidFlungMl);
        }
        if (wb.film.freeMl > 0.f) ++wetBlades;
        maxFreeMl = (std::max)(maxFreeMl, wb.film.freeMl + wb.film.dripMl);
    }
    activeWeaponBloodMax.store(maxAmount, std::memory_order_relaxed);
    wd::bladeAmountMax.store(maxAmount, std::memory_order_relaxed);
    wd::bladeFreeMlMax.store(maxFreeMl, std::memory_order_relaxed);
    wd::gauge(wd::g_blades_tracked, tracked);
    wd::gauge(wd::g_blades_wet, wetBlades);
}

// Moves a contact point onto the centre line of the weapon's drawn mesh, and gives the blade's axis in the world.
// The game's contact point is the mean of the contact on the victim: a play session gave points up to 12 cm off
// the blade, where no blade pixel is, so the mark was not drawn. The mesh's long axis is its box's longest side
// (the game's weapon meshes run along local +Y, 0x1006FC). False when the mesh cannot be read: the point stays.
static bool snapPointToBlade(uintptr_t weaponPart, float point[3], float alongWorldOut[3]) noexcept {
    __try {
        if (!weaponPart || !readable(weaponPart, field::bodyPart::meshNode + 8)) return false;
        const uintptr_t mesh = *reinterpret_cast<const uintptr_t*>(weaponPart + field::bodyPart::meshNode);
        // The weapon part's pose of this physics step, not the mesh node's pose of the last drawn frame (item_bake.inl
        // itemBloodAdd tells why).
        float mpose[12], local[3];
        if (!mesh || !readable(weaponPart + field::bodyPart::pose, 48)) return false;
        std::memcpy(mpose, reinterpret_cast<const void*>(weaponPart + field::bodyPart::pose), 48);
        if (!intoPose(mpose, point, true, local)) return false;
        const fp::blood::WeaponBox box = readWeaponBox(mesh);
        const float keep = 0.75f * fp::blood::tune(fp::blood::Tune::bladeHalfWidthCm);
        for (int a = 0; a < 3; ++a) {
            const float reach = a == box.longAxis ? box.half[a] : keep;
            local[a] = std::clamp(local[a], box.centre[a] - reach, box.centre[a] + reach);
        }
        outOfPose(mpose, local, true, point);
        if (alongWorldOut) {
            const float* axis = mpose + box.longAxis * 3;
            const float len = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
            if (!(len > 1e-4f)) return false;
            for (int a = 0; a < 3; ++a) alongWorldOut[a] = axis[a] / len;
        }
        return std::isfinite(point[0] + point[1] + point[2]);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Custom blood on the blade (owner's decision, 2026-12-02): a hit that drew blood leaves a wet mark on the striking
// weapon at the contact point, along the blade. It is a `woundSpatter` on the weapon's own rigid body with no
// normal (two-sided), so the wound shader draws it on both faces: wet and glossy at first, with a run that grows
// down the blade, then dry and dark. The game's own stain stays under it as the old dried layer.
// `Wound::pool` holds the longest run for this mark (a weapon has no pool). Caller holds woundLock.
static void addBladeBloodMarkLocked(uintptr_t weaponPart, const float point[3], float permanent) {
    if (!weaponPart || !point || !isValidRigidBodyPart(weaponPart)) { wd::hit(wd::blade_mark_rejected); return; }
    float pose[12]{};
    uintptr_t root = 0;
    __try {
        if (!readable(weaponPart + field::bodyPart::pose, 48)) { wd::hit(wd::blade_mark_rejected); return; }
        std::memcpy(pose, reinterpret_cast<const void*>(weaponPart + field::bodyPart::pose), 48);
        root = *reinterpret_cast<const uintptr_t*>(weaponPart + field::bodyPart::rootPart);
    } __except (EXCEPTION_EXECUTE_HANDLER) { wd::hit(wd::blade_mark_rejected); return; }
    Wound w{};
    w.part = weaponPart;
    w.owner = root ? root : weaponPart;
    float onBlade3[3] = {point[0], point[1], point[2]}, alongWorld[3]{};
    const bool snapped = snapPointToBlade(weaponPart, onBlade3, alongWorld);
    if (!intoPose(pose, onBlade3, true, w.local)) { wd::hit(wd::blade_mark_rejected); return; }
    if (!snapped || !intoPose(pose, alongWorld, false, w.along)) std::memset(w.along, 0, sizeof w.along);
    const float bladeHalfWidth = fp::blood::tune(fp::blood::Tune::bladeHalfWidthCm);
    const float movedCm = std::sqrt((onBlade3[0] - point[0]) * (onBlade3[0] - point[0]) + (onBlade3[1] - point[1]) * (onBlade3[1] - point[1]) +
                                    (onBlade3[2] - point[2]) * (onBlade3[2] - point[2]));
    const fp::blood::BladeMark size = fp::blood::bladeMarkForHit(permanent, bladeHalfWidth);
    // Into the weapon's own texture (item_bake.inl). The screen-pass mark below is only for a weapon whose mesh
    // cannot be read.
    if (snapped && itemBloodAdd(weaponPart, onBlade3, alongWorld, size.halfLength, size.halfWidth, size.severity)) return;
    uint8_t weaponMaterial = 17;
    isWeaponBodyPart(weaponPart, weaponMaterial);
    w.kind = woundSpatter;
    w.nonCharacter = true;
    w.weaponSurface = true;
    w.mapTried = true;
    w.partIndex = -1;
    w.material = weaponMaterial;
    w.bloodCarry = 1.f;
    w.wet = 1.f;
    w.fade = 1.f;
    w.severity = size.severity;
    w.halfLength = size.halfLength;
    w.halfWidth = size.halfWidth;
    w.run = 1.f;
    w.pool = size.runMax;
    w.born = GetTickCount64();
    w.seed = float((++woundSerial * 2654435761u) >> 8) / float(1u << 24);
    fp::blood::computeSurfaceImpactBasis(nullptr, nullptr, /*twoSidedBlade=*/true, w.normal, w.along, w.seed);

    // A new hit near an old mark makes that mark wet again and larger. A blade keeps at most four blood marks.
    const fp::mark::Place place = fp::mark::placeNearest(woundStore, woundLimit, w, 6.f, 4,
        [&](const Wound& e) { return e.part == w.part && e.owner == w.owner && e.kind == woundSpatter; },
        [](const Wound&) { return false; }); // a full store: the wound policy below picks the slot
    if (place.join) {
        Wound& e = woundStore[place.slot];
        fp::mark::joinBlood(e, w);
        e.pool = (std::max)(e.pool, w.pool);
        e.wet = 1.f;
        wd::hit(wd::blade_mark_merged);
        return;
    }
    unsigned pick = place.slot;
    if (pick == woundLimit) {
        fp::blood::WoundSlotMeta meta[woundLimit]{};
        for (unsigned i = 0; i < woundLimit; ++i) {
            meta[i].occupied = woundStore[i].part != 0;
            meta[i].born = woundStore[i].born;
            meta[i].isSpatter = woundStore[i].kind == woundSpatter;
            meta[i].isSurfaceMark = woundStore[i].nonCharacter || woundStore[i].worldStatic;
        }
        pick = fp::blood::selectWoundReplacementSlot(meta, woundLimit, 0, woundLimit, woundLimit, woundNext);
    }
    if (woundStore[pick].part && woundStore[pick].mapped) ++woundSkinVersion;
    woundStore[pick] = w.carried();
    wd::hit(wd::blade_mark_added);
    wd::event("blade_mark part=%llx perm=%.3f half_len=%.1f half_w=%.2f run_max=%.1f snapped=%d moved_cm=%.1f mat=%u local=%.1f,%.1f,%.1f",
              (unsigned long long)weaponPart, double(permanent), double(w.halfLength), double(w.halfWidth), double(w.pool),
              snapped ? 1 : 0, double(movedCm), unsigned(w.material), double(w.local[0]), double(w.local[1]), double(w.local[2]));
}
