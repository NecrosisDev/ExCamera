// Blood that runs down a body: the mod's side of fp::bodyflow and fp::bodytrail (blood_body_flow.h,
// blood_body_trail.h, docs/BLOOD-FLUID-SCOPE.md section 6e). Included inside wounds.inl, after wound_drops.inl.
// Only the render thread touches the table: the wound step (under woundLock) and the draw hook (item_surface.inl).
//
// What it does:
//  - A drop of a character's wound does not fall from the wound's own place. The wound gives the drop's volume to
//    the body part that it is on, and starts a run there (bodyBloodTake).
//  - 30 times a second the blood of each body moves to lower parts and the front of each run moves on. The drops
//    that leave fall from the lowest point of the part that they leave (bodyBloodStep).
//  - At a draw of a character's skin or worn gear, the game's own shader draws the runs (item_surface.inl takes
//    the pieces from bodyBloodPieces, made one time for each body in each frame with the poses of that moment).
//  - Where the shader draws a body's runs, the wound mark's own run is not drawn (bodyBloodOldRun).
#include "../blood_body_flow.h"
#include "../blood_body_trail.h"

constexpr int bodyRunPieces = 32; // the pieces that the shader term draws at most (body_surface.inl)
struct BodyBlood {
    uintptr_t owner = 0;     // the character's root part
    uintptr_t actor = 0;     // the character's scene node: its skin and each worn piece are children of it
    ULONGLONG seen = 0;      // the last time a wound gave blood
    ULONGLONG fedAt = 0;     // the last draw of this body's SKIN that got its runs (a draw with the skin form)
    unsigned stateFlags = 0; // the character's state at that time (0xA00: down or dead)
    fp::bodyflow::Body body;
    fp::bodytrail::Trail trail;
    fp::bodytrail::Piece pieces[bodyRunPieces];
    int pieceCount = 0;
    unsigned piecesFrame = ~0u; // the frame that `pieces` are of
};
static BodyBlood bodyBloods[24];
static unsigned bodyBloodWorld = ~0u; // the value of bloodWorldGen that the table is of
static unsigned bodyBloodFrame = 0;   // counts the wound steps: one for each frame
static ULONGLONG bodyBloodSteppedMs = 0;

static bool bodyBloodWet(const BodyBlood& b) noexcept {
    for (int i = 0; i < fp::bodyflow::partCount; ++i)
        if (b.body.wet[i] > 0.f || b.body.hanging[i] > 0.f) return true;
    return false;
}

// The middle and the axes of each part, from the game. False: no part reads (the character is gone).
static bool bodyBloodPose(uintptr_t owner, fp::bodytrail::Pose& pose) noexcept {
    unsigned read = 0;
    for (int i = 0; i < fp::bodyflow::partCount; ++i) {
        pose.ok[i] = false;
        const uintptr_t part = bodyPartAt(owner, i);
        if (!part) continue;
        __try {
            if (readable(part, field::bodyPart::pose + 48)) {
                const float* p = reinterpret_cast<const float*>(part + field::bodyPart::pose);
                float sum = 0.f;
                for (int k = 0; k < 12; ++k) sum += p[k];
                if (std::isfinite(sum)) {
                    std::memcpy(pose.basis[i], p, sizeof pose.basis[i]);
                    pose.centre[i][0] = p[9]; pose.centre[i][1] = p[10]; pose.centre[i][2] = p[11];
                    pose.ok[i] = true;
                    ++read;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { pose.ok[i] = false; }
    }
    return read != 0;
}

// A wound of `owner` on the part `partIndex`, at the world place `at`, has a drop to give (`drip` >= 1). `key` is
// the wound's own number. True: the body took the drop's volume, and `drip` is one less. False: not a part of a
// human body, the owner's switch is off, or no place in the table (the drop falls from the wound as before).
static bool bodyBloodTake(uintptr_t owner, int partIndex, float& drip, unsigned stateFlags, ULONGLONG now, const float at[3], uint32_t key) noexcept {
    if (!owner || partIndex < 0 || partIndex >= fp::bodyflow::partCount) return false;
    if (!(fp::blood::tune(fp::blood::Tune::bodyBloodRuns) > 0.5f)) return false; // the owner's switch: the old path
    // The joints of blood_body_flow.h are a human's 18 parts. A body with another count keeps the old path.
    int parts = 0;
    uintptr_t actor = 0;
    __try {
        if (readable(owner, field::character::partCount + 4)) parts = *reinterpret_cast<const int*>(owner + field::character::partCount);
        if (readable(owner, field::character::sceneNode + 8)) actor = *reinterpret_cast<const uintptr_t*>(owner + field::character::sceneNode);
    } __except (EXCEPTION_EXECUTE_HANDLER) { parts = 0; }
    if (parts != fp::bodyflow::partCount) { wd::hit(wd::body_not_human); return false; }
    BodyBlood* slot = nullptr;
    for (BodyBlood& b : bodyBloods)
        if (b.owner == owner) { slot = &b; break; }
    if (!slot)
        for (BodyBlood& b : bodyBloods)
            if (!b.owner) { slot = &b; break; }
    if (!slot) { // the table is full: the body whose blood is all dry and that bled the longest time ago gives its place
        for (BodyBlood& b : bodyBloods)
            if (!bodyBloodWet(b) && (!slot || b.seen < slot->seen)) slot = &b;
        if (!slot) { wd::hit(wd::body_no_slot); return false; }
        *slot = {};
        wd::hit(wd::body_blood_dried);
    }
    slot->owner = owner;
    slot->actor = actor;
    slot->seen = now;
    slot->stateFlags = stateFlags;
    fp::bodyflow::add(slot->body, partIndex, fp::blood::tune(fp::blood::Tune::dropMl));
    // The run of this wound (one for each wound: a second call for the same key does nothing).
    fp::bodytrail::Pose pose;
    if (at && std::isfinite(at[0] + at[1] + at[2]) && bodyBloodPose(owner, pose) && !fp::bodytrail::start(slot->trail, pose, key, partIndex, at))
        wd::hit(wd::body_run_no_room);
    drip -= 1.f;
    wd::hit(wd::drop_to_body);
    return true;
}

// A drop of `ml` leaves the body at `from` and falls to the floor: the same drop in the air and the same stain as
// a drop from a wound (the wound step made it at the wound's place before).
static void bodyBloodDrop(const BodyBlood& b, const float from[3], float ml, ULONGLONG now, uint32_t salt) noexcept {
    const bool downed = (b.stateFlags & 0xA00u) != 0;
    float floorY = from[1] - 95.f;
    __try {
        const float* chest = reinterpret_cast<const float*>(b.owner + field::character::chestPosition);
        estimateCharacterFloorY(b.owner, chest[1], downed, floorY);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    const float fallH = std::clamp(from[1] - floorY, 0.f, 240.f);
    const float fallSec = std::sqrt(2.f * fallH / 981.f);
    float across = 1.f, along = 1.f, thick = 0.55f;
    uint8_t streakCls = 0, seed6 = 0;
    fp::blood::sampleStainInto(fp::blood::StainClass::passiveDrop, salt, 0.f, fallH, across, along, thick, streakCls, seed6);
    WoundDrip& d = woundDrips[woundDripNext];
    woundDripNext = (woundDripNext + 1) % woundDripLimit;
    d = {};
    d.from[0] = from[0] + float(int(salt % 7) - 3) * 0.3f;
    d.from[1] = from[1];
    d.from[2] = from[2] + float(int((salt >> 8) % 7) - 3) * 0.3f;
    d.radius = across;
    d.born = now;
    std::memcpy(d.start, d.from, sizeof d.start);
    d.flight = fallSec;
    d.state = 0;
    d.seed6 = seed6;
    d.streakClass = streakCls;
    const float angle = float((salt >> 12) & 255u) * (6.2831853f / 256.f);
    const float direction[3] = {std::cos(angle), 0.f, std::sin(angle)};
    const float land[3] = {d.from[0], floorY + 2.f, d.from[2]};
    queueSplat(land, along > across * 1.15f ? direction : nullptr, across, along, thick, float(salt % 10000u) / 10000.f, 0, fallSec, ml);
    wd::hit(wd::drop_from_body);
}

// One time each frame, after the wounds gave their blood.
static void bodyBloodStep(ULONGLONG now) noexcept {
    ++bodyBloodFrame;
    if (bodyBloodWorld != bloodWorldGen) { // a new scene: the characters of before are gone
        for (BodyBlood& b : bodyBloods) b = {};
        bodyBloodWorld = bloodWorldGen;
        bodyBloodSteppedMs = 0;
    }
    if (!bodyBloodSteppedMs) bodyBloodSteppedMs = now;
    const ULONGLONG passed = now - bodyBloodSteppedMs;
    if (passed < 33) return; // 30 steps a second are enough for blood that moves 3 cm a second
    bodyBloodSteppedMs = now;
    const float seconds = float((std::min)(passed, 250ull)) * 0.001f; // a long frame (a load) is not time for the blood
    unsigned bodies = 0, points = 0;
    double wet = 0.0, dry = 0.0;
    for (BodyBlood& b : bodyBloods) {
        if (!b.owner) continue;
        fp::bodytrail::Pose pose;
        if (!bodyBloodPose(b.owner, pose)) { // the character is gone
            wd::hit(wd::body_gone);
            b = {};
            continue;
        }
        float height[fp::bodyflow::partCount];
        for (int i = 0; i < fp::bodyflow::partCount; ++i) height[i] = pose.ok[i] ? pose.centre[i][1] : std::nanf("");
        fp::bodyflow::Leave leaves[8];
        const unsigned count = fp::bodyflow::step(b.body, height, seconds, leaves, 8);
        for (unsigned k = 0; k < count; ++k) {
            const int part = leaves[k].part;
            // The lowest point of the part: its middle, less the part's radius (blood_policy.h, a fitted table).
            const float from[3] = {pose.centre[part][0], pose.centre[part][1] - fp::blood::spatterSphereRadiusForPart(part), pose.centre[part][2]};
            bodyBloodDrop(b, from, leaves[k].ml, now, uint32_t(now) * 2654435761u + uint32_t(part) * 40503u + k * 524287u + uint32_t(b.owner >> 4));
        }
        fp::bodytrail::advance(b.trail, b.body, pose, seconds);
        ++bodies;
        points += unsigned(b.trail.count);
        for (int i = 0; i < fp::bodyflow::partCount; ++i) { wet += double(b.body.wet[i]) + double(b.body.hanging[i]); dry += double(b.body.dry[i]); }
    }
    wd::gauge(wd::g_body_bloods, bodies);
    wd::gauge(wd::g_body_wet_ml100, unsigned(wet * 100.0));
    wd::gauge(wd::g_body_dry_ml100, unsigned(dry * 100.0));
    wd::gauge(wd::g_body_run_points, points);
}

// The body whose skin or worn piece the scene node `node` is; null: none with blood. (A character's skin mesh and
// each worn piece are children of the character's own scene node.)
static BodyBlood* bodyBloodOfMesh(uintptr_t node) noexcept {
    uintptr_t parent = 0;
    __try {
        if (readable(node, field::sceneNode::parent + 8)) parent = *reinterpret_cast<const uintptr_t*>(node + field::sceneNode::parent);
    } __except (EXCEPTION_EXECUTE_HANDLER) { parent = 0; }
    if (!parent) return nullptr;
    for (BodyBlood& b : bodyBloods)
        if (b.owner && b.actor == parent) return &b;
    return nullptr;
}

// The pieces of this body's runs for a draw of this frame: made one time for each frame, with the poses of the
// moment of the body's first draw (the wound step's poses are a frame old: on an arm that swings they are some
// centimetres off). When the body has more pieces than the shader draws, the newest are taken.
static int bodyBloodPieces(BodyBlood& b) noexcept {
    if (b.piecesFrame == bodyBloodFrame) return b.pieceCount;
    b.piecesFrame = bodyBloodFrame;
    b.pieceCount = 0;
    fp::bodytrail::Pose pose;
    if (!b.trail.count || !bodyBloodPose(b.owner, pose)) return 0;
    static fp::bodytrail::Piece all[fp::bodytrail::pointLimit]; // render thread only
    const int count = fp::bodytrail::show(b.trail, b.body, pose, all, fp::bodytrail::pointLimit);
    const int first = count > bodyRunPieces ? count - bodyRunPieces : 0;
    for (int i = first; i < count; ++i) b.pieces[b.pieceCount++] = all[i];
    return b.pieceCount;
}

// 0 for the run mark of a wound whose body's runs the shader drew on the body's skin in the last half second (one
// blood is not drawn two times); 1 for each other mark. `other`: the mark is not an open wound of a character (a
// spatter, a mark on a thing): its own run stays. A body whose skin form did not take the term keeps the old marks,
// also when its worn gear shows the new runs.
static float bodyBloodOldRun(uintptr_t owner, bool other, ULONGLONG now) noexcept {
    if (other || !owner) return 1.f;
    for (const BodyBlood& b : bodyBloods)
        if (b.owner == owner) return b.fedAt && now - b.fedAt < 500 ? 0.f : 1.f;
    return 1.f;
}
