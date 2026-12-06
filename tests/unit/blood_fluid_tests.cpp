// Blood as a liquid: stain sizes, the film on a blade, pools, drying, and the tuning table (blood_fluid.h).
#include "blood_fluid.h"
#include "blood_policy.h"
#include "game_blood_pattern.h"
#include "blood_surface_sim.h"
#include <cmath>
#include <cstdio>

namespace {
int failures = 0;

void check(bool ok, const char* msg, int line) {
    if (!ok) {
        std::fprintf(stderr, "FAIL (%d): %s\n", line, msg);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

using namespace fp::blood;

void test_passive_stain_matches_the_forensic_series() {
    resetTune();
    setTune("FloorSpread", 1.f); // the series is for a smooth surface
    const struct { float fallCm, widthMm; } series[] = {{15.f, 13.7f}, {30.f, 15.2f}, {60.f, 17.4f}, {100.f, 19.2f}, {200.f, 20.9f}};
    for (const auto& s : series) CHECK(std::fabs(passiveStainDiameterCm(0.05f, s.fallCm) * 10.f - s.widthMm) < 0.6f);
    // Eight times the volume is twice the width (cube root).
    CHECK(std::fabs(passiveStainDiameterCm(0.4f, 100.f) / passiveStainDiameterCm(0.05f, 100.f) - 2.f) < 0.01f);
    resetTune();
    // A rough floor (the default) makes a smaller stain than a smooth one.
    CHECK(passiveStainDiameterCm(0.05f, 100.f) < 1.92f * 0.9f);
}

void test_stain_classes_have_real_sizes() {
    resetTune();
    int impactSmall = 0, heavy = 0;
    const int n = 2000;
    for (int i = 0; i < n; ++i) {
        const uint32_t salt = uint32_t(i) * 2654435761u + 99u;
        const Stain drop = sampleStain(StainClass::passiveDrop, salt, 0.f, 120.f);
        // A passive drop: 1.1 to 3 cm wide (one drop in twenty is two or three drops together). Nearly round.
        CHECK(drop.across * 2.f > 1.1f && drop.across * 2.f < 3.0f);
        CHECK(drop.along / drop.across < 1.21f);
        const Stain hit = sampleStain(StainClass::impact, salt, 600.f, 0.f);
        CHECK(hit.across * 2.f >= 0.1f && hit.across * 2.f <= 3.0f && hit.along >= hit.across);
        if (hit.across * 2.f <= 0.45f) ++impactSmall;
        if (hit.across * 2.f > 1.1f) ++heavy;
        const Stain cast = sampleStain(StainClass::castOff, salt, 900.f, 0.f);
        CHECK(cast.across * 2.f >= 0.4f && cast.across * 2.f <= 2.0f && cast.along / cast.across <= 6.001f);
        const Stain spurt = sampleStain(StainClass::arterial, salt, 700.f, 0.f);
        CHECK(spurt.across * 2.f >= 0.5f && spurt.across * 2.f <= 4.0f);
        CHECK(drop.thickness >= 0.2f && drop.thickness <= 0.94f);
    }
    CHECK(impactSmall > n / 2);               // most impact spatter is 1 to 4 mm wide
    CHECK(heavy > n / 40 && heavy < n / 10);  // about one in twenty is a heavy one
}

void test_blade_film_stops_dripping() {
    resetTune();
    const float half[3] = {2.f, 40.f, 0.3f}; // a blade 80 cm long and 4 cm wide
    const float area = bladeFaceAreaCm2(half);
    CHECK(std::fabs(area - 320.f) < 1.f);
    // The box of a real sword holds its crossguard (10 cm half width). The area must not grow with the guard:
    // a play session gave 1500 cm^2 and 4.5 mL from one hit.
    const float guarded[3] = {10.f, 55.f, 1.f};
    CHECK(std::fabs(bladeFaceAreaCm2(guarded) - 440.f) < 1.f);

    BladeFilm film{};
    film.lastAmount = 0.f;
    const float added = bladeFilmObserve(film, 0.5f, area); // one heavy hit: the game adds 0.5
    CHECK(std::fabs(added - 0.5f * 320.f * 0.006f) < 1e-4f && std::fabs(film.freeMl - 0.96f) < 1e-3f);

    // The stain drain leaves the game's amount at a floor for good. The liquid must still run out.
    float amount = 0.5f;
    int drops = 0, lastDropStep = -1;
    const float dt = 1.f / 60.f;
    for (int step = 0; step < 60 * 600; ++step) { // ten minutes
        const int fell = bladeFilmDrip(film, dt, -0.8f);
        for (int k = 0; k < fell; ++k) amount = drainWeaponAmount(amount, 0.01f, 1, false);
        CHECK(bladeFilmObserve(film, amount, area) == 0.f); // a falling amount adds no liquid
        if (fell) { drops += fell; lastDropStep = step; }
    }
    CHECK(amount >= passiveResidualFloor);        // the stain stays on the blade
    CHECK(film.freeMl == 0.f && film.dripMl == 0.f); // the liquid is gone
    CHECK(drops >= 18 && drops <= 24);            // 0.96 mL in drops of 0.04 mL
    CHECK(float(lastDropStep) * dt < 130.f);      // the last drop falls in about 2 minutes (BladeDripTauSec 20 s), not without end
    CHECK(float(lastDropStep) * dt > 25.f);       // and it does not all fall at once

    // With no liquid, a swing throws off nothing.
    CHECK(bladeFilmCastOff(film, 900.f) == 0);

    // A level blade drains more slowly than a steep one.
    BladeFilm steep{}, level{};
    steep.freeMl = level.freeMl = 1.f;
    int steepDrops = 0, levelDrops = 0;
    for (int step = 0; step < 300; ++step) { steepDrops += bladeFilmDrip(steep, dt, 1.f); levelDrops += bladeFilmDrip(level, dt, 0.f); }
    CHECK(steepDrops > levelDrops && levelDrops > 0);
}

void test_blade_cast_off_takes_liquid() {
    resetTune();
    BladeFilm film{};
    film.freeMl = 0.5f;
    const float before = film.freeMl;
    const int slow = bladeFilmCastOff(film, 300.f);
    CHECK(slow >= 1 && slow <= 10);
    CHECK(std::fabs((before - film.freeMl) - float(slow) * 0.01f) < 1e-4f); // each drop is 0.01 mL
    BladeFilm fast{};
    fast.freeMl = 0.5f;
    CHECK(bladeFilmCastOff(fast, 1200.f) >= slow);
    // Swings empty the blade in a small number of swings.
    int swings = 0;
    while (bladeFilmCastOff(film, 900.f) > 0 && swings < 100) ++swings;
    CHECK(swings < 30 && film.freeMl + film.dripMl < 0.01f);
    // A first reading adds no liquid: old dry blood does not start to drip.
    BladeFilm old{};
    CHECK(bladeFilmObserve(old, 0.26f, 320.f) == 0.f && old.freeMl == 0.f);
    // The free liquid cannot be more than the full film.
    BladeFilm full{};
    full.lastAmount = 0.f;
    bladeFilmObserve(full, 1.f, 320.f);
    full.lastAmount = 0.f;
    bladeFilmObserve(full, 1.f, 320.f);
    CHECK(std::fabs(full.freeMl - 320.f * 0.006f) < 1e-3f);
}

void test_blade_gets_wet_from_each_hit_when_fully_stained() {
    resetTune();
    // The game holds its stain amount at 1. Ten heavy hits: each one must make the blade drip again.
    BladeFilm film{};
    film.lastAmount = 0.f;
    float amount = 0.f;
    const float area = 320.f, dt = 1.f / 60.f;
    for (int hit = 0; hit < 10; ++hit) {
        CHECK(bladeFilmAddHit(film, 0.3f, area) > 0.5f); // 0.96 mL each, the film was empty
        amount = (std::min)(amount + 0.6f, 1.f);         // the game's AddBlood, held at 1
        int drops = 0;
        for (int step = 0; step < 60 * 180; ++step) {    // three minutes between hits: the film runs out
            const int fell = bladeFilmDrip(film, dt, -0.8f);
            for (int k = 0; k < fell; ++k) amount = drainWeaponAmount(amount, 0.01f, 1, false);
            bladeFilmObserve(film, amount, area);
            drops += fell;
        }
        CHECK(drops >= 18 && drops <= 24);
        CHECK(film.freeMl == 0.f);
    }
    // The same hit is not counted twice: the amount's rise after a hit of ours adds nothing.
    BladeFilm once{};
    once.lastAmount = 0.f;
    const float fromHit = bladeFilmAddHit(once, 0.3f, area);
    CHECK(bladeFilmObserve(once, 0.6f, area) == 0.f && once.freeMl == fromHit);
    // A rise with no hit of ours (the hook did not see it) does add liquid.
    CHECK(bladeFilmObserve(once, 0.8f, area) > 0.f);
    // A nick gives less than a deep cut, and the film cannot be more than full.
    BladeFilm nick{}, deep{};
    CHECK(bladeFilmAddHit(nick, 0.002f, area) < 0.25f * bladeFilmAddHit(deep, 0.3f, area));
    for (int k = 0; k < 8; ++k) bladeFilmAddHit(deep, 1.f, area);
    CHECK(std::fabs(deep.freeMl - area * 0.006f) < 1e-3f);
}

void test_blade_mark_sizes() {
    const BladeMark nick = bladeMarkForHit(0.002f, 2.f), deep = bladeMarkForHit(0.3f, 2.f);
    CHECK(nick.halfLength < deep.halfLength && nick.severity < deep.severity && nick.runMax < deep.runMax);
    CHECK(deep.halfWidth <= 2.f && bladeMarkForHit(0.3f, 0.9f).halfWidth <= 0.9f); // never wider than the blade
    CHECK(std::fabs(deep.halfLength - 13.f) < 1e-3f && std::fabs(deep.runMax - 18.f) < 1e-3f && deep.severity <= 1.f);
    CHECK(bladeMarkForHit(NAN, NAN).halfLength == 4.f);
}

void test_pool_volume_and_radius() {
    resetTune();
    // 35 mL at a depth of 2 mm is 15 cm wide; 770 mL is 70 cm wide.
    CHECK(std::fabs(poolRadiusCm(35.f) * 2.f - 14.9f) < 0.3f);
    CHECK(std::fabs(poolRadiusCm(770.f) * 2.f - 70.f) < 0.5f);
    // The wounds of one character share the total.
    const float a = poolTotalMl(1.6f, 1.0f), b = poolTotalMl(1.6f, 0.6f);
    const float one = poolTotalMl(1.6f, 1.6f);
    CHECK(std::fabs(a + b - one) < 0.01f * one);
    CHECK(poolTotalMl(0.24f, 0.24f) < 36.f && poolTotalMl(2.5f, 2.5f) <= 770.01f);
    CHECK(poolTotalMl(0.f, 0.5f) == 0.f);
    // Most of the blood is out after two time constants, and the share never passes 1.
    CHECK(poolFilledShare(0.f) == 0.f && std::fabs(poolFilledShare(120.f) - 0.8647f) < 0.001f && poolFilledShare(1e6f) <= 1.f);
}

void test_drying_and_units() {
    resetTune();
    CHECK(dryingSeconds(0.1f) < dryingSeconds(1.f)); // a larger stain dries more slowly
    CHECK(std::fabs(dryingSeconds(0.15f) - 96.f) < 0.5f && std::fabs(dryingSeconds(1.f) - 300.f) < 0.5f);
    CHECK(std::fabs(stepSpeedToCmPerSec(10.f) - 830.f) < 0.01f);
    // A stain scale changes the width and nothing else.
    const Stain plain = sampleStain(StainClass::castOff, 7u, 900.f, 0.f);
    setTune("CastOffStainScale", 3.f);
    const Stain wide = sampleStain(StainClass::castOff, 7u, 900.f, 0.f);
    CHECK(std::fabs(wide.across / plain.across - 3.f) < 1e-3f && std::fabs(wide.along / wide.across - plain.along / plain.across) < 1e-3f);
    resetTune();
    CHECK(std::fabs(cmPerSecToStepSpeed(830.f) - 10.f) < 1e-4f);
}

void test_floor_strike() {
    const float chest[3] = {0.f, 125.f, 0.f};
    const float low[3] = {40.f, 2.f, 10.f}, high[3] = {40.f, 110.f, 10.f};
    const float down[3] = {2.f, -9.f, 1.f}, side[3] = {9.f, -2.f, 1.f}, up[3] = {1.f, 9.f, 0.f};
    CHECK(strikeIsOnFloor(low, chest, down));   // a downward blow that ends at the floor
    CHECK(!strikeIsOnFloor(high, chest, down)); // the same blow at chest height met a wall or a prop
    CHECK(!strikeIsOnFloor(low, chest, side));  // a level swing that meets the base of a wall
    CHECK(!strikeIsOnFloor(low, chest, up));
    CHECK(!strikeIsOnFloor(low, nullptr, down) && !strikeIsOnFloor(nullptr, chest, down));
}

void test_game_blood_pattern() {
    using namespace fp::gameblood;
    CHECK(addBloodPatternSize == 199);
    // The routine among other bytes: found once, at its place, whatever the call's target is.
    static uint8_t image[1024];
    for (size_t i = 0; i < sizeof image; ++i) image[i] = uint8_t(i * 37u + 11u);
    for (size_t i = 0; i < addBloodPatternSize; ++i) image[300 + i] = addBloodPattern[i] < 0 ? uint8_t(0xA0 + i) : uint8_t(addBloodPattern[i]);
    CHECK(findOnly(image, sizeof image, addBloodPattern, addBloodPatternSize) == 300);
    image[300 + 35] ^= 1; // the list's count offset (0x78C) is different: not this routine
    CHECK(findOnly(image, sizeof image, addBloodPattern, addBloodPatternSize) == -1);
    image[300 + 35] ^= 1;
    for (size_t i = 0; i < addBloodPatternSize; ++i) image[700 + i] = addBloodPattern[i] < 0 ? 0 : uint8_t(addBloodPattern[i]);
    CHECK(findOnly(image, sizeof image, addBloodPattern, addBloodPatternSize) == -2); // two places: refuse
    CHECK(findOnly(image, 100, addBloodPattern, addBloodPatternSize) == -1 && findOnly(nullptr, 10, addBloodPattern, 4) == -1);
    // The game's step makes the radius amount x 30 + 10 cm.
    CHECK(amountForRadiusCm(10.f) == 0.f && amountForRadiusCm(4.f) == 0.f && std::fabs(amountForRadiusCm(25.f) - 0.5f) < 1e-6f);
    CHECK(amountForRadiusCm(90.f) == 1.f);
    // A repeat at one place is not a new stain; a move of 8 cm or a wait of 5 s is.
    const float at[3] = {10.f, 20.f, 30.f}, near[3] = {14.f, 20.f, 33.f}, far[3] = {10.f, 28.f, 30.f};
    CHECK(!stainIsNew(at, near, 0.3f) && stainIsNew(at, far, 0.3f) && stainIsNew(at, near, 5.f) && !stainIsNew(at, at, 4.9f));
    CHECK(pendingModShare == 3 && pendingModShare < pendingLimit); // the game keeps 4 of its 7 places
    CHECK(pendingCountOffset == 0x78C && addBloodPattern[35] == 0x8C && addBloodPattern[36] == 0x07 && addBloodPattern[39] == pendingLimit);
}

void test_find_clean_routine() {
    using namespace fp::gameblood;
    // A small image: code from 0x100 to 0x400, the sound name after it, and one lea to the name in the routine.
    static uint8_t image[0x800];
    for (size_t i = 0; i < sizeof image; ++i) image[i] = 0xCC;
    const size_t routine = 0x180, lea = 0x1C0, name = 0x500;
    std::memcpy(image + routine, cleanPrologue, sizeof cleanPrologue);
    std::memcpy(image + name, cleanSoundName, sizeof cleanSoundName);
    image[lea] = 0x48; image[lea + 1] = 0x8D; image[lea + 2] = 0x0D; // lea rcx, [rip + disp]
    const int32_t disp = int32_t(name) - int32_t(lea + 7);
    std::memcpy(image + lea + 3, &disp, 4);
    CHECK(findCleanRoutine(image, sizeof image, 0x100, 0x400) == ptrdiff_t(routine));
    image[routine + 16] = 0xD7; // the item id goes to another register: not this routine
    CHECK(findCleanRoutine(image, sizeof image, 0x100, 0x400) == -1);
    image[routine + 16] = 0xD6;
    std::memcpy(image + 0x600, cleanSoundName, sizeof cleanSoundName); // the name twice: refuse
    CHECK(findCleanRoutine(image, sizeof image, 0x100, 0x400) == -1);
    std::memset(image + 0x600, 0xCC, sizeof cleanSoundName);
    CHECK(findCleanRoutine(image, sizeof image, 0x100, 0x400) == ptrdiff_t(routine));
    CHECK(findCleanRoutine(image, sizeof image, 0x1D0, 0x400) == -1); // the reference is outside the code range
    CHECK(findCleanRoutine(nullptr, 10, 0, 5) == -1);
}

void test_bleeding_lasts() {
    resetTune();
    // A downed body: half of its blood is out after about 42 s, and the bleeding ends after 4 minutes.
    CHECK(std::fabs(poolFilledShare(41.6f) - 0.5f) < 0.01f);
    CHECK(evaluateDownedPool(true, 200.f, 0.f, 1.f, 0.8f).flow > 0.f && evaluateDownedPool(true, 241.f, 0.f, 1.f, 0.8f).flow == 0.f);
    // A living body's open wound: its ooze starts at its severity, is above the drip limit (0.12) for about 5
    // minutes on a deep cut and 2 on a light one, and never rises.
    CHECK(std::fabs(woundOozeFlow(0.8f, 0.f) - 0.8f) < 1e-6f);
    CHECK(woundOozeFlow(0.8f, 270.f) > 0.12f && woundOozeFlow(0.8f, 300.f) < 0.12f);
    CHECK(woundOozeFlow(0.3f, 120.f) > 0.12f && woundOozeFlow(0.3f, 150.f) < 0.12f);
    CHECK(woundOozeFlow(0.5f, 60.f) < woundOozeFlow(0.5f, 30.f));
    CHECK(woundOozeFlow(0.f, 10.f) == 0.f && woundOozeFlow(NAN, 10.f) == 0.f && woundOozeFlow(2.f, 0.f) == 1.f);
}

void test_tuning_table() {
    resetTune();
    for (size_t i = 0; i < size_t(Tune::count); ++i) {
        const TuneInfo& info = tuneInfo[i];
        CHECK(info.name && info.unit && info.why && info.lo <= info.def && info.def <= info.hi);
        CHECK(tune(Tune(i)) == info.def);
    }
    bool changed = false;
    CHECK(setTune("bladedriptausec", 33.f, &changed) && changed && tune(Tune::bladeDripTauSec) == 33.f); // any case
    CHECK(setTune("BladeDripTauSec", 33.f, &changed) && !changed);
    CHECK(setTune("BladeDripTauSec", 1e9f) && tune(Tune::bladeDripTauSec) == 120.f); // held to the range
    CHECK(!setTune("NoSuchKey", 1.f) && !setTune("DropMl", NAN) && !setTune(nullptr, 1.f));
    // The impact threshold is a tuning value now.
    resetTune();
    CHECK(computeKineticImpactSeverity(2.5f) < 0.f);
    setTune("ImpactMinStep", 2.f);
    CHECK(computeKineticImpactSeverity(2.5f) > 0.f);
    resetTune();
}
} // namespace

int main() {
    test_passive_stain_matches_the_forensic_series();
    test_stain_classes_have_real_sizes();
    test_blade_film_stops_dripping();
    test_blade_cast_off_takes_liquid();
    test_blade_gets_wet_from_each_hit_when_fully_stained();
    test_blade_mark_sizes();
    test_pool_volume_and_radius();
    test_drying_and_units();
    test_floor_strike();
    test_game_blood_pattern();
    test_find_clean_routine();
    test_bleeding_lasts();
    test_tuning_table();
    if (failures) {
        std::fprintf(stderr, "%d blood fluid check(s) failed\n", failures);
        return 1;
    }
    std::puts("blood fluid tests passed");
    return 0;
}
