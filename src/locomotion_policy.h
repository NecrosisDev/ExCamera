#pragma once
// Pure locomotion policy helpers for first-person exploration, standing turn-in-place, and physical sidestep footwork.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fp {

inline float wrapAnglePi(float a) noexcept {
    return std::remainder(a, 6.28318530718f);
}

// In First-Person Exploration, pure lateral movement (A or D with neither W nor S) uses Exanima's
// procedural sidestep/shuffle (combatStep 0xC13F0) instead of exploration's forward Walk/Run clip.
// W/WA/WD walks or runs forward (Shift+W+A/D sprints cleanly); S/SA/SD uses continuous backstep.
inline bool exploreSidestep(bool firstPerson, bool digital, unsigned keyMask) noexcept {
    if (!firstPerson || !digital) return false;
    const int forward = int(bool(keyMask & 1u)) - int(bool(keyMask & 4u));
    const int left = int(bool(keyMask & 2u)) - int(bool(keyMask & 8u));
    return forward == 0 && left != 0;
}

// Exploration crouch-walking (both FP and TP) and FP pure-lateral strafing use Exanima's procedural
// stepper (combatStep 0xC13F0) instead of originalExplore's upright Walk clip (which causes marionette feet
// when duckAmount bends the knees).
inline bool exploreProceduralStep(bool firstPerson, bool crouched, bool digital, bool stick, unsigned keyMask) noexcept {
    if (crouched && (digital || stick)) return true;
    return exploreSidestep(firstPerson, digital, keyMask);
}

// In Third-Person Exploration crouch-walking, smoothly rotate movementFacing (+0xA48) toward the world
// travel vector so the crouched character turns into their movement direction as they step.
inline bool exploreCrouchTurn(bool crouched, bool firstPerson, bool moving, const float* travel,
                              float* movementFacing) noexcept {
    if (!crouched || firstPerson || !moving || !travel || !movementFacing) return false;
    const float tx = travel[0], tz = travel[2];
    const float tSq = tx * tx + tz * tz;
    if (!std::isfinite(tSq) || !(tSq > 1e-4f)) return false;
    const float targetYaw = std::atan2(tx, tz);
    const float fx = movementFacing[0], fz = movementFacing[2];
    const float fSq = fx * fx + fz * fz;
    const float curYaw = (std::isfinite(fSq) && fSq > 1e-4f) ? std::atan2(fx, fz) : targetYaw;
    const float diff = wrapAnglePi(targetYaw - curYaw);
    if (std::fabs(diff) <= 1e-4f) return false;
    constexpr float stepRad = 0.095f;
    const float nextYaw = curYaw + std::clamp(diff, -stepRad, stepRad);
    movementFacing[0] = std::sin(nextYaw);
    movementFacing[1] = 0.f;
    movementFacing[2] = std::cos(nextYaw);
    return true;
}

struct StandingTurnState {
    uintptr_t root = 0;
    bool turning = false;
};

// When standing still in Exploration, allow natural head/spine free-look inside a comfortable deadband
// (38 deg in FP, 50 deg in TP), then smoothly rotate movementFacing (+0xA48) to follow the camera with a
// hard lag cap (42 deg in FP, 55 deg in TP) so 90/180 deg turns pivot the character's facing direction
// in place instead of hitting the physical neck limit.
inline bool standingExploreTurn(StandingTurnState& state, uintptr_t root, bool standing, bool firstPerson,
                                float aimYaw, float* movementFacing) noexcept {
    if (!standing || !movementFacing || !std::isfinite(aimYaw)) {
        state.root = root;
        state.turning = false;
        return false;
    }
    if (state.root != root) state = {root, false};
    const float fx = movementFacing[0], fz = movementFacing[2];
    const float lenSq = fx * fx + fz * fz;
    const float mfYaw = (std::isfinite(lenSq) && lenSq > 1e-4f) ? std::atan2(fx, fz) : aimYaw;
    const float startRad = firstPerson ? 0.6632251f : 0.8726646f;
    const float maxLagRad = firstPerson ? 0.7330383f : 0.9599311f;
    constexpr float stopRad = 0.0872665f;
    constexpr float stepRad = 0.085f;
    const float diff = wrapAnglePi(aimYaw - mfYaw);
    const float absDiff = std::fabs(diff);
    if (absDiff > startRad) state.turning = true;
    else if (absDiff <= stopRad) {
        state.turning = false;
        return false;
    }
    if (!state.turning) return false;
    float nextYaw = mfYaw + std::clamp(diff, -stepRad, stepRad);
    const float rem = wrapAnglePi(aimYaw - nextYaw);
    if (std::fabs(rem) > maxLagRad) nextYaw = aimYaw - std::copysign(maxLagRad, rem);
    movementFacing[0] = std::sin(nextYaw);
    movementFacing[1] = 0.f;
    movementFacing[2] = std::cos(nextYaw);
    if (std::fabs(wrapAnglePi(aimYaw - nextYaw)) <= stopRad) state.turning = false;
    return true;
}

// Clamps horizontal neck gaze relative to the physical body forward vector (+0xA08) so fast 90-180 deg
// flicks never wrench the Verlet head tetrahedron against its constraint wall while the torso catches up.
inline bool clampGazeHorizontal(float* gaze, const float* bodyForward, float maxAngleRad = 1.134464f) noexcept {
    if (!gaze || !bodyForward) return false;
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(gaze[i]) || !std::isfinite(bodyForward[i])) return false;
    const float bLen = std::hypot(bodyForward[0], bodyForward[2]);
    const float gHoriz = std::hypot(gaze[0], gaze[2]);
    if (!(bLen > 0.2f) || !(gHoriz > 1e-4f)) return false;
    const float bYaw = std::atan2(bodyForward[0], bodyForward[2]);
    const float gYaw = std::atan2(gaze[0], gaze[2]);
    const float diff = wrapAnglePi(gYaw - bYaw);
    if (std::fabs(diff) <= maxAngleRad) return false;
    const float clampedYaw = bYaw + std::copysign(maxAngleRad, diff);
    gaze[0] = std::sin(clampedYaw) * gHoriz;
    gaze[2] = std::cos(clampedYaw) * gHoriz;
    const float norm = std::sqrt(gaze[0] * gaze[0] + gaze[1] * gaze[1] + gaze[2] * gaze[2]);
    if (norm > 1e-6f)
        for (int i = 0; i < 3; ++i) gaze[i] /= norm;
    return true;
}

// Memoryless C1 exponential soft-knee clamp around 0: 1:1 inside [-knee, +knee], smoothly approaching +-maxAbs
// for outward motion, and 1:1 immediately when reversing back toward 0 (zero deadband or stored wind-up debt).
inline float softStepSignedLead(float lead, float delta, float knee, float maxAbs) noexcept {
    if (!std::isfinite(lead)) lead = 0.f;
    if (!std::isfinite(delta) || delta == 0.f) return lead;
    const float effMax = (std::max)(maxAbs, std::fabs(lead));
    if (!(effMax > knee) || !(knee > 0.f)) return std::clamp(lead + delta, -effMax, effMax);
    float cur = lead;
    float remDelta = delta;
    // 1) Inward motion toward 0 is 1:1 all the way back to 0.
    if (cur * remDelta < 0.f) {
        if (std::fabs(remDelta) <= std::fabs(cur)) return cur + remDelta;
        remDelta += cur;
        cur = 0.f;
    }
    const float sign = remDelta >= 0.f ? 1.f : -1.f;
    float absCur = std::fabs(cur);
    float out = std::fabs(remDelta);
    // 2) Linear 1:1 inside [0, knee].
    if (absCur < knee) {
        const float linearRoom = knee - absCur;
        if (out <= linearRoom) return sign * (absCur + out);
        out -= linearRoom;
        absCur = knee;
    }
    // 3) Smooth exponential shoulder in [knee, effMax): frame-rate independent and C1-continuous at knee.
    const float band = effMax - knee;
    if (band <= 1e-5f || absCur >= effMax) return sign * absCur;
    const float room = effMax - absCur;
    const float gain = room * (-std::expm1(-out / band));
    return sign * (std::min)(effMax - 1e-4f, absCur + gain);
}

// Tracks unwrapped bodyYaw from character::bodyHeading (+0xAD4) and advances targetYaw / yaw without modulo-2pi
// wrap reversals (so a hard right flick never wraps >180 deg into a left turn or 360 deg into a no-op, and FP look
// cushions smoothly before the +-90 deg physical neck/body clamp).
inline void stepCoupledYaw(float& bodyYaw, bool& bodyValid, int& lastMode, int mode, float rawBodyHeading,
                           float& targetYaw, float& yaw, float yawDelta, bool combat, bool tpMovingExplore,
                           float dt) noexcept {
    if (!std::isfinite(targetYaw)) targetYaw = 0.f;
    if (!std::isfinite(yaw)) yaw = targetYaw;
    if (!std::isfinite(yawDelta)) yawDelta = 0.f;
    if (std::isfinite(rawBodyHeading)) {
        if (!bodyValid) {
            bodyYaw = yaw + wrapAnglePi(rawBodyHeading - yaw);
            bodyValid = true;
        } else {
            bodyYaw += wrapAnglePi(rawBodyHeading - bodyYaw);
        }
    } else if (!bodyValid) {
        bodyYaw = yaw;
        bodyValid = true;
    }
    if (lastMode != mode) {
        // Re-sheet targetYaw onto the nearest 2pi branch around bodyYaw on FP/TP mode transitions (zero visual jump).
        const float wrappedLead = wrapAnglePi(targetYaw - bodyYaw);
        const float viewLag = targetYaw - yaw;
        targetYaw = bodyYaw + wrappedLead;
        yaw = targetYaw - std::clamp(viewLag, -0.5f, 0.5f);
        lastMode = mode;
    }
    const bool firstPerson = (mode == 0);
    if (firstPerson) {
        // FP anatomical comfort zone: 1:1 up to 46 deg, cushioned smoothly to 78 deg (< 90 deg engine clamp).
        constexpr float fpKnee = 0.8028515f; // 46 deg
        constexpr float fpMax = 1.3613568f;  // 78 deg
        const float nextLead = softStepSignedLead(targetYaw - bodyYaw, yawDelta, fpKnee, fpMax);
        targetYaw = bodyYaw + nextLead;
    } else if (tpMovingExplore && !combat) {
        // TP moving orbit: free 360 orbit, with per-tick spike anti-aliasing (< 150 deg/tick) so single-frame
        // ultra-fast flicks cannot alias across 180/360 deg.
        const float step = softStepSignedLead(0.f, yawDelta, 1.6580628f, 2.6179939f);
        targetYaw += step;
    } else {
        // TP combat or standing turn: 1:1 up to 85 deg, cushioned to 140 deg (< 180 deg) so hard flicks always
        // turn in the swiped direction without reversing or wrapping 360 deg to zero.
        constexpr float tpKnee = 1.4835299f; // 85 deg
        constexpr float tpMax = 2.4434610f;  // 140 deg
        const float nextLead = softStepSignedLead(targetYaw - bodyYaw, yawDelta, tpKnee, tpMax);
        targetYaw = bodyYaw + nextLead;
    }
    if (combat || !firstPerson) {
        yaw = targetYaw;
    } else {
        const float k = (std::isfinite(dt) && dt > 0.f) ? (1.f - std::exp(-(std::min)(dt, 0.1f) / 0.045f)) : 1.f;
        yaw += (targetYaw - yaw) * k; // unwrapped: never reverses on fast swipes
    }
    // Periodic sheet renormalization keeps float32 precision crisp across hours of spinning.
    if (std::fabs(bodyYaw) > 62.831853f) {
        const float shift = std::nearbyint(bodyYaw / 6.28318530718f) * 6.28318530718f;
        bodyYaw -= shift;
        targetYaw -= shift;
        yaw -= shift;
    }
}

// Standing turn-in-place driven by unwrapped signed lead relative to bodyHeading (+0xAD4). Caps presented
// movementFacing (+0xA48) and facing (+0xCFC) within 75 deg (< Exanima's 90 deg clamp at 0x16C39B) so the body
// pivots at full natural speed with zero +-90 deg jitter and zero +-180 deg direction flips.
inline bool standingBodyTurn(StandingTurnState& state, uintptr_t root, bool standing, bool firstPerson,
                             bool cameraTurned, float aimYaw, float bodyYaw, float rawBodyHeading,
                             float* movementFacing, float* characterFacing) noexcept {
    if (!standing || !movementFacing || !std::isfinite(aimYaw)) {
        state.root = root;
        state.turning = false;
        return false;
    }
    if (state.root != root) state = {root, false};
    const float refBody = std::isfinite(bodyYaw) ? bodyYaw : aimYaw;
    const float lead = aimYaw - refBody;
    const float absLead = std::fabs(lead);
    const float startRad = firstPerson ? 0.6108652f : 0.8377580f; // 35 deg FP, 48 deg TP
    constexpr float stopRad = 0.0698132f;                         // 4 deg
    if (absLead > startRad && (firstPerson || cameraTurned)) state.turning = true;
    else if (absLead <= stopRad) {
        state.turning = false;
        return false;
    }
    if (!state.turning) return false;
    const float baseHeading = std::isfinite(rawBodyHeading) ? rawBodyHeading : wrapAnglePi(refBody);
    constexpr float maxTurnLead = 1.3089969f; // 75 deg (< 90 deg 0x16C39B clamp)
    const float targetYaw = baseHeading + std::clamp(lead, -maxTurnLead, maxTurnLead);
    const float sx = std::sin(targetYaw), cz = std::cos(targetYaw);
    movementFacing[0] = sx;
    movementFacing[1] = 0.f;
    movementFacing[2] = cz;
    if (characterFacing) {
        characterFacing[0] = sx;
        characterFacing[1] = 0.f;
        characterFacing[2] = cz;
    }
    if (absLead <= stopRad) state.turning = false;
    return true;
}

// Presents combat / cursor horizontal aim direction within +-78 deg of bodyHeading when unwrapped lead is known,
// so Exanima's combat turn (which copies +0xCB0/+0xCC0 into +0xA48/+0xCFC) never flips sign across +-180 deg or
// slams the +-90 deg clamp at 0x16C39B.
inline float steeredAimYaw(float fallbackYaw, float aimYaw, float bodyYaw, float rawBodyHeading, bool bodyValid,
                           bool clampToBody) noexcept {
    if (!clampToBody || !bodyValid || !std::isfinite(aimYaw) || !std::isfinite(bodyYaw) ||
        !std::isfinite(rawBodyHeading))
        return fallbackYaw;
    const float extraRay = wrapAnglePi(fallbackYaw - aimYaw);
    const float lead = (aimYaw - bodyYaw) + extraRay;
    constexpr float maxAimLead = 1.3613568f; // 78 deg
    return rawBodyHeading + std::clamp(lead, -maxAimLead, maxAimLead);
}

// Smooth 360-continuous horizontal gaze stabilizer:
// - In FP (or signed-lead turns), clamps neck twist to +-56 deg using the unwrapped lead sign (never vibrates at
//   the Verlet neck wall and never flips left/right across +-180 deg).
// - In TP when the character faces/sprints toward the camera (|diff| > 95..180 deg), smoothly returns head/spine
//   gaze back to bodyForward (0 deg at +-180 deg) so running toward the camera never wrenches the neck or spine.
inline bool stabilizeCharacterGaze(float* gaze, const float* bodyForward, bool firstPerson, bool tpMovingExplore,
                                   float signedLead, bool leadValid) noexcept {
    if (!gaze || !bodyForward) return false;
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(gaze[i]) || !std::isfinite(bodyForward[i])) return false;
    const float bLen = std::hypot(bodyForward[0], bodyForward[2]);
    const float gHoriz = std::hypot(gaze[0], gaze[2]);
    if (!(bLen > 0.2f) || !(gHoriz > 1e-4f)) return false;
    const float bYaw = std::atan2(bodyForward[0], bodyForward[2]);
    const float gYaw = std::atan2(gaze[0], gaze[2]);
    const float wrappedDiff = wrapAnglePi(gYaw - bYaw);
    constexpr float maxNeckRad = 0.9773844f; // 56 deg: safely inside Verlet neck constraint
    float desiredOffset = wrappedDiff;
    float pitchKeep = 1.f;
    if (firstPerson || (!tpMovingExplore && leadValid && std::fabs(signedLead) <= 2.45f)) {
        const float ref = leadValid ? signedLead : wrappedDiff;
        if (std::fabs(ref) <= maxNeckRad && std::fabs(wrappedDiff) <= maxNeckRad) return false;
        desiredOffset = std::clamp(ref, -maxNeckRad, maxNeckRad);
    } else {
        const float a = std::fabs(wrappedDiff);
        if (a <= 0.8377580f) return false; // <= 48 deg: natural 1:1 look
        const float sign = wrappedDiff >= 0.f ? 1.f : -1.f;
        if (a <= 1.6580628f) { // 48..95 deg: smooth shoulder to 56 deg
            const float u = (a - 0.8377580f) / (1.6580628f - 0.8377580f);
            const float s = u * u * (3.f - 2.f * u);
            desiredOffset = sign * (0.8377580f + (maxNeckRad - 0.8377580f) * s);
        } else if (a < 2.9321531f) { // 95..168 deg: smooth return to 0 deg (facing ahead while running toward camera)
            const float u = (a - 1.6580628f) / (2.9321531f - 1.6580628f);
            const float s = u * u * (3.f - 2.f * u);
            desiredOffset = sign * maxNeckRad * (1.f - s);
            pitchKeep = 1.f - 0.65f * s;
        } else {
            desiredOffset = 0.f;
            pitchKeep = 0.35f;
        }
    }
    const float outYaw = bYaw + desiredOffset;
    gaze[0] = std::sin(outYaw) * gHoriz;
    gaze[1] *= pitchKeep;
    gaze[2] = std::cos(outYaw) * gHoriz;
    const float norm = std::sqrt(gaze[0] * gaze[0] + gaze[1] * gaze[1] + gaze[2] * gaze[2]);
    if (norm > 1e-6f)
        for (int i = 0; i < 3; ++i) gaze[i] /= norm;
    return true;
}

struct WasdTravelState {
    uintptr_t root = 0;
    float yaw = 0.f;
    float wasdTurnSign = 0.f;
    float bodyTurnSign = 0.f;
    bool active = false;
};

// Subtle unit-circle interpolation for digital WASD direction changes (~38 ms time constant, zero lag from rest,
// zero glide on release) so 45/90/180 deg key transitions aren't jarring while letting Exanima's gait blend finish.
inline bool smoothWasdTravel(WasdTravelState& state, uintptr_t root, bool digital, const float* rawTravel,
                             bool firstPerson, float rawBodyHeading, float dt, float* outTravel) noexcept {
    if (state.root != root) state = {root, 0.f, 0.f, 0.f, false};
    if (!digital || !rawTravel || !outTravel) {
        state.active = false;
        state.wasdTurnSign = 0.f;
        state.bodyTurnSign = 0.f;
        if (outTravel) outTravel[0] = outTravel[1] = outTravel[2] = 0.f;
        return false;
    }
    const float targetYaw = std::atan2(rawTravel[0], rawTravel[2]);
    if (!state.active || !std::isfinite(state.yaw)) {
        state.yaw = targetYaw;
        state.wasdTurnSign = 0.f;
        state.active = true;
        for (int i = 0; i < 3; ++i) outTravel[i] = rawTravel[i];
        return true;
    }
    float diff = wrapAnglePi(targetYaw - state.yaw);
    const float absDiff = std::fabs(diff);
    // In First Person, a pure W <-> S reversal (>152 deg) switches directly between forward walk and backstep
    // along the body axis instead of arcing sideways through 90 deg.
    if (firstPerson && absDiff > 2.6529005f) {
        state.yaw = targetYaw;
        state.wasdTurnSign = 0.f;
    } else if (absDiff > 1e-4f) {
        if (!firstPerson && absDiff > 2.75f) {
            if (state.wasdTurnSign == 0.f) {
                const float fromBody = std::isfinite(rawBodyHeading) ? wrapAnglePi(targetYaw - rawBodyHeading) : 0.f;
                state.wasdTurnSign = (std::fabs(fromBody) < 2.95f && std::fabs(fromBody) > 0.05f)
                                         ? (fromBody >= 0.f ? 1.f : -1.f)
                                         : -1.f;
            }
            diff = std::copysign(absDiff, state.wasdTurnSign);
        } else if (absDiff < 0.45f) {
            state.wasdTurnSign = 0.f;
        }
        const float stepDt = (std::isfinite(dt) && dt > 0.f) ? (std::min)(dt, 0.05f) : 0.012f;
        const float alpha = 1.f - std::exp(-stepDt / 0.038f);
        const float maxStep = 28.f * stepDt; // ~19 deg per 12 ms tick
        const float step = std::clamp(diff * alpha, -maxStep, maxStep);
        const float minStep = (std::min)(absDiff, 8.5f * stepDt);
        const float move = std::fabs(step) < minStep ? std::copysign(minStep, diff) : step;
        state.yaw = wrapAnglePi(state.yaw + move);
    }
    outTravel[0] = std::sin(state.yaw);
    outTravel[1] = 0.f;
    outTravel[2] = std::cos(state.yaw);
    return true;
}

// Steers Exploration's nativeAnalog walkInput:
// - First Person: forward body heading along yaw; returns true when backstepping.
// - Third Person: steers movementFacing (+0xA48) along travel with a consistent latched turn side and <= 72 deg
//   lead over bodyHeading (+0xAD4), breaking the 180 deg antipodal singularity when turning to sprint toward camera.
inline bool steerExploreWalkInput(WasdTravelState& state, bool steer, bool firstPerson, float yaw,
                                  float rawBodyHeading, const float* travel, float* walkInput) noexcept {
    walkInput[0] = walkInput[1] = walkInput[2] = 0.f;
    if (!steer || !travel) {
        state.bodyTurnSign = 0.f;
        return false;
    }
    const float mag = std::hypot(travel[0], travel[2]);
    if (!(mag > 1e-4f)) {
        state.bodyTurnSign = 0.f;
        return false;
    }
    if (firstPerson) {
        state.bodyTurnSign = 0.f;
        const float x = std::sin(yaw), z = std::cos(yaw);
        walkInput[0] = x * mag;
        walkInput[2] = z * mag;
        return travel[0] * x + travel[2] * z < -0.001f;
    }
    const float targetYaw = std::atan2(travel[0], travel[2]);
    if (!std::isfinite(rawBodyHeading)) {
        walkInput[0] = travel[0];
        walkInput[2] = travel[2];
        return false;
    }
    float diff = wrapAnglePi(targetYaw - rawBodyHeading);
    const float absDiff = std::fabs(diff);
    constexpr float maxSteerLead = 1.2566371f; // 72 deg (< Exanima's 90 deg 0x16C39B clamp)
    if (absDiff > 2.65f) {
        if (state.bodyTurnSign == 0.f)
            state.bodyTurnSign = state.wasdTurnSign != 0.f ? state.wasdTurnSign : -1.f;
        diff = std::copysign(absDiff, state.bodyTurnSign);
    } else if (absDiff > 0.50f) {
        state.bodyTurnSign = diff >= 0.f ? 1.f : -1.f;
    } else {
        state.bodyTurnSign = 0.f;
    }
    const float presentedYaw = absDiff > maxSteerLead ? (rawBodyHeading + std::copysign(maxSteerLead, diff)) : targetYaw;
    walkInput[0] = std::sin(presentedYaw) * mag;
    walkInput[2] = std::cos(presentedYaw) * mag;
    return false;
}

// Exanima's analog exploration branch (0xBFEA0 at 0x0C036B) grants full sprint (gaitFlags 4 | 8) only when
// keyWord bit 0x40 is set; keyboard Shift (0x20) alone gets downgraded to jog (4, ~8) at 0x0C03C3 whenever
// nativeAnalog sets gaitFlags |= 0x40 or W is not held.
inline bool exploreAnalogSprintBit(bool steer, bool backstep, bool crouched, unsigned savedKeyWord,
                                   unsigned runKeyMask) noexcept {
    return steer && !backstep && !crouched && (savedKeyWord & runKeyMask) != 0u;
}

// Native originalInput (0x11FB85 / 0x11FB99) sets 2 (backing) at low speed and 0x210 (0x200 brake + 0x10 walk-only)
// once travelSpeed > 1.5 whenever keyboard 'S' is held. Third-person forward-turn gait clears all three bits so
// S + Shift sprints toward the camera instead of getting locked into gaitMode 0 (walk) and -70 cm backing targets.
inline constexpr unsigned nativeBackingGaitMask = 0x212u;

// In First-Person and Third-Person Exploration, prevents Exanima's ~70 cm ("2-3 feet") overhead cursor obstacle
// probe (0x0C049B/0x0C04CF) from halting the player or stripping run/sprint before physical contact.
inline void keepContinuousObstacleWalk(bool activeWalk, bool forwardGait, bool sprintWanted, const float* position,
                                       const float* bodyForward, const float* travel, float* travelTarget,
                                       unsigned char* travelClearFlag, unsigned* gaitFlags) noexcept {
    if (!activeWalk || !position || !travelTarget || !travelClearFlag || !gaitFlags) return;
    const float* dir = (forwardGait && bodyForward) ? bodyForward : travel;
    if (!dir) return;
    const float dLen = std::hypot(dir[0], dir[2]);
    if (!std::isfinite(dLen) || !(dLen > 1e-4f)) return;
    const float inv = 120.f / dLen;
    travelTarget[0] = position[0] + dir[0] * inv;
    travelTarget[1] = position[1];
    travelTarget[2] = position[2] + dir[2] * inv;
    *travelClearFlag = 1u;
    *gaitFlags &= ~0x10u;
    if (sprintWanted) *gaitFlags |= (4u | 8u);
}

} // namespace fp
