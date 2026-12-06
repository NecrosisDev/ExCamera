// Blade contact behaviours, every build, for every character: a blade edge drawn across a body deals
// damage, and a thrust sinks into a soft target instead of stopping at its surface.
//
// Both ride the game's own impact path. The physics calls the contact collector 1590D0(weapon part,
// other part, a, b, point) for every weapon contact and keeps the one it accepts in the attacker's
// impact bookkeeping (+C18 kind, +C20 target, +C28 point, +C38 weapon); the per-character commit
// 1592D0 turns that into the weapon impact 159A60, which reads the velocity cache, the weapon values,
// the contact position along the blade (the edge window), the struck part's armour layers and the
// victim's state, and applies 159700. The collector only accepts a contact while the weapon carries
// the swing's active bit, so a blade resting on or drawn across a body never counts.
//
// Drag: a weapon contact that persists while the blade slides along its own axis fast enough is
// replayed every 150 ms through the collector under borrowed bookkeeping (the same borrow the VR
// physical contacts use), with the sliding velocity as the impact velocity, and the game's impact
// runs on it: its own speed threshold, edge window, cut and armour maths, blood and reaction. No
// damage number is invented; the only knob is a gain on the velocity, 100% by default (a Combat row).
// One continuous draw is one cut that deepens: a drag replays once per edge segment it crosses on a
// target part (four segments along the blade), never twice on the same segment of the same stroke,
// and a sinking thrust replays per 5 cm of travel, so neither reads as a flurry of hits.
//
// Sink: a thrust (motion 0xB) whose point meets a soft part (armour rows carry little pierce
// protection; never the head) has the weapon's collision-off bit (+8 bit 0x800) set for up to 20 cm of
// travel, 300 ms, or until the blade slows or withdraws; the commit replays the contact along the
// way so the thrust keeps cutting through the game's point-damage path. The bit is restored exactly.
// PROVEN (docs/GAME-FIELDS-AUDIT.md section 7.4, `bodyPart::motionFlags` bit 0x800): the physics step skips
// a body with it in every body-to-body contact (characters, shields, weapons), in single-body queries, sensor
// callbacks and cursor picking, and drops a lodged-weapon link to it; the level still collides with it (the
// world contact pass and the integration filter only 0x105), so a sunk blade never falls through a floor.
// Only event code writes it (stow, hold, equip, drop, spells), never the per-step physics; the sink's end
// leaves it to the game when the part is no longer the weapon its character holds (bladeSinkEnd).
// On by default (state.inl stabSink, settings_model.h). A sink never outlives its 300 ms: every character's commit ends any sink
// that is over, whoever started it (its attacker may have stopped committing: dead, removed, another
// scene), and removing the hooks ends them all (bladeSinksEndAll).
//
// The hooks on 1590D0 and 1592D0 are the VR drive's in the headset build (which binds this file to
// its trampolines) and this file's own in the plain build. Sim thread for contacts, the commit thread
// for events; one lock between them; every game call in its own SEH frame; a fault latch.
#include "../xr/physical_contact.h"
namespace xd = fp::xr;
static std::atomic<unsigned> bladeDrags{0}, bladeSinks{0}, bladeFaults{0};
static std::atomic<bool> bladeFault{false}, bladeReady{false};
static float bladeGain() { return static_cast<float>((std::min)(400, (std::max)(10, bladeGainPercent.load(std::memory_order_relaxed)))) / 100.f; } // the Combat row
using BladeContactFn = void (*)(uintptr_t, uintptr_t, const float*, const float*, const float*);
static BladeContactFn bladeOriginalContact = nullptr; // the game's collector (through the trampoline)
static void (*bladeImpact)(uintptr_t) = nullptr;      // 159A60
namespace blade {
// Speeds below are centimetres a second; the parts' tetra velocities are per physics step and are
// scaled by the step rate (physicsContext::frequencyHz) before comparing.
constexpr float dragMinSpeed = 40.f;    // the edge must move along itself this fast to be drawn
// The weapon impact 159A60 takes the velocity cache per step, doubles its square, takes the root and
// does nothing below 10 (31BF68) and no more above 30 (31C4E0): per step, 7.07 and 21.2. A drawn edge is
// nowhere near a swing, so the draw is mapped onto that scale: a draw at `dragReferenceSpeed` becomes
// the impact's minimum cutting speed, faster draws proportionally more; the gain row scales it.
constexpr float impactMinStepSpeed = 10.f / 1.41421356f;
constexpr float dragReferenceSpeed = 100.f; // cm/s of draw that just cuts at 100% gain
constexpr float dragEdgeLow = .2f;      // the contact must sit on the blade, not the grip: fraction of the rest length from the hilt end
constexpr float dragEdgeHigh = 1.05f;
constexpr uint64_t dragHoldMs = 80;     // a contact seen again within this is the same drag
constexpr uint64_t dragEveryMs = 150;   // never two replays closer than this on one drag
constexpr unsigned dragSegments = 4;    // edge segments along the blade: a new one on the same stroke deepens the cut
constexpr float sinkStepDepth = 5.f;    // native units of travel per replay while sinking
constexpr float sinkMinSpeed = 150.f;   // a thrust this fast along the blade, point first
constexpr float sinkPointFrom = .8f;    // the contact near the point
constexpr float sinkDepth = 20.f;       // native units the point may travel past the entry
constexpr float sinkStopSpeed = 20.f;   // slower than this along the blade ends the sink
constexpr uint64_t sinkMaxMs = 300;
constexpr float softPierce = .25f;      // more pierce protection than this on a layer stops the blade
constexpr unsigned collisionOffBit = 0x800; // body +8
struct Event {
    uintptr_t root = 0, part = 0, other = 0, otherCharacter = 0;
    std::array<float, 3> a{}, b{}, point{};
    XrVector3f velocity{};
    uint64_t tick = 0;
};
struct Drag { uintptr_t part = 0, other = 0; uint64_t lastSeen = 0, lastEmit = 0; int lastSegment = -1; };
struct Sink {
    uintptr_t root = 0, part = 0, other = 0, otherCharacter = 0;
    XrVector3f axis{}, entryTip{}, centre{};
    float radius = 0; // the struck part's reach from its tetra centroid: the sink ends when the point leaves it
    std::array<float, 3> a{}, b{}, point{};
    uintptr_t scene = 0; // the current scene when it began: a sink does not outlive it
    uint64_t start = 0, lastEmit = 0;
    float lastDepth = 0;
    unsigned savedFlags = 0;
    bool bitSet = false;
};
} // namespace blade
static SRWLOCK bladeLock = SRWLOCK_INIT;
static std::array<blade::Event, 16> bladeEvents;
static std::array<blade::Drag, 16> bladeDragLedger;
static std::array<blade::Sink, 4> bladeSinkTable;
// The physics step rate, for per-step velocities; 60 when the context cannot be read.
static float bladeStepHz() {
    const uintptr_t scene = *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::currentScene));
    if (!readable(scene, field::scene::physicsContext + 8)) return 60.f;
    const uintptr_t context = *reinterpret_cast<uintptr_t*>(scene + field::scene::physicsContext);
    if (!readable(context, field::physicsContext::frequencyHz + 4)) return 60.f;
    const int hz = *reinterpret_cast<int*>(context + field::physicsContext::frequencyHz);
    return hz >= 10 && hz <= 1000 ? float(hz) : 60.f;
}
// The impact velocity (per step, as the cache holds it) for a draw or a sink at `speed` cm/s along the blade.
static XrVector3f bladeImpactVelocity(XrVector3f axis, float speed) {
    return xd::scale(axis, blade::impactMinStepSpeed * (speed / blade::dragReferenceSpeed) * bladeGain());
}
static bool bladeVelocityAt(uintptr_t part, XrVector3f point, XrVector3f& velocity) {
    if (!readable(part + field::bodyPart::points, 48) || !readable(part + field::bodyPart::velocityTetra, 48)) return false;
    std::array<XrVector3f, 4> tetra{}, values{};
    memcpy(tetra.data(), reinterpret_cast<void*>(part + field::bodyPart::points), 48);
    memcpy(values.data(), reinterpret_cast<void*>(part + field::bodyPart::velocityTetra), 48);
    return xd::contactVelocity(tetra, values, point, velocity);
}
// The blade line in the world, on the engine's own terms (docs/BLADE-CONTACT-STUDY.md):
//  - the origin of the weapon part's pose is the grip (the collector 0x1590D0 treats a negative place as "behind
//    the grip"), and the place along the blade is a pose-local coordinate divided by weaponData +0x54 (0x159E44);
//  - which pose axis is the length is taken from the drawn mesh: the pose row nearest the mesh's long axis (the
//    game's weapon meshes run along local +Y, 0x1006FC), pointing from the grip to the middle of the mesh.
// The line was the longest edge of the physics tetrahedron. That shape is not a blade (a play session measured
// 43 cm and 38 cm across it), so "near the point" and "along the edge" were tested on a wrong line.
struct BladeAxis { uintptr_t weapon = 0; int row = 1; float sign = 1.f; ULONGLONG at = 0; };
static SRWLOCK bladeAxisLock = SRWLOCK_INIT;
static BladeAxis bladeAxes[8];
static bool bladeAxisOf(uintptr_t weapon, const float* pose, BladeAxis& out) {
    const ULONGLONG now = GetTickCount64();
    if (TryAcquireSRWLockShared(&bladeAxisLock)) {
        bool hit = false;
        for (const BladeAxis& a : bladeAxes)
            if (a.weapon == weapon && now - a.at < 2000) { out = a; hit = true; }
        ReleaseSRWLockShared(&bladeAxisLock);
        if (hit) return true;
    }
    const uintptr_t mesh = *reinterpret_cast<const uintptr_t*>(weapon + field::bodyPart::meshNode);
    float mp[12], centreWorld[3];
    if (!mesh || !meshPose(mesh, mp)) return false;
    const fp::blood::WeaponBox box = readWeaponBox(mesh);
    const float* longAxis = mp + box.longAxis * 3;
    outOfPose(mp, box.centre, true, centreWorld);
    float best = 0.f;
    out = {weapon, 1, 1.f, now};
    for (int row = 0; row < 3; ++row) {
        const float d = pose[row * 3] * longAxis[0] + pose[row * 3 + 1] * longAxis[1] + pose[row * 3 + 2] * longAxis[2];
        if (std::fabs(d) > best) { best = std::fabs(d); out.row = row; out.sign = d < 0.f ? -1.f : 1.f; }
    }
    if (!(best > 0.5f)) return false; // no pose axis lies along the mesh: not a weapon this can work with
    const float toCentre = (centreWorld[0] - pose[9]) * pose[out.row * 3] + (centreWorld[1] - pose[10]) * pose[out.row * 3 + 1] +
                           (centreWorld[2] - pose[11]) * pose[out.row * 3 + 2];
    if (std::fabs(toCentre) > 3.f) out.sign = toCentre < 0.f ? -1.f : 1.f; // the blade is on the mesh's side of the grip
    if (TryAcquireSRWLockExclusive(&bladeAxisLock)) {
        BladeAxis* slot = &bladeAxes[0];
        for (BladeAxis& a : bladeAxes) {
            if (a.weapon == weapon) { slot = &a; break; }
            if (a.at < slot->at) slot = &a;
        }
        *slot = out;
        ReleaseSRWLockExclusive(&bladeAxisLock);
    }
    return true;
}
static bool bladeLine(uintptr_t weapon, XrVector3f& hilt, XrVector3f& tip, XrVector3f& axis, float& length) {
    if (!readable(weapon, field::bodyPart::weaponData + 8) || !readable(weapon + field::bodyPart::pose, 48)) return false;
    float pose[12];
    memcpy(pose, reinterpret_cast<const void*>(weapon + field::bodyPart::pose), sizeof pose);
    for (float v : pose)
        if (!std::isfinite(v)) return false;
    BladeAxis found{};
    if (!bladeAxisOf(weapon, pose, found)) return false;
    // The length: the engine's own (weaponData +0x54), else the drawn mesh's.
    length = 0.f;
    const uintptr_t data = *reinterpret_cast<const uintptr_t*>(weapon + field::bodyPart::weaponData);
    if (readable(data, 0x58)) length = *reinterpret_cast<const float*>(data + 0x54);
    if (!std::isfinite(length) || length < 10.f || length > 300.f) return false; // ten centimetres to three metres
    const float* row = pose + found.row * 3;
    const float rowLength = std::sqrt(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]);
    if (!(rowLength > 1e-4f)) return false;
    axis = {row[0] / rowLength * found.sign, row[1] / rowLength * found.sign, row[2] / rowLength * found.sign};
    hilt = {pose[9], pose[10], pose[11]};
    tip = xd::add(hilt, xd::scale(axis, length));
    return xd::finite(axis) && xd::finite(tip);
}
// A part the blade may sink into: little pierce protection on both armour rows, and not the head.
static bool bladeSoftPart(uintptr_t other, uintptr_t victim) {
    if (!readable(other, field::bodyPart::armourOuter + 0x18) || !readable(victim, field::character::headPart + 8)) return false;
    if (other == *reinterpret_cast<uintptr_t*>(victim + field::character::headPart)) return false;
    const float* outer = reinterpret_cast<const float*>(other + field::bodyPart::armourOuter);
    const float* under = reinterpret_cast<const float*>(other + field::bodyPart::armour);
    for (unsigned i = 0; i < 6; ++i)
        if (!std::isfinite(outer[i]) || !std::isfinite(under[i])) return false;
    return outer[0] * outer[4] < blade::softPierce && under[4] < blade::softPierce;
}
// A body part's flags word (field::bodyPart::motionFlags, 32 bits) for an interlocked read-modify-write; null when
// it is unreadable or not LONG-aligned (body parts are heap objects, so +8 is aligned; the check keeps an
// Interlocked call off a misaligned address, which would not be atomic).
static volatile LONG* bladeFlagsWord(uintptr_t part) {
    static_assert(sizeof(LONG) == sizeof(unsigned), "the flags word is 32 bits");
    const uintptr_t at = part + field::bodyPart::motionFlags;
    return part && (at % alignof(LONG)) == 0 && readable(at, sizeof(LONG)) ? reinterpret_cast<volatile LONG*>(at) : nullptr;
}
static bool bladeQueue(const blade::Event& event) {
    if (!TryAcquireSRWLockExclusive(&bladeLock)) return false;
    bool queued = false;
    for (auto& slot : bladeEvents)
        if (!slot.root || event.tick - slot.tick > 200) { slot = event; queued = true; break; }
    ReleaseSRWLockExclusive(&bladeLock);
    return queued;
}
// ---- Slicing: the mod's own contact test ----
// The game reports a weapon contact only while a swing is active (the solver's report flag, 0x866E5: one body with
// flag 0x10000, the other with 0x20000). A blade that rests on a body or is drawn across it is never reported. So
// the mod tests for it: once a step for each character (the commit hook, the simulation thread), each of its
// held weapons that is NOT in a swing, as a line from 20% of the blade to its point, against the body parts of
// the characters near it. A body part is taken as a ball round its pose origin (the radii the blood code uses).
// A contact that lasts, and slides along the edge at dragMinSpeed or more, becomes one cut for each edge segment
// it crosses, through the game's own impact with the draw speed (bladeImpactEvent). Nothing else is invented.
static void bladeDragObserve(uintptr_t root, uintptr_t victim, uintptr_t part, uintptr_t other, XrVector3f at, XrVector3f hilt,
                             XrVector3f axis, float length, uint64_t now) {
    const float u = xd::dot(xd::sub(at, hilt), axis) / length;
    XrVector3f ours{}, theirs{};
    if (!bladeVelocityAt(part, at, ours) || !bladeVelocityAt(other, at, theirs)) return;
    const float along = xd::dot(xd::scale(xd::sub(ours, theirs), bladeStepHz()), axis); // cm/s, towards the point when positive
    if (!std::isfinite(along)) return;
    wd::hit(wd::slice_contacts);
    if (std::abs(along) < blade::dragMinSpeed) { wd::hit(wd::slice_too_slow); return; }
    blade::Drag* entry = &bladeDragLedger[0];
    for (auto& item : bladeDragLedger) {
        if (item.part == part && item.other == other) { entry = &item; break; }
        if (item.lastSeen < entry->lastSeen) entry = &item;
    }
    if (entry->part != part || entry->other != other) *entry = {part, other, 0, 0, -1};
    const bool sustained = entry->lastSeen && now - entry->lastSeen <= blade::dragHoldMs;
    if (!sustained) { entry->lastEmit = 0; entry->lastSegment = -1; } // a new stroke cuts again
    entry->lastSeen = now;
    const int segment = (std::min)(int(blade::dragSegments) - 1, (std::max)(0, int((u - blade::dragEdgeLow) / (blade::dragEdgeHigh - blade::dragEdgeLow) * float(blade::dragSegments))));
    if (!sustained || segment == entry->lastSegment || now - entry->lastEmit < blade::dragEveryMs) return;
    blade::Event event{};
    event.root = root;
    event.part = part;
    event.other = other;
    event.otherCharacter = victim;
    event.point = {at.x, at.y, at.z};
    event.velocity = bladeImpactVelocity(axis, along); // the draw along the edge is what cuts
    event.tick = now;
    if (bladeQueue(event)) {
        entry->lastEmit = now;
        entry->lastSegment = segment;
        wd::hit(wd::slice_cuts_queued);
        wd::event("slice place=%.2f along_cms=%.0f segment=%d step=%.2f", double(u), double(along), segment,
                  double(xd::length(event.velocity)));
    }
}
// The reach of a body part round its pose origin, for the contact test (cm). These decide a hit, so they are this
// file's own numbers, apart from the blood code's.
static float bladeBodyPartReach(int partIndex) {
    switch (partIndex) {
    case 0: case 7: case 8: return 14.f;                                 // pelvis, belly, chest
    case 9: return 10.f;                                                 // head
    case 1: case 4: case 10: case 11: case 13: case 14: return 8.f;      // thighs, shoulders, upper arms
    case 2: case 5: case 12: case 15: return 5.5f;                       // shins, forearms
    default: return 4.f;                                                 // feet, hands
    }
}
static void bladeSliceScan(uintptr_t root, uint64_t now) {
    if (!bladeDrag.load(std::memory_order_relaxed) || bladeFault.load() || !readable(root, 0x1300)) return;
    // The player's weapons only. Other fighters do not slice until the limits are tuned in play: a cut that the
    // game did not make, on every fighter, is a change to the game's combat.
    const uintptr_t playerAt = gameAt(fp::sig::playerRoot);
    if (!playerAt || !readable(playerAt, 8) || *reinterpret_cast<const uintptr_t*>(playerAt) != root) return;
    const int weaponCount = std::clamp(*reinterpret_cast<const int*>(root + field::character::weaponCount), 0, 2);
    for (int k = 0; k < weaponCount; ++k) {
        const uintptr_t weapon = *reinterpret_cast<const uintptr_t*>(root + field::character::weapons + size_t(k) * 8);
        if (!weapon || !readable(weapon, field::bodyPart::weaponData + 8)) continue;
        const unsigned flags = *reinterpret_cast<const unsigned*>(weapon + field::bodyPart::flags);
        if (!(flags & 1u)) continue;
        // In a swing the game's own hit has it. For half a second after a swing the blade still moves through the
        // body it struck: that is the end of the same blow, not a new cut.
        static struct { uintptr_t weapon; uint64_t at; } lastSwing[16]; // simulation thread only
        auto* swing = &lastSwing[0];
        for (auto& s : lastSwing) {
            if (s.weapon == weapon) { swing = &s; break; }
            if (s.at < swing->at) swing = &s;
        }
        if (flags & 0x10000u) { swing->weapon = weapon; swing->at = now; continue; }
        if (swing->weapon == weapon && now - swing->at < 500) { wd::hit(wd::slice_after_swing); continue; }
        XrVector3f hilt{}, tip{}, axis{};
        float length = 0;
        if (!bladeLine(weapon, hilt, tip, axis, length)) continue;
        wd::hit(wd::slice_scans);
        const XrVector3f from = xd::add(hilt, xd::scale(axis, length * blade::dragEdgeLow));
        const float span = length * (1.f - blade::dragEdgeLow);
        for (unsigned c = 0; c < 32; ++c) {
            const uintptr_t victim = woundRecentChars[c].load(std::memory_order_relaxed);
            if (!victim || victim == root || !readable(victim, 0x1300)) continue;
            if (fp::deadState(*reinterpret_cast<const unsigned*>(victim + field::character::stateFlags))) continue;
            const float* chest = reinterpret_cast<const float*>(victim + field::character::chestPosition);
            if (xd::length(xd::sub({chest[0], chest[1], chest[2]}, from)) > length + 200.f) continue;
            const int partCount = *reinterpret_cast<const int*>(victim + field::character::partCount);
            const uintptr_t parts = *reinterpret_cast<const uintptr_t*>(victim + field::character::parts);
            if (partCount < 1 || partCount > 32 || !readable(parts, size_t(partCount) * 8)) continue;
            for (int i = 0; i < partCount; ++i) {
                const uintptr_t other = *reinterpret_cast<const uintptr_t*>(parts + size_t(i) * 8);
                if (!other || !readable(other, field::bodyPart::pose + 48)) continue;
                const unsigned otherFlags = *reinterpret_cast<const unsigned*>(other + field::bodyPart::flags);
                if (!(otherFlags & 0x2000u) || (otherFlags & 8u)) continue; // a body part the collector would take
                const float* pose = reinterpret_cast<const float*>(other + field::bodyPart::pose);
                const XrVector3f centre = {pose[9], pose[10], pose[11]};
                const float t = std::clamp(xd::dot(xd::sub(centre, from), axis), 0.f, span);
                const XrVector3f at = xd::add(from, xd::scale(axis, t));
                const int index = *reinterpret_cast<const int*>(other + field::bodyPart::index);
                if (xd::length(xd::sub(centre, at)) > bladeBodyPartReach(index) + 1.f) continue;
                bladeDragObserve(root, victim, weapon, other, at, hilt, axis, length, now);
            }
        }
    }
}

// Sim thread, after the game's collector saw the contact.
static void bladeContact(uintptr_t part, uintptr_t other, const float* a, const float* b, const float* point) {
    const bool drag = bladeDrag.load(std::memory_order_relaxed), sink = stabSink.load(std::memory_order_relaxed);
    if (!bladeReady.load() || bladeFault.load() || (!drag && !sink)) return;
    if (!readable(part, field::bodyPart::character + 8) || !readable(other, field::bodyPart::character + 8)) return;
    if (!(*reinterpret_cast<unsigned*>(part + field::bodyPart::flags) & 1u) || !(*reinterpret_cast<unsigned*>(other + field::bodyPart::flags) & 0x2000u)) return; // a weapon on a body part
    const uintptr_t root = *reinterpret_cast<uintptr_t*>(part + field::bodyPart::character), victim = *reinterpret_cast<uintptr_t*>(other + field::bodyPart::character);
    if (!root || !victim || root == victim || !readable(root, 0x1300) || !readable(victim, 0x1300)) return;
    if (!readable(reinterpret_cast<uintptr_t>(a), 12) || !readable(reinterpret_cast<uintptr_t>(b), 12) || !readable(reinterpret_cast<uintptr_t>(point), 12)) return;
    XrVector3f hilt{}, tip{}, axis{}, at{};
    float length = 0;
    memcpy(&at, point, 12);
    if (!xd::finite(at) || !bladeLine(part, hilt, tip, axis, length)) return;
    const float u = xd::dot(xd::sub(at, hilt), axis) / length;
    if (u < blade::dragEdgeLow || u > blade::dragEdgeHigh) return; // the grip, or off the blade
    XrVector3f ours{}, theirs{};
    if (!bladeVelocityAt(part, at, ours) || !bladeVelocityAt(other, at, theirs)) return;
    const XrVector3f relative = xd::scale(xd::sub(ours, theirs), bladeStepHz()); // cm/s
    const float along = xd::dot(relative, axis); // towards the point when positive
    if (!std::isfinite(along)) return;
    const uint64_t now = worldClockMs(); // contact times are world time: slow in slow motion
    // The draw cut is not taken here: the game calls this only inside a swing, where its own hit does the work.
    // Slicing has its own contact test (bladeSliceScan).
    (void)drag;
    if (*reinterpret_cast<int*>(root + field::character::motion) == 0xB) {
        wd::hit(wd::stab_thrust_contacts);
        wd::event("stab_contact place=%.2f along_cms=%.0f need_place=%.2f need_cms=%.0f soft=%d", double(u), double(along),
                  double(blade::sinkPointFrom), double(blade::sinkMinSpeed), bladeSoftPart(other, victim) ? 1 : 0);
    }
    if (sink && u >= blade::sinkPointFrom && along >= blade::sinkMinSpeed && *reinterpret_cast<int*>(root + field::character::motion) == 0xB && bladeSoftPart(other, victim)) {
        if (!TryAcquireSRWLockExclusive(&bladeLock)) return;
        bool held = false;
        blade::Sink* free = nullptr;
        for (auto& s : bladeSinkTable) {
            if (s.part == part) held = true;
            if (!s.root && !free) free = &s;
        }
        if (!held && free && !InterlockedCompareExchange(&stopping, 0, 0) && bladeFlagsWord(part)) {
            volatile LONG* const flags = bladeFlagsWord(part);
            blade::Sink s{};
            s.root = root;
            s.part = part;
            s.other = other;
            s.otherCharacter = victim;
            s.axis = axis;
            s.entryTip = tip;
            { // the struck part's extent, so the blade stops inside it rather than passing out the far side
                const float* pts = reinterpret_cast<const float*>(other + field::bodyPart::points);
                XrVector3f c{};
                for (unsigned i = 0; i < 4; ++i) c = xd::add(c, {pts[i * 3], pts[i * 3 + 1], pts[i * 3 + 2]});
                c = xd::scale(c, .25f);
                float r = 0;
                for (unsigned i = 0; i < 4; ++i) r = (std::max)(r, xd::length(xd::sub({pts[i * 3], pts[i * 3 + 1], pts[i * 3 + 2]}, c)));
                s.centre = c;
                s.radius = r + 3.f;
            }
            memcpy(s.a.data(), a, 12);
            memcpy(s.b.data(), b, 12);
            memcpy(s.point.data(), point, 12);
            s.scene = *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::currentScene));
            s.start = s.lastEmit = now;
            // The blade passes the soft body; restored by the commit. One interlocked OR: the bits the game writes
            // meanwhile (from its own threads) are kept, and the word as it was before ours is the saved one.
            s.savedFlags = unsigned(InterlockedOr(flags, LONG(blade::collisionOffBit)));
            s.bitSet = true;
            *free = s;
            bladeSinks.fetch_add(1, std::memory_order_relaxed);
            wd::hit(wd::stab_started);
        }
        ReleaseSRWLockExclusive(&bladeLock);
    }
}
static void bladeContactSafe(uintptr_t part, uintptr_t other, const float* a, const float* b, const float* point) {
    try { bladeContact(part, other, a, b, point); } catch (const std::exception&) { bladeFault = true; }
}
static void bladeContactGuarded(uintptr_t part, uintptr_t other, const float* a, const float* b, const float* point) { // SEH-only frame
    __try { bladeContactSafe(part, other, a, b, point); }
    __except (EXCEPTION_EXECUTE_HANDLER) { bladeFault = true; bladeFaults.fetch_add(1, std::memory_order_relaxed); }
}
// Who owns the sunk weapon's 0x800 bit at the sink's end. The game sets it when a weapon is stowed (hung on a body
// part that is not a hand) or vanishes, and clears it when one is equipped or let go (docs/GAME-FIELDS-AUDIT.md
// section 7). So the bit is ours to clear while the weapon still hangs from one of the sinking character's hands,
// and also when it hangs from nothing (dropped or knocked loose: a free weapon must collide, and the game's own
// let-go clears the bit too); left as it is when it hangs from another part (stowed: the game's setting).
static bool bladeSinkBitOurs(uintptr_t part, uintptr_t root) {
    if (!part || !root || !readable(part + field::bodyPart::parentPart, 8) || !readable(root + field::character::handParts, 16))
        return false;
    const uintptr_t parent = *reinterpret_cast<const uintptr_t*>(part + field::bodyPart::parentPart);
    if (!parent || parent == part) return true; // free
    const uintptr_t* hands = reinterpret_cast<const uintptr_t*>(root + field::character::handParts);
    return parent == hands[0] || parent == hands[1];
}
static void bladeSinkEnd(blade::Sink& s) {
    // Only our own set is undone, with one interlocked AND: the commit thread and a stopping thread end sinks
    // while the simulation thread may write the word's other bits, which a plain read-modify-write could drop.
    // A weapon stowed meanwhile carries the game's own setting of the same bit, left as the game has it
    // (bladeSinkBitOurs).
    if (s.bitSet && !(s.savedFlags & blade::collisionOffBit) && bladeSinkBitOurs(s.part, s.root))
        if (volatile LONG* const flags = bladeFlagsWord(s.part)) InterlockedAnd(flags, ~LONG(blade::collisionOffBit));
    s = {};
}
// Any thread, where the hooks are removed (frame.inl disableNativeHooks: a stop, a failed start): no commit
// runs after that to end a sink, so every one still open has its bit put back here. The lock is tried, not
// waited on: a hook that faulted while holding it never releases it, and a stop must not hang on that.
static void bladeSinksEndAll() {
    bool locked = false;
    for (int attempt = 0; attempt < 50 && !locked; ++attempt) {
        locked = TryAcquireSRWLockExclusive(&bladeLock) != 0;
        if (!locked) Sleep(1);
    }
    if (!locked) return;
    __try {
        for (auto& s : bladeSinkTable)
            if (s.root) bladeSinkEnd(s);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        bladeFault = true;
        bladeFaults.fetch_add(1, std::memory_order_relaxed);
    }
    ReleaseSRWLockExclusive(&bladeLock);
}
// Native impact bookkeeping borrowed for one replayed contact and restored byte for byte (the VR drive's borrow, generic).
struct BladeBorrow {
    struct Field { uintptr_t address = 0; size_t size = 0; std::array<unsigned char, 48> saved{}; };
    std::array<Field, 8> fields{};
    unsigned count = 0;
    bool write(uintptr_t address, const void* value, size_t size) {
        if (count >= fields.size() || size > 48 || !readable(address, size)) return false;
        auto& field = fields[count++];
        field.address = address;
        field.size = size;
        memcpy(field.saved.data(), reinterpret_cast<void*>(address), size);
        memcpy(reinterpret_cast<void*>(address), value, size);
        return true;
    }
    void restore() {
        while (count) {
            auto& field = fields[--count];
            if (readable(field.address, field.size)) memcpy(reinterpret_cast<void*>(field.address), field.saved.data(), field.size);
        }
    }
};
static bool bladeImpactContext(const blade::Event& event, BladeBorrow& borrow) {
    const uintptr_t root = event.root, part = event.part, other = event.other;
    if (!readable(root, 0x1300) || !readable(part, field::bodyPart::weaponData + 8) || !readable(other, field::bodyPart::character + 8)) return false;
    if (*reinterpret_cast<uintptr_t*>(part + field::bodyPart::character) != root || *reinterpret_cast<uintptr_t*>(other + field::bodyPart::character) != event.otherCharacter) return false;
    if (*reinterpret_cast<int*>(root + field::character::impactKind)) return false; // the game has its own impact pending: ours waits
    if (!readable(*reinterpret_cast<uintptr_t*>(part + field::bodyPart::weaponData), 0x70)) return false;
    const std::array<unsigned char, 40> emptyContact{};
    std::array<float, 8> velocity{};
    memcpy(velocity.data(), &event.velocity, 12);
    velocity[3] = xd::dot(event.velocity, event.velocity);
    const std::array<uintptr_t, 2> parts{part, 0};
    const int count = 1;
    const unsigned zero = 0;
    const unsigned flags = *reinterpret_cast<unsigned*>(part + field::bodyPart::flags) | 0x10001u;
    return borrow.write(root + field::character::impactKind, emptyContact.data(), 40) && borrow.write(root + field::character::impactVelocity, velocity.data(), 32) &&
           borrow.write(root + field::character::activePartCount, &count, 4) && borrow.write(root + field::character::activeParts, parts.data(), 16) &&
           borrow.write(root + field::character::swingWeapon, &part, 8) && borrow.write(root + field::character::swingBits, &zero, 4) &&
           borrow.write(part + field::bodyPart::flags, &flags, 4);
}
static bool bladeImpactContextSafe(const blade::Event& event, BladeBorrow& borrow) {
    try { return bladeImpactContext(event, borrow); } catch (const std::exception&) { return false; }
}
static void bladeImpactEvent(const blade::Event& event) { // SEH-only frame
    BladeBorrow borrow{};
    __try {
        if (bladeImpactContextSafe(event, borrow)) {
            bladeOriginalContact(event.part, event.other, event.a.data(), event.b.data(), event.point.data());
            if (*reinterpret_cast<int*>(event.root + field::character::impactKind) == 1 && *reinterpret_cast<uintptr_t*>(event.root + field::character::impactWeapon) == event.part &&
                *reinterpret_cast<uintptr_t*>(event.root + field::character::impactTarget) == event.other) {
                bladeImpact(event.root);
                bladeDrags.fetch_add(1, std::memory_order_relaxed);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { bladeFault = true; bladeFaults.fetch_add(1, std::memory_order_relaxed); }
    borrow.restore();
}
// The commit thread, before the game's own commit for this character: sinks advance or end, and the
// queued contacts of this attacker are replayed.
static void bladeCommit(uintptr_t root) {
    if (!bladeReady.load() || !root) return;
    const uint64_t now = worldClockMs(); // contact times are world time: slow in slow motion
    bladeSliceScan(root, now); // Slicing: this character's blades against the bodies near them
    std::array<blade::Event, 16> events{};
    unsigned count = 0;
    if (TryAcquireSRWLockExclusive(&bladeLock)) {
        const uintptr_t scene = *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::currentScene));
        const bool off = bladeFault.load() || !stabSink.load(std::memory_order_relaxed) || InterlockedCompareExchange(&stopping, 0, 0);
        for (auto& s : bladeSinkTable) {
            if (!s.root) continue;
            // Whoever commits ends a sink that is over (its time, its scene, the behaviour switched off): its own
            // attacker may never commit again, and the weapon would keep its collision off and the slot stay taken.
            if (off || now - s.start > blade::sinkMaxMs || s.scene != scene) { bladeSinkEnd(s); continue; }
            if (s.root != root) continue;
            XrVector3f hilt{}, tip{}, axis{}, velocity{};
            float length = 0;
            bool alive = !bladeFault.load() && stabSink.load(std::memory_order_relaxed) && now - s.start <= blade::sinkMaxMs &&
                         readable(s.other, field::bodyPart::character + 8) && *reinterpret_cast<uintptr_t*>(s.other + field::bodyPart::character) == s.otherCharacter &&
                         bladeLine(s.part, hilt, tip, axis, length) && bladeVelocityAt(s.part, tip, velocity);
            const float depth = alive ? xd::dot(xd::sub(tip, s.entryTip), s.axis) : 0, along = alive ? xd::dot(velocity, s.axis) * bladeStepHz() : 0;
            const bool inside = alive && xd::length(xd::sub(tip, s.centre)) <= s.radius;
            if (!alive || !inside || !std::isfinite(depth) || !std::isfinite(along) || depth > blade::sinkDepth || depth < -2.f || along < blade::sinkStopSpeed) { bladeSinkEnd(s); continue; }
            if (depth - s.lastDepth >= blade::sinkStepDepth && now - s.lastEmit >= blade::dragEveryMs && count < events.size()) { // the thrust cuts deeper per step of travel
                blade::Event event{};
                event.root = root;
                event.part = s.part;
                event.other = s.other;
                event.otherCharacter = s.otherCharacter;
                event.a = s.a;
                event.b = s.b;
                const XrVector3f point = xd::add({s.point[0], s.point[1], s.point[2]}, xd::scale(s.axis, depth));
                event.point = {point.x, point.y, point.z};
                event.velocity = bladeImpactVelocity(s.axis, along);
                event.tick = now;
                events[count++] = event;
                s.lastEmit = now;
                s.lastDepth = depth;
            }
        }
        for (auto& event : bladeEvents)
            if (event.root == root && count < events.size()) { events[count++] = event; event = {}; }
            else if (event.root && now - event.tick > 200) event = {};
        ReleaseSRWLockExclusive(&bladeLock);
    }
    if (bladeFault.load()) {
        if (TryAcquireSRWLockExclusive(&bladeLock)) { for (auto& s : bladeSinkTable) if (s.root) bladeSinkEnd(s); ReleaseSRWLockExclusive(&bladeLock); }
        return;
    }
    for (unsigned i = 0; i < count; ++i) bladeImpactEvent(events[i]);
}
static void bladeCommitSafe(uintptr_t root) {
    try { bladeCommit(root); } catch (const std::exception&) { bladeFault = true; }
}
static void bladeCommitGuarded(uintptr_t root) { // SEH-only frame
    __try { bladeCommitSafe(root); }
    __except (EXCEPTION_EXECUTE_HANDLER) { bladeFault = true; bladeFaults.fetch_add(1, std::memory_order_relaxed); }
}
static void bladeBind(BladeContactFn original, void (*impact)(uintptr_t)) {
    bladeOriginalContact = original;
    bladeImpact = impact;
    bladeReady = original && impact;
}
#ifndef FP_OPENXR_EMULATION
// The plain build hooks the collector and the commit itself; the headset build's VR drive owns them and binds us.
static BladeContactFn bladeOriginalHook = nullptr;
static void (*bladeOriginalCommit)(uintptr_t, uint32_t) = nullptr;
static void bladeContactHook(uintptr_t part, uintptr_t other, const float* a, const float* b, const float* point) {
    bladeOriginalHook(part, other, a, b, point);
    observeWeaponSurfaceContactGuarded(part, other, point);
    bladeContactGuarded(part, other, a, b, point);
}
static void bladeCommitHook(uintptr_t root, uint32_t tick) {
    bladeCommitGuarded(root);
    bladeOriginalCommit(root, tick);
}
static bool createBladeHooks() {
    if (!layout.optionalGroupAvailable("xrPhysicalContacts")) return true;
    if (MH_CreateHook(reinterpret_cast<void*>(gameAt(fp::sig::xrPhysicalContact)), reinterpret_cast<void*>(bladeContactHook), reinterpret_cast<void**>(&bladeOriginalHook)) != MH_OK) return false;
    if (MH_CreateHook(reinterpret_cast<void*>(gameAt(fp::sig::xrPhysicalCommit)), reinterpret_cast<void*>(bladeCommitHook), reinterpret_cast<void**>(&bladeOriginalCommit)) != MH_OK) return false;
    bladeBind(bladeOriginalHook, reinterpret_cast<void (*)(uintptr_t)>(gameAt(fp::sig::xrPhysicalImpact)));
    return true;
}
#else
// The headset build shares the collector and commit detours with the VR drive (xr_drive.inl), which gates its own
// part: they are created here at session start whether or not a headset is used, so playing on the screen keeps
// blade drag and stab sink exactly as the plain build has them.
static bool createPhysicalContactHooks();
static bool createBladeHooks() { return createPhysicalContactHooks(); }
#endif
