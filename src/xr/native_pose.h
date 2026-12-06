#pragma once
#include "math.h"

namespace fp::xr {
// ExCamera's camera layout: right, up and back axes followed by the origin, in game units.
using NativePose = std::array<float, 12>;

enum class RigidIssue { none, nonFinite, nonRigid, reflected };

inline RigidIssue checkRigid(const NativePose& pose) {
    for (float value : pose)
        if (!std::isfinite(value)) return RigidIssue::nonFinite;
    for (int axis = 0; axis < 3; ++axis)
        for (int other = 0; other < 3; ++other) {
            float d = 0;
            for (int k = 0; k < 3; ++k) d += pose[axis * 3 + k] * pose[other * 3 + k];
            if (std::abs(d - (axis == other ? 1.f : 0.f)) > .001f) return RigidIssue::nonRigid;
        }
    const float determinant = pose[0] * (pose[4] * pose[8] - pose[5] * pose[7]) -
                              pose[1] * (pose[3] * pose[8] - pose[5] * pose[6]) +
                              pose[2] * (pose[3] * pose[7] - pose[4] * pose[6]);
    if (determinant < .999f) return RigidIssue::reflected;
    return RigidIssue::none;
}

inline void requireRigid(const NativePose& pose) {
    switch (checkRigid(pose)) {
    case RigidIssue::nonFinite: throw std::runtime_error("invalid native pose");
    case RigidIssue::nonRigid: throw std::runtime_error("nonrigid native pose");
    case RigidIssue::reflected: throw std::runtime_error("reflected native pose");
    case RigidIssue::none: break;
    }
}
// Composes a calibrated tracked pose (metres) onto a native anchor. The anchor must be the
// locomotion frame, never the animated head, or real and animated rotation would multiply.
inline bool tryNativeEye(const NativePose& anchor, XrPosef relative, float unitsPerMetre, NativePose& out) {
    if (checkRigid(anchor) != RigidIssue::none || !valid(relative) || !std::isfinite(unitsPerMetre) || unitsPerMetre <= 0)
        return false;
    const auto matrix = poseMatrix(relative);
    out = {};
    for (int axis = 0; axis < 3; ++axis)
        for (int k = 0; k < 3; ++k)
            for (int local = 0; local < 3; ++local) out[axis * 3 + k] += anchor[local * 3 + k] * matrix[axis * 4 + local];
    const float position[3] = {relative.position.x, relative.position.y, relative.position.z};
    for (int k = 0; k < 3; ++k) {
        out[9 + k] = anchor[9 + k];
        for (int local = 0; local < 3; ++local) out[9 + k] += anchor[local * 3 + k] * position[local] * unitsPerMetre;
    }
    for (float value : out)
        if (!std::isfinite(value)) return false;
    return true;
}
inline NativePose nativeEye(const NativePose& anchor, XrPosef relative, float unitsPerMetre) {
    requireRigid(anchor);
    if (!valid(relative) || !std::isfinite(unitsPerMetre) || unitsPerMetre <= 0) throw std::runtime_error("invalid native eye");
    NativePose out{};
    if (!tryNativeEye(anchor, relative, unitsPerMetre, out)) throw std::runtime_error("unrepresentable native eye");
    return out;
}
inline bool tryNativeItemPose(XrPosef pose, NativePose& out, float unitsPerMetre = 100) {
    return tryNativeEye({1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, pose, unitsPerMetre, out);
}
inline NativePose nativeItemPose(XrPosef pose, float unitsPerMetre = 100) {
    return nativeEye({1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, pose, unitsPerMetre);
}
inline XrPosef convertRigidPoseMetres(const NativePose& native, float unitsPerMetre) {
    const float m00 = native[0], m11 = native[4], m22 = native[8], trace = m00 + m11 + m22;
    XrQuaternionf q{};
    if (trace > 0) {
        const float s = 2 * std::sqrt(trace + 1);
        q = {(native[5] - native[7]) / s, (native[6] - native[2]) / s, (native[1] - native[3]) / s, s * .25f};
    } else if (m00 > m11 && m00 > m22) {
        const float s = 2 * std::sqrt(1 + m00 - m11 - m22);
        q = {s * .25f, (native[3] + native[1]) / s, (native[6] + native[2]) / s, (native[5] - native[7]) / s};
    } else if (m11 > m22) {
        const float s = 2 * std::sqrt(1 + m11 - m00 - m22);
        q = {(native[3] + native[1]) / s, s * .25f, (native[7] + native[5]) / s, (native[6] - native[2]) / s};
    } else {
        const float s = 2 * std::sqrt(1 + m22 - m00 - m11);
        q = {(native[6] + native[2]) / s, (native[7] + native[5]) / s, s * .25f, (native[1] - native[3]) / s};
    }
    const float inverse = 1 / unitsPerMetre;
    return {q, {native[9] * inverse, native[10] * inverse, native[11] * inverse}};
}
inline bool tryNativePoseMetres(const NativePose& native, XrPosef& out, float unitsPerMetre = 100) {
    if (checkRigid(native) != RigidIssue::none || !std::isfinite(unitsPerMetre) || unitsPerMetre <= 0) return false;
    out = convertRigidPoseMetres(native, unitsPerMetre);
    return valid(out);
}
// Soft-body Verlet tetrahedron poses (bodyPart::pose +0x2A0) stretch and shear slightly under contact/motor load.
// Accept finite right-handed frames with sane axis lengths via Gram-Schmidt orthonormalization without throwing.
inline bool tryOrthonormalPoseMetres(const NativePose& native, XrPosef& out, float unitsPerMetre = 100) noexcept {
    if (!std::isfinite(unitsPerMetre) || unitsPerMetre <= 0) return false;
    for (float value : native)
        if (!std::isfinite(value)) return false;
    auto rowLen = [&](int r) {
        const float* a = &native[r * 3];
        return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    };
    const float l0 = rowLen(0), l1 = rowLen(1), l2 = rowLen(2);
    if (l0 < 0.25f || l0 > 4.f || l1 < 0.25f || l1 > 4.f || l2 < 0.25f || l2 > 4.f) return false;
    const float det = native[0] * (native[4] * native[8] - native[5] * native[7]) -
                      native[1] * (native[3] * native[8] - native[5] * native[6]) +
                      native[2] * (native[3] * native[7] - native[4] * native[6]);
    if (!(det > 0.15f)) return false;
    NativePose ortho{};
    for (int k = 0; k < 3; ++k) ortho[k] = native[k] / l0;
    const float d01 = ortho[0] * native[3] + ortho[1] * native[4] + ortho[2] * native[5];
    for (int k = 0; k < 3; ++k) ortho[3 + k] = native[3 + k] - d01 * ortho[k];
    const float u1 = std::sqrt(ortho[3] * ortho[3] + ortho[4] * ortho[4] + ortho[5] * ortho[5]);
    if (!(u1 > 0.15f)) return false;
    for (int k = 0; k < 3; ++k) ortho[3 + k] /= u1;
    ortho[6] = ortho[1] * ortho[5] - ortho[2] * ortho[4];
    ortho[7] = ortho[2] * ortho[3] - ortho[0] * ortho[5];
    ortho[8] = ortho[0] * ortho[4] - ortho[1] * ortho[3];
    for (int k = 9; k < 12; ++k) ortho[k] = native[k];
    out = convertRigidPoseMetres(ortho, unitsPerMetre);
    return valid(out);
}
inline XrPosef nativePoseMetres(const NativePose& native, float unitsPerMetre = 100) {
    requireRigid(native);
    return convertRigidPoseMetres(native, unitsPerMetre);
}
}
