#pragma once
// Engine-free: the marks that a strike sprays, a downed body's bleed-out, and the state of a fighter's contacts.
// (The floor blood itself is a liquid: blood_floor_field.h. The wet grid, the foot and drag stamps, and the pool
// stamps that were here are gone; commit a534009 has them.)
// Zero Windows/GL dependencies; all hot paths are noexcept, allocation-free, and O(1) per sample.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "blood_fluid.h"

namespace fp::blood {

enum SplatKind : uint8_t {
    splatDrop = 0,      // round/organic drop or sub-texel speck
    splatStreak = 1,    // directional flung/arterial teardrop streak
    splatPool = 2,      // multi-lobed organic downed/corpse pool
    splatFootprint = 3, // oriented boot-sole or bare-foot stamp (seed encodes left/right & shod/bare)
    splatSmear = 4,     // striated surface smear / corpse drag / combat pivot scuff
    splatMistFan = 5    // single-quad procedural cluster of 14-24 fine 2-6 mm mist specks
};

struct EmittedSplat {
    float at[3]{};
    float dir[3]{};
    float across = 1.f;
    float along = 1.f;
    float thickness = 0.3f;
    float seed = 0.f;
    uint8_t kind = splatDrop;
};

// Generates immediate strike spray: 1 procedural mist-fan splat (rendering 16-24 fine 2-6 mm specks in 1 GPU quad)
// plus 2-4 varied irregular mid-drops and 0-1 directional slash streak. Returns count written to `out` (<= 6).
inline unsigned buildImpactSpraySplats(const float hitWorld[3],
                                       const float strikeDirWorld[3],
                                       float floorY,
                                       float severity01,
                                       uint32_t salt,
                                       EmittedSplat out[6]) noexcept {
    if (!hitWorld || !out || !std::isfinite(hitWorld[0] + hitWorld[1] + hitWorld[2]) || !std::isfinite(floorY))
        return 0;
    const float sev = std::clamp(std::isfinite(severity01) ? severity01 : 0.4f, 0.15f, 1.f);
    float dx = strikeDirWorld && std::isfinite(strikeDirWorld[0]) ? strikeDirWorld[0] : 0.f;
    float dz = strikeDirWorld && std::isfinite(strikeDirWorld[2]) ? strikeDirWorld[2] : 0.f;
    const float flatLen = std::sqrt(dx * dx + dz * dz);
    if (flatLen > 0.05f) {
        dx /= flatLen;
        dz /= flatLen;
    } else {
        const float ang = float(salt & 0xFFFFu) * (6.2831853f / 65536.f);
        dx = std::cos(ang);
        dz = std::sin(ang);
    }

    unsigned n = 0;
    // 1. Atomized fine mist fan (18-32 cm wide x 26-48 cm along): 1 single GPU quad paints 16-24 2-6 mm crimson specks!
    {
        EmittedSplat& m = out[n++];
        const float fwd = 14.f + 22.f * sev;
        m.at[0] = hitWorld[0] + dx * fwd;
        m.at[1] = floorY + 2.f;
        m.at[2] = hitWorld[2] + dz * fwd;
        m.dir[0] = dx;
        m.dir[1] = 0.f;
        m.dir[2] = dz;
        m.across = 13.f + 12.f * sev;
        m.along = 20.f + 22.f * sev;
        m.thickness = 0.22f + 0.20f * sev; // translucent bright crimson specks
        m.seed = float((salt * 747796405u) & 0xFFFFu) / 65535.f;
        m.kind = splatMistFan;
    }

    // 2. 2..4 discrete irregular mid drops & 1 optional arterial slash streak
    const unsigned midCount = 2u + unsigned((salt >> 11) % 3u);
    for (unsigned k = 0; k < midCount && n < 5; ++k) {
        const uint32_t h0 = (salt + (k + 1u) * 1597334677u) * 2246822519u;
        const uint32_t h1 = (h0 ^ (h0 >> 13)) * 747796405u;
        const float u0 = float(h0 & 0xFFFFu) / 65535.f;
        const float u1 = float(h1 & 0xFFFFu) / 65535.f;
        const float spreadAng = (u0 - 0.5f) * 1.45f;
        const float ca = std::cos(spreadAng), sa = std::sin(spreadAng);
        const float fdx = dx * ca - dz * sa;
        const float fdz = dx * sa + dz * ca;
        const float dist = (8.f + 52.f * u1) * (0.55f + 0.55f * sev);

        EmittedSplat& s = out[n++];
        s.at[0] = hitWorld[0] + fdx * dist;
        s.at[1] = floorY + 2.f;
        s.at[2] = hitWorld[2] + fdz * dist;
        s.dir[0] = fdx;
        s.dir[1] = 0.f;
        s.dir[2] = fdz;
        // True sub-centimetre to medium radii: 0.22 cm (4.4 mm) up to 2.6 cm
        s.across = 0.22f + 2.15f * (u0 * u0) * (0.6f + 0.5f * sev);
        const bool streak = (k == 0 && sev > 0.42f) || u1 > 0.62f;
        s.along = streak ? std::clamp(s.across * (1.8f + 4.8f * u1 * sev), s.across, 22.f) : s.across * (1.f + 0.35f * u1);
        s.thickness = 0.18f + 0.52f * u0 * sev;
        s.seed = float((h1 >> 8) & 0xFFFFu) / 65535.f;
        s.kind = streak ? splatStreak : splatDrop;
    }
    return n;
}

// The pool under one open wound of a downed or dead character, as a volume of blood.
// The wounds of a character share one total (blood_fluid.h poolTotalMl: 35 mL for one light cut, 770 mL for a
// severity sum of 2). The blood comes out as the pressure falls: share 1 - exp(-t / PoolTauSec), over 4 time
// constants (72 s). The radius follows from the volume at the pool depth (2 mm): r = sqrt(V / (pi * depth)).
// 35 mL makes a pool 15 cm wide; 770 mL makes one 70 cm wide. Before this, the radius came from a formula with
// no volume, and it reached 68 cm (2.9 L at 2 mm) for one wound.
// It works when Exanima stops character::bleed at a fatal blow: the native rate only raises the flow.
struct CorpsePoolSample {
    float flow = 0.f;           // 1 at the collapse, falls to 0 as the blood runs out
    float targetRadiusCm = 0.f;
    float durationSec = 72.f;
    float volumeMl = 0.f;       // blood on the floor from this wound so far
};

inline CorpsePoolSample evaluateDownedPool(bool downedOrDead,
                                           float downElapsedSec,
                                           float nativeBleedRate,
                                           float totalOpenWoundSeverity,
                                           float woundSeverity) noexcept {
    CorpsePoolSample out{};
    if (!downedOrDead || !(totalOpenWoundSeverity > 0.02f) || !(woundSeverity > 0.02f) || !std::isfinite(downElapsedSec))
        return out;
    const float t = (std::max)(downElapsedSec, 0.f);
    const float tot = std::clamp(totalOpenWoundSeverity, 0.05f, 2.5f);
    out.durationSec = 4.f * tune(Tune::poolTauSec);
    if (t >= out.durationSec) return out;

    const float filled = poolFilledShare(t);
    const float woundDrive = std::clamp(0.28f + 0.52f * tot, 0.25f, 1.0f);
    const float nativeDrive = std::isfinite(nativeBleedRate) ? std::clamp(nativeBleedRate / 6.f, 0.f, 1.f) : 0.f;
    out.flow = (std::max)(woundDrive, nativeDrive) * (1.f - filled);
    out.volumeMl = poolTotalMl(tot, woundSeverity) * filled;
    out.targetRadiusCm = (std::max)(poolRadiusCm(out.volumeMl), 2.f);
    return out;
}

// What the mod remembers of one fighter's contacts with floor blood. (The blood that a part or a foot carries is
// in the floor field's contacts: blood_field.inl.)
struct FighterContactState {
    uintptr_t owner = 0;
    float partLastStainAt[18]{}; // seconds: when the part last took the game's blood from the floor
    uint32_t stepCounter = 0;    // salt for the marks of this fighter

    void reset(uintptr_t newOwner = 0) noexcept {
        *this = {};
        owner = newOwner;
    }
};

} // namespace fp::blood
