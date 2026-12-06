// Blood that runs down a body (docs/BLOOD-FLUID-SCOPE.md stage 3, slice 1): a store of millilitres. Engine-free.
//
// Before this, the blood of a wound fell from the wound's own place, through the body. Here a wound gives its
// millilitres to the body part that it is on. A part keeps a run of blood on its skin (its hold). Blood above the
// hold moves on to the next lower part that it is joined to, and at a part with no lower neighbour it leaves the
// body as drops. So a cut forearm drips from the hand, a cut chest runs down a leg to the foot, and a body that
// lies flat drips where the wound is.
//
// This slice has no picture of the run. It decides only where the blood is and where it leaves the body.
//
// Volume is the test: what the wounds gave = wet + dried + the drop that hangs + what left.
//
// Assumptions (each is a tuning key or a table here, and none is measured on the game's meshes):
// the length of the run over each part, the run's width and depth, and its speed.
#pragma once
#include "blood_fluid.h"
#include <cmath>
#include <cstdint>

namespace fp::bodyflow {

inline constexpr int partCount = 18;
// The game's part indices (blood_policy.h): 0 pelvis, 1 right thigh, 2 right shin, 3 right foot, 4 left thigh,
// 5 left shin, 6 left foot, 7 belly, 8 chest, 9 head, 10 right shoulder, 11 right upper arm, 12 right forearm,
// 13 left shoulder, 14 left upper arm, 15 left forearm, 16 right hand, 17 left hand.
// The part that each part is joined to on the side of the pelvis; -1 for the pelvis.
inline constexpr int8_t parentOf[partCount] = {-1, 0, 1, 2, 0, 4, 5, 0, 7, 8, 8, 10, 11, 8, 13, 14, 12, 15};
// The length of the way that blood runs over each part (cm), for a grown man. An assumption.
inline constexpr float runLengthCm[partCount] = {20.f, 42.f, 42.f, 22.f, 42.f, 42.f, 22.f, 18.f, 28.f, 24.f,
                                                 16.f, 30.f, 26.f, 16.f, 30.f, 26.f, 18.f, 18.f};
inline constexpr float lowerByCm = 2.f; // a neighbour is "lower" when its middle is this far under the part's middle

inline bool joined(int a, int b) noexcept { return parentOf[a] == b || parentOf[b] == a; }

// The blood on one body.
struct Body {
    float wet[partCount]{};     // wet blood on each part (mL): the run, and what is on its way down
    float dry[partCount]{};     // dried blood on each part (mL): it does not move
    float hanging[partCount]{}; // blood at a part's lowest point that is not yet a whole drop (mL)
    double inMl = 0.0, leftMl = 0.0;
    double onBodyMl() const noexcept {
        double sum = 0.0;
        for (int i = 0; i < partCount; ++i) sum += double(wet[i]) + double(dry[i]) + double(hanging[i]);
        return sum;
    }
    bool any() const noexcept {
        for (int i = 0; i < partCount; ++i)
            if (wet[i] > 0.f || dry[i] > 0.f || hanging[i] > 0.f) return true;
        return false;
    }
};

// The blood that a part's run keeps (mL).
inline float holdMl(int part) noexcept {
    return runLengthCm[part] * fp::blood::tune(fp::blood::Tune::bodyRunWidthCm) * fp::blood::tune(fp::blood::Tune::bodyFilmCm);
}

// A wound on `part` gives `ml`.
inline void add(Body& body, int part, float ml) noexcept {
    if (part < 0 || part >= partCount || !(ml > 0.f) || !std::isfinite(ml)) return;
    body.wet[part] += ml;
    body.inMl += double(ml);
}

// A drop that leaves the body at the lowest point of `part`.
struct Leave { int part = -1; float ml = 0.f; };

// `seconds` go by. `height[i]` is the height of the middle of part i (cm, up is more); a height that is not a
// number is a part that cannot be read (no blood moves to it or from it). `out` gets the drops that leave (room
// for `most`); a drop that has no room stays on the body and leaves in a later step. Returns the count.
inline unsigned step(Body& body, const float height[partCount], float seconds, Leave* out, unsigned most) noexcept {
    if (!(seconds > 0.f) || !std::isfinite(seconds)) return 0;
    const float speed = fp::blood::tune(fp::blood::Tune::bodyRunCmPerSec), drySec = fp::blood::tune(fp::blood::Tune::bodyFilmDrySec);
    const float dropMl = fp::blood::tune(fp::blood::Tune::dropMl);
    float change[partCount]{};
    for (int i = 0; i < partCount; ++i) {
        const float hold = holdMl(i), over = body.wet[i] - hold;
        if (!(over > 0.f) || !std::isfinite(height[i])) continue;
        // The share of the blood above the hold that gets off this part in this time: it crosses the part at `speed`.
        const float share = (std::min)(seconds * speed / runLengthCm[i], 1.f);
        const float moves = over * share;
        // Its lower neighbours take it, each by how far it is under this part.
        float drop[partCount]{}, sum = 0.f;
        for (int n = 0; n < partCount; ++n) {
            if (n == i || !joined(i, n)) continue;
            const float under = height[i] - height[n];
            if (under > lowerByCm) { drop[n] = under; sum += under; } // (false for a neighbour whose height is not a number)
        }
        change[i] -= moves;
        if (sum > 0.f) {
            for (int n = 0; n < partCount; ++n)
                if (drop[n] > 0.f) change[n] += moves * drop[n] / sum;
        } else {
            body.hanging[i] += moves; // no lower neighbour: this part is a low point of the body
        }
    }
    for (int i = 0; i < partCount; ++i) body.wet[i] += change[i];
    // The run dries: a hold of blood dries in drySec. Blood above the hold is on its way and stays wet.
    for (int i = 0; i < partCount; ++i) {
        const float film = (std::min)(body.wet[i], holdMl(i));
        const float e = (std::min)(film, holdMl(i) * seconds / drySec);
        if (e > 0.f) { body.wet[i] -= e; body.dry[i] += e; }
    }
    // Whole drops leave.
    unsigned count = 0;
    for (int i = 0; i < partCount; ++i)
        while (body.hanging[i] >= dropMl && count < most) {
            body.hanging[i] -= dropMl;
            body.leftMl += double(dropMl);
            out[count++] = {i, dropMl};
        }
    return count;
}

} // namespace fp::bodyflow
