// What touches the floor: feet, body parts, dragged bodies, and loose weapons. Each one takes blood from the
// floor field and leaves it where it goes next (blood_field.inl); a part that took blood gets a stain.
// Included inside wounds.inl (under woundLock, on the render thread).

static fp::blood::FighterContactState bloodFighterContacts[24];
static unsigned bloodFighterNext = 0;
static ULONGLONG bloodContactLastStepMs = 0;
static ULONGLONG bloodWetEpochMs = 0;

struct WeaponFloorSlideState {
    uintptr_t node = 0;
    float lastPos[3]{};
    float smearAnchor[3]{};
    float lastSmearSec = -10.f;
    float strokeSeed = 0.f; // the seed of the slide stroke in progress
    bool initialized = false;
};
static WeaponFloorSlideState bloodWeaponSlides[16];
static unsigned bloodWeaponSlideNext = 0;

static std::atomic<unsigned> bloodFootprintsEmitted{0};
static std::atomic<unsigned> bloodSmearsEmitted{0};
static std::atomic<unsigned> bloodPoolsEmitted{0};
static std::atomic<unsigned> bloodContactLastUs{0};
static std::atomic<unsigned> bloodContactMaxUs{0};

static float bloodWetNowSeconds(ULONGLONG nowMs) noexcept {
    if (!bloodWetEpochMs || nowMs < bloodWetEpochMs) bloodWetEpochMs = nowMs;
    return float(nowMs - bloodWetEpochMs) * 0.001f;
}

static void queueEmittedSplat(const fp::blood::EmittedSplat& s, ULONGLONG /*nowMs*/) noexcept {
    const float dirSq = s.dir[0] * s.dir[0] + s.dir[1] * s.dir[1] + s.dir[2] * s.dir[2];
    queueSplat(s.at, dirSq > 1e-4f ? s.dir : nullptr, s.across, s.along, s.thickness, s.seed, s.kind);
    if (s.kind == fp::blood::splatFootprint) bloodFootprintsEmitted.fetch_add(1, std::memory_order_relaxed);
    else if (s.kind == fp::blood::splatSmear) bloodSmearsEmitted.fetch_add(1, std::memory_order_relaxed);
    else if (s.kind == fp::blood::splatPool) bloodPoolsEmitted.fetch_add(1, std::memory_order_relaxed);
}

static fp::blood::FighterContactState& fighterContactFor(uintptr_t owner) noexcept {
    for (auto& s : bloodFighterContacts)
        if (s.owner == owner) return s;
    auto& slot = bloodFighterContacts[bloodFighterNext++ % 24];
    slot.reset(owner);
    return slot;
}

static WeaponFloorSlideState& weaponSlideFor(uintptr_t node) noexcept {
    for (auto& s : bloodWeaponSlides)
        if (s.node == node) return s;
    auto& slot = bloodWeaponSlides[bloodWeaponSlideNext++ % 16];
    slot = {};
    slot.node = node;
    return slot;
}

// Applies or deepens a part-local blood contact stain (`woundSpatter`) on a foot, knee, hand, forearm, torso, or head.
static void applyFloorContactBodyStain(uintptr_t owner,
                                       uintptr_t part,
                                       const float pose[12],
                                       const float contactWorld[3],
                                       const float outwardWorld[3],
                                       const float slideDirWorld[3],
                                       float amount01,
                                       float radiusCm,
                                       uint32_t salt,
                                       ULONGLONG nowMs) noexcept {
    if (!owner || !part || !(amount01 > 0.05f)) return;
    // On the mesh, by the game's own blood (game_blood.inl): round the part's own centre, so the side that lies
    // in the pool and the sides beside it take it. The screen-pass stain below is only for a game build where
    // the game's routine was not found.
    if (gameBloodOn()) { gameBloodQueue(owner, part, pose + 9, (std::max)(10.f, radiusCm * 1.2f + 8.f * amount01)); return; }
    Wound w{};
    w.part = part;
    w.owner = owner;
    if (!intoPose(pose, contactWorld, true, w.local)) return;
    if (!outwardWorld || !intoPose(pose, outwardWorld, false, w.normal)) std::memset(w.normal, 0, sizeof w.normal);
    if (!slideDirWorld || !intoPose(pose, slideDirWorld, false, w.along)) std::memset(w.along, 0, sizeof w.along);
    w.kind = woundSpatter;
    w.openFlesh = false;
    w.bloodCarry = 1.f;
    w.mapped = false;
    w.born = nowMs;
    w.wet = 1.f;
    w.fade = 1.f;
    w.seed = float(((salt * 2654435761u) >> 8) & 0xFFFFFFu) / float(1u << 24);
    w.severity = std::clamp(0.42f + 0.62f * amount01, 0.42f, 1.0f);
    w.halfWidth = std::clamp(radiusCm * 0.90f, 1.8f, 6.8f);
    w.halfLength = std::clamp(radiusCm * (1.35f + 0.85f * amount01), w.halfWidth * 1.15f, 13.5f);
    w.run = amount01 > 0.48f ? std::clamp((amount01 - 0.42f) * 4.2f, 0.f, 3.2f) : 0.f;
    __try {
        const int idx = *reinterpret_cast<const int*>(part + field::bodyPart::index);
        w.partIndex = int8_t(idx >= 0 && idx < 18 ? idx : -1);
        if (readable(part, field::bodyPart::armourOuter + 24))
            w.material = fp::blood::classifyPartGarmentMaterial(
                reinterpret_cast<const float*>(part + field::bodyPart::armour),
                reinterpret_cast<const float*>(part + field::bodyPart::armourOuter));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        w.partIndex = -1;
    }
    if (w.material == 0 && partHasApparelMesh(w.owner, w.part)) w.material = 1;
    // Only bake onto `_SKIN` when truly bare skin (`w.material == 0`); 0-protection tunics/trousers render on apparel!
    w.mapTried = (w.material != 0);
    if (w.normal[0] * w.normal[0] + w.normal[1] * w.normal[1] + w.normal[2] * w.normal[2] < 1e-4f) {
        float tetraLocal[4][3]{};
        const bool hasTetra = readPartLocalTetra(w.part, pose, tetraLocal);
        fp::blood::computeLimbRadialBasis(w.local, hasTetra ? tetraLocal : nullptr, w.normal, w.along, w.seed);
    } else {
        fp::blood::stabilizeWoundBasis(w.local, w.normal, w.along, w.seed);
    }

    // Only stains that truly overlap (< 8 cm) join; a part with 8 stains gives up its oldest one (mark_record.h).
    const fp::mark::Place place = spatterPlaceFor(w, 8.f, 8);
    // A body that stays in the blood, or is dragged through it, soaks: each new contact near an old stain makes
    // that stain larger (to 9.5 cm by 17 cm half sizes), not only darker.
    if (place.join) {
        Wound& e = woundStore[place.slot];
        const float prevSev = e.severity;
        e.severity = (std::min)(e.severity + 0.45f * w.severity, 1.f);
        e.halfLength = (std::min)((std::max)(e.halfLength, w.halfLength) * 1.12f, 17.f);
        e.halfWidth = (std::min)((std::max)(e.halfWidth, w.halfWidth) * 1.12f, 9.5f);
        e.material = w.material;
        e.wet = 1.f;
        e.fade = 1.f;
        e.born = nowMs;
        if (e.mapped && (e.severity - prevSev >= 0.16f)) ++woundSkinVersion;
        return;
    }
    const unsigned pick = place.slot;
    if (pick == woundLimit) return;
    Wound& replaced = woundStore[pick];
    if (replaced.part && replaced.mapped) ++woundSkinVersion;
    replaced = w.carried();
}

static bool estimateCharacterFloorY(uintptr_t root, float fallbackChestY, bool downed, float& floorYOut) noexcept {
    __try {
        const int legCount = *reinterpret_cast<const int*>(root + field::character::legCount);
        const uintptr_t legs = *reinterpret_cast<const uintptr_t*>(root + field::character::legs);
        float sum = 0.f;
        int n = 0;
        if (legCount > 0 && legCount <= 4 && readable(legs, size_t(legCount) * 8)) {
            for (int i = 0; i < legCount; ++i) {
                const uintptr_t shin = reinterpret_cast<const uintptr_t*>(legs)[i];
                if (!shin || !readable(shin, field::bodyPart::contacts + 8)) continue;
                if (*reinterpret_cast<const int*>(shin + field::bodyPart::contactCount) <= 0) continue;
                const uintptr_t contact = *reinterpret_cast<const uintptr_t*>(shin + field::bodyPart::contacts);
                if (!contact || !readable(contact, field::contact::groundHeight + 4)) continue;
                const float g = *reinterpret_cast<const float*>(contact + field::contact::groundHeight);
                if (std::isfinite(g) && std::fabs(g - fallbackChestY) < 260.f) {
                    sum += g;
                    ++n;
                }
            }
        }
        if (n > 0) {
            floorYOut = sum / float(n);
            return true;
        }
        if (downed) {
            const int pCount = *reinterpret_cast<const int*>(root + field::character::partCount);
            const uintptr_t parts = *reinterpret_cast<const uintptr_t*>(root + field::character::parts);
            if (pCount > 0 && pCount <= 24 && readable(parts, size_t(pCount) * 8)) {
                float minY = 1e9f;
                for (int pi = 0; pi < pCount; ++pi) {
                    const uintptr_t part = reinterpret_cast<const uintptr_t*>(parts)[pi];
                    if (!part || !readable(part, field::bodyPart::pose + 48)) continue;
                    const float py = *reinterpret_cast<const float*>(part + field::bodyPart::pose + 40);
                    if (std::isfinite(py) && py < minY) minY = py;
                }
                if (minY < 1e8f) {
                    floorYOut = minY - 4.2f;
                    return true;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    floorYOut = fallbackChestY - (downed ? 12.f : 115.f);
    return std::isfinite(floorYOut);
}

// Runs at <= 50 Hz (20 ms interval) under woundLock to step footprints, combat scuffs, body stains, corpse drags,
// and loose-weapon blood pickup/smearing in ~15-45 microseconds on i5-9600K.
static void stepBloodSurfaceContacts(const float* view, ULONGLONG nowMs, WoundUniforms& outUniforms) noexcept {
    if (!view) return;
    const float camWorld[3] = {
        -(view[12] * view[0] + view[13] * view[1] + view[14] * view[2]),
        -(view[12] * view[4] + view[13] * view[5] + view[14] * view[6]),
        -(view[12] * view[8] + view[13] * view[9] + view[14] * view[10])
    };
    if (!std::isfinite(camWorld[0] + camWorld[1] + camWorld[2])) return;

    float anchorWorld[3] = {camWorld[0], camWorld[1], camWorld[2]};
    uintptr_t playerRootPtr = 0;
    __try {
        playerRootPtr = gameAt(fp::sig::playerRoot) ? *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)) : 0;
        if (playerRootPtr && readable(playerRootPtr, field::character::chestPosition + 12)) {
            const float* pChest = reinterpret_cast<const float*>(playerRootPtr + field::character::chestPosition);
            if (std::isfinite(pChest[0] + pChest[1] + pChest[2])) {
                anchorWorld[0] = pChest[0];
                anchorWorld[1] = pChest[1];
                anchorWorld[2] = pChest[2];
                outUniforms.anchorValid = true;
                std::memcpy(outUniforms.anchorWorld, anchorWorld, sizeof anchorWorld);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        playerRootPtr = 0;
    }

    const float nowSec = bloodWetNowSeconds(nowMs);

    if (bloodContactLastStepMs && (nowMs - bloodContactLastStepMs) < 20) return;
    const float dtSec = bloodContactLastStepMs ? std::clamp(float(nowMs - bloodContactLastStepMs) * 0.001f, 0.005f, 0.25f) : 0.02f;
    bloodContactLastStepMs = nowMs;

    static LARGE_INTEGER qpcFreq{};
    if (!qpcFreq.QuadPart) QueryPerformanceFrequency(&qpcFreq);
    LARGE_INTEGER t0{}, t1{};
    QueryPerformanceCounter(&t0);

    // 1. Gather player + up to 11 nearest characters within 15 m of player/anchor (<= 12 total).
    struct NearFighter { uintptr_t root; float distSq; float floorY; bool downed; };
    NearFighter fighters[12]{};
    unsigned fCount = 0;
    __try {
        const uintptr_t player = playerRootPtr;
        auto considerChar = [&](uintptr_t c) {
            if (!c || !readable(c, 0x1100)) return;
            for (unsigned i = 0; i < fCount; ++i)
                if (fighters[i].root == c) return;
            const float* chest = reinterpret_cast<const float*>(c + field::character::chestPosition);
            if (!std::isfinite(chest[0] + chest[1] + chest[2])) return;
            const float dx = chest[0] - anchorWorld[0], dy = chest[1] - anchorWorld[1], dz = chest[2] - anchorWorld[2];
            const float dSq = dx * dx + dy * dy + dz * dz;
            if (!(dSq < 1500.f * 1500.f)) return;
            const unsigned state = *reinterpret_cast<const unsigned*>(c + field::character::stateFlags);
            const bool downed = (state & 0xA00u) != 0;
            float floorY = chest[1] - 115.f;
            if (!estimateCharacterFloorY(c, chest[1], downed, floorY)) return;
            if (fCount < 12) {
                fighters[fCount++] = {c, dSq, floorY, downed};
            } else {
                unsigned worst = 1; // keep slot 0 if player
                for (unsigned i = 2; i < 12; ++i)
                    if (fighters[i].distSq > fighters[worst].distSq) worst = i;
                if (dSq < fighters[worst].distSq) fighters[worst] = {c, dSq, floorY, downed};
            }
        };
        if (player) considerChar(player);
        const uintptr_t world = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::world));
        if (readable(world, field::worldObject::characters + 8)) {
            const uintptr_t roster = *reinterpret_cast<const uintptr_t*>(world + field::worldObject::characters);
            if (readable(roster, field::list::items + 8)) {
                const int nChars = *reinterpret_cast<const int*>(roster + field::list::count);
                const uintptr_t items = *reinterpret_cast<const uintptr_t*>(roster + field::list::items);
                if (nChars > 0 && nChars <= 4096 && readable(items, size_t(nChars) * 8)) {
                    for (int i = 0; i < nChars; ++i) considerChar(reinterpret_cast<const uintptr_t*>(items)[i]);
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}

    // 2. Step each nearby character's left/right feet + floor-contacting body parts / dragged corpses.
    for (unsigned fi = 0; fi < fCount; ++fi) {
        const uintptr_t root = fighters[fi].root;
        const float floorY = fighters[fi].floorY;
        const bool downed = fighters[fi].downed;
        auto& fState = fighterContactFor(root);
        __try {
            const int pCount = *reinterpret_cast<const int*>(root + field::character::partCount);
            const uintptr_t parts = *reinterpret_cast<const uintptr_t*>(root + field::character::parts);
            if (pCount < 1 || pCount > 24 || !readable(parts, size_t(pCount) * 8)) continue;
            const uintptr_t pelvis = reinterpret_cast<const uintptr_t*>(parts)[0];
            if (!pelvis || !readable(pelvis, field::bodyPart::pose + 48)) continue;
            const float* pelvisPose = reinterpret_cast<const float*>(pelvis + field::bodyPart::pose);
            const float* charFacing = reinterpret_cast<const float*>(root + field::character::facing);

            // Step feet when upright / walking / fighting
            const int legCount = *reinterpret_cast<const int*>(root + field::character::legCount);
            const uintptr_t legs = *reinterpret_cast<const uintptr_t*>(root + field::character::legs);
            const uint8_t walking = *reinterpret_cast<const uint8_t*>(root + field::character::walking);
            uintptr_t footParts[2]{};
            if (!downed && legCount >= 2 && legCount <= 4 && readable(legs, 16)) {
                for (int leg = 0; leg < 2; ++leg) {
                    const uintptr_t shin = reinterpret_cast<const uintptr_t*>(legs)[leg];
                    if (!shin || !readable(shin, field::bodyPart::contacts + 8)) continue;
                    uintptr_t footPart = 0;
                    for (int pi = 1; pi < pCount; ++pi) {
                        const uintptr_t cand = reinterpret_cast<const uintptr_t*>(parts)[pi];
                        if (cand && readable(cand, field::bodyPart::role + 4) &&
                            *reinterpret_cast<const uintptr_t*>(cand + field::bodyPart::parentPart) == shin &&
                            *reinterpret_cast<const int*>(cand + field::bodyPart::role) == 0x13) {
                            footPart = cand;
                            break;
                        }
                    }
                    if (!footPart || !readable(footPart, field::bodyPart::pose + 48)) continue;
                    const float* fPose = reinterpret_cast<const float*>(footPart + field::bodyPart::pose);
                    const float relX = (fPose[9] - pelvisPose[9]) * pelvisPose[0] +
                                       (fPose[10] - pelvisPose[10]) * pelvisPose[1] +
                                       (fPose[11] - pelvisPose[11]) * pelvisPose[2];
                    const bool rightFoot = relX < 0.f;
                    const unsigned side = rightFoot ? 1u : 0u;
                    footParts[side] = footPart;

                    bool planted = false;
                    float contactPos[3] = {fPose[9], fPose[10] - 5.f, fPose[11]};
                    float localGroundY = floorY;
                    if (*reinterpret_cast<const int*>(shin + field::bodyPart::contactCount) > 0) {
                        const uintptr_t cPtr = *reinterpret_cast<const uintptr_t*>(shin + field::bodyPart::contacts);
                        if (cPtr && readable(cPtr, field::contact::groundHeight + 4)) {
                            const float* at = reinterpret_cast<const float*>(cPtr + field::contact::position);
                            const float gY = *reinterpret_cast<const float*>(cPtr + field::contact::groundHeight);
                            const unsigned cFlags = *reinterpret_cast<const unsigned*>(cPtr + field::contact::flags);
                            const float reach = walking ? 26.f : 18.f;
                            if (!(cFlags & 0x20u) && std::isfinite(at[0] + at[1] + at[2]) && std::isfinite(gY) && at[1] <= gY + reach) {
                                planted = true;
                                contactPos[0] = at[0];
                                contactPos[1] = gY;
                                contactPos[2] = at[2];
                                localGroundY = gY;
                            }
                        }
                    }

                    // Toe heading perpendicular to ankle hinge axis (row 0 = left), aligned with facing/row2:
                    float fwdXZ[2] = {-fPose[2], fPose[0]};
                    const float refX = std::isfinite(fPose[6]) ? fPose[6] : charFacing[0];
                    const float refZ = std::isfinite(fPose[8]) ? fPose[8] : charFacing[2];
                    if (fwdXZ[0] * refX + fwdXZ[1] * refZ < 0.f) {
                        fwdXZ[0] = -fwdXZ[0];
                        fwdXZ[1] = -fwdXZ[1];
                    }
                    bool shod = false;
                    if (readable(footPart, field::bodyPart::armourOuter + 24)) {
                        shod = fp::blood::classifyPartGarmentMaterial(
                                   reinterpret_cast<const float*>(footPart + field::bodyPart::armour),
                                   reinterpret_cast<const float*>(footPart + field::bodyPart::armourOuter)) != 0;
                    }
                    if (!shod) shod = partHasApparelMesh(root, footPart);

                    // The foot on the floor takes blood from the floor field and leaves it at its next places. A
                    // foot in the air is lifted (50 cm puts it out of reach).
                    const float footAt[3] = {contactPos[0], planted ? localGroundY : localGroundY + 50.f, contactPos[2]};
                    const bool stainFoot = floorFieldTouch(root, floorFootSlot + side, footAt, localGroundY, 6.f, shod ? 5.6f : 4.8f, nowMs) > 0.02f;
                    if (stainFoot) {
                        ++fState.stepCounter;
                        const float fDir[3] = {fwdXZ[0], 0.f, fwdXZ[1]};
                        const float footStainPt[3] = {fPose[9] + fwdXZ[0] * 2.8f, fPose[10] + 2.2f, fPose[11] + fwdXZ[1] * 2.8f};
                        const float footOutward[3] = {fwdXZ[0] * 0.42f, 0.90f, fwdXZ[1] * 0.42f};
                        applyFloorContactBodyStain(root, footPart, fPose, footStainPt, footOutward, fDir, 0.78f, 5.8f,
                                                   fState.stepCounter * 747796405u + side, nowMs);
                    }
                }
            }

            // An upright body with no blood on it over a floor with no blood: none of its parts has work.
            floorField.atFloor(floorY + 1.5f);
            if (!downed && !floorFieldCarries(root) && !floorField.bloodNear(pelvisPose[9], pelvisPose[11], 90.f)) continue;

            // Anchor downed/dragged corpse floorY against nearby upright player floorY if on the same floor plane
            float partFloorY = floorY;
            if (downed && fCount > 0 && !fighters[0].downed && std::fabs(fighters[0].floorY - floorY) < 28.f)
                partFloorY = 0.65f * fighters[0].floorY + 0.35f * floorY;

            for (int pi = 0; pi < pCount && pi < 24; ++pi) {
                const uintptr_t part = reinterpret_cast<const uintptr_t*>(parts)[pi];
                if (!part || part == footParts[0] || part == footParts[1] ||
                    !readable(part, (std::max)(field::bodyPart::pose + 48, field::bodyPart::index + 4)))
                    continue;
                const int rawIdx = *reinterpret_cast<const int*>(part + field::bodyPart::index);
                const unsigned partIdx = (rawIdx >= 0 && rawIdx < 18) ? unsigned(rawIdx) : (pi < 18 ? unsigned(pi) : 18u);
                if (partIdx >= 18) continue;
                const float* pose = reinterpret_cast<const float*>(part + field::bodyPart::pose);
                // Exanima bodyPart::index: 0=pelvis, 1..3=R leg, 4..6=L leg, 7=belly, 8=chest, 9=head, 10..17=arms/hands
                const bool isTorso = (partIdx == 0 || partIdx == 7 || partIdx == 8);
                const bool isHead = (partIdx == 9);
                const float contactH = downed ? (isTorso ? 29.0f : (isHead ? 24.0f : 19.5f))
                                              : (isTorso ? 22.0f : 15.5f);
                const float smearHalfW = isTorso ? 9.2f : (isHead ? 6.5f : 4.8f);

                // The part on the floor takes blood from the floor field and leaves a film where it slides. What it
                // took in this step stains it (one stain each 0.28 s for a part at most). A wound's own blood is
                // in the field already: it lands under the wound (wounds.inl, floorFieldBleed).
                float stainAmt = 0.f;
                float stainDir[3]{1.f, 0.f, 0.f};
                const float took = floorFieldTouch(root, partIdx, pose + 9, partFloorY, contactH, smearHalfW, nowMs, stainDir);
                if (took > 0.02f && nowSec - fState.partLastStainAt[partIdx] >= 0.28f) {
                    fState.partLastStainAt[partIdx] = nowSec;
                    stainAmt = std::clamp(0.42f + 0.65f * (std::min)(took, 1.f), 0.42f, 1.0f);
                }
                if (stainAmt > 0.f) {
                    const uint32_t stainSalt = (++fState.stepCounter) * 1597334677u + partIdx * 40503u;
                    const float sideSign = (stainSalt & 1u) ? 1.f : -1.f;
                    const float sideX = -stainDir[2] * sideSign;
                    const float sideZ = stainDir[0] * sideSign;
                    // Place contact stain on the outer tunic/skin surface (~13.5 cm out on chest/belly, ~7.5 cm on head, ~5 cm on limbs)
                    const float latOff = isTorso ? 11.2f : (isHead ? 6.8f : 4.2f);
                    const float upOff = isTorso ? 7.8f : (isHead ? 5.2f : 3.0f);
                    const float contactPt[3] = {
                        pose[9] + sideX * latOff + stainDir[0] * 1.8f,
                        pose[10] + upOff,
                        pose[11] + sideZ * latOff + stainDir[2] * 1.8f
                    };
                    const float outwardWorld[3] = {sideX * 0.65f, 0.76f, sideZ * 0.65f};
                    applyFloorContactBodyStain(root, part, pose, contactPt, outwardWorld, stainDir, stainAmt, smearHalfW,
                                               stainSalt, nowMs);
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    // 3. Loose / dropped / flung weapons & shields sliding through wet floor blood:
    // check tracked weaponBlood nodes + currently dragged world item (`heldNode()`).
    uintptr_t candidateNodes[18]{};
    unsigned candNodeCount = 0;
    auto addWeaponCand = [&](uintptr_t node) {
        if (!node || candNodeCount >= 18) return;
        for (unsigned i = 0; i < candNodeCount; ++i)
            if (candidateNodes[i] == node) return;
        candidateNodes[candNodeCount++] = node;
    };
    for (const WeaponBlood& wb : weaponBlood)
        if (wb.node && !wb.holder) addWeaponCand(wb.node);
    __try {
        const uintptr_t drag = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::dragManager));
        if (readable(drag, 0x20) && (*reinterpret_cast<const unsigned*>(drag + field::drag::flags) == 0x2000u))
            addWeaponCand(*reinterpret_cast<const uintptr_t*>(drag + field::drag::object));
    } __except (EXCEPTION_EXECUTE_HANDLER) {}

    if (candNodeCount > 0 && fCount > 0) {
        const float refFloorY = fighters[0].floorY;
        for (unsigned ni = 0; ni < candNodeCount; ++ni) {
            const uintptr_t node = candidateNodes[ni];
            float wpose[12]{};
            if (!meshPose(node, wpose)) continue;
            auto& slide = weaponSlideFor(node);
            if (!slide.initialized) {
                std::memcpy(slide.lastPos, wpose + 9, 12);
                std::memcpy(slide.smearAnchor, wpose + 9, 12);
                slide.initialized = true;
                continue;
            }
            const float dxFrame = wpose[9] - slide.lastPos[0];
            const float dzFrame = wpose[11] - slide.lastPos[2];
            const float frameDist = std::sqrt(dxFrame * dxFrame + dzFrame * dzFrame);
            const float speed = dtSec <= 0.25f ? (frameDist / dtSec) : 0.f;
            std::memcpy(slide.lastPos, wpose + 9, 12);

            const float adx = wpose[9] - slide.smearAnchor[0];
            const float adz = wpose[11] - slide.smearAnchor[2];
            const float dist = std::sqrt(adx * adx + adz * adz);
            if (dist > 65.f) std::memcpy(slide.smearAnchor, wpose + 9, 12);

            if (wpose[10] - refFloorY > 18.f || wpose[10] - refFloorY < -8.f) continue;
            // A weapon on the floor takes blood from the floor field at three places along its length (the box of its
            // mesh), as a part does: while it slides, and also while it lies still (two times a second). Half of what
            // a place takes stays on the weapon itself, as liquid on its surface (item_liquid.inl); the other half
            // is carried and left as a film when the weapon moves. (Before 2026-12-04 the blood went to the game's
            // own stain amount, which is not drawn while the mod draws the weapon's blood: the weapon stayed clean.)
            const bool slides = speed >= 16.f && dist >= 3.0f && dist <= 65.f;
            if ((nowSec - slide.lastSmearSec) < (slides ? 0.075f : 0.5f)) continue;
            slide.lastSmearSec = nowSec;
            const fp::blood::WeaponBox box = readWeaponBox(node);
            float onWeapon = 0.f;
            for (unsigned k = 0; k < 3; ++k) {
                float local[3] = {box.centre[0], box.centre[1], box.centre[2]}, at[3];
                local[box.longAxis] += box.half[box.longAxis] * (float(k) - 1.f) * 0.6f;
                outOfPose(wpose, local, true, at);
                if (!std::isfinite(at[0] + at[1] + at[2]) || at[1] - refFloorY > 6.f) continue; // this place is not on the floor
                const float took = floorFieldTouch(node, k, at, refFloorY, 6.f, 4.4f, nowMs);
                if (!(took > 0.005f)) continue;
                const float kept = floorFieldKeep(node, k, 0.5f * took, nowMs);
                if (kept > 0.f && !itemBloodFromFloor(node, local, kept)) floorFieldBleed(at[0], refFloorY, at[2], kept); // no place on the item: back to the floor
                else onWeapon += kept;
            }
            if (onWeapon > 0.f) {
                std::memcpy(slide.smearAnchor, wpose + 9, 12);
                wd::hit(wd::item_blood_from_floor);
            }
        }
    }

    QueryPerformanceCounter(&t1);
    if (qpcFreq.QuadPart > 0) {
        const unsigned us = unsigned(((t1.QuadPart - t0.QuadPart) * 1000000ll) / qpcFreq.QuadPart);
        bloodContactLastUs.store(us, std::memory_order_relaxed);
        unsigned prevMax = bloodContactMaxUs.load(std::memory_order_relaxed);
        while (us > prevMax && !bloodContactMaxUs.compare_exchange_weak(prevMax, us, std::memory_order_relaxed)) {}
    }
}
