#pragma once
// Blood as a liquid with a volume. This file is the single source for the blood tuning numbers and for the
// physical formulas that use them. It has no Windows, GL, or game dependency.
//
// Units: centimetres, seconds, millilitres (1 mL = 1 cm^3). The game uses 1 unit = 1 cm and 83 physics steps a second.
//
// Sources for the default values (forensic bloodstain data and fluid mechanics):
//  - A passive drop of blood from a blunt edge has a volume of about 0.05 mL.
//  - A 0.05 mL drop makes a stain 13 mm wide after a 15 cm fall and 21.5 mm wide after a 2 m fall (smooth surface).
//  - Impact spatter from a beating or a stab (1.5 to 7.5 m/s) makes stains 1 to 4 mm wide.
//  - Cast-off from a swung weapon makes stains 4 to 8 mm wide.
//  - A pool on a flat hard floor is about 2 mm deep. Thus 1 L covers a circle with a radius of about 40 cm.
//  - A thin film that drains under gravity gets thinner as 1/sqrt(time) (Jeffreys). A blade film of 0.1 mm
//    loses most of its free liquid in 10 to 30 s. The remaining film does not drip. It dries.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace fp::blood {

enum class Tune : unsigned {
    stepHz,
    dropMl,
    bladeDropMl,
    bladeFilmCm,
    bladeDripTauSec,
    castOffDropMl,
    castOffMaxDrops,
    stainRefMm,
    floorSpread,
    poolDepthCm,
    poolMinMl,
    poolMaxMl,
    poolTauSec,
    woundOozeTauSec,
    floorFilmCm,
    floorCarryCm,
    floorSweepTake,
    floorFilmDrySec,
    dryBaseSec,
    drySecPerCm,
    impactMinStep,
    impactSpanStep,
    bladeHitShare,
    passiveStainScale,
    impactStainScale,
    castOffStainScale,
    arterialStainScale,
    wallMarkScale,
    bladeHalfWidthCm,
    sweepProbeCm,
    spatterShown,
    weaponBloodShine,
    weaponBloodInShader,
    bodyRunWidthCm,
    bodyFilmCm,
    bodyRunCmPerSec,
    bodyFilmDrySec,
    bodyBloodRuns,
    count
};

struct TuneInfo {
    const char* name; // the key in [BloodTuning] of first-person.ini
    float def, lo, hi;
    const char* unit;
    const char* why;
};

inline constexpr TuneInfo tuneInfo[size_t(Tune::count)] = {
    {"StepHz", 83.f, 30.f, 240.f, "1/s", "Game physics steps a second (proven: 0x2AE740)."},
    {"DropMl", 0.05f, 0.01f, 0.2f, "mL", "Volume of one passive drop from a wound."},
    {"BladeDropMl", 0.04f, 0.005f, 0.2f, "mL", "Volume of one drop that falls from a blade."},
    {"BladeFilmCm", 0.006f, 0.0005f, 0.05f, "cm", "Depth of the free (drippable) film on a fully bloody blade."},
    {"BladeDripTauSec", 20.f, 1.f, 120.f, "s", "Time constant of the film drainage. Dripping stops after about 3 to 4 of these."},
    {"CastOffDropMl", 0.01f, 0.002f, 0.1f, "mL", "Volume of one drop that a swing throws off."},
    {"CastOffMaxDrops", 10.f, 1.f, 16.f, "drops", "Largest number of drops that one swing throws off."},
    {"StainRefMm", 21.5f, 8.f, 40.f, "mm", "Stain width of a 0.05 mL drop after a long fall on a smooth floor."},
    {"FloorSpread", 0.85f, 0.4f, 1.2f, "ratio", "Stain width on wood or stone compared with a smooth surface."},
    {"PoolDepthCm", 0.2f, 0.05f, 0.6f, "cm", "Depth of a pool on a flat floor."},
    {"PoolMinMl", 35.f, 5.f, 300.f, "mL", "Blood that the lightest open wound loses to the floor after a collapse."},
    {"PoolMaxMl", 770.f, 100.f, 3000.f, "mL", "Blood that the heaviest set of wounds loses to the floor after a collapse."},
    {"PoolTauSec", 60.f, 4.f, 600.f, "s", "Time constant of the bleed-out after a collapse. The bleeding ends after 4 of these."},
    {"WoundOozeTauSec", 150.f, 20.f, 1200.f, "s", "Time constant of the ooze of an open wound on a living body (it clots)."},
    {"FloorFilmCm", 0.02f, 0.005f, 0.08f, "cm", "Film of blood that a swept floor keeps (blood_floor_field.h)."},
    {"FloorCarryCm", 0.05f, 0.01f, 0.2f, "cm", "Layer of blood that a part carries under its contact area."},
    {"FloorSweepTake", 0.7f, 0.1f, 1.f, "share", "Share of the liquid under a part that one pass takes."},
    {"FloorFilmDrySec", 600.f, 20.f, 3600.f, "s", "Time in which a film of FloorFilmCm dries to a stain."},
    {"DryBaseSec", 60.f, 10.f, 900.f, "s", "Time for the thinnest spatter to dry."},
    {"DrySecPerCm", 240.f, 0.f, 3000.f, "s/cm", "More drying time for each centimetre of stain radius."},
    {"ImpactMinStep", 2.8f, 0.5f, 15.f, "cm/step", "Slowest weapon contact that leaves a mark on a surface."},
    {"ImpactSpanStep", 18.5f, 4.f, 60.f, "cm/step", "Speed range from the lightest mark to the heaviest mark."},
    {"BladeHitShare", 0.5f, 0.05f, 1.f, "ratio", "Share of the full film that the heaviest hit puts on the blade."},
    {"PassiveStainScale", 1.f, 0.25f, 8.f, "ratio", "Width of a fallen drop's stain compared with the real one."},
    {"ImpactStainScale", 1.f, 0.25f, 8.f, "ratio", "Width of an impact spatter stain compared with the real one."},
    {"CastOffStainScale", 1.f, 0.25f, 8.f, "ratio", "Width of a cast-off stain compared with the real one."},
    {"ArterialStainScale", 1.f, 0.25f, 8.f, "ratio", "Width of an arterial stain compared with the real one."},
    {"WallMarkScale", 2.5f, 0.5f, 10.f, "ratio", "Radius of a wall mark compared with one stain. A hit throws 2 to 6 drops; a real one throws hundreds, so one mark stands for a group."},
    {"BladeHalfWidthCm", 2.f, 0.5f, 6.f, "cm", "Half width of a blade. The weapon's box cannot give it: the box holds the crossguard."},
    {"SweepProbeCm", 25.f, 3.f, 60.f, "cm", "How far past the weapon tip the wall test looks. The physics stops the blade at the wall, so the tip itself does not go into it."},
    {"SpatterShown", 64.f, 4.f, 88.f, "marks", "Most spatter marks drawn in one frame (of 96 marks in all). The rest of the 96 is for wounds and impact marks."},
    {"WeaponBloodShine", 1.f, 0.f, 1.f, "0 or 1", "1: blood on a weapon is also painted into the weapon's shine map (wet blood has a sharp glint and is not lit as metal). 0: the game's own map."},
    {"WeaponBloodInShader", 1.f, 0.f, 1.f, "0 or 1", "1: the game's own shader draws the blood on an item for each pixel, from the item's liquid; the game's own weapon stain is not drawn. 0: the blood is painted into the item's maps, and the game's stain is drawn."},
    {"BodyRunWidthCm", 0.8f, 0.2f, 4.f, "cm", "Width of a run of blood on a body (assumption; blood_body_flow.h)."},
    {"BodyFilmCm", 0.02f, 0.005f, 0.1f, "cm", "Depth of the blood that a run leaves on a body before more blood moves on (assumption)."},
    {"BodyRunCmPerSec", 3.f, 0.3f, 30.f, "cm/s", "Speed of blood that runs down a body (assumption)."},
    {"BodyFilmDrySec", 240.f, 20.f, 3600.f, "s", "Time in which a run of BodyFilmCm on a body dries."},
    {"BodyBloodRuns", 1.f, 0.f, 1.f, "0 or 1", "1: a wound's blood runs down the body and falls from its lowest point. 0: each drop falls from the wound's own place, as before 2026-12-04."},
};

struct TuneTable {
    std::atomic<float> v[size_t(Tune::count)];
    TuneTable() noexcept {
        for (size_t i = 0; i < size_t(Tune::count); ++i) v[i].store(tuneInfo[i].def, std::memory_order_relaxed);
    }
};
inline TuneTable& tuneTable() noexcept {
    static TuneTable table;
    return table;
}
inline float tune(Tune t) noexcept { return tuneTable().v[size_t(t)].load(std::memory_order_relaxed); }

// Sets one value by its ini key. The value is held to the permitted range. Returns false for an unknown key or a
// value that is not a number. `changedOut` tells if the stored value is now different.
inline bool setTune(const char* name, float value, bool* changedOut = nullptr) noexcept {
    if (changedOut) *changedOut = false;
    if (!name || !std::isfinite(value)) return false;
    for (size_t i = 0; i < size_t(Tune::count); ++i) {
        if (_stricmp(tuneInfo[i].name, name) != 0) continue;
        const float held = std::clamp(value, tuneInfo[i].lo, tuneInfo[i].hi);
        const float before = tuneTable().v[i].exchange(held, std::memory_order_relaxed);
        if (changedOut) *changedOut = before != held;
        return true;
    }
    return false;
}
inline void resetTune() noexcept {
    for (size_t i = 0; i < size_t(Tune::count); ++i) tuneTable().v[i].store(tuneInfo[i].def, std::memory_order_relaxed);
}

// Speed (cm/s) for a weapon step speed (cm a physics step), and back.
inline float stepSpeedToCmPerSec(float stepSpeedCm) noexcept { return stepSpeedCm * tune(Tune::stepHz); }
inline float cmPerSecToStepSpeed(float cmPerSec) noexcept { return cmPerSec / tune(Tune::stepHz); }

// ---- Stains ----

// Width (cm) of the stain that a falling drop makes on a hard floor.
// Fit to the forensic series for 0.05 mL: 13.7 mm at 15 cm, 15.2 at 30, 17.4 at 60, 19.2 at 100, 20.9 at 200.
// Width scales with the cube root of the volume because the drop diameter does.
inline float passiveStainDiameterCm(float volumeMl, float fallCm) noexcept {
    const float v = std::isfinite(volumeMl) ? std::clamp(volumeMl, 0.001f, 1.f) : 0.05f;
    const float h = std::isfinite(fallCm) ? std::clamp(fallCm, 0.f, 400.f) : 100.f;
    const float ref = tune(Tune::stainRefMm) * 0.1f * (1.f - 0.45f * std::exp(-h / 70.f));
    return ref * std::cbrt(v / 0.05f) * tune(Tune::floorSpread);
}

// An open wound on a living body goes on oozing after the game's own bleed count has ended, and it clots: its
// flow (0 to 1) starts at the wound's severity and falls with the time constant WoundOozeTauSec. With the
// default, a deep cut drips for about 5 minutes and a light cut for about 2. (A standard small skin cut bleeds
// for 2 to 9 minutes in the Ivy bleeding-time test; a deeper wound bleeds longer.)
inline float woundOozeFlow(float severity, float ageSec) noexcept {
    if (!std::isfinite(severity) || !std::isfinite(ageSec) || !(severity > 0.f)) return 0.f;
    return std::clamp(severity, 0.f, 1.f) * std::exp(-(std::max)(ageSec, 0.f) / tune(Tune::woundOozeTauSec));
}

// The volume of a stain from its outline: an ellipse of the half width and half length, 0.3 mm deep. This is
// the one rule for a stain whose volume is not known from its drop.
inline constexpr float stainDepthCm = 0.03f;
inline float stainVolumeMl(float halfWidthCm, float halfLengthCm) noexcept {
    return 3.14159f * (std::max)(halfWidthCm, 0.f) * (std::max)(halfLengthCm, 0.f) * stainDepthCm;
}

enum class StainClass : uint8_t {
    passiveDrop, // a drop that falls from a wound or a blade
    impact,      // blood that a blow throws out of a wound
    castOff,     // blood that a swing throws off a blade
    arterial     // blood that an artery pushes out
};

struct Stain {
    float across = 0.5f; // half width, cm
    float along = 0.5f;  // half length, cm
    float thickness = 0.4f;
    float volumeMl = 0.f;
    uint8_t streakClass = 0;
    uint8_t seed6 = 0;
};

// One stain of the given class. `speedCmPerSec` is the speed of the drop along the surface. `fallCm` is used for
// passive drops only. One stain in twenty is a heavy one (two or three drops together).
inline Stain sampleStain(StainClass cls, uint32_t salt, float speedCmPerSec, float fallCm) noexcept {
    const uint32_t h0 = salt * 747796405u + 2891336453u;
    const uint32_t h1 = (h0 ^ (h0 >> 13)) * 1597334677u;
    const uint32_t h2 = (h1 ^ (h1 >> 15)) * 2246822519u;
    const float u0 = float(h0 & 0xFFFFu) / 65535.f;
    const float u1 = float(h1 & 0xFFFFu) / 65535.f;
    const float u2 = float(h2 & 0xFFFFu) / 65535.f;
    const bool heavy = ((h2 >> 16) % 20u) == 0u;

    Stain s{};
    s.seed6 = uint8_t((h2 >> 18) & 63u);
    float widthCm = 1.f, aspect = 1.f;
    switch (cls) {
    case StainClass::passiveDrop: {
        s.volumeMl = tune(Tune::dropMl) * (0.7f + 0.6f * u0) * (heavy ? 2.5f : 1.f);
        widthCm = passiveStainDiameterCm(s.volumeMl, fallCm);
        aspect = 1.f + 0.2f * u1 * u1;
        s.streakClass = uint8_t(std::clamp(int(u1 * 3.f), 0, 2));
        break;
    }
    case StainClass::impact:
        widthCm = heavy ? 1.2f + 1.8f * u0 : 0.1f + 0.3f * u0 + 0.6f * u0 * u0 * u0; // 1 to 4 mm most; to 10 mm
        break;
    case StainClass::castOff:
        widthCm = heavy ? 1.0f + 1.0f * u0 : 0.4f + 0.4f * u0; // 4 to 8 mm
        break;
    case StainClass::arterial:
        widthCm = heavy ? 2.0f + 2.0f * u0 : 0.5f + 1.5f * u0 * u0; // 5 to 20 mm
        break;
    }
    widthCm *= tune(cls == StainClass::passiveDrop ? Tune::passiveStainScale : cls == StainClass::impact ? Tune::impactStainScale
                    : cls == StainClass::castOff ? Tune::castOffStainScale : Tune::arterialStainScale);
    if (cls != StainClass::passiveDrop) {
        // A drop that meets the surface at an angle makes an ellipse. Its length divided by its width is
        // 1 / sin(angle). Fast drops along the surface have small angles. The value is held to 6.
        const float spd = std::isfinite(speedCmPerSec) ? std::clamp(speedCmPerSec / 600.f, 0.15f, 1.5f) : 0.5f;
        aspect = std::clamp(1.15f + (0.4f + 3.2f * u1 * u1) * spd, 1.15f, 6.f);
        s.streakClass = uint8_t(std::clamp(int(std::lround((aspect - 1.f) * 1.4f)), 0, 7));
        s.volumeMl = stainVolumeMl(0.5f * widthCm, 0.5f * widthCm * aspect);
    }
    s.across = 0.5f * widthCm;
    s.along = s.across * aspect;
    s.thickness = std::clamp(0.24f + 0.50f * u2 + (heavy ? 0.2f : 0.f), 0.20f, 0.94f);
    return s;
}

inline void sampleStainInto(StainClass cls, uint32_t salt, float speedCmPerSec, float fallCm, float& acrossOut,
                            float& alongOut, float& thicknessOut, uint8_t& streakClassOut, uint8_t& seed6Out) noexcept {
    const Stain s = sampleStain(cls, salt, speedCmPerSec, fallCm);
    acrossOut = s.across;
    alongOut = s.along;
    thicknessOut = s.thickness;
    streakClassOut = s.streakClass;
    seed6Out = s.seed6;
}

// Time (s) for a stain of this radius to dry. A larger stain is deeper, and a deeper stain dries more slowly.
inline float dryingSeconds(float radiusCm) noexcept {
    const float r = std::isfinite(radiusCm) ? std::clamp(radiusCm, 0.f, 6.f) : 1.f;
    return tune(Tune::dryBaseSec) + tune(Tune::drySecPerCm) * r;
}

// ---- Blood on a blade ----

// The free liquid on one weapon. The game's own stain amount (0 to 1) stays the picture of the stain. This is
// the liquid that can still drip or fly off. It always goes to zero.
struct BladeFilm {
    float freeMl = 0.f;
    float lastAmount = -1.f; // the game's amount at the last reading; below 0: not read yet
    float dripMl = 0.f;      // liquid that has drained to the lowest point and has not fallen yet
    bool fedByHit = false;   // a hit put liquid on since the last reading: the amount's rise is that same blood
};

// Area (cm^2) of the two faces of a blade or head. Only the length comes from the weapon's box (its longest half
// size). The width is BladeHalfWidthCm: the box holds the crossguard, so its width is the guard's (a play session
// gave 1500 cm^2 and 4.5 mL from one hit with the box width). Half of the face is counted: a blade tapers and has a grip.
inline float bladeFaceAreaCm2(const float half[3]) noexcept {
    if (!half) return 300.f;
    const float a = (std::max)((std::max)(std::fabs(half[0]), std::fabs(half[1])), std::fabs(half[2]));
    if (!std::isfinite(a)) return 300.f;
    return std::clamp(2.f * (2.f * a) * (2.f * tune(Tune::bladeHalfWidthCm)) * 0.5f, 20.f, 1000.f);
}

// A hit that drew blood puts liquid on the blade: from 15% (a nick) to 100% (permanent damage 0.25 and more) of
// BladeHitShare of the full film. This is the main source. It does not use the game's amount, because the game
// holds that amount at 1: a blade that is fully stained must still get wet from each new hit. Returns mL added.
inline float bladeFilmAddHit(BladeFilm& film, float permanentDamage, float faceAreaCm2) noexcept {
    const float perm = std::isfinite(permanentDamage) ? (std::max)(permanentDamage, 0.f) : 0.f;
    const float full = faceAreaCm2 * tune(Tune::bladeFilmCm);
    const float added = full * tune(Tune::bladeHitShare) * (0.15f + 0.85f * (std::min)(perm * 4.f, 1.f));
    const float before = film.freeMl;
    film.freeMl = (std::min)(film.freeMl + added, full);
    film.fedByHit = true;
    return film.freeMl - before;
}

// The game added blood to the blade when its amount is larger than at the last reading. When no hit of ours
// put that blood on (the hit hook did not see it), the increase puts free liquid on the blade. A decrease (our
// own stain drain) adds nothing. Returns the liquid added (mL).
inline float bladeFilmObserve(BladeFilm& film, float gameAmount, float faceAreaCm2) noexcept {
    const float amount = std::isfinite(gameAmount) ? std::clamp(gameAmount, 0.f, 1.f) : 0.f;
    float added = 0.f;
    const bool fed = film.fedByHit;
    film.fedByHit = false;
    if (!fed && film.lastAmount >= 0.f && amount > film.lastAmount + 1e-4f) {
        added = (amount - film.lastAmount) * faceAreaCm2 * tune(Tune::bladeFilmCm);
        film.freeMl = (std::min)(film.freeMl + added, faceAreaCm2 * tune(Tune::bladeFilmCm));
    }
    film.lastAmount = amount;
    return added;
}

// Drains the film for `dtSec`. `downAlong` is how much the blade points down or up (-1 to 1): a steep blade
// drains faster than a level one. Returns the number of drops that fall in this step (0 or more).
inline int bladeFilmDrip(BladeFilm& film, float dtSec, float downAlong) noexcept {
    if (!(film.freeMl > 0.f) || !(dtSec > 0.f) || !std::isfinite(dtSec)) return 0;
    const float dropMl = tune(Tune::bladeDropMl);
    // Too little is left to make one more drop: it stays on the blade as a film and dries.
    if (film.freeMl < 0.25f * dropMl && film.dripMl < dropMl) {
        film.freeMl = 0.f;
        film.dripMl = 0.f;
        return 0;
    }
    const float steep = 0.35f + 0.65f * std::clamp(std::fabs(std::isfinite(downAlong) ? downAlong : 0.f), 0.f, 1.f);
    const float moved = film.freeMl * (1.f - std::exp(-(std::min)(dtSec, 0.5f) * steep / tune(Tune::bladeDripTauSec)));
    film.freeMl -= moved;
    film.dripMl += moved;
    int drops = 0;
    while (film.dripMl >= dropMl && drops < 4) {
        film.dripMl -= dropMl;
        ++drops;
    }
    return drops;
}

// A swing throws off a share of the free liquid. A faster tip throws off more. Returns the number of drops.
// With no free liquid, a swing throws off nothing.
inline int bladeFilmCastOff(BladeFilm& film, float tipSpeedCmPerSec) noexcept {
    const float dropMl = tune(Tune::castOffDropMl);
    const float liquid = film.freeMl + film.dripMl;
    if (!(liquid >= dropMl) || !std::isfinite(tipSpeedCmPerSec)) return 0;
    const float share = std::clamp((tipSpeedCmPerSec - 200.f) / 1000.f, 0.15f, 0.6f);
    const int drops = std::clamp(int(liquid * share / dropMl), 1, int(tune(Tune::castOffMaxDrops)));
    const float shed = (std::min)(float(drops) * dropMl, liquid);
    const float fromDrip = (std::min)(film.dripMl, shed);
    film.dripMl -= fromDrip;
    film.freeMl = (std::max)(film.freeMl - (shed - fromDrip), 0.f);
    return drops;
}

// The wet mark that a hit leaves on the blade, in the blade's own frame: a film along the edge where it cut, and a
// run that grows down the blade while the film is wet. Sizes in cm. A blade is a few cm wide, so the half width is
// held to the blade's own half width.
struct BladeMark {
    float halfLength = 0.f, halfWidth = 0.f, severity = 0.f, runMax = 0.f;
};
inline BladeMark bladeMarkForHit(float permanentDamage, float bladeHalfWidthCm) noexcept {
    const float perm = std::isfinite(permanentDamage) ? (std::max)(permanentDamage, 0.f) : 0.f;
    const float depth = (std::min)(perm * 4.f, 1.f); // 0 a nick .. 1 permanent damage of 0.25 and more
    const float bladeHalf = std::isfinite(bladeHalfWidthCm) ? std::clamp(bladeHalfWidthCm, 0.6f, 6.f) : 2.f;
    BladeMark m{};
    m.halfLength = 4.f + 9.f * depth;                       // 8 to 26 cm of the edge was in the wound
    m.halfWidth = (std::min)(1.2f + 1.6f * depth, bladeHalf);
    m.severity = 0.45f + 0.55f * depth;
    m.runMax = 4.f + 14.f * depth;
    return m;
}

// ---- Pools ----

// Radius (cm) of a pool that holds `volumeMl` at the pool depth.
inline float poolRadiusCm(float volumeMl) noexcept {
    const float v = std::isfinite(volumeMl) ? (std::max)(volumeMl, 0.f) : 0.f;
    return std::sqrt(v / (3.14159f * tune(Tune::poolDepthCm)));
}

// Blood (mL) that one wound loses to the floor in total after its owner collapses. All the open wounds of a
// character share one total. That total goes from PoolMinMl (one light cut) to PoolMaxMl (severity sum of 2).
inline float poolTotalMl(float totalOpenWoundSeverity, float woundSeverity) noexcept {
    if (!(totalOpenWoundSeverity > 0.02f) || !(woundSeverity > 0.02f)) return 0.f;
    const float tot = std::clamp(totalOpenWoundSeverity, 0.05f, 2.5f);
    const float load = std::clamp((tot - 0.24f) / (2.f - 0.24f), 0.f, 1.f);
    const float all = tune(Tune::poolMinMl) + (tune(Tune::poolMaxMl) - tune(Tune::poolMinMl)) * load;
    return all * std::clamp(woundSeverity / tot, 0.f, 1.f);
}

// Share (0 to 1) of that blood that is on the floor `elapsedSec` after the collapse. The flow falls as the
// pressure falls: an exponential with the time constant PoolTauSec.
inline float poolFilledShare(float elapsedSec) noexcept {
    if (!std::isfinite(elapsedSec) || elapsedSec <= 0.f) return 0.f;
    return 1.f - std::exp(-elapsedSec / tune(Tune::poolTauSec));
}

} // namespace fp::blood
