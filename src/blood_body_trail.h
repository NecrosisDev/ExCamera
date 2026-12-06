// The trail of blood that runs down a body (docs/BLOOD-FLUID-SCOPE.md section 6e, slice 2). Engine-free.
//
// The store (blood_body_flow.h) says how much blood each part has. The trail says where on the part's surface the
// blood went: a line of points from each wound, down over the part, and on to the next lower part. A point is laid
// in the frame of its part, with the pose and the gravity of the moment in which the front of the run was there.
// A laid point never moves in that frame: a swing of the arm does not move the run on the arm.
//
// A part's shape is an ASSUMPTION: a round bar on the line between the middles of the parts that it is joined to,
// with the length of blood_body_flow.h and the radius of blood_policy.h. So a point is kept as a place along the
// bar (cm from its middle) and a direction out from the bar. The picture needs no radius: it compares the
// direction of a pixel with the direction of the run (blood_body.inl, the surface term).
//
// The length of the run on a part comes from the store: (wet + dried) / hold of the part's length. So the picture
// and the store are one blood.
#pragma once
#include "blood_body_flow.h"
#include "blood_policy.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fp::bodytrail {

using fp::bodyflow::partCount;
inline constexpr int pointLimit = 96;    // points of one body
inline constexpr int streamLimit = 6;    // runs of one body that are still on their way
inline constexpr float pointEveryCm = 2.f; // the run lays a point each 2 cm
inline constexpr float leastAlong = 0.25f; // a run on a level part still goes to its lower end at this share of its speed

// What the trail needs of a body at one moment. basis[p]: the three world vectors of part p's own axes (the first
// 9 floats of the game's pose); centre[p]: its middle (cm); ok[p]: the part was read.
struct Pose {
    float centre[partCount][3]{};
    float basis[partCount][9]{};
    bool ok[partCount]{};
};

struct Point {
    int8_t part = -1;
    int16_t before = -1; // the point of the same run and the same part that was laid before this one; -1: none
    float along = 0.f;   // cm from the part's middle, along its bar
    float out[3]{};     // the direction out from the bar, in the part's own frame (a unit vector)
};
struct Stream {
    bool live = false; // the run is on its way
    bool done = false; // the run came to the low point of the body: its wound starts no second run
    uint32_t key = 0;  // the wound that it comes from
    int8_t part = -1;
    float along = 0.f, out[3]{}; // the front of the run, as a point
    float sinceLaid = 0.f;
    int16_t last = -1; // its last point on this part; -1: none yet
};
struct Trail {
    Point points[pointLimit];
    int count = 0;
    Stream streams[streamLimit];
    float laidCm[partCount]{}; // the length of all runs on each part
    unsigned full = 0;         // points that had no room
};

namespace detail {
inline float dot(const float* a, const float* b) noexcept { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline bool unit(float* v) noexcept {
    const float l = std::sqrt(dot(v, v));
    if (!(l > 1e-5f) || !std::isfinite(l)) return false;
    v[0] /= l; v[1] /= l; v[2] /= l;
    return true;
}
inline void toWorld(const float* basis, const float* local, float* world) noexcept {
    for (int i = 0; i < 3; ++i) world[i] = local[0] * basis[i] + local[1] * basis[3 + i] + local[2] * basis[6 + i];
}
inline void toLocal(const float* basis, const float* world, float* local) noexcept {
    for (int j = 0; j < 3; ++j) local[j] = world[0] * basis[3 * j] + world[1] * basis[3 * j + 1] + world[2] * basis[3 * j + 2];
}
// `v` without its share along the unit vector `a`, as a unit vector. False: nothing is left.
inline bool across(const float* a, float* v) noexcept {
    const float d = dot(v, a);
    for (int i = 0; i < 3; ++i) v[i] -= d * a[i];
    return unit(v);
}
} // namespace detail

// The bar of a part: the unit direction from the parts on its pelvis side to the parts on its far side (for an end
// part: from its neighbour to itself). False: the part or each of its neighbours was not read.
inline bool axisOf(const Pose& pose, int part, float axis[3]) noexcept {
    if (part < 0 || part >= partCount || !pose.ok[part]) return false;
    float pelvisSide[3]{}, farSide[3]{};
    int nearCount = 0, farCount = 0;
    const int parent = fp::bodyflow::parentOf[part];
    if (parent >= 0 && pose.ok[parent]) { for (int i = 0; i < 3; ++i) pelvisSide[i] = pose.centre[parent][i]; nearCount = 1; }
    for (int n = 0; n < partCount; ++n)
        if (fp::bodyflow::parentOf[n] == part && pose.ok[n]) {
            // The pelvis has the belly on one side and the thighs on the other: the thighs are its "pelvisSide" side.
            const bool thighOfPelvis = part == 0 && (n == 1 || n == 4);
            float* side = thighOfPelvis ? pelvisSide : farSide;
            for (int i = 0; i < 3; ++i) side[i] += pose.centre[n][i];
            ++(thighOfPelvis ? nearCount : farCount);
        }
    if (!nearCount && !farCount) return false;
    for (int i = 0; i < 3; ++i) {
        const float from = nearCount ? pelvisSide[i] / float(nearCount) : pose.centre[part][i];
        const float to = farCount ? farSide[i] / float(farCount) : pose.centre[part][i];
        axis[i] = to - from;
    }
    return detail::unit(axis);
}
inline float halfLength(int part) noexcept { return 0.5f * fp::bodyflow::runLengthCm[part]; }

// The joined part that the blood of `part` goes to: the one that is lowest, and lower than the part. -1: none
// (the part is a low point of the body).
inline int lowerNeighbour(const Pose& pose, int part) noexcept {
    int pick = -1;
    float most = fp::bodyflow::lowerByCm;
    for (int n = 0; n < partCount; ++n) {
        if (n == part || !fp::bodyflow::joined(part, n) || !pose.ok[n]) continue;
        const float under = pose.centre[part][1] - pose.centre[n][1];
        if (under > most) { most = under; pick = n; }
    }
    return pick;
}

inline bool lay(Trail& trail, Stream& s) noexcept {
    if (trail.count == pointLimit) { ++trail.full; return false; }
    Point& p = trail.points[trail.count++];
    p.part = s.part;
    p.before = s.last;
    p.along = s.along;
    for (int i = 0; i < 3; ++i) p.out[i] = s.out[i];
    s.last = int16_t(trail.count - 1);
    s.sinceLaid = 0.f;
    return true;
}

// A wound with the key `key` on `part` at the world place `at` starts a run (one time for each key). False: no
// room, or the part cannot be read.
inline bool start(Trail& trail, const Pose& pose, uint32_t key, int part, const float at[3]) noexcept {
    float axis[3];
    if (!axisOf(pose, part, axis)) return false;
    Stream* slot = nullptr;
    for (Stream& s : trail.streams) {
        if ((s.live || s.done) && s.key == key) return true; // it runs already, or it ran to the end
        if (!s.live && !s.done && !slot) slot = &s;
    }
    if (!slot) // a run that is at its end gives its place
        for (Stream& s : trail.streams)
            if (!s.live && !slot) slot = &s;
    if (!slot) return false;
    float rel[3] = {at[0] - pose.centre[part][0], at[1] - pose.centre[part][1], at[2] - pose.centre[part][2]};
    const float along = detail::dot(rel, axis);
    float world[3] = {rel[0], rel[1], rel[2]};
    if (!detail::across(axis, world)) { // the wound is on the bar's own line: any direction across it
        world[0] = axis[1]; world[1] = -axis[0]; world[2] = 0.f;
        if (!detail::across(axis, world)) { world[0] = 0.f; world[1] = axis[2]; world[2] = -axis[1]; detail::across(axis, world); }
    }
    *slot = {};
    slot->live = true;
    slot->key = key;
    slot->part = int8_t(part);
    slot->along = std::clamp(along, -halfLength(part), halfLength(part));
    detail::toLocal(pose.basis[part], world, slot->out);
    return lay(trail, *slot);
}

// `seconds` go by: the front of each run moves, as far as the blood of the store lets it.
inline void advance(Trail& trail, const fp::bodyflow::Body& body, const Pose& pose, float seconds) noexcept {
    if (!(seconds > 0.f) || !std::isfinite(seconds)) return;
    const float speed = fp::blood::tune(fp::blood::Tune::bodyRunCmPerSec);
    for (Stream& s : trail.streams) {
        if (!s.live) continue;
        float left = speed * seconds;
        // A run can cross a short part in one step: some parts at most.
        for (int hop = 0; hop < 4 && s.live && left > 1e-4f; ++hop) {
            const int p = s.part;
            float axis[3];
            if (!axisOf(pose, p, axis)) break; // the part cannot be read now: the run waits
            const float hold = fp::bodyflow::holdMl(p);
            const float allowed = (std::min)((body.wet[p] + body.dry[p]) / (hold > 0.f ? hold : 1.f), 1.f) * fp::bodyflow::runLengthCm[p];
            const float canAlong = allowed - trail.laidCm[p]; // cm of the part's bar that the blood still lets the run cover
            if (!(canAlong > 1e-4f)) break; // the part has no more blood for a longer run: the run waits
            const int next = lowerNeighbour(pose, p);
            // Gravity is (0, -1, 0). Its share along the bar moves the run along it; its share across the bar
            // turns the run to the bar's low side.
            const float gAlong = -axis[1];
            float sign = gAlong >= 0.f ? 1.f : -1.f, share = std::fabs(gAlong);
            if (next >= 0) {
                const float to[3] = {pose.centre[next][0] - pose.centre[p][0], pose.centre[next][1] - pose.centre[p][1], pose.centre[next][2] - pose.centre[p][2]};
                sign = detail::dot(to, axis) >= 0.f ? 1.f : -1.f;
                share = (std::max)(share, leastAlong);
            }
            const float end = sign * halfLength(p);
            const float toEnd = (end - s.along) * sign; // cm of bar to the end that the run goes to
            // The run moves `moved` cm over the surface: `share` of it along the bar, the rest round it.
            float moved = left;
            if (share > 1e-4f) moved = (std::min)(moved, (std::max)((std::min)(toEnd, canAlong) / share, 0.f));
            s.along += sign * moved * share;
            float down[3] = {0.f, -1.f, 0.f};
            const float lowSide = std::sqrt((std::max)(1.f - gAlong * gAlong, 0.f)); // the share of gravity across the bar
            float out[3];
            detail::toWorld(pose.basis[p], s.out, out);
            if (detail::across(axis, down) && detail::across(axis, out)) {
                const float turn = moved * lowSide / fp::blood::spatterSphereRadiusForPart(p);
                if (detail::dot(out, down) < -0.98f) {
                    // The run is on the very top of the bar: it goes down one side (which side: by the wound's key).
                    const float side[3] = {axis[1] * down[2] - axis[2] * down[1], axis[2] * down[0] - axis[0] * down[2], axis[0] * down[1] - axis[1] * down[0]};
                    const float way = (s.key & 1u) ? 1.f : -1.f;
                    for (int i = 0; i < 3; ++i) out[i] += side[i] * turn * way;
                }
                for (int i = 0; i < 3; ++i) out[i] += down[i] * turn;
                if (detail::across(axis, out)) detail::toLocal(pose.basis[p], out, s.out);
            }
            trail.laidCm[p] += moved * share;
            s.sinceLaid += moved;
            const bool onLowSide = !(lowSide > 1e-3f) || (detail::toWorld(pose.basis[p], s.out, out), detail::dot(out, down) > 0.999f);
            left -= moved;
            const bool atEnd = (end - s.along) * sign <= 1e-3f;
            if (atEnd && next >= 0) {
                // On to the next part, at its end on this part's side, in the same world direction.
                lay(trail, s);
                float nextAxis[3];
                if (!axisOf(pose, next, nextAxis)) break;
                const float back[3] = {pose.centre[p][0] - pose.centre[next][0], pose.centre[p][1] - pose.centre[next][1], pose.centre[p][2] - pose.centre[next][2]};
                float world[3];
                detail::toWorld(pose.basis[p], s.out, world);
                if (!detail::across(nextAxis, world)) {
                    world[0] = 0.f; world[1] = -1.f; world[2] = 0.f;
                    if (!detail::across(nextAxis, world)) { world[0] = 1.f; world[1] = 0.f; world[2] = 0.f; detail::across(nextAxis, world); }
                }
                s.part = int8_t(next);
                s.along = (detail::dot(back, nextAxis) >= 0.f ? 1.f : -1.f) * halfLength(next);
                detail::toLocal(pose.basis[next], world, s.out);
                s.last = -1;
                s.sinceLaid = pointEveryCm; // the first point on the new part is laid when the run moves there
            } else if (atEnd || (share <= 1e-4f && onLowSide)) { // (a level part with no lower neighbour: the run ends on its low side)
                lay(trail, s); // the low point of the body: the run ends here (the store lets the drops fall)
                s.live = false;
                s.done = true;
            } else if (s.sinceLaid >= pointEveryCm) {
                if (!lay(trail, s)) s.live = false;
            }
            if (moved <= 1e-5f) break;
        }
    }
}

// The trail for the picture, in the world of this moment: pieces of a run on one part. A piece is a straight line on
// the part's surface when the surface is rolled flat (so far along the bar, so far round it): a run that goes
// straight down a limb is one piece for that limb, and a run that goes round a level limb is some pieces. (A run of
// one point gives a piece whose two ends are that point.)
struct Piece {
    int part = -1;
    float barA[3]{}, outA[3]{}; // the older end: the point of the part's bar, and the unit direction from the bar to the run
    float barB[3]{}, outB[3]{}; // the newer end
    float bar[3]{};             // the unit direction of the part's bar
    float wet = 0.f;            // the share of the part's blood that is wet (1 fresh, 0 dry)
};
inline int show(const Trail& trail, const fp::bodyflow::Body& body, const Pose& pose, Piece* out, int most) noexcept {
    int count = 0;
    int endsAt = -1;          // the point that the last piece ends at
    float lastAlong = 0.f, lastRound = 0.f; // the last piece's own way: cm along the bar, cm round it
    auto place = [&](const Point& p, const float* axis, float* bar, float* dir) {
        for (int k = 0; k < 3; ++k) bar[k] = pose.centre[p.part][k] + axis[k] * p.along;
        detail::toWorld(pose.basis[p.part], p.out, dir);
        return detail::across(axis, dir);
    };
    for (int i = 0; i < trail.count && count < most; ++i) {
        const Point& b = trail.points[i];
        float axis[3];
        if (b.part < 0 || !axisOf(pose, b.part, axis)) continue;
        // A point with a point before it ends a piece. A point with none is shown alone if no later point starts from it.
        bool alone = b.before < 0;
        for (int j = i + 1; alone && j < trail.count; ++j) alone = trail.points[j].before != i;
        if (b.before < 0 && !alone) continue;
        const Point& a = alone ? b : trail.points[b.before];
        Piece fresh;
        fresh.part = b.part;
        for (int k = 0; k < 3; ++k) fresh.bar[k] = axis[k];
        if (!place(a, axis, fresh.barA, fresh.outA) || !place(b, axis, fresh.barB, fresh.outB)) continue;
        // This step's way on the flat surface: along the bar, and round it (at the part's assumed radius).
        const float cx[3] = {fresh.outA[1] * fresh.outB[2] - fresh.outA[2] * fresh.outB[1], fresh.outA[2] * fresh.outB[0] - fresh.outA[0] * fresh.outB[2],
                             fresh.outA[0] * fresh.outB[1] - fresh.outA[1] * fresh.outB[0]};
        const float stepAlong = b.along - a.along;
        const float stepRound = std::atan2(detail::dot(cx, axis), detail::dot(fresh.outA, fresh.outB)) * fp::blood::spatterSphereRadiusForPart(b.part);
        // It goes on from the last piece in the same direction: the last piece gets longer (to a third of a turn at most).
        if (!alone && count > 0 && endsAt == b.before && out[count - 1].part == b.part) {
            const float was = std::sqrt(lastAlong * lastAlong + lastRound * lastRound), now = std::sqrt(stepAlong * stepAlong + stepRound * stepRound);
            const float same = was > 1e-4f && now > 1e-4f ? (lastAlong * stepAlong + lastRound * stepRound) / (was * now) : 0.f;
            if (same > 0.985f && std::fabs(lastRound + stepRound) < 2.f * fp::blood::spatterSphereRadiusForPart(b.part)) {
                Piece& longer = out[count - 1];
                for (int k = 0; k < 3; ++k) { longer.barB[k] = fresh.barB[k]; longer.outB[k] = fresh.outB[k]; }
                lastAlong += stepAlong;
                lastRound += stepRound;
                endsAt = i;
                continue;
            }
        }
        Piece& piece = out[count];
        piece = fresh;
        endsAt = i;
        lastAlong = stepAlong;
        lastRound = stepRound;
        const float all = body.wet[b.part] + body.dry[b.part];
        piece.wet = all > 0.f ? body.wet[b.part] / all : 0.f;
        ++count;
    }
    return count;
}
} // namespace fp::bodytrail
