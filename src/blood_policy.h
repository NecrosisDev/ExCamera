#pragma once
// Pure policies for weapon-blood drying, sticky wound/droplet selection, and camera depth precision.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "blood_fluid.h"

namespace fp::blood {

// Exanima's stain pass (0x100820) draws weapon blood as sqrt(amount) and hard-skips at amount <= 0.01
// (10% visible blade stain). Linear subtraction drained light hits below 0.01 in ~2s and snapped that
// 10% stain off in 1 frame. Instead:
//  - Swing cast-off sheds a proportional share of wet excess blood quickly as swings fling drops off.
//  - Passive dripping tapers proportionally and settles onto a thin residual trace (0.0115 > 0.01) so
//    idle blades never pop off at the 0.01 cliff on their own.
//  - drainPerDrop <= 0 preserves never-drying weapon blood when [Wounds] BladeDrainPerDrop=0.
inline constexpr float nativeStainCutoff = 0.01f;
inline constexpr float passiveResidualFloor = 0.38f;
inline constexpr float castOffResidualFloor = 0.26f;

inline float drainWeaponAmount(float amount, float drainPerDrop, int drops, bool castOff) noexcept {
    if (!std::isfinite(amount) || !(amount > 0.f)) return 0.f;
    amount = std::clamp(amount, 0.f, 1.f);
    if (!std::isfinite(drainPerDrop) || !(drainPerDrop > 0.f) || drops <= 0) return amount;

    const int n = (std::min)(drops, 16);
    if (castOff) {
        // Vigorous swings fling off wet excess blood above castOffResidualFloor while keeping a vivid
        // battle-stained coat on the blade throughout the fight instead of stripping it clean in one swing.
        if (amount <= castOffResidualFloor) return amount;
        const float excess = amount - castOffResidualFloor;
        const float keep = 1.f - std::clamp(drainPerDrop * 2.2f, 0.005f, 0.12f);
        return std::clamp(castOffResidualFloor + excess * std::pow(keep, float(n)), castOffResidualFloor, 1.f);
    }

    if (amount <= passiveResidualFloor) return amount;
    const float excess = amount - passiveResidualFloor;
    const float keep = 1.f - std::clamp(drainPerDrop * 1.6f, 0.003f, 0.08f);
    return std::clamp(passiveResidualFloor + excess * std::pow(keep, float(n)), passiveResidualFloor, 1.f);
}

// Expands a screen-space bounding box helper input for an airborne falling droplet (centre + velocity streak).
inline void airDropBoundsSphere(const float fA[4], const float fB[4], float centreOut[3], float& radiusOut) noexcept {
    // Shader fallAt stretches each bead from A.xyz - 0.012 * B.xyz to A.xyz with radius A.w.
    const float sx = fB[0] * 0.006f, sy = fB[1] * 0.006f, sz = fB[2] * 0.006f;
    centreOut[0] = fA[0] - sx;
    centreOut[1] = fA[1] - sy;
    centreOut[2] = fA[2] - sz;
    const float halfStreak = std::sqrt(sx * sx + sy * sy + sz * sz);
    radiusOut = (std::max)(fA[3], 0.3f) + halfStreak + 2.5f;
}

// Third-person camera sits ~1-3 m behind the head, so keeping First Person's 2.97 cm near plane wastes
// ~6x-10x of 24-bit depth buffer precision on character armour and weapon blood decals. Scale near up to
// 18 cm in Third Person while always staying <= 9% of actual camera-to-head distance so tight pull-ins never clip.
inline float cameraNearPlane(int mode, float fpNearCm, float cameraToHeadCm) noexcept {
    if (!std::isfinite(fpNearCm) || fpNearCm <= 0.1f) fpNearCm = 2.97f;
    if (mode != 1 || !std::isfinite(cameraToHeadCm) || cameraToHeadCm <= fpNearCm * 12.f) return fpNearCm;
    return std::clamp(cameraToHeadCm * 0.085f, fpNearCm, 18.f);
}

struct WeaponBox {
    float centre[3]{0.f, 35.f, 0.f};
    float half[3]{4.f, 35.f, 4.f};
    int longAxis = 1; // Exanima weapon meshes align shaft/blade length along local +Y (0x1006FC)
};

inline WeaponBox resolveWeaponBox(const float* rawCentre, const float* rawHalf) noexcept {
    WeaponBox b{};
    if (rawCentre && rawHalf) {
        bool ok = true;
        for (int a = 0; a < 3; ++a)
            ok = ok && std::isfinite(rawCentre[a]) && std::isfinite(rawHalf[a]) && rawHalf[a] > 0.15f && rawHalf[a] < 260.f;
        if (ok) {
            for (int a = 0; a < 3; ++a) {
                b.centre[a] = rawCentre[a];
                b.half[a] = rawHalf[a];
            }
        }
    }
    b.longAxis = (b.half[0] >= b.half[1] && b.half[0] >= b.half[2]) ? 0 : (b.half[2] > b.half[1] ? 2 : 1);
    return b;
}

inline void clampSpotToWeaponBox(const WeaponBox& box, float local[3]) noexcept {
    for (int a = 0; a < 3; ++a) {
        if (!std::isfinite(local[a])) local[a] = box.centre[a];
        local[a] = std::clamp(local[a], box.centre[a] - box.half[a], box.centre[a] + box.half[a]);
    }
}

// Picks a drip/cast-off point on the bloody distal blade section (never {0,0,0} at the hand grip) when no
// local hit spot was recorded on this mesh node yet.
inline void seedWeaponStainSpot(const WeaponBox& box, const float wpose[12], float mass, float outLocal[3]) noexcept {
    const int L = box.longAxis;
    float tip[3] = {box.centre[0], box.centre[1], box.centre[2]};
    float base[3] = {box.centre[0], box.centre[1], box.centre[2]};
    const float span = std::clamp(mass, 0.15f, 1.f);
    tip[L] = box.centre[L] + 0.85f * box.half[L];
    base[L] = box.centre[L] + (0.85f - 0.65f * span) * box.half[L];
    const float tipY = wpose[10] + tip[0] * wpose[1] + tip[1] * wpose[4] + tip[2] * wpose[7];
    const float baseY = wpose[10] + base[0] * wpose[1] + base[1] * wpose[4] + base[2] * wpose[7];
    const float* pick = (tipY <= baseY) ? tip : base;
    for (int a = 0; a < 3; ++a) outLocal[a] = pick[a];
}

inline void weaponTipWorld(const WeaponBox& box, const float wpose[12], float outWorld[3]) noexcept {
    float tip[3] = {box.centre[0], box.centre[1], box.centre[2]};
    tip[box.longAxis] += 0.85f * box.half[box.longAxis];
    for (int i = 0; i < 3; ++i)
        outWorld[i] = wpose[9 + i] + tip[0] * wpose[i] + tip[1] * wpose[3 + i] + tip[2] * wpose[6 + i];
}

// Builds a deterministic camera-independent tangent orthogonal to `normal` (or arbitrary unit 3D direction when `normal == 0`).
inline void finalizeTangentBasis(const float normal[3], float alongInOut[3], float seed) noexcept {
    const float nSq = normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2];
    if (nSq > 0.25f) {
        float dotNA = 0.f;
        for (int i = 0; i < 3; ++i) {
            if (!std::isfinite(alongInOut[i])) alongInOut[i] = 0.f;
            dotNA += alongInOut[i] * normal[i];
        }
        const float t[3] = {alongInOut[0] - normal[0] * dotNA,
                            alongInOut[1] - normal[1] * dotNA,
                            alongInOut[2] - normal[2] * dotNA};
        const float tSq = t[0] * t[0] + t[1] * t[1] + t[2] * t[2];
        if (std::isfinite(tSq) && tSq > 6.4e-3f) {
            const float inv = 1.f / std::sqrt(tSq);
            for (int i = 0; i < 3; ++i) alongInOut[i] = t[i] * inv;
            return;
        }
        const float ref[3] = {std::fabs(normal[1]) < 0.9f ? 0.f : 1.f,
                              std::fabs(normal[1]) < 0.9f ? 1.f : 0.f, 0.f};
        float u[3] = {normal[1] * ref[2] - normal[2] * ref[1],
                      normal[2] * ref[0] - normal[0] * ref[2],
                      normal[0] * ref[1] - normal[1] * ref[0]};
        const float uLen = std::sqrt((std::max)(u[0] * u[0] + u[1] * u[1] + u[2] * u[2], 1e-8f));
        for (float& c : u) c /= uLen;
        const float v[3] = {normal[1] * u[2] - normal[2] * u[1],
                            normal[2] * u[0] - normal[0] * u[2],
                            normal[0] * u[1] - normal[1] * u[0]};
        const float ang = (std::isfinite(seed) ? seed : 0.f) * 6.2831853f;
        const float ca = std::cos(ang), sa = std::sin(ang);
        for (int i = 0; i < 3; ++i) alongInOut[i] = u[i] * ca + v[i] * sa;
        return;
    }
    // Two-sided surface (`normal == {0,0,0}`, e.g. thin weapon blade): keep unit 3D swing direction in part-local space.
    float aSq = 0.f;
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(alongInOut[i])) alongInOut[i] = 0.f;
        aSq += alongInOut[i] * alongInOut[i];
    }
    if (aSq > 1e-5f) {
        const float inv = 1.f / std::sqrt(aSq);
        for (int i = 0; i < 3; ++i) alongInOut[i] *= inv;
    } else {
        const float ang = (std::isfinite(seed) ? seed : 0.f) * 6.2831853f;
        alongInOut[0] = std::cos(ang);
        alongInOut[1] = 0.35f * std::sin(ang);
        alongInOut[2] = std::sin(ang);
        const float inv = 1.f / std::sqrt(alongInOut[0] * alongInOut[0] + alongInOut[1] * alongInOut[1] + alongInOut[2] * alongInOut[2]);
        for (int i = 0; i < 3; ++i) alongInOut[i] *= inv;
    }
}

// Builds a radial cylinder outward normal in limb-local space relative to the limb's actual tetrahedron bone segment
// (never assuming {0,0,0} joint pivot is the limb centre, which tilted wrist/ankle/shoulder normals 80° along the bone!).
inline void computeLimbRadialBasis(const float local[3],
                                   const float (*tetraLocal)[3],
                                   float normalOut[3],
                                   float alongInOut[3],
                                   float seed) noexcept {
    if (tetraLocal) {
        float centroid[3]{};
        bool finite = true;
        for (int k = 0; k < 4; ++k)
            for (int a = 0; a < 3; ++a) {
                finite = finite && std::isfinite(tetraLocal[k][a]);
                centroid[a] += tetraLocal[k][a] * 0.25f;
            }
        if (finite) {
            int bi = 0, bk = 1;
            float bestSq = 0.f;
            for (int i = 0; i < 4; ++i) {
                for (int k = i + 1; k < 4; ++k) {
                    const float dx = tetraLocal[k][0] - tetraLocal[i][0];
                    const float dy = tetraLocal[k][1] - tetraLocal[i][1];
                    const float dz = tetraLocal[k][2] - tetraLocal[i][2];
                    const float sq = dx * dx + dy * dy + dz * dz;
                    if (sq > bestSq) { bestSq = sq; bi = i; bk = k; }
                }
            }
            float rad[3] = {local[0] - centroid[0], local[1] - centroid[1], local[2] - centroid[2]};
            if (bestSq > 16.f) {
                const float ax[3] = {tetraLocal[bk][0] - tetraLocal[bi][0],
                                     tetraLocal[bk][1] - tetraLocal[bi][1],
                                     tetraLocal[bk][2] - tetraLocal[bi][2]};
                const float tSeg = std::clamp(((local[0] - tetraLocal[bi][0]) * ax[0] +
                                               (local[1] - tetraLocal[bi][1]) * ax[1] +
                                               (local[2] - tetraLocal[bi][2]) * ax[2]) / bestSq, 0.12f, 0.88f);
                const float onAxis[3] = {tetraLocal[bi][0] + ax[0] * tSeg,
                                         tetraLocal[bi][1] + ax[1] * tSeg,
                                         tetraLocal[bi][2] + ax[2] * tSeg};
                const float cyl[3] = {local[0] - onAxis[0], local[1] - onAxis[1], local[2] - onAxis[2]};
                const float cylSq = cyl[0] * cyl[0] + cyl[1] * cyl[1] + cyl[2] * cyl[2];
                if (cylSq > 0.25f) {
                    rad[0] = cyl[0]; rad[1] = cyl[1]; rad[2] = cyl[2];
                }
            }
            const float rSq = rad[0] * rad[0] + rad[1] * rad[1] + rad[2] * rad[2];
            if (rSq > 1e-4f) {
                const float inv = 1.f / std::sqrt(rSq);
                for (int i = 0; i < 3; ++i) normalOut[i] = rad[i] * inv;
                finalizeTangentBasis(normalOut, alongInOut, seed);
                return;
            }
        }
    }
    float nSq = 0.f;
    for (int i = 0; i < 3; ++i) nSq += std::isfinite(local[i]) ? local[i] * local[i] : 0.f;
    if (nSq > 1e-4f) {
        const float inv = 1.f / std::sqrt(nSq);
        for (int i = 0; i < 3; ++i) normalOut[i] = local[i] * inv;
    } else {
        normalOut[0] = 0.f; normalOut[1] = 0.f; normalOut[2] = 1.f;
    }
    finalizeTangentBasis(normalOut, alongInOut, seed);
}

inline void stabilizeWoundBasis(const float local[3], float normalOut[3], float alongInOut[3], float seed) noexcept {
    computeLimbRadialBasis(local, nullptr, normalOut, alongInOut, seed);
}

// Outward hemisphere normal for non-character rigid bodies (doors, crates, tables, barrels, shields) facing the striker,
// or two-sided `{0,0,0}` on thin weapon blades so battle scratches appear on both bevels regardless of wrist roll.
inline void computeSurfaceImpactBasis(const float toStrikerLocal[3],
                                      const float negStrikeDirLocal[3],
                                      bool twoSidedBlade,
                                      float normalOut[3],
                                      float alongInOut[3],
                                      float seed) noexcept {
    if (twoSidedBlade) {
        normalOut[0] = normalOut[1] = normalOut[2] = 0.f;
        finalizeTangentBasis(normalOut, alongInOut, seed);
        return;
    }
    const float* src = nullptr;
    float sSq = 0.f;
    if (toStrikerLocal) {
        const float sq = toStrikerLocal[0] * toStrikerLocal[0] + toStrikerLocal[1] * toStrikerLocal[1] + toStrikerLocal[2] * toStrikerLocal[2];
        if (std::isfinite(sq) && sq > 1e-4f) { src = toStrikerLocal; sSq = sq; }
    }
    if (!src && negStrikeDirLocal) {
        const float sq = negStrikeDirLocal[0] * negStrikeDirLocal[0] + negStrikeDirLocal[1] * negStrikeDirLocal[1] + negStrikeDirLocal[2] * negStrikeDirLocal[2];
        if (std::isfinite(sq) && sq > 1e-4f) { src = negStrikeDirLocal; sSq = sq; }
    }
    if (src) {
        const float inv = 1.f / std::sqrt(sSq);
        for (int i = 0; i < 3; ++i) normalOut[i] = src[i] * inv;
    } else {
        normalOut[0] = normalOut[1] = normalOut[2] = 0.f;
    }
    finalizeTangentBasis(normalOut, alongInOut, seed);
}

// Infers cloth (1), leather (8), or metal (12) coverage from bodyPart::armour / armourOuter when per-texel replay ids are off.
inline uint8_t classifyPartGarmentMaterial(const float* underArmour, const float* outerArmour) noexcept {
    float sum = 0.f, hard = 0.f;
    if (underArmour) {
        for (int i = 0; i < 6; ++i)
            if (std::isfinite(underArmour[i]) && underArmour[i] > 0.f) sum += underArmour[i];
    }
    if (outerArmour) {
        for (int i = 0; i < 6; ++i)
            if (std::isfinite(outerArmour[i]) && outerArmour[i] > 0.f) sum += outerArmour[i];
        if (std::isfinite(outerArmour[0])) hard = (std::max)(hard, outerArmour[0]);
        if (std::isfinite(outerArmour[4])) hard = (std::max)(hard, outerArmour[4]);
    }
    if (hard >= 0.35f) return 12;                  // plate/chain metal
    if (sum >= 0.38f && hard >= 0.12f) return 8;   // heavy leather / cured hide / brigandine backing
    if (sum > 0.005f) return 1;                    // cloth / linen / padded gambeson
    return 0;                                      // bare skin
}

// Power-law droplet size, streak elongation, film thickness, and camera-invariant 6-bit seed/3-bit streak class
// so spatters span fine mist specks (0.35 cm), medium splashes, long whip-lash streaks, and heavy globs (~5.8 cm).
inline void sampleSpatterProfile(uint32_t salt,
                                 float speedCmPerSec,
                                 bool directional,
                                 float& acrossOut,
                                 float& alongOut,
                                 float& thicknessOut,
                                 uint8_t& streakClassOut,
                                 uint8_t& seed6Out) noexcept {
    const uint32_t h0 = salt * 747796405u + 2891336453u;
    const uint32_t h1 = (h0 ^ (h0 >> 13)) * 1597334677u;
    const uint32_t h2 = (h1 ^ (h1 >> 15)) * 2246822519u;
    const float u0 = float(h0 & 0xFFFFu) / 65535.f;
    const float u1 = float(h1 & 0xFFFFu) / 65535.f;
    const float u2 = float(h2 & 0xFFFFu) / 65535.f;

    acrossOut = 0.35f + 4.45f * (u0 * u0) + (u0 > 0.86f ? (u0 - 0.86f) * 7.0f : 0.f);
    if (!directional) {
        const float ecc = 1.0f + 0.75f * (u1 * u1);
        alongOut = acrossOut * ecc;
        streakClassOut = uint8_t(std::clamp(int(u1 * 3.f), 0, 2));
    } else {
        const float spd = std::isfinite(speedCmPerSec) ? std::clamp(speedCmPerSec / 900.f, 0.18f, 1.5f) : 0.5f;
        const float aspect = 1.12f + (0.35f + 11.2f * (u1 * u1)) * spd;
        alongOut = std::clamp(acrossOut * aspect, acrossOut, 38.f);
        streakClassOut = uint8_t(std::clamp(int(std::lround((aspect - 1.f) * 0.62f)), 0, 7));
    }
    thicknessOut = std::clamp(0.24f + 0.50f * u2 + 0.18f * u0, 0.20f, 0.94f);
    seed6Out = uint8_t((h2 >> 18) & 63u);
}

// Lossless 23-bit IEEE-754 float packing for dripA[j].w (exact integer < 2^23, negative when wallHit):
// bits [0..6] dry (0..127), [7..13] radius tenths of cm (1..127), [14..19] camera-invariant seed (0..63),
// [20..22] streak class (0..7).
inline float packDripWord(float radiusCm, float dry01, uint8_t seed6, uint8_t streakClass, bool wallHit) noexcept {
    const uint32_t dry7 = uint32_t(std::clamp(int(std::lround((std::isfinite(dry01) ? dry01 : 0.f) * 127.f)), 0, 127));
    const uint32_t rad7 = uint32_t(std::clamp(int(std::lround((std::isfinite(radiusCm) ? radiusCm : 1.f) * 10.f)), 1, 127));
    const uint32_t s6 = uint32_t(seed6 & 63u);
    const uint32_t st3 = uint32_t(streakClass & 7u);
    const uint32_t packed = dry7 | (rad7 << 7) | (s6 << 14) | (st3 << 20);
    return wallHit ? -float(packed) : float(packed);
}

inline void unpackDripWord(float w, bool& wallHitOut, float& radiusCmOut, float& dry01Out,
                           uint8_t& seed6Out, uint8_t& streakClassOut) noexcept {
    wallHitOut = w < 0.f;
    const float mag = std::isfinite(w) ? std::fabs(w) : 128.f;
    const uint32_t packed = uint32_t(std::clamp(mag, 128.f, 8388607.f));
    dry01Out = float(packed & 127u) / 127.f;
    radiusCmOut = float((packed >> 7) & 127u) * 0.1f;
    seed6Out = uint8_t((packed >> 14) & 63u);
    streakClassOut = uint8_t((packed >> 20) & 7u);
}

// Admits centrifugal cast-off from bloody blades during attack swings, fast held flourishes, and thrown/flung loose weapons.
inline bool shouldEmitWeaponCastOff(bool attacking, bool heldByCharacter, float tipSpeedCmPerSec,
                                    float flatSpeedCmPerSec, float cooldownSec) noexcept {
    if (!(cooldownSec <= 0.f) || !std::isfinite(tipSpeedCmPerSec) || !std::isfinite(flatSpeedCmPerSec)) return false;
    if (attacking) return tipSpeedCmPerSec > 235.f && flatSpeedCmPerSec > 70.f;
    if (!heldByCharacter) return tipSpeedCmPerSec > 235.f && flatSpeedCmPerSec > 60.f;
    return tipSpeedCmPerSec > 370.f && flatSpeedCmPerSec > 115.f;
}

// Builds a ballistic cast-off ray up to ~4.2 m along the blade tip's tangent so nearby walls and characters catch spray.
inline void buildCastOffTrajectory(const float start[3], const float vel[3], float speed, uint32_t salt, int index,
                                   float outEnd[3], float& outFlightSec) noexcept {
    const float invSpd = speed > 1e-3f ? 1.f / speed : 0.f;
    const float dir[3] = {vel[0] * invSpd, vel[1] * invSpd, vel[2] * invSpd};
    const float flat = std::sqrt(vel[0] * vel[0] + vel[2] * vel[2]);
    const float sideX = flat > 1e-3f ? -vel[2] / flat : 1.f;
    const float sideZ = flat > 1e-3f ? vel[0] / flat : 0.f;

    const uint32_t h = (salt + uint32_t(index) * 2246822519u) * 3266489917u;
    const float uReach = float(h & 255u) / 255.f;
    const float uSide = float((h >> 8) & 255u) / 255.f - 0.5f;
    const float uElev = float((h >> 16) & 255u) / 255.f - 0.35f;

    const float clamped = std::clamp(speed, 235.f, 1650.f);
    const float reach = (105.f + clamped * 0.21f) * (0.42f + 0.84f * uReach);
    outFlightSec = std::clamp(reach / (std::max)(clamped * 0.85f, 260.f), 0.10f, 0.48f);
    const float spread = uSide * (16.f + 0.09f * reach);
    const float gravDrop = 0.5f * 981.f * outFlightSec * outFlightSec * 0.35f;

    outEnd[0] = start[0] + dir[0] * reach + sideX * spread;
    outEnd[1] = start[1] + dir[1] * reach * 0.65f + uElev * 22.f - gravDrop;
    outEnd[2] = start[2] + dir[2] * reach + sideZ * spread;
}

// Tests whether a flung blood segment [start, start + (end - start) * maxFraction] intersects a character body-part sphere.
inline bool segmentHitsBodySphere(const float start[3], const float end[3], const float partCenter[3],
                                  float partRadius, float maxFraction, float& hitFractionOut,
                                  float hitPointOut[3]) noexcept {
    if (!(partRadius > 0.5f) || !(maxFraction > 0.02f)) return false;
    const float seg[3] = {end[0] - start[0], end[1] - start[1], end[2] - start[2]};
    const float segSq = seg[0] * seg[0] + seg[1] * seg[1] + seg[2] * seg[2];
    if (!std::isfinite(segSq) || segSq < 16.f) return false;
    const float rel[3] = {partCenter[0] - start[0], partCenter[1] - start[1], partCenter[2] - start[2]};
    const float tClosest = std::clamp((rel[0] * seg[0] + rel[1] * seg[1] + rel[2] * seg[2]) / segSq, 0.02f, maxFraction);
    const float nearPt[3] = {start[0] + seg[0] * tClosest, start[1] + seg[1] * tClosest, start[2] + seg[2] * tClosest};
    const float off[3] = {nearPt[0] - partCenter[0], nearPt[1] - partCenter[1], nearPt[2] - partCenter[2]};
    const float dSq = off[0] * off[0] + off[1] * off[1] + off[2] * off[2];
    if (!std::isfinite(dSq) || dSq > partRadius * partRadius) return false;

    hitFractionOut = tClosest;
    const float d = std::sqrt(dSq);
    const float shell = partRadius * 0.78f;
    if (d > 1e-3f) {
        const float s = shell / d;
        for (int i = 0; i < 3; ++i) hitPointOut[i] = partCenter[i] + off[i] * s;
    } else {
        const float invLen = 1.f / std::sqrt(segSq);
        for (int i = 0; i < 3; ++i) hitPointOut[i] = partCenter[i] - seg[i] * invLen * shell;
    }
    return true;
}

// Packs the 40-bit mask of non-object replay slots (held items + character apparel, excluding static world props)
// into two exact 20-bit floats for woundShader so world-space wall/prop drips paint crates/doors/walls while skipping characters.
inline void nonObjectSlotMaskPair(uint64_t nonObjectSlots, bool maskValid, float& low20Out, float& high20Out) noexcept {
    if (!maskValid) {
        low20Out = -1.f;
        high20Out = 0.f;
        return;
    }
    low20Out = float(nonObjectSlots & 0xFFFFFu);
    high20Out = float((nonObjectSlots >> 20) & 0xFFFFFu);
}

// Exanima bodyPart::index parts where bone sits close beneath skin/periosteum (skull, ribs, clavicles, shins, forearms, hands, feet),
// allowing severe cleaves (severity > 0.74) to reveal a recessed wet bone glint; deep soft parts (belly=7, thighs=1,4) stay muscle-only.
inline bool isShallowBonePart(int partIndex) noexcept {
    switch (partIndex) {
    case 2: case 3:   // right shin, foot
    case 5: case 6:   // left shin, foot
    case 8: case 9:   // ribcage/sternum, head/skull
    case 10: case 12: // right shoulder/clavicle, forearm
    case 13: case 15: // left shoulder/clavicle, forearm
    case 16: case 17: // right hand, left hand
        return true;
    default:
        return false;
    }
}

// Maps Exanima's 0x159700 damage (`0.1 * recoverable + 0.2 * permanent` over `healthMax`) onto [0.24 .. 1.00] with concave
// response so glancing nicks stay narrow (~0.30), solid slashes expose muscle (~0.55-0.70), and heavy cleaves gape open (>= 0.76).
inline float computeHitSeverity(float recoverable, float permanent, float healthMax) noexcept {
    const float rec = (std::isfinite(recoverable) && recoverable > 0.f) ? recoverable : 0.f;
    const float perm = (std::isfinite(permanent) && permanent > 0.f) ? permanent : 0.f;
    const float hMax = (std::isfinite(healthMax) && healthMax >= 0.05f) ? healthMax : 1.f;
    const float taken = std::clamp((0.1f * rec + 0.2f * perm) / hMax, 0.f, 1.f);
    return std::clamp(0.24f + 0.76f * std::pow(taken, 0.70f), 0.24f, 1.0f);
}

// Blunt impacts on an unhelmeted head (`partIndex == 9`, `outerMaterialId == 0`) split cranial skin (brow/nose/lip)
// when delivered with solid force, adding a wet laceration trickle over the contusion.
inline bool shouldSplitHeadSkin(int partIndex,
                                uint8_t outerMaterialId,
                                uint8_t woundKind,
                                float recoverable,
                                float permanent) noexcept {
    if (partIndex != 9 || outerMaterialId != 0 || woundKind != 2 /*woundCrush*/) return false;
    const float rec = std::isfinite(recoverable) ? recoverable : 0.f;
    const float perm = std::isfinite(permanent) ? permanent : 0.f;
    return perm >= 0.005f || rec >= 1.35f;
}

// Builds a close-quarters melee back-spatter ray from `hitPoint` toward an attacker limb/chest point (`<= 235 cm` reach)
// so landing heavy cuts/thrusts up close flecks the striker's knuckles, weapon forearm, and gambeson/face.
inline bool buildAttackerBackSpatterRay(const float hitPoint[3],
                                        const float attackerTarget[3],
                                        float permanentDamage,
                                        uint32_t salt,
                                        int rayIdx,
                                        float endOut[3],
                                        float dirOut[3],
                                        float& acrossOut,
                                        float& alongOut) noexcept {
    if (!hitPoint || !attackerTarget || !endOut || !dirOut) return false;
    if (!(permanentDamage >= 0.015f) ||
        !std::isfinite(hitPoint[0] + hitPoint[1] + hitPoint[2] + attackerTarget[0] + attackerTarget[1] + attackerTarget[2]))
        return false;
    const float dx = attackerTarget[0] - hitPoint[0];
    const float dy = attackerTarget[1] - hitPoint[1];
    const float dz = attackerTarget[2] - hitPoint[2];
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!(dist > 8.f && dist <= 235.f)) return false;

    const uint32_t h = (salt + uint32_t(rayIdx + 1) * 2246822519u) * 3266489917u;
    const float jx = (float(h & 0xFFu) / 255.f - 0.5f) * 14.f;
    const float jy = (float((h >> 8) & 0xFFu) / 255.f - 0.5f) * 12.f;
    const float jz = (float((h >> 16) & 0xFFu) / 255.f - 0.5f) * 14.f;
    const float tx = dx + jx, ty = dy + jy, tz = dz + jz;
    const float tLen = std::sqrt(tx * tx + ty * ty + tz * tz);
    if (tLen < 4.f) return false;

    dirOut[0] = tx / tLen;
    dirOut[1] = ty / tLen;
    dirOut[2] = tz / tLen;
    // Extend 25 cm past the target center so segmentHitsBodySphere cleanly intersects the outer limb/torso shell:
    const float reach = tLen + 25.f;
    endOut[0] = hitPoint[0] + dirOut[0] * reach;
    endOut[1] = hitPoint[1] + dirOut[1] * reach;
    endOut[2] = hitPoint[2] + dirOut[2] * reach;

    const float intensity = std::clamp(permanentDamage * 2.2f, 0.25f, 1.0f);
    const float sizeVar = float((h >> 24) & 0xFFu) / 255.f;
    acrossOut = (0.75f + 1.65f * sizeVar) * (0.65f + 0.55f * intensity);
    alongOut = acrossOut * (1.55f + 1.85f * (1.f - dist / 260.f));
    return true;
}

// Anatomically fitted spatter hit-sphere radius (cm) so hands/feet & forearms place marks close to the skin/glove shell.
inline float spatterSphereRadiusForPart(int partIndex) noexcept {
    switch (partIndex) {
    case 0: case 7: case 8:   return 14.5f; // pelvis, belly, chest
    case 9:                   return 11.0f; // head
    case 1: case 4:
    case 10: case 11:
    case 13: case 14:         return 9.5f;  // thighs, shoulders, upper arms
    case 2: case 5:
    case 12: case 15:         return 6.0f;  // shins, forearms (tightened around narrow limb shell)
    case 3: case 6:
    case 16: case 17:         return 4.5f;  // feet, hands (tightened so wrist/knuckle spatters hug skin/gloves)
    default:                  return 9.5f;
    }
}

// Maps weapon physics-step contact velocity (cm/step; 159A60 threshold ~7.07, heavy ~21.2) onto [0.24 .. 0.96]
// for blocked armour blows, shield blocks, parried weapons, wooden doors/crates, and stone walls; < 0 when too slow.
// The slowest speed and the speed range are tuning values (blood_fluid.h: ImpactMinStep 2.8, ImpactSpanStep 18.5).
// At 83 steps a second they are 2.3 m/s and 17.7 m/s. The game's own blow needs 7.07 a step (5.9 m/s) to do damage,
// so a mark starts at 40% of the speed that hurts.
inline float computeKineticImpactSeverity(float stepSpeedCm) noexcept {
    const float least = tune(Tune::impactMinStep);
    if (!std::isfinite(stepSpeedCm) || stepSpeedCm < least) return -1.f;
    const float norm = std::clamp((stepSpeedCm - least) / tune(Tune::impactSpanStep), 0.f, 1.f);
    return std::clamp(0.24f + 0.72f * std::pow(norm, 0.75f), 0.24f, 0.96f);
}

// True when a weapon struck the floor and not a wall: the point is at shin height or lower below the striker's
// chest (85 cm; a standing chest is about 125 cm above the floor) and the weapon moved down at least as much as
// it moved sideways. The mark then faces up, and the shader draws it on the floor.
inline bool strikeIsOnFloor(const float point[3], const float strikerChest[3], const float direction[3]) noexcept {
    if (!point || !strikerChest || !direction) return false;
    if (!std::isfinite(point[1] + strikerChest[1] + direction[0] + direction[1] + direction[2])) return false;
    if (!(strikerChest[1] - point[1] >= 85.f)) return false;
    const float flat = std::sqrt(direction[0] * direction[0] + direction[2] * direction[2]);
    return direction[1] < 0.f && -direction[1] >= flat;
}

// Exact integer float32 packing of `materialId` (0..31; 26=stone/masonry), `shallowBone` (+32), and `bloodLoad`
// (0..1 -> 0..100 * 64; max 6463 << 2^24) for `woundM[i].x`, distinguishing bloody cuts from dry armour/shield/prop scratches!
inline float packWoundMaterialWord(uint8_t materialId, bool shallowBone, float bloodLoad) noexcept {
    const unsigned mat = unsigned(materialId) & 31u;
    const unsigned bone = shallowBone ? 32u : 0u;
    const float bClamp = std::isfinite(bloodLoad) ? std::clamp(bloodLoad, 0.f, 1.f) : 0.f;
    const unsigned bloodPct = unsigned(std::lround(bClamp * 100.f));
    return float(mat + bone + bloodPct * 64u);
}

inline void unpackWoundMaterialWord(float packed, uint8_t& materialIdOut, bool& shallowBoneOut, float& bloodLoadOut) noexcept {
    const unsigned word = (std::isfinite(packed) && packed > 0.f) ? unsigned(std::lround(packed)) : 0u;
    const unsigned rem = word & 63u;
    shallowBoneOut = (rem >= 32u);
    materialIdOut = uint8_t(rem & 31u);
    bloodLoadOut = std::clamp(float(word / 64u) * 0.01f, 0.f, 1.f);
}

// Per-(weaponPart, targetKey) contact debounce so one weapon swing against a door, crate, table, shield,
// parried blade, or static wall records one clean impact decal + blade nick instead of stacking per physics substep.
struct ImpactPairCooldown {
    uintptr_t weapon = 0;
    uintptr_t target = 0;
    uint64_t lastMs = 0;
};

template <size_t N>
inline bool acceptSurfaceContactPair(ImpactPairCooldown (&table)[N],
                                     uintptr_t weapon,
                                     uintptr_t target,
                                     uint64_t nowMs,
                                     uint64_t cooldownMs = 185ull) noexcept {
    if (!weapon) return false;
    size_t oldest = 0;
    for (size_t i = 0; i < N; ++i) {
        if (table[i].weapon == weapon && table[i].target == target) {
            if (nowMs >= table[i].lastMs && (nowMs - table[i].lastMs) < cooldownMs) return false;
            table[i].lastMs = nowMs;
            return true;
        }
        if (table[i].lastMs < table[oldest].lastMs) oldest = i;
    }
    table[oldest] = {weapon, target, nowMs};
    return true;
}

// Selects up to `shownLimit` wounds sorted by `effectiveSq`, capping secondary `isSpatter` marks at `maxSpatters`
// so close-up spatters on the player's own first-person hands/sleeves never evict enemy wounds or prop/wall/weapon marks!
struct ShownWoundOrderItem {
    float effectiveSq = 0.f;
    unsigned storeIndex = 0;
    bool isSpatter = false;
};

inline unsigned selectShownWoundIndices(ShownWoundOrderItem* items,
                                        unsigned itemCount,
                                        unsigned shownLimit,
                                        unsigned maxSpatters,
                                        unsigned* outStoreIndices) noexcept {
    if (!items || !outStoreIndices || !itemCount || !shownLimit) return 0;
    std::sort(items, items + itemCount, [](const ShownWoundOrderItem& a, const ShownWoundOrderItem& b) {
        return a.effectiveSq < b.effectiveSq;
    });
    unsigned picked = 0, spatters = 0;
    for (unsigned i = 0; i < itemCount && picked < shownLimit; ++i) {
        if (items[i].isSpatter) {
            if (spatters >= maxSpatters) continue;
            ++spatters;
        }
        outStoreIndices[picked++] = items[i].storeIndex;
    }
    return picked;
}

struct WoundSlotMeta {
    uint64_t born = 0;
    bool occupied = false;
    bool isSpatter = false;
    bool isSurfaceMark = false; // nonCharacter or worldStatic
};

// When a part is below its per-part cap, selects in priority order: (1) first empty slot, (2) oldest spatter,
// (3) oldest non-character/wall surface mark, (4) `ringNextInOut` fallback — so heavy prop/wall bashing never evicts live character wounds!
inline unsigned selectWoundReplacementSlot(const WoundSlotMeta* slots,
                                           unsigned limit,
                                           unsigned onPart,
                                           unsigned capOnPart,
                                           unsigned oldestSamePart,
                                           unsigned& ringNextInOut) noexcept {
    if (!slots || !limit) return 0;
    if (onPart >= capOnPart && oldestSamePart < limit) return oldestSamePart;
    unsigned oldestSpatter = limit, oldestSurface = limit;
    for (unsigned i = 0; i < limit; ++i) {
        if (!slots[i].occupied) return i;
        if (slots[i].isSpatter) {
            if (oldestSpatter == limit || slots[i].born < slots[oldestSpatter].born) oldestSpatter = i;
        } else if (slots[i].isSurfaceMark) {
            if (oldestSurface == limit || slots[i].born < slots[oldestSurface].born) oldestSurface = i;
        }
    }
    if (oldestSpatter < limit) return oldestSpatter;
    if (oldestSurface < limit) return oldestSurface;
    const unsigned pick = ringNextInOut % limit;
    ringNextInOut = (pick + 1) % limit;
    return pick;
}

} // namespace fp::blood
