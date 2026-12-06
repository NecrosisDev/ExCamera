#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <type_traits>
#include <cstring>

namespace fp {
// The game's field of view is vertical (EXP_build_projection 0x9F2E0 scales the width by the aspect).
inline constexpr int fovMin = 30, fovMax = 130;
// The FOV a new settings file starts with, and the one F11 goes back to.
inline constexpr int fovDefault = 75;
// Third-person camera placement, cm: behind the eye, to the right (negative: left), above the eye.
inline constexpr int tpDistanceMin = 50, tpDistanceMax = 1200, tpShoulderMax = 160, tpHeightMin = -100,
                     tpHeightMax = 300;
inline int clampRange(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
inline int clampFov(int degrees) {
    return degrees < fovMin ? fovMin : (degrees > fovMax ? fovMax : degrees);
}
// Capture once per FP/TP camera epoch; zero TP override inherits the selected FOV.
// Blend/hold paths retain their own explicit FOV rather than resolving settings again.
inline float resolveCameraFov(int mode, float selected, float thirdPerson) {
    return mode == 1 && thirdPerson > 0.f && std::isfinite(thirdPerson) ? thirdPerson : selected;
}
// Sprinting widens first person's view by up to `degrees` (Settings > Camera > Sprint widening: 0..sprintFovMax,
// sprintFovDefault as before, 0 off), eased at sprintFovRate a second whatever the frame time. The camera eases the
// offset and publishes it; the aim reads the same one (viewFov). A row lowered mid-sprint eases down the same way.
inline constexpr int sprintFovMax = 8, sprintFovDefault = 4;
inline constexpr float sprintFovRate = 6.f;
// "Sprinting" is the game's own run under the Run/Sprint key (docs/GAME-FIELDS-AUDIT.md section 7): the key word
// has the key's bit (binding slot 5, 0x20), the character travels (+12EA), and its gait flags (+10F4) give the run
// gait. The game picks the gait from these flags (combatUpdate 0x16BC32-0x16BCED): 2 backing on & 2, walk on & 0x10,
// run on & 4, else walk. A sprint keeps 4 with 8; 8 alone (Run held while stepping in combat) is a walk. Whatever
// key the player bound, and only while the game runs.
inline constexpr unsigned runGaitFlag = 4u, notRunGaitFlags = 2u | 0x10u;
inline bool sprintingNow(bool runKey, bool travelling, unsigned gaitFlags) {
    return runKey && travelling && (gaitFlags & runGaitFlag) != 0 && (gaitFlags & notRunGaitFlags) == 0;
}
inline float sprintFovStep(float offset, bool sprinting, float seconds, float degrees) {
    if (!std::isfinite(offset)) offset = 0.f;
    const float most = std::isfinite(degrees) ? std::clamp(degrees, 0.f, float(sprintFovMax)) : 0.f;
    const float target = sprinting ? most : 0.f;
    const float share = std::isfinite(seconds) && seconds > 0.f ? 1.f - std::exp(-sprintFovRate * seconds) : 0.f;
    return std::clamp(offset + (target - offset) * share, 0.f, float(sprintFovMax));
}
// The field of view a view is drawn with, and the one its aim maths must use: resolveCameraFov, plus first
// person's sprint offset, never past fovMax (a base already beyond it is left alone).
inline float viewFov(int mode, float selected, float thirdPerson, float sprintOffset) {
    const float base = resolveCameraFov(mode, selected, thirdPerson);
    if (mode != 0 || !(sprintOffset > 0.f) || !std::isfinite(sprintOffset)) return base;
    return (std::min)(base + sprintOffset, (std::max)(base, float(fovMax)));
}
// F9, F10 and F11 change the field of view of the view on screen: third person's own when it has one
// (thirdPerson > 0), stepped within fovMin..fovMax and reset to 0 ("same as first person"); otherwise the
// selected one, reset to fovDefault.
struct FovKeyResult {
    int selected, thirdPerson;
};
inline FovKeyResult fovKeyStep(int mode, int selected, int thirdPerson, int delta, bool reset) {
    if (mode == 1 && thirdPerson > 0) return {selected, reset ? 0 : clampFov(thirdPerson + delta)};
    return {reset ? fovDefault : clampFov(selected + delta), thirdPerson};
}
// A hit's view jolt crosses threads: the hit's thread adds to a pending value, the camera's thread takes it
// into a value only it owns and fades that. Neither loses the other's work.
// The hit side: adds to what is pending, held within +-limit.
inline void impactAdd(std::atomic<float>& pending, float add, float limit) {
    float current = pending.load(std::memory_order_relaxed);
    while (!pending.compare_exchange_weak(current, std::clamp(current + add, -limit, limit), std::memory_order_relaxed)) {}
}
// The camera side, once per frame: takes what is pending into the shown value (within +-limit), then fades it
// by decay (0..1); under a ten-thousandth it is nothing.
inline float impactTake(std::atomic<float>& pending, float& shown, float limit, float decay) {
    shown = std::clamp(shown + pending.exchange(0.f, std::memory_order_relaxed), -limit, limit) * decay;
    if (!(std::abs(shown) >= 1e-4f)) shown = 0.f;
    return shown;
}
// The damage flash (0..1) fades at a steady rate: what 0.045 per call was at 60 calls a second. A gap longer
// than a quarter second (the first call, a pause) counts as a quarter second.
inline constexpr float damageFlashPerSecond = 2.7f, damageFlashGapSeconds = 0.25f;
inline float damageFlashDecay(float flash, float seconds) {
    const float gone = seconds > 0.f ? (std::min)(seconds, damageFlashGapSeconds) : 0.f; // a NaN counts as none
    return (std::max)(0.f, flash - damageFlashPerSecond * gone);
}
// Off balance (the finish shader's condition.y, "winded"): nothing while balance is at least windedStart of its
// maximum (0.8, where the game's own balance tests begin), rising smoothly to 1 at windedFull (0.4). Balance is
// character+10B8 over +10BC (game_structs.h); a value that cannot be read as a share counts as steady.
inline constexpr float windedStart = 0.8f, windedFull = 0.4f;
inline float windedTarget(float balance, float balanceMax) {
    if (!std::isfinite(balance) || !std::isfinite(balanceMax) || !(balanceMax > 0.f)) return 0.f;
    const float t = std::clamp((windedStart - balance / balanceMax) / (windedStart - windedFull), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
// The shown level follows the target by the clock so it never flickers: quickly up (windedRiseSeconds), slowly
// back (windedFallSeconds). A gap longer than a quarter second counts as a quarter second, as the damage flash's
// does; no time, or a time that is not a number, changes nothing.
inline constexpr float windedRiseSeconds = 0.15f, windedFallSeconds = 0.6f, windedGapSeconds = 0.25f;
inline float windedEase(float shown, float target, float seconds) {
    if (!std::isfinite(shown)) shown = 0.f;
    if (!std::isfinite(target)) target = 0.f;
    target = std::clamp(target, 0.f, 1.f);
    const float gone = seconds > 0.f ? (std::min)(seconds, windedGapSeconds) : 0.f; // a NaN counts as none
    const float share = 1.f - std::exp(-gone / (target > shown ? windedRiseSeconds : windedFallSeconds));
    const float next = std::clamp(shown + (target - shown) * share, 0.f, 1.f);
    return next < 1e-3f && target == 0.f ? 0.f : next;
}
// What the edges darken by: the level, breathing slowly between all of it and (1 - windedPulseDepth) of it, once
// every windedPulseSeconds. clockSeconds is any steady clock.
inline constexpr float windedPulseSeconds = 2.4f, windedPulseDepth = 0.35f;
inline float windedPulse(float level, double clockSeconds) {
    if (!(level > 0.f) || !std::isfinite(level)) return 0.f;
    const double phase = std::isfinite(clockSeconds) ? std::fmod(clockSeconds, double(windedPulseSeconds)) : 0.0;
    const float dip = 0.5f - 0.5f * std::cos(float(phase / windedPulseSeconds * 6.28318530718));
    return (std::min)(level, 1.f) * (1.f - windedPulseDepth * dip);
}
inline float projectionScale(float height, float degrees) {
    return height * 0.5f / std::tan(degrees * 3.14159265359f / 360.f);
}
inline bool projectCursor(const float* delta, const float* pose, float width, float height, float fov,
                          float& px, float& py) {
    float x = 0, y = 0, z = 0;
    for (int i = 0; i < 3; i++) {
        x += delta[i] * pose[i];
        y += delta[i] * pose[3 + i];
        z += delta[i] * pose[6 + i];
    }
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || z >= -.01f || width <= 0 ||
        height <= 0)
        return false;
    const float scale = projectionScale(height, fov);
    px = width * .5f + x / (-z) * scale;
    py = height * .5f - y / (-z) * scale;
    return std::isfinite(px) && std::isfinite(py);
}
inline bool travel(unsigned mask, float yaw, float* out) {
    const float forward = float(bool(mask & 1)) - float(bool(mask & 4));
    const float left = float(bool(mask & 2)) - float(bool(mask & 8));
    const float length = std::sqrt(forward * forward + left * left);
    out[0] = out[1] = out[2] = 0;
    if (length == 0) return false;
    out[0] = (std::sin(yaw) * forward + std::cos(yaw) * left) / length;
    out[2] = (std::cos(yaw) * forward - std::sin(yaw) * left) / length;
    return true;
}
// Exploration consumes an analog heading separately from its world-space travel target.
inline bool exploreFacing(bool firstPerson, float yaw, const float* travel, float* heading) {
    if (!firstPerson) {
        for (int i = 0; i < 3; ++i) heading[i] = travel[i];
        return false;
    }
    const float x = std::sin(yaw), z = std::cos(yaw);
    const float magnitude = std::hypot(travel[0], travel[2]);
    heading[0] = x * magnitude;
    heading[1] = 0.f;
    heading[2] = z * magnitude;
    return travel[0] * x + travel[2] * z < -0.001f;
}
// World-up basis: physical head roll and gait never rotate the rendered horizon.
inline void basis(float yaw, float pitch, float* pose) {
    const float s = std::sin(yaw), c = std::cos(yaw), sp = std::sin(pitch), cp = std::cos(pitch);
    pose[0] = -c;
    pose[1] = 0;
    pose[2] = s;
    pose[3] = -s * sp;
    pose[4] = cp;
    pose[5] = -c * sp;
    pose[6] = -s * cp;
    pose[7] = -sp;
    pose[8] = -c * cp;
}
inline float approachAngle(float value, float target, float seconds) {
    const float delta = std::remainder(target - value, 6.28318530718f);
    return value + delta * (1.f - std::exp(-seconds / 0.055f));
}
inline void unit(float* v) {
    const float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (n > 1.e-6f)
        for (int i = 0; i < 3; i++) v[i] /= n;
}
inline void cross(const float* a, const float* b, float* out) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}
// The eye's place in the head part's frame: cm along its second and third axes (pose rows 3-5 and 6-8).
inline constexpr float eyeAlongAxis2 = 9.60687065f, eyeAlongAxis3 = 16.5f;
// The eye in the frame a 3x4 pose (three axes, then the origin) is given in.
// [Camera] EyeSetback: cm the viewpoint (and the aim's origin with it) sits behind the eyes, along the head's
// forward axis, toward the head's middle where its collision keeps arms, weapons and walls furthest away. Your
// head is handled separately by camera-only render filtering; the camera stays at the centered head mount (and
// a hidden mesh still casts its shadow: the shadow maps choose casters by their own flag, not the pass mask).
// At most eyeAlongAxis3: never behind the head part's origin.
inline constexpr int eyeSetbackMax = 16;
inline int clampEyeSetback(int cm) {
    return cm < 0 ? 0 : (cm > eyeSetbackMax ? eyeSetbackMax : cm);
}
inline void eyePoint(const float* pose, float* eye, float setback = 0.f) {
    const float along =
        eyeAlongAxis3 - (setback < 0.f ? 0.f : (setback > eyeAlongAxis3 ? eyeAlongAxis3 : setback));
    for (int i = 0; i < 3; ++i) eye[i] = pose[9 + i] + pose[3 + i] * eyeAlongAxis2 + pose[6 + i] * along;
}
// The first-person pose straight from the head: its back axis is the head's forward reversed and its up
// axis the head's up (made unit length and square to each other, forward kept), so it turns, tilts and rolls
// with the head; its position is the eye given. headPose itself smooths, levels and offsets nothing. Its
// callers (mod/camera.inl) do more: blendPose eases a view change, stabilizeEyeRotation turns the view part of
// the way back to the aim, and head tracking (tracking.h) is added on top.
// false: the head's up and forward are (nearly) parallel, a matrix no view can be made from; the
// caller treats it as a bad head frame (hold, then park).
inline bool headPose(const float* head, const float* eye, float* pose) {
    float back[3] = {-head[6], -head[7], -head[8]}, up[3] = {head[3], head[4], head[5]};
    unit(back);
    unit(up);
    float right[3];
    cross(up, back, right);
    if (!(std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]) > 0.05f)) return false;
    std::memcpy(pose + 6, back, 12);
    std::memcpy(pose, right, 12);
    unit(pose);
    cross(pose + 6, pose, pose + 3);
    std::memcpy(pose + 9, eye, 12);
    return true;
}
// An angle wrapped into [-pi, pi).
inline float wrapPi(float a) {
    a = std::fmod(a + 3.14159265f, 6.2831853f);
    return a < 0.f ? a + 3.14159265f : a - 3.14159265f;
}
// The horizontal field of view a vertical one gives at an aspect (width / height).
inline float horizontalFov(float verticalDegrees, float aspect) {
    return 2.f * std::atan(std::tan(verticalDegrees * 3.14159265f / 360.f) * aspect) * 360.f / 6.2831853f;
}
// third person:
// an over-the-shoulder orbit. The camera looks along the mouse aim (yaw, pitch: the same angles that
// turn the head and body), from behind a pivot above the eye, shifted to the right shoulder (negative:
// left). `clear(origin, dir, length)` returns how far the camera may go from the pivot (walls, props);
// the camera pulls in at once and eases back out (0.35 s). The pivot follows the head with a short
// spring (0.08 s) so head bob does not shake the view. Modest smoothing only; first person has none.
// A rigid camera frame as a unit quaternion (x,y,z,w), using its stored row
// convention. The largest-diagonal branches stay conditioned at a half turn.
inline bool poseQuaternion(const float* p, float* q) {
    const float trace = p[0] + p[4] + p[8];
    if (trace > 0.f) {
        const float s = 2.f * std::sqrt(trace + 1.f);
        if (!(s > 1e-6f) || !std::isfinite(s)) return false;
        q[0] = (p[7] - p[5]) / s;
        q[1] = (p[2] - p[6]) / s;
        q[2] = (p[3] - p[1]) / s;
        q[3] = 0.25f * s;
    } else {
        int i = p[4] > p[0] ? 1 : 0;
        if (p[8] > p[3 * i + i]) i = 2;
        const int j = (i + 1) % 3, k = (i + 2) % 3;
        const float s = 2.f * std::sqrt(std::fmax(0.f, 1.f + p[3 * i + i] - p[3 * j + j] - p[3 * k + k]));
        if (!(s > 1e-6f) || !std::isfinite(s)) return false;
        q[i] = 0.25f * s;
        q[j] = (p[3 * i + j] + p[3 * j + i]) / s;
        q[k] = (p[3 * i + k] + p[3 * k + i]) / s;
        q[3] = (p[3 * k + j] - p[3 * j + k]) / s;
    }
    float n = 0.f;
    for (int i = 0; i < 4; ++i) n += q[i] * q[i];
    if (!(n > 1e-8f) || !std::isfinite(n)) return false;
    n = std::sqrt(n);
    for (int i = 0; i < 4; ++i) q[i] /= n;
    return true;
}
inline void quaternionAxes(const float* q, float* p) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    p[0] = 1.f - 2.f * (y * y + z * z);
    p[1] = 2.f * (x * y - z * w);
    p[2] = 2.f * (x * z + y * w);
    p[3] = 2.f * (x * y + z * w);
    p[4] = 1.f - 2.f * (x * x + z * z);
    p[5] = 2.f * (y * z - x * w);
    p[6] = 2.f * (x * z - y * w);
    p[7] = 2.f * (y * z + x * w);
    p[8] = 1.f - 2.f * (x * x + y * y);
}
// Third person -> overhead keeps the existing smoothstep timing and position
// lerp. Blend orientation on the shortest quaternion arc: lerping camera axes
// makes up/back parallel halfway through a 180-degree heading change.
inline void blendPose(const float* from, const float* to, float t, float* out, bool ease = true) {
    t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
    if (t == 0.f || t == 1.f) {
        std::memcpy(out, t == 0.f ? from : to, 48);
        return;
    }
    if (ease) t = t * t * (3.f - 2.f * t);
    float a[4], b[4], q[4];
    if (poseQuaternion(from, a) && poseQuaternion(to, b)) {
        float dot = 0.f;
        for (int i = 0; i < 4; ++i) dot += a[i] * b[i];
        if (dot < 0.f) {
            dot = -dot;
            for (float& v : b) v = -v;
        }
        dot = std::fmin(1.f, dot);
        float wa = 1.f - t, wb = t;
        if (dot < 0.9995f) {
            const float angle = std::acos(dot), sine = std::sin(angle);
            wa = std::sin((1.f - t) * angle) / sine;
            wb = std::sin(t * angle) / sine;
        }
        float n = 0.f;
        for (int i = 0; i < 4; ++i) {
            q[i] = wa * a[i] + wb * b[i];
            n += q[i] * q[i];
        }
        n = std::sqrt(n);
        for (float& v : q) v /= n;
        quaternionAxes(q, out);
    } else
        std::memcpy(out, from, 36); // Keep the last good view if a native frame is unusable.
    for (int i = 9; i < 12; ++i) out[i] = from[i] + (to[i] - from[i]) * t;
}
// Eyes compensate ordinary simulated head motion without relocating the physical
// eye or turning large knockdowns into a detached camera. Stateless rotation
// composition keeps all temporal samples on the same mouse intent and adds no lag.
inline constexpr float eyeCompensationInner = 0.174532925f;  // ten degrees
inline constexpr float eyeCompensationLimit = 0.6981317008f; // forty degrees
inline void stabilizeEyeRotation(float* physical, float yaw, float pitch) {
    if (!std::isfinite(yaw) || !std::isfinite(pitch)) return;
    float desired[12], a[4], b[4];
    basis(yaw, pitch, desired);
    for (int i = 9; i < 12; ++i) desired[i] = physical[i];
    if (!poseQuaternion(physical, a) || !poseQuaternion(desired, b)) return;
    float dot = 0.f;
    for (int i = 0; i < 4; ++i) dot += a[i] * b[i];
    const float angle = 2.f * std::acos(std::clamp(std::fabs(dot), 0.f, 1.f));
    float share = 1.f;
    if (angle <= eyeCompensationInner) {
        share = 1.f;
    } else if (angle >= eyeCompensationLimit) {
        share = eyeCompensationLimit / angle;
    } else {
        const float u = (angle - eyeCompensationInner) / (eyeCompensationLimit - eyeCompensationInner);
        const float allowed =
            eyeCompensationInner + (eyeCompensationLimit - eyeCompensationInner) * (u + u * u - u * u * u);
        share = allowed / angle;
    }
    blendPose(physical, desired, share, physical, false);
}
inline constexpr float tpPivotMargin =
    20.f; // cm the pivot keeps from a ceiling or floor above or below the eye
// Third-person blockers: characters, walls, floors and placed props always pull the camera in; loose items
// and the player tree are ignored. The one remaining mode, still named in the status and profile captures.
inline constexpr int blockersSmart = 2;
// The free-aim region is an ellipse (or circle when both screen-space radii match).
// Mouse motion below the soft-edge band goes to the cursor. In the outer band,
// the *outward radial component* is progressively shared with camera turning.
// The tangential component keeps the cursor free to slide around the ellipse;
// we do not add a camera velocity filter, stored pressure, or drift after release.
inline constexpr int defaultAimEdgeSoftness = 100;
inline constexpr int fixedAimHalfExtent = 25, fixedHeadStabilization = 100;
struct AimBox {
    float x = 0.f, y = 0.f;
};
inline void aimBoxStep(AimBox& box, float& dx, float& dy, float halfWidth, float halfHeight,
                       int edgeSoftness) {
    if (!std::isfinite(dx)) {
        dx = 0.f;
        box.x = 0.f;
    }
    if (!std::isfinite(dy)) {
        dy = 0.f;
        box.y = 0.f;
    }
    const bool useX = std::isfinite(halfWidth) && halfWidth > 0.f;
    const bool useY = std::isfinite(halfHeight) && halfHeight > 0.f;
    const float previousX = useX && std::isfinite(box.x) ? box.x : 0.f;
    const float previousY = useY && std::isfinite(box.y) ? box.y : 0.f;
    const float wantX = previousX + dx, wantY = previousY + dy;
    float keptX = useX ? std::clamp(wantX, -halfWidth, halfWidth) : 0.f;
    float keptY = useY ? std::clamp(wantY, -halfHeight, halfHeight) : 0.f;
    const int softness = std::clamp(edgeSoftness, 1, 100); // percent of the oval radius; there is no hard edge
    if (useX || useY) {
        // Normalized radii also handle a zero-sized axis: that axis turns
        // directly, while the other gets a one-dimensional soft shoulder.
        const double x = useX ? double(previousX) / double(halfWidth) : 0.;
        const double y = useY ? double(previousY) / double(halfHeight) : 0.;
        const double vx = useX ? double(dx) / double(halfWidth) : 0.;
        const double vy = useY ? double(dy) / double(halfHeight) : 0.;
        const double length = std::hypot(x, y);
        const double deltaLength = std::hypot(vx, vy);
        const double rx = length > 1.e-8 ? x / length : (deltaLength > 0. ? vx / deltaLength : 0.);
        const double ry = length > 1.e-8 ? y / length : (deltaLength > 0. ? vy / deltaLength : 0.);
        const double outward = vx * rx + vy * ry;
        double keepOutward = outward;
        const double band = double(softness) * 0.01;
        const double start = 1. - band;
        if (outward > 0. && length >= 0. && length < 1.) {
            if (length < start && length + outward > start) {
                const double past = outward - (start - length);
                keepOutward = (start - length) + band * (-std::expm1(-past / band));
            } else if (length >= start) {
                keepOutward = (1. - length) * (-std::expm1(-outward / band));
            }
        } else if (outward > 0. && length >= 1.) {
            keepOutward = 0.; // already at the rim: outward input goes to the view
        }
        // A radial shoulder only: tangential movement still traces the oval
        // instead of getting eaten by the camera when it reaches the rim.
        double nx = x + vx + (keepOutward - outward) * rx;
        double ny = y + vy + (keepOutward - outward) * ry;
        const double r = std::hypot(nx, ny);
        if (r > 1.) {
            nx /= r;
            ny /= r;
        }
        keptX = useX ? float(nx * double(halfWidth)) : 0.f;
        keptY = useY ? float(ny * double(halfHeight)) : 0.f;
    }
    dx = wantX - keptX;
    dy = wantY - keptY;
    box.x = keptX;
    box.y = keptY;
}
// One frame's mouse move, split as many small ones: a slow frame turns the view as far as fast
// frames would for the same move. What the oval keeps and what turns the view still add up to it.
inline void aimBoxMove(AimBox& box, float& dx, float& dy, float halfWidth, float halfHeight,
                       int edgeSoftness) {
    const float spanX = std::isfinite(dx) && halfWidth > 0.f ? std::fabs(dx) / halfWidth : 0.f;
    const float spanY = std::isfinite(dy) && halfHeight > 0.f ? std::fabs(dy) / halfHeight : 0.f;
    const float span = (std::max)(spanX, spanY);
    if (!std::isfinite(span) || span <= 0.1f) {
        aimBoxStep(box, dx, dy, halfWidth, halfHeight, edgeSoftness);
        return;
    }
    const int steps = (std::min)(int(std::ceil(span / 0.1f)), 32);
    const float partX = dx / float(steps), partY = dy / float(steps);
    float restX = 0.f, restY = 0.f;
    for (int i = 0; i < steps; ++i) {
        float stepX = partX, stepY = partY;
        aimBoxStep(box, stepX, stepY, halfWidth, halfHeight, edgeSoftness);
        restX += stepX;
        restY += stepY;
    }
    dx = restX;
    dy = restY;
}
// The oval shrank (a new window size): pull the cursor back onto it, keeping its direction.
inline void aimBoxClamp(AimBox& box, float halfWidth, float halfHeight) {
    if (!(halfWidth > 0.f) || !(halfHeight > 0.f) || !std::isfinite(box.x) || !std::isfinite(box.y)) {
        box = {};
        return;
    }
    const double r = std::hypot(double(box.x) / double(halfWidth), double(box.y) / double(halfHeight));
    if (r > 1.) {
        box.x = float(double(box.x) / r);
        box.y = float(double(box.y) / r);
    }
}
// What a frame does to the aim's place in the oval before the mouse moves it. Without free aim, in another view
// mode, or without the pointer captured it starts from the centre, except that a capture dropped by a window
// move or resize (resized) keeps it and holds it to the new oval, as any change of the oval's size does.
enum class AimBoxFrame { reset, clamp, keep };
inline AimBoxFrame aimBoxFrame(bool freeAim, bool sameMode, bool captured, bool resized, bool ovalChanged) {
    if (!freeAim || !sameMode || (!captured && !resized)) return AimBoxFrame::reset;
    return resized || ovalChanged ? AimBoxFrame::clamp : AimBoxFrame::keep;
}
// A screen offset unprojected through a view orientation. No hit depth or camera/body parallax:
// looking at nearby ground cannot reverse the horizontal heading.
inline void cursorRay(const float* pose, float x, float y, float height, float fov, float* out) {
    const float scale = projectionScale(height, fov);
    const float sx = scale > 0.f ? x / scale : 0.f, sy = scale > 0.f ? -y / scale : 0.f;
    for (int i = 0; i < 3; ++i) out[i] = -pose[6 + i] + sx * pose[i] + sy * pose[3 + i];
    unit(out);
}
inline float cursorHeading(const float* pose, const float* ray) {
    const float yaw = std::atan2(-pose[6], -pose[8]);
    const float forward = ray[0] * std::sin(yaw) + ray[2] * std::cos(yaw);
    const float side = ray[0] * std::cos(yaw) - ray[2] * std::sin(yaw);
    // A vertical cursor ray can cross a pitch pole; body heading stays in the view's forward hemisphere.
    return yaw + std::atan2(side, std::fmax(0.15f, forward));
}
// Move the *camera's desired direction* toward the cursor's world-space ray, then
// reproject that SAME ray to the new screen offset. A snap (middle click) skips
// the easing; continuous follow is frame-time independent. No new physics camera
// transform is manufactured: first-person still follows the real head.
inline bool recenterAimOnCursor(AimBox& box, float& yaw, float& pitch,
                               float width, float height, float fov, float dt, bool snap) {
    if (!std::isfinite(yaw) || !std::isfinite(pitch) ||
        !std::isfinite(box.x) || !std::isfinite(box.y) ||
        !(width > 40.f && height > 40.f) || !std::isfinite(fov) ||
        fov < 1.f || fov > 170.f || (std::fabs(box.x) < 1e-4f && std::fabs(box.y) < 1e-4f))
        return false;
    float pose[12]{}, ray[3];
    basis(yaw, pitch, pose);
    cursorRay(pose, box.x, box.y, height, fov, ray);
    const float desiredYaw = cursorHeading(pose, ray);
    const float desiredPitch = std::atan2(ray[1], std::hypot(ray[0], ray[2]));
    const float k = snap ? 1.f : (std::isfinite(dt) && dt > 0.f
                                     ? 1.f - std::exp(-(std::min)(dt, 0.1f) / 0.75f)
                                     : 0.f);
    if (!(k > 0.f)) return false;
    const float ny = wrapPi(yaw + wrapPi(desiredYaw - yaw) * k);
    const float np = std::clamp(pitch + (desiredPitch - pitch) * k, -1.15f, 1.15f);
    if (std::fabs(wrapPi(ny - yaw)) < 1e-6f && std::fabs(np - pitch) < 1e-6f)
        return false; // pitched against the native head limit
    float newPose[12]{}, px = 0.f, py = 0.f;
    basis(ny, np, newPose);
    if (!projectCursor(ray, newPose, width, height, fov, px, py)) return false;
    yaw = ny;
    pitch = np;
    box.x = px - width * .5f;
    box.y = py - height * .5f;
    if (std::fabs(box.x) < 0.0005f) box.x = 0.f;
    if (std::fabs(box.y) < 0.0005f) box.y = 0.f;
    return true;
}
// Dead (either state): character+DF4 is a state value; the death routine 156480 stores 0x800 (1564D6, also 167EDF)
// and 156D20, called from 167ED0, then stores 0xA00 (156E48; also F12C4, 1A0A95). The game itself tests DF4 & 0x800,
// which only those two stored values pass. character+DF8 bit 0x100 is not death: 17B100 sets it for a spell-hit stun.
inline constexpr bool deadState(unsigned stateFlags) { return (stateFlags & 0x800) != 0; }
// Down (docs/GAME-FIELDS-AUDIT.md): DF4 & 0xA00, the game's own test (16990A, 169AB7, 168426). It passes 0x200 on the
// ground (16A6BA, 156AA8, 156D04), 0x300 getting up (162D69, 16A998), 0x600 a scripted lay-down (126555) and the two
// dead values. Not the standing stagger 0xC0 (17B0E1) or 0x10004 (16B504), which the old mask took for a knockdown.
inline constexpr bool downState(unsigned stateFlags) { return (stateFlags & 0xA00) != 0; }
// One of the game's own reactions it does not interrupt (DF4 & 0xAC0, 169BE6): down, dead or the stagger 0xC0.
inline constexpr bool reactionState(unsigned stateFlags) { return (stateFlags & 0xAC0) != 0; }
// The other proven standing values in which the game is busy with a motion of its own (docs/GAME-FIELDS-AUDIT.md):
// 8 a reactive defence motion (16B168, 16B1B1), 0x20 a power/command motion (179E40, 16B2D6), 0x100 a stumble
// recover (16B05C). DF4 is a value, so each is compared whole. The kick and jump gate refuses them (fp::motionGate).
// The off-balance view effect's target with the player's state: nothing while dead or down, so the darkened edges
// ease out through a knockdown or a death screen instead of following whatever balance reads there.
inline float windedTargetFor(float balance, float balanceMax, unsigned stateFlags) {
    return deadState(stateFlags) || downState(stateFlags) ? 0.f : windedTarget(balance, balanceMax);
}
inline constexpr unsigned reactiveDefenceState = 0x8, powerMotionState = 0x20, stumbleRecoverState = 0x100;
inline constexpr bool busyStandingState(unsigned stateFlags) {
    return stateFlags == reactiveDefenceState || stateFlags == powerMotionState || stateFlags == stumbleRecoverState;
}
// Down, for the third-person follow: held 0.3 s after it clears so getting up does not flicker.
inline constexpr unsigned long long knockdownReleaseMs = 300;
struct KnockdownFollow {
    bool down = false;
    unsigned long long clearSince = 0;
};
inline bool knockdownStep(KnockdownFollow& k, unsigned stateFlags, unsigned long long ms) {
    if (downState(stateFlags)) {
        k.down = true;
        k.clearSince = 0;
        return true;
    }
    if (k.down) {
        if (!k.clearSince) k.clearSince = ms;
        if (ms - k.clearSince >= knockdownReleaseMs) {
            k.down = false;
            k.clearSince = 0;
        }
    }
    return k.down;
}
// First person while knocked down ("Show third person"): the view goes to third person as a knockdown starts and
// back to first once the character has been up for knockdownViewSettleMs. Never for a death, and a death that
// follows such a switch goes back to first person at once, so the next life does not start in third. Never
// against the player: an F6 during the knockdown keeps the view it chose.
// f6Presses is a counter of F6 view changes; the caller applies the returned step. down and dead come from the
// caller: down is downState(stateFlags), dead is deadState(stateFlags) (dead is checked first).
inline constexpr unsigned long long knockdownViewSettleMs = 400;
struct KnockdownView {
    bool down = false, switched = false, manual = false;
    unsigned long long upSince = 0;
    unsigned presses = 0;
};
enum class KnockdownViewStep { none, toThird, toFirst };
inline KnockdownViewStep knockdownViewStep(KnockdownView& k, bool enabled, int mode, bool down, bool dead,
                                           unsigned f6Presses, unsigned long long ms) {
    const bool pressed = f6Presses != k.presses;
    k.presses = f6Presses;
    if (dead) {
        const bool back = k.switched && !pressed && mode == 1;
        k = KnockdownView{};
        k.presses = f6Presses;
        return back ? KnockdownViewStep::toFirst : KnockdownViewStep::none;
    }
    if (down) {
        k.upSince = 0;
        if (!k.down) {
            k.down = true;
            k.switched = k.manual = false;
        } else if (pressed) {
            k.manual = true;
            k.switched = false;
        }
        if (enabled && !k.manual && !k.switched && mode == 0) {
            k.switched = true;
            return KnockdownViewStep::toThird;
        }
        return KnockdownViewStep::none;
    }
    if (!k.down) return KnockdownViewStep::none;
    if (pressed) {
        k.manual = true;
        k.switched = false;
    }
    if (!k.upSince) k.upSince = ms ? ms : 1;
    if (ms - k.upSince < knockdownViewSettleMs) return KnockdownViewStep::none;
    const bool back = k.switched && mode == 1;
    k = KnockdownView{};
    k.presses = f6Presses;
    return back ? KnockdownViewStep::toFirst : KnockdownViewStep::none;
}
// The jump's upward push (docs/GAME-BALANCE-PHYSICS.md, "The jump"). The game's rigid push 0x89240 adds its vector to
// a body's current tetra points (+F0, through 0x7DB30), and the velocity is the difference to the step before (+120,
// Verlet): a push of d cm is a velocity change of d x the step rate. The old push added 120 cm/s on each of up to
// eight steps, so the speeds compounded (about 840 cm/s at takeoff) and the 20 cm cap only stopped further pushes.
// Now the push aims at one takeoff speed, v = sqrt(2 g h), with the game's gravity g (980.665 cm/s^2, world block
// 0x2AE690) and a peak rise h under the game's in-air rule: supportHeight sets uprightness +12B0 to 0 (0x16F98D)
// when no leg's contact is within its +94 tolerance plus 20 cm of the ground (0x16F7FF, 0x16F84B-0x16F878) while
// the character is not moving (+12EA clear), and the lean rule then drops him (0x16A6BA). Each step it tops the
// body's measured upward speed back up to v (the balance motors take some of it), never above, for at most
// jumpPushSteps steps; a missed run of steps, a different character or scene, death or a reaction ends it.
// jumpPushStep returns the velocity change (cm/s) to add now. The peak rise is kept until he lands, for the status.
inline constexpr float jumpGravity = 980.665f; // cm/s^2, the game's (0x2AE690)
inline constexpr float jumpPeakCm = 15.f;      // ours: a standing hop, under the in-air rule's 20 cm (0x16F7FF)
inline constexpr float jumpInAirMarginCm = 20.f;
inline constexpr int jumpPushSteps = 8;
inline constexpr unsigned jumpStepGap = 3;      // more steps than this between polls: stop
inline constexpr unsigned jumpTrackSteps = 166; // the peak is followed for at most two seconds of steps
// Travelling (+12EA, set by TPlayerBehaviour's travel at 0xC2A22), the in-air margin is 30 x character+410 instead of
// 20 cm (0x16F7E9) and uprightness is not zeroed (0x16F975): a running hop may rise to that margin less
// jumpRunSlackCm, at most jumpRunPeakCm (both ours).
inline constexpr float jumpRunMarginScale = 30.f, jumpRunPeakCm = 40.f, jumpRunSlackCm = 5.f;
inline float jumpRunPeak(float supportScale) {
    const float room = jumpRunMarginScale * supportScale - jumpRunSlackCm;
    return std::isfinite(room) ? std::clamp(room, jumpPeakCm, jumpRunPeakCm) : jumpPeakCm;
}
inline float jumpTakeoffSpeed(float peakCm = jumpPeakCm) { return std::sqrt(2.f * jumpGravity * peakCm); }
struct JumpPush {
    bool active = false, tracking = false;
    uintptr_t root = 0, scene = 0;
    unsigned lastStep = 0, firstStep = 0;
    int left = 0;
    float startY = 0.f, lastY = 0.f, risen = 0.f, peak = 0.f, peakCm = jumpPeakCm, target = 0.f, predicted = 0.f, speed = 0.f;
    static JumpPush start(uintptr_t root, uintptr_t scene, unsigned step, float y, float peakCm = jumpPeakCm) {
        JumpPush p;
        p.peakCm = peakCm;
        p.target = jumpTakeoffSpeed(peakCm);
        p.active = p.tracking = std::isfinite(y);
        p.root = root;
        p.scene = scene;
        p.lastStep = p.firstStep = step;
        p.left = jumpPushSteps;
        p.startY = p.lastY = y;
        return p;
    }
};
inline float jumpPushStep(JumpPush& p, bool owned, uintptr_t root, uintptr_t scene, unsigned step, float y,
                          unsigned stateFlags, bool dead, float stepHz) {
    if (!p.tracking) return 0.f;
    const unsigned passed = step - p.lastStep;
    const bool stop = !owned || root != p.root || scene != p.scene || dead || reactionState(stateFlags) ||
                      !std::isfinite(y) || passed > jumpStepGap || !(stepHz > 0);
    if (stop) {
        p.active = p.tracking = false;
        return 0.f;
    }
    if (!passed) return 0.f;
    const float speed = (y - p.lastY) * stepHz / float(passed);
    p.speed = speed;
    p.lastStep = step;
    p.lastY = y;
    p.risen = y - p.startY;
    p.peak = std::fmax(p.peak, p.risen);
    if (step - p.firstStep > jumpTrackSteps || (p.peak > 1.f && p.risen <= 0.f)) p.active = p.tracking = false;
    if (!p.active) return 0.f;
    const int n = int(passed) < p.left ? int(passed) : p.left;
    p.left -= n;
    // The peak this flight reaches from here without another push: rise + v^2 / 2g. Once it is at the target, stop;
    // else top up only as far as the target needs (the measured speed lags the body, which overshot by 2x).
    const float up = std::fmax(speed, 0.f), predicted = p.risen + up * up / (2.f * jumpGravity);
    p.predicted = predicted;
    if (p.left <= 0 || predicted >= p.peakCm || p.risen >= p.peakCm) {
        p.active = false;
        return 0.f;
    }
    const float need = std::sqrt(2.f * jumpGravity * std::fmax(p.peakCm - p.risen, 0.f));
    return std::fmax(std::fmin(need - up, p.target), 0.f);
}
// The half-size of the box the camera is kept clear by (cm): bigger than the near plane's own rectangle, so
// a wall beside the view never comes inside the near plane and shows through.
inline constexpr float tpCameraRadius = 12.f;
// A cast for ThirdPerson: clear(origin, unit direction, length[, levelOnly]) -> how far is free. levelOnly asks
// for walls and floors alone (no props, no people); a three-argument clear answers every cast the same way.
template <class Clear>
inline float tpCast(Clear& clear, const float* origin, const float* dir, float length, bool levelOnly) {
    float a;
    if constexpr (std::is_invocable_v<Clear&, const float*, const float*, float, bool>)
        a = clear(origin, dir, length, levelOnly);
    else
        a = clear(origin, dir, length);
    return std::isfinite(a) && a < length ? a : length;
}
// Third person follows the look angle outside combat: looking down lifts the camera and pulls it back so the
// ground ahead shows, looking up brings it closer and lower so the ceiling does not fill the view. look runs
// from -1 (full up) through 0 (level) to 1 (full down), lookFollowFullPitch and beyond counting as full; the
// caller eases it, so the boom never jumps with the mouse.
inline constexpr float lookFollowFullPitch = 1.05f; // about 60 degrees
inline float lookFollowTarget(float pitch) {
    return std::isfinite(pitch) ? std::clamp(-pitch / lookFollowFullPitch, -1.f, 1.f) : 0.f;
}
inline void lookFollowFraming(float look, float& distanceScale, float& heightCm) {
    look = std::isfinite(look) ? std::clamp(look, -1.f, 1.f) : 0.f;
    distanceScale = 1.f + (look >= 0.f ? 0.25f : 0.20f) * look; // +25 % down, -20 % up
    heightCm = (look >= 0.f ? 30.f : 15.f) * look;               // +30 cm down, -15 cm up
}
inline constexpr float lookFollowEaseSeconds = 0.4f;
// A change of the chosen shoulder (the setting or the swap key) slides the camera across over this long, eased
// in and out, instead of jumping. `left` counts down from shoulderSlideSeconds; the return is the side now.
inline constexpr float shoulderSlideSeconds = 0.35f;
inline float shoulderSlide(float from, float to, float& left, float seconds) {
    left = std::fmax(0.f, left - (std::isfinite(seconds) && seconds > 0.f ? seconds : 0.f));
    const float t = 1.f - left / shoulderSlideSeconds, s = t * t * (3.f - 2.f * t);
    return from + (to - from) * s;
}
// How long the boom takes to ease back out after a pull-in, and to ease in to a shorter chosen distance.
inline float tpBoomEaseSeconds(float lag) {
    return 0.35f + 0.004f * (lag < 0.f ? 0.f : (lag > 100.f ? 100.f : lag));
}
// The chosen distance (the setting, the mouse wheel) as the camera uses it. A longer one is taken at once: the
// boom's own ease-out in ThirdPerson::update glides to it. A shorter one would be taken as a pull-in, which is
// immediate, so it eases in here over the same time. shown < 0: none yet.
inline float tpChosenDistanceStep(float shown, float chosen, float lag, float seconds) {
    if (!(shown >= 0.f) || !std::isfinite(shown) || !std::isfinite(seconds) || seconds < 0.f || seconds > 0.5f ||
        chosen >= shown)
        return chosen;
    const float next = shown + (chosen - shown) * (1.f - std::exp(-seconds / tpBoomEaseSeconds(lag)));
    return next - chosen < 0.5f ? chosen : next;
}
// One mouse-wheel message for the third-person distance: every whole notch (wheelNotch) steps it by `step`, wheel
// up closer, within min..max. carry keeps a part notch (a fine-stepped wheel) for the next message.
inline constexpr int wheelNotch = 120; // WHEEL_DELTA
inline int wheelDistanceStep(int distance, int wheelDelta, int& carry, int min, int max, int step) {
    if ((carry > 0 && wheelDelta < 0) || (carry < 0 && wheelDelta > 0)) carry = 0; // a turn back starts afresh
    carry += wheelDelta;
    const int notches = carry / wheelNotch;
    carry -= notches * wheelNotch;
    return clampRange(distance - notches * step, min, max);
}
struct ThirdPerson {
    bool valid = false;
    float pivot[3]{}, distance = -1.f, anchor[3]{};
    float boom = -1.f; // the eased chosen distance (tpChosenDistanceStep), <0 none yet; the caller owns it
    // tight spaces (third person only): when a wall pins the camera, the shoulder swaps toward the open side
    // (eased, held 1 s before swapping back) and the framing goes closer to centre and a little higher,
    // easing back as the room opens.
    float side = 0.f, sideNow = 0.f, pinned = 0.f, swapHold = 0.f, lastSign = 0.f;
    float slideFrom = 0.f, slideLeft = 0.f; // a chosen-side change in progress (shoulderSlide)
    float look = 0.f; // the eased look-angle framing, -1 up .. 1 down (lookFollowFraming); the caller owns it
    unsigned swaps = 0;
    // feel: lag 0..100 slows the pivot's follow and leads it toward where the eye travels (up to 0.4 s ahead,
    // 50 cm at most). Knockdown: while down, the pivot follows the given body point with 0.3 s.
    float lag = 0.f;
    bool down = false;
    KnockdownFollow knock; // Belongs to this camera/actor lifetime, including its delayed release.
    float downPoint[3]{}, vel[3]{}, lastEye[3]{};
    bool haveEye = false;
    float radius = tpCameraRadius;
    // What the last update decided (the status file shows them): the room above the eye (-1 not asked), the
    // height a ceiling took away (given to the boom instead), how far the pivot was pulled back out of a wall,
    // and the free length behind the pivot.
    float lastCeilingRoom = -1.f, lastLostHeight = 0.f, lastPivotPulled = 0.f, lastAllowed = 0.f;
    // After a pull-in the boom waits this long before easing back out, so a pillar or a passer-by
    // sliding past does not pump it in and out.
    float outHold = 0.f;
    void reset() {
        valid = false;
        distance = -1.f;
        outHold = 0.f;
        side = 0.f;
        sideNow = 0.f;
        pinned = 0.f;
        swapHold = 0.f;
        slideLeft = 0.f;
        look = 0.f;
        boom = -1.f;
        haveEye = false;
        down = false;
        knock = {};
        for (float& v : vel) v = 0.f;
    }
    // How far the camera can go from `from` along dir, kept `radius` clear: the centre ray (the only one that
    // also meets props and people), and four parallel level rays through the corners of a box of that
    // half-size. A corner that would start inside a wall is pulled in toward the centre first.
    template <class Clear>
    float boxCast(Clear& clear, const float* from, const float* dir, float length, const float* pose) {
        float allowed = tpCast(clear, from, dir, length, false);
        if (radius <= 0.f) return allowed;
        for (int k = 0; k < 4; ++k) {
            const float sx = (k & 1) ? radius : -radius, sy = (k & 2) ? radius : -radius;
            float off[3], ol = 0;
            for (int i = 0; i < 3; ++i) {
                off[i] = pose[i] * sx + pose[3 + i] * sy;
                ol += off[i] * off[i];
            }
            ol = std::sqrt(ol);
            if (!(ol > 1e-3f)) continue;
            const float n[3] = {off[0] / ol, off[1] / ol, off[2] / ol};
            const float reach = tpCast(clear, from, n, ol, true);
            const float s = reach >= ol ? 1.f : std::fmax(0.f, 0.8f * reach / ol);
            const float o[3] = {from[0] + off[0] * s, from[1] + off[1] * s, from[2] + off[2] * s};
            allowed = std::fmin(allowed, tpCast(clear, o, dir, length, true));
        }
        return allowed;
    }
    template <class Clear>
    void update(const float* eye, float yaw, float pitch, float want, float shoulder, float height,
                float seconds, Clear clear, float* pose, bool tight = false,
                const float* orientation = nullptr) {
        if (orientation)
            std::memcpy(pose, orientation, 9 * sizeof(float));
        else
            basis(yaw, pitch, pose);
        const bool fresh = !valid || !std::isfinite(seconds) || seconds < 0.f || seconds > 0.5f;
        const float ease = fresh ? 1.f : 1.f - std::exp(-seconds / 0.35f);
        const float chosen = shoulder < 0.f ? -1.f : 1.f;
        // The chosen side changed (the setting or the swap key): slide across, in both modes. Tight spaces then
        // hold the new side for a second before their own swap could take it straight back.
        const bool chosenChanged = side != 0.f && lastSign != 0.f && lastSign != chosen && shoulder != 0.f;
        if (chosenChanged && !fresh) {
            slideFrom = sideNow;
            slideLeft = shoulderSlideSeconds;
        } else if (fresh)
            slideLeft = 0.f;
        lastSign = chosen;
        if (!tight || shoulder == 0.f) {
            side = chosen;
            pinned = 0.f;
            swapHold = 0.f;
        } else {
            if (side == 0.f || chosenChanged) {
                side = chosen;
                swapHold = 1.f;
            } // the setting changed: go to it
            else if (swapHold > 0.f && std::isfinite(seconds)) swapHold -= seconds;
        }
        if (slideLeft > 0.f)
            sideNow = shoulderSlide(slideFrom, side, slideLeft, seconds);
        else if (tight && shoulder != 0.f && sideNow != 0.f && !fresh)
            sideNow += (side - sideNow) * ease; // tight spaces' own swaps ease as before
        else
            sideNow = side;
        const float mag = std::fabs(shoulder) * (tight ? 1.f - 0.5f * pinned : 1.f);
        shoulder = mag * sideNow;
        height += tight ? 18.f * pinned : 0.f;
        // The pivot rises above the eye only as far as the level allows: a pivot inside a low ceiling starts
        // every pull-in ray in the ceiling and the camera collapses onto it. The height the ceiling takes away
        // is not lost: the boom behind the pivot rises by it instead, so the setting still lifts the view.
        float ceilingY = INFINITY;
        lastCeilingRoom = -1.f;
        lastLostHeight = 0.f;
        if (height > 0.f && !down) {
            const float v[3] = {0.f, 1.f, 0.f};
            const float room = tpCast(clear, eye, v, height + tpPivotMargin, true);
            lastCeilingRoom = room;
            ceilingY = eye[1] + std::fmax(0.f, room - tpPivotMargin);
            if (eye[1] + height > ceilingY) {
                lastLostHeight = eye[1] + height - ceilingY;
                height = ceilingY - eye[1];
            }
        }
        const float up[3] = {eye[0], eye[1] + height, eye[2]};
        float jump = 0;
        for (int i = 0; i < 3; ++i) jump += std::fabs(up[i] - anchor[i]);
        float goal[3] = {up[0], up[1], up[2]};
        if (fresh)
            for (float& v : vel) v = 0.f; // no lead carried over a hitch or a teleport
        if (lag > 0.f && haveEye && !fresh &&
            seconds > 0.f) { // where the eye travels (horizontal), smoothed over 0.3 s
            const float b = 1.f - std::exp(-seconds / 0.3f);
            for (int i = 0; i < 3; i += 2) {
                const float v = (eye[i] - lastEye[i]) / seconds;
                if (std::isfinite(v) && std::fabs(v) < 2000.f) vel[i] += (v - vel[i]) * b;
            }
            const float lead = 0.004f * lag;
            float ax = vel[0] * lead, az = vel[2] * lead;
            const float l = std::sqrt(ax * ax + az * az);
            if (l > 50.f) {
                ax *= 50.f / l;
                az *= 50.f / l;
            }
            goal[0] += ax;
            goal[2] += az;
        }
        std::memcpy(lastEye, eye, 12);
        haveEye = true;
        if (down) std::memcpy(goal, downPoint, 12);
        const float tau = down ? 0.3f : 0.08f + 0.002f * (lag < 0.f ? 0.f : (lag > 100.f ? 100.f : lag));
        if (!valid || !std::isfinite(seconds) || seconds < 0.f || seconds > 0.5f || jump > 200.f) {
            std::memcpy(pivot, goal, 12);
            valid = true;
            distance = -1.f;
        } else {
            // Vertical follows a little slower than horizontal so running head bob stays out of the view.
            const float a = 1.f - std::exp(-seconds / tau),
                        ay = down ? a : 1.f - std::exp(-seconds / std::fmax(tau, 0.15f));
            for (int i = 0; i < 3; ++i) pivot[i] += (goal[i] - pivot[i]) * (i == 1 ? ay : a);
        }
        if (pivot[1] > ceilingY && ceilingY >= eye[1])
            pivot[1] = ceilingY; // easing never carries it into a lintel either
        // The pivot itself must be reachable from the eye: the lead, the lag and the height can carry it into a
        // wall, and every ray from a pivot inside a wall misses that wall, so the camera ended up behind it.
        lastPivotPulled = 0.f;
        {
            float d[3], l = 0;
            for (int i = 0; i < 3; ++i) {
                d[i] = pivot[i] - eye[i];
                l += d[i] * d[i];
            }
            l = std::sqrt(l);
            if (l > 1e-3f) {
                const float n[3] = {d[0] / l, d[1] / l, d[2] / l};
                const float free = tpCast(clear, eye, n, l + radius, true);
                if (free < l + radius) {
                    const float keep = std::fmax(0.f, free - radius);
                    for (int i = 0; i < 3; ++i) pivot[i] = eye[i] + n[i] * keep;
                    lastPivotPulled = l - keep;
                }
            }
        }
        std::memcpy(anchor, up, 12);
        float dir[3];
        for (int i = 0; i < 3; ++i)
            dir[i] = pose[6 + i] * want + pose[i] * shoulder +
                     (i == 1 ? lastLostHeight : 0.f); // back, right, and the lifted boom
        float len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        if (!(len > 1.f)) {
            dir[0] = pose[6];
            dir[1] = pose[7];
            dir[2] = pose[8];
            len = 1.f;
        } else
            for (float& v : dir) v /= len;
        // A minimum boom length must never overrule an actual collision. At zero
        // clearance the camera stays at the reachable pivot until space opens.
        const float allowed = std::fmax(0.f, boxCast(clear, pivot, dir, len, pose));
        lastAllowed = allowed;
        if (tight && mag > 1.f) {
            const float p =
                std::fmin(1.f, std::fmax(0.f, (0.6f - allowed / len) / 0.4f)); // 0 open .. 1 pinned
            pinned += (p - pinned) * (p > pinned ? (fresh ? 1.f : 1.f - std::exp(-seconds / 0.12f)) : ease);
            const bool onChosen = side == chosen;
            if (swapHold <= 0.f &&
                (p > 0.25f ||
                 !onChosen)) { // pinned: try the other shoulder; swapped: go back once the chosen one is open
                float other[3];
                for (int i = 0; i < 3; ++i)
                    other[i] =
                        pose[6 + i] * want -
                        pose[i] * mag * side; // the mirror of the side we are going to, not the eased one
                float ol = std::sqrt(other[0] * other[0] + other[1] * other[1] + other[2] * other[2]);
                if (ol > 1.f) {
                    for (float& v : other) v /= ol;
                    const float oa = boxCast(clear, pivot, other, ol, pose);
                    if (onChosen ? oa > allowed * 1.4f + 20.f : oa >= 0.9f * ol) {
                        side = -side;
                        swapHold = 1.f;
                        ++swaps;
                    }
                }
            }
        }
        if (distance < 0.f || !std::isfinite(seconds) || seconds < 0.f || seconds > 0.5f) {
            distance = allowed;
            outHold = 0.f;
        } else if (allowed < distance) {
            distance = allowed;
            outHold = 0.25f;
        } else if (outHold > 0.f) {
            outHold -= seconds;
        } else {
            distance += (allowed - distance) * (1.f - std::exp(-seconds / tpBoomEaseSeconds(lag)));
        }
        for (int i = 0; i < 3; ++i) pose[9 + i] = pivot[i] + dir[i] * distance;
    }
};
// dynamic near plane. clearance = view depth to the nearest level geometry in view (<0
// unknown). Tightens at once (nothing slices into view), widens gently (no pop), stays within
// [minNear, maxNear]; a wider near plane gives the depth buffer more precision far away.
struct NearPlane {
    bool valid = false;
    float value = 1.f;
    void reset() { valid = false; }
    float update(float clearance, float seconds, float minNear = 1.f, float maxNear = 4.f) {
        const float want = clearance < 0.f || !std::isfinite(clearance)
                               ? minNear
                               : std::fmin(maxNear, std::fmax(minNear, clearance * 0.5f));
        if (!valid || !std::isfinite(seconds) || seconds < 0.f || seconds > 0.5f || want < value) {
            value = want;
            valid = true;
            return value;
        }
        value += (want - value) * (1.f - std::exp(-seconds / 0.35f));
        if (value > maxNear) value = maxNear;
        return value;
    }
};
} // namespace fp
