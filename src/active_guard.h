#pragma once
// Continuous 2D Half Sword-style active guard math (RMB hold + mouse/stick angle).
// Pure C++ header: zero game pointers or OS dependencies so unit tests exercise every path.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace fp::guard {

struct Quat {
    float x = 0.f, y = 0.f, z = 0.f, w = 1.f;
};

struct State {
    float gx = 0.f, gy = 0.f; // guard disk [-1..1]^2: +gx right, -gx left, +gy high, -gy low
    float weight = 0.f;       // 0..1 blend weight into upper-body joint motors
    bool holding = false;
};

inline constexpr float riseSeconds = 0.085f;
inline constexpr float fallSeconds = 0.110f;
inline constexpr float cancelSeconds = 0.035f; // fast release when starting an attack swing
inline constexpr float stickDeadZone = 7849.f; // XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE

inline bool finiteQuat(const Quat& q) {
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}

inline Quat normalizeQuat(const Quat& q) {
    if (!finiteQuat(q)) return {};
    const float n2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (!(n2 > 1e-12f) || !std::isfinite(n2)) return {};
    const float inv = 1.f / std::sqrt(n2);
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

inline float dotQuat(const Quat& a, const Quat& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

inline Quat nlerpQuat(const Quat& a, const Quat& b, float t) {
    if (!std::isfinite(t)) return normalizeQuat(a);
    const float u = std::clamp(t, 0.f, 1.f);
    const Quat na = normalizeQuat(a);
    Quat nb = normalizeQuat(b);
    if (dotQuat(na, nb) < 0.f) nb = {-nb.x, -nb.y, -nb.z, -nb.w};
    return normalizeQuat({
        na.x + (nb.x - na.x) * u,
        na.y + (nb.y - na.y) * u,
        na.z + (nb.z - na.z) * u,
        na.w + (nb.w - na.w) * u,
    });
}

// Exanima's 0x1CF20 row-vector rotation convention (poseBuilder local 3x4 pose):
//   m[0] = 1 - 2(y^2 + z^2),  m[1] = 2(xy + zw),      m[2] = 2(zx - yw)
//   m[3] = 2(xy - zw),        m[4] = 1 - 2(x^2 + z^2), m[5] = 2(yz + xw)
//   m[6] = 2(zx + yw),        m[7] = 2(yz - xw),       m[8] = 1 - 2(x^2 + y^2)
inline void quatToAxes3x3(const Quat& in, float out[9]) {
    const Quat q = normalizeQuat(in);
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const float xy = q.x * q.y, yz = q.y * q.z, zx = q.z * q.x;
    const float xw = q.x * q.w, yw = q.y * q.w, zw = q.z * q.w;
    out[0] = 1.f - 2.f * (yy + zz);
    out[1] = 2.f * (xy + zw);
    out[2] = 2.f * (zx - yw);
    out[3] = 2.f * (xy - zw);
    out[4] = 1.f - 2.f * (xx + zz);
    out[5] = 2.f * (yz + xw);
    out[6] = 2.f * (zx + yw);
    out[7] = 2.f * (yz - xw);
    out[8] = 1.f - 2.f * (xx + yy);
}

inline bool axes3x3ToQuat(const float m[9], Quat& out) {
    for (int i = 0; i < 9; ++i)
        if (!std::isfinite(m[i])) return false;
    // Check approximate orthonormal rigidity so corrupted memory is rejected without throwing.
    for (int r = 0; r < 3; ++r) {
        const float len2 = m[r * 3] * m[r * 3] + m[r * 3 + 1] * m[r * 3 + 1] + m[r * 3 + 2] * m[r * 3 + 2];
        if (!(len2 > 0.7f && len2 < 1.3f)) return false;
    }
    const float det = m[0] * (m[4] * m[8] - m[5] * m[7]) -
                      m[1] * (m[3] * m[8] - m[5] * m[6]) +
                      m[2] * (m[3] * m[7] - m[4] * m[6]);
    if (!(det > 0.7f && det < 1.3f)) return false;

    const float trace = m[0] + m[4] + m[8];
    Quat q{};
    if (trace > 0.f) {
        const float s = 2.f * std::sqrt(trace + 1.f);
        q = {(m[5] - m[7]) / s, (m[6] - m[2]) / s, (m[1] - m[3]) / s, 0.25f * s};
    } else if (m[0] > m[4] && m[0] > m[8]) {
        const float s = 2.f * std::sqrt((std::max)(1e-6f, 1.f + m[0] - m[4] - m[8]));
        q = {0.25f * s, (m[1] + m[3]) / s, (m[6] + m[2]) / s, (m[5] - m[7]) / s};
    } else if (m[4] > m[8]) {
        const float s = 2.f * std::sqrt((std::max)(1e-6f, 1.f + m[4] - m[0] - m[8]));
        q = {(m[1] + m[3]) / s, 0.25f * s, (m[5] + m[7]) / s, (m[6] - m[2]) / s};
    } else {
        const float s = 2.f * std::sqrt((std::max)(1e-6f, 1.f + m[8] - m[0] - m[4]));
        q = {(m[6] + m[2]) / s, (m[5] + m[7]) / s, 0.25f * s, (m[1] - m[3]) / s};
    }
    out = normalizeQuat(q);
    return finiteQuat(out);
}

inline void clampDisk(float& gx, float& gy) {
    if (!std::isfinite(gx) || !std::isfinite(gy)) {
        gx = gy = 0.f;
        return;
    }
    const float r2 = gx * gx + gy * gy;
    if (r2 > 1.f) {
        const float inv = 1.f / std::sqrt(r2);
        gx *= inv;
        gy *= inv;
    }
}

inline void beginHold(State& s) {
    if (!s.holding) {
        if (s.weight < 0.05f) s.gx = s.gy = 0.f;
        s.holding = true;
    }
}

// Mouse dx (+right), dy (+down on screen -> -gy in guard space).
inline void moveMouse(State& s, float dx, float dy, float deadZonePx) {
    beginHold(s);
    if (!std::isfinite(dx) || !std::isfinite(dy)) return;
    const float dz = std::isfinite(deadZonePx) && deadZonePx > 4.f ? deadZonePx : 40.f;
    const float span = (std::max)(dz * 3.f, 60.f);
    s.gx += dx / span;
    s.gy -= dy / span;
    clampDisk(s.gx, s.gy);
}

inline void moveStick(State& s, int16_t rx, int16_t ry) {
    beginHold(s);
    const float fx = float(rx), fy = float(ry);
    const float mag = std::sqrt(fx * fx + fy * fy);
    if (!(mag > stickDeadZone)) return;
    const float norm = std::clamp((mag - stickDeadZone) / (32767.f - stickDeadZone), 0.f, 1.f);
    s.gx = (fx / mag) * norm;
    s.gy = (fy / mag) * norm;
    clampDisk(s.gx, s.gy);
}

// Whether the character's current state & motion allow driving the upper-body active guard.
inline bool poseAllowed(unsigned stateFlags, int motion, float health, float balance, float balanceMax) {
    if (!std::isfinite(health) || !std::isfinite(balance) || !std::isfinite(balanceMax)) return false;
    if (health < 0.01f || balance < balanceMax - 0.05f) return false;
    // Allow standing base (0), settle step (1), active/reactive defense (2, 8).
    // Refuse knockdowns/death (& 0xA00), stagger (0xC0, 0x100), kick (0x8000), power motions (0x20).
    if (stateFlags != 0u && stateFlags != 1u && stateFlags != 2u && stateFlags != 8u) return false;
    // Refuse offensive swings/stabs (5..12), kick (13), get-up/fall/jump (14..18), weapon switch (31), powers (34..40).
    if ((motion >= 5 && motion <= 18) || motion == 31 || (motion >= 34 && motion <= 40)) return false;
    return true;
}

inline float stepWeight(State& s, bool wanted, bool attacking, float dtSeconds) {
    const float dt = std::isfinite(dtSeconds) && dtSeconds > 0.f ? (std::min)(dtSeconds, 0.1f) : (1.f / 83.f);
    if (wanted && !attacking) {
        beginHold(s);
        const float alpha = 1.f - std::exp(-dt / riseSeconds);
        s.weight = std::clamp(s.weight + (1.f - s.weight) * alpha, 0.f, 1.f);
    } else {
        s.holding = false;
        const float tau = attacking ? cancelSeconds : fallSeconds;
        s.weight = std::clamp(s.weight * std::exp(-dt / tau), 0.f, 1.f);
        if (s.weight < 0.005f) {
            s.weight = 0.f;
            s.gx = s.gy = 0.f;
        }
    }
    return s.weight;
}

// Smooth 2D weights across Exanima's 5 authored parry motions:
//   index 0 -> motion 20 (Parry Left)
//   index 1 -> motion 21 (Parry Right)
//   index 2 -> motion 22 (Parry Up)
//   index 3 -> motion 23 (Parry Left Dn)
//   index 4 -> motion 24 (Parry Rgt Dn)
inline std::array<float, 5> poseWeights(float gx, float gy) {
    clampDisk(gx, gy);
    constexpr float ax[5] = {-0.85f, +0.85f, 0.00f, -0.75f, +0.75f};
    constexpr float ay[5] = {+0.22f, +0.22f, +0.95f, -0.78f, -0.78f};
    constexpr float sigma2 = 0.52f * 0.52f;
    std::array<float, 5> w{};
    float sum = 0.f;
    for (unsigned i = 0; i < 5; ++i) {
        const float dx = gx - ax[i], dy = gy - ay[i];
        const float d2 = dx * dx + dy * dy + sigma2;
        w[i] = 1.f / (d2 * d2);
        sum += w[i];
    }
    if (!(sum > 1e-8f)) return {0.25f, 0.25f, 0.22f, 0.14f, 0.14f};
    const float inv = 1.f / sum;
    for (float& v : w) v *= inv;
    return w;
}

inline Quat blendFive(const std::array<Quat, 5>& poses, const std::array<float, 5>& w) {
    unsigned dom = 0;
    for (unsigned i = 1; i < 5; ++i)
        if (w[i] > w[dom]) dom = i;
    const Quat ref = normalizeQuat(poses[dom]);
    Quat acc{0.f, 0.f, 0.f, 0.f};
    for (unsigned i = 0; i < 5; ++i) {
        Quat q = normalizeQuat(poses[i]);
        if (dotQuat(q, ref) < 0.f) q = {-q.x, -q.y, -q.z, -q.w};
        acc.x += q.x * w[i];
        acc.y += q.y * w[i];
        acc.z += q.z * w[i];
        acc.w += q.w * w[i];
    }
    return normalizeQuat(acc);
}

// Discrete parry clip (20..24) matching the current guard angle for 0x156FB0 (0 inside deadzone).
inline int chosenMotion(float gx, float gy, float normDeadZone = (1.f / 3.f)) {
    if (!std::isfinite(gx) || !std::isfinite(gy)) return 0;
    const float dz = std::clamp(normDeadZone, 0.05f, 0.85f);
    if (gx * gx + gy * gy < dz * dz) return 0;
    const float degrees = std::atan2(gy, gx) * 57.2957795f;
    if (degrees >= 45.f && degrees <= 135.f) return 22;  // Parry Up
    if (degrees > -30.f && degrees < 45.f) return 21;    // Parry Right
    if (degrees >= -90.f && degrees <= -30.f) return 24; // Parry Rgt Dn
    if (degrees > -150.f && degrees < -90.f) return 23;  // Parry Left Dn
    return 20;                                           // Parry Left
}

} // namespace fp::guard
