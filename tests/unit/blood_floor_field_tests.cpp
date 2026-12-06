// Blood on the floor as a liquid with a volume (blood_floor_field.h): nothing makes or loses blood.
#include "blood_floor_field.h"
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

using namespace fp::floorfield;

float filmCm = 0.02f; // set in main from the tuning table

Field field; // static: its tiles are large

// The wet area (cm2) and its centre.
struct Wet { float area, x, z; };
Wet wetOf(float above) {
    double area = 0.0, sx = 0.0, sz = 0.0;
    for (const Tile& t : field.tiles()) {
        if (!t.used) continue;
        for (int iz = 0; iz < tileCells; ++iz)
            for (int ix = 0; ix < tileCells; ++ix)
                if (t.depth[iz * tileCells + ix] > above) {
                    area += 1.0;
                    sx += double(t.tx * tileCells + ix);
                    sz += double(t.tz * tileCells + iz);
                }
    }
    return {float(area), area > 0.0 ? float(sx / area) : 0.f, area > 0.0 ? float(sz / area) : 0.f};
}

// Millilitres on the floor within `radius` of a place.
float volumeNear(float x, float z, float radius) {
    float sum = 0.f;
    for (float dz = -radius; dz <= radius; dz += 1.f)
        for (float dx = -radius; dx <= radius; dx += 1.f)
            if (dx * dx + dz * dz <= radius * radius) sum += field.depthAt(x + dx, z + dz);
    return sum;
}

void test_a_pool_has_the_area_of_its_volume() {
    // 35 mL (the lightest wound's loss) at one place becomes a pool of the pool depth: about 15 cm wide. It lies
    // on all four sides of the place (the place is at a corner of four tiles).
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    field.relax(1500);
    CHECK(std::fabs(field.totalMl() - 35.0) < 0.01);
    const Wet wet = wetOf(filmCm);
    const float radius = std::sqrt(wet.area / 3.14159f), expected = fp::blood::poolRadiusCm(35.f);
    CHECK(std::fabs(radius - expected) < 0.12f * expected);
    CHECK(std::fabs(wet.x) < 1.5f && std::fabs(wet.z) < 1.5f);
    CHECK(field.depthAt(-4.f, -4.f) > filmCm && field.depthAt(4.f, 4.f) > filmCm && field.depthAt(-4.f, 4.f) > filmCm);
    CHECK(field.tilesUsed() == 4);
    // It is at rest: more steps change nothing.
    const float before = field.depthAt(3.f, 0.f);
    field.relax(200);
    CHECK(std::fabs(field.depthAt(3.f, 0.f) - before) < 0.005f);
}

void test_two_near_pools_merge() {
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    field.deposit(12.f, 0.f, 35.f);
    field.relax(1500);
    CHECK(field.depthAt(6.f, 0.f) > filmCm); // liquid between the two places
    const Wet wet = wetOf(filmCm);
    CHECK(std::fabs(wet.area - 70.f / fp::blood::tune(fp::blood::Tune::poolDepthCm)) < 0.15f * 350.f);
    // Far apart, they stay two pools.
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    field.deposit(40.f, 0.f, 35.f);
    field.relax(1500);
    CHECK(field.depthAt(20.f, 0.f) == 0.f);
}

void test_a_drag_only_moves_blood() {
    // A part of 9 cm radius is pulled 4 m through a pool of 35 mL.
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    field.relax(1500);
    Contact part;
    for (float x = -30.f; x <= 400.f; x += 1.2f) {
        field.sweep(part, x, 0.f, 9.f);
        field.relax(1);
        CHECK(std::fabs(field.totalMl() + double(part.loadMl) - 35.0) < 0.02); // at each step
    }
    // The pool is gone from its place: most of it went along the trail.
    CHECK(field.depthAt(0.f, 0.f) <= filmCm + 1e-4f);
    // The trail ends: its length is of the order of volume / (width x film) = 35 / (18 x 0.02) = 97 cm, and
    // longer because the film gets thinner as the load runs out. It does not reach the end of the pull.
    float last = 0.f;
    for (float x = 10.f; x <= 400.f; x += 1.f)
        if (field.depthAt(x, 0.f) > 0.1f * filmCm) last = x;
    CHECK(last > 80.f && last < 330.f);
    CHECK(part.loadMl < 1.0f);
    // The film gets thinner along the trail.
    CHECK(field.depthAt(40.f, 3.f) + field.depthAt(40.f, -3.f) > field.depthAt(last - 15.f, 3.f) + field.depthAt(last - 15.f, -3.f));
}

void test_a_trail_is_not_even_across_its_width() {
    // The same pull as above. The part carries its blood in lanes, and it does not press evenly.
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    field.relax(1500);
    Contact part;
    for (float x = -30.f; x <= 400.f; x += 1.2f) {
        field.sweep(part, x, 0.f, 9.f);
        field.relax(1);
    }
    // Each lane ends at its own place: the ends of the lanes are spread over more than 20 cm.
    float nearest = 1e9f, farthest = 0.f;
    for (float z = -7.f; z <= 7.f; z += 2.f) {
        float last = 0.f;
        for (float x = 20.f; x <= 400.f; x += 1.f)
            if (field.depthAt(x, z) > 0.1f * filmCm) last = x;
        nearest = (std::min)(nearest, last);
        farthest = (std::max)(farthest, last);
    }
    CHECK(farthest - nearest > 20.f);
    // Across the width, 50 cm along the trail, the thickest line holds more than twice the thinnest one.
    float thin = 1e9f, thick = 0.f;
    for (float z = -7.f; z <= 7.f; z += 1.f) {
        float line = 0.f;
        for (float x = 45.f; x < 55.f; x += 1.f) line += field.depthAt(x, z);
        thin = (std::min)(thin, line);
        thick = (std::max)(thick, line);
    }
    CHECK(thick > 2.f * thin);
    // The load is the sum of the lanes.
    float sum = 0.f;
    for (float v : part.lane) sum += v;
    CHECK(std::fabs(sum - part.loadMl) < 1e-4f);
}

void test_a_dry_floor_gives_nothing() {
    field.clear();
    Contact part;
    for (float x = 0.f; x <= 200.f; x += 1.f) field.sweep(part, x, 0.f, 9.f);
    CHECK(field.totalMl() == 0.0 && part.loadMl == 0.f);
}

void test_a_lifted_part_leaves_nothing_between() {
    // The part takes blood, is lifted, and lands 60 cm away: the floor between the two places stays dry.
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    field.relax(1500);
    Contact part;
    for (float x = -12.f; x <= 12.f; x += 1.f) field.sweep(part, x, 0.f, 5.f);
    CHECK(part.loadMl > 1.f);
    Field::lift(part);
    field.sweep(part, 80.f, 0.f, 5.f);
    for (float x = 30.f; x <= 70.f; x += 2.f) CHECK(field.depthAt(x, 0.f) == 0.f);
    CHECK(field.depthAt(80.f, 0.f) > 0.f); // and it leaves a print where it lands
}

void test_a_print_fades_from_step_to_step() {
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    field.relax(1500);
    Contact foot;
    field.sweep(foot, 0.f, 0.f, 5.f);
    // A place on the floor takes a little more or less (the contact is not even), so one print can hold more
    // than the print before it. Over the walk the prints fade: the load only goes down, and the last two prints
    // together hold less than 60% of the first two.
    float print[7]{}, load = foot.loadMl;
    int prints = 0;
    for (int step = 1; step <= 6; ++step) {
        Field::lift(foot);
        field.sweep(foot, 70.f * float(step), 0.f, 5.f);
        print[step] = volumeNear(70.f * float(step), 0.f, 7.f); // the blood of the whole print
        CHECK(foot.loadMl < load);
        load = foot.loadMl;
        if (print[step] > 0.02f) ++prints;
    }
    if (!(print[5] + print[6] < 0.6f * (print[1] + print[2])))
        std::fprintf(stderr, "prints (mL): %.3f %.3f %.3f %.3f %.3f %.3f\n", double(print[1]), double(print[2]), double(print[3]),
                     double(print[4]), double(print[5]), double(print[6]));
    CHECK(print[5] + print[6] < 0.6f * (print[1] + print[2]));
    CHECK(prints >= 3);
}

void test_blood_runs_downhill() {
    field.clear();
    field.tiltX = -0.02f; // the floor falls 2 cm for each metre towards +x
    field.deposit(0.f, 0.f, 35.f);
    field.relax(3000);
    field.tiltX = 0.f;
    CHECK(wetOf(filmCm).x > 3.f);
    CHECK(std::fabs(field.totalMl() - 35.0) < 0.01);
}

void test_liquid_at_rest_costs_nothing() {
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    CHECK(field.relax(1) > 0);
    field.relax(1500);
    CHECK(field.relax(1) == 0); // the pool is at rest: no tile is stepped
    // New blood wakes its tile and the tiles beside it; a pool far away stays at rest.
    field.deposit(500.f, 500.f, 35.f);
    field.relax(4000); // a pool of 35 mL can take about 2,300 passes to come to rest (its edge creeps)
    field.deposit(2.f, 2.f, 5.f);
    const unsigned stepped = field.relax(1);
    if (!(stepped >= 1 && stepped <= 4)) std::fprintf(stderr, "stepped %u of %u tiles\n", stepped, field.tilesUsed());
    CHECK(stepped >= 1 && stepped <= 4);
    CHECK(std::fabs(field.totalMl() - 75.0) < 0.01);
}

void test_blood_dries_to_a_stain_that_stays() {
    // A pool and its trail. After the film's drying time, the trail is a stain and the pool is still wet.
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    field.relax(1500);
    Contact part;
    for (float x = -30.f; x <= 150.f; x += 1.2f) field.sweep(part, x, 0.f, 9.f);
    Field::lift(part);
    field.deposit(-200.f, 0.f, 35.f); // a second pool, which nothing touches
    field.relax(1500);
    const double before = field.totalMl();
    const float trail = field.depthAt(60.f, 3.f) + field.depthAt(60.f, -3.f);
    CHECK(trail > 0.f && field.dryAt(60.f, 3.f) == 0.f);
    field.dry(fp::blood::tune(fp::blood::Tune::floorFilmDrySec));
    CHECK(std::fabs(field.totalMl() - before) < 0.01); // drying keeps the blood: it only changes its state
    CHECK(field.depthAt(60.f, 3.f) == 0.f && field.depthAt(60.f, -3.f) == 0.f);
    CHECK(std::fabs(field.dryAt(60.f, 3.f) + field.dryAt(60.f, -3.f) - trail) < 1e-5f);
    CHECK(field.depthAt(-200.f, 0.f) > 0.5f * fp::blood::tune(fp::blood::Tune::poolDepthCm)); // the pool is still liquid
    CHECK(field.dryAt(-200.f, 0.f) > 0.f);                                                    // with a dried share
    // When all of it is dry, a dry part that crosses the trail takes nothing and changes nothing.
    field.dry(1e6f);
    CHECK(field.wetMl() == 0.0 && std::fabs(field.totalMl() - before) < 0.01);
    Contact second;
    const float stain = field.dryAt(60.f, 3.f);
    for (float z = -40.f; z <= 40.f; z += 1.f) field.sweep(second, 60.f, z, 6.f);
    CHECK(second.loadMl == 0.f && field.dryAt(60.f, 3.f) == stain);
    // The stain is not a wall: new blood on it flows as on a floor.
    field.deposit(60.f, 0.f, 10.f);
    field.relax(800);
    CHECK(field.depthAt(63.f, 0.f) > filmCm);
}

void test_a_full_field_gives_up_its_oldest_dry_stain() {
    field.clear();
    for (unsigned k = 0; k < tileLimit; ++k) {
        field.deposit(float(k) * 64.f + 5.f, 5.f, 1.f, 3.f);
        field.relax(1);
    }
    field.dry(1e6f); // every tile holds a dried stain only
    CHECK(field.tilesUsed() == tileLimit && field.wetMl() == 0.0 && std::fabs(field.dryMl() - double(tileLimit)) < 0.01);
    field.deposit(-500.f, -500.f, 2.f);
    CHECK(field.tilesUsed() == tileLimit && field.lostMl() == 0.0);
    CHECK(std::fabs(field.recycledMl() - 1.0) < 0.01);       // one stain of 1 mL gave its tile
    CHECK(field.dryAt(5.f, 5.f) == 0.f && field.dryAt(64.f + 5.f, 5.f) > 0.f); // the oldest one, not the next
    CHECK(std::fabs(field.totalMl() + field.recycledMl() - double(tileLimit + 2)) < 0.01);
    CHECK(field.depthAt(-500.f, -500.f) > 0.f);
}

void test_a_body_at_rest_leaves_its_pool_at_rest() {
    // A body lies in its pool for 60 s: three parts touch the floor at each step and do not move. The pool
    // takes its usual size, the parts take what they can hold one time, and then nothing moves.
    field.clear();
    Contact part[3];
    const float at[3][2] = {{0.f, 0.f}, {14.f, -6.f}, {-12.f, 8.f}}, radius[3] = {9.f, 5.f, 5.f};
    double in = 0.0;
    for (int step = 0; step < 3000; ++step) {
        if (step < 1500) { field.deposit(0.f, 0.f, 35.f / 1500.f); in += 35.0 / 1500.0; }
        for (int p = 0; p < 3; ++p) field.sweep(part[p], at[p][0], at[p][1], radius[p]);
        field.relax(2);
    }
    for (int k = 0; k < 2500; ++k) {
        for (int p = 0; p < 3; ++p) field.sweep(part[p], at[p][0], at[p][1], radius[p]);
        field.relax(1);
    }
    for (int p = 0; p < 3; ++p) field.sweep(part[p], at[p][0], at[p][1], radius[p]);
    CHECK(field.relax(1) == 0); // at rest, with the parts still on the floor
    double carried = 0.0;
    for (const Contact& c : part) carried += double(c.loadMl);
    CHECK(std::fabs(field.totalMl() + carried - in) < 0.02);
    const float radiusNow = std::sqrt(wetOf(filmCm).area / 3.14159f), expected = fp::blood::poolRadiusCm(float(in - carried));
    CHECK(std::fabs(radiusNow - expected) < 0.2f * expected);
    CHECK(field.depthAt(0.f, 0.f) > 0.5f * fp::blood::tune(fp::blood::Tune::poolDepthCm)); // no hole under the body
}

void test_a_jump_between_two_calls_draws_nothing() {
    // The caller skipped steps: the part is "down" at both calls, 50 cm apart. That is a lift and a landing.
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    field.relax(1500);
    Contact part;
    for (float x = -12.f; x <= 12.f; x += 1.f) field.sweep(part, x, 0.f, 5.f);
    CHECK(part.loadMl > 1.f);
    field.sweep(part, 62.f, 0.f, 5.f); // no lift() in between
    for (float x = 22.f; x <= 52.f; x += 2.f) CHECK(field.depthAt(x, 0.f) == 0.f);
    CHECK(field.depthAt(62.f, 0.f) > 0.f);
    // A slide of less than the footprint still joins.
    field.sweep(part, 70.f, 0.f, 5.f);
    CHECK(field.depthAt(66.f, 0.f) > 0.f);
}

void test_a_sweep_reports_what_it_took() {
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    field.relax(1500);
    Contact part;
    const float took = field.sweep(part, 0.f, 0.f, 5.f);
    CHECK(took > 0.5f && std::fabs(took - part.loadMl) < 1e-4f);
    Field::lift(part);
    CHECK(field.sweep(part, 300.f, 300.f, 5.f) == 0.f); // on a dry floor it takes nothing (it leaves a print)
    // A part with no blood over a floor with no blood changes nothing and makes no tile.
    field.clear();
    Contact dry;
    for (float x = 0.f; x < 500.f; x += 3.f) CHECK(field.sweep(dry, x, 0.f, 9.f) == 0.f);
    CHECK(field.tilesUsed() == 0 && dry.down && dry.x > 490.f);
}

void test_a_bloody_foot_runs_dry() {
    // A foot steps in a pool and then walks 30 m on a dry floor. Its load reaches exactly 0, and from then on
    // it makes no tile: a foot that was bloody one time must not use up the field.
    field.clear();
    field.deposit(0.f, 0.f, 35.f);
    field.relax(1500);
    Contact foot;
    for (int k = 0; k < 10; ++k) field.sweep(foot, 0.f, 0.f, 5.f);
    CHECK(foot.loadMl > 1.f);
    const double all = field.totalMl() + double(foot.loadMl);
    unsigned tilesWhenDry = 0, dryAtStep = 0;
    for (unsigned step = 1; step <= 45; ++step) {
        Field::lift(foot);
        for (int k = 0; k < 10; ++k) field.sweep(foot, 68.f * float(step), 0.f, 5.f);
        if (!dryAtStep && foot.loadMl == 0.f) { dryAtStep = step; tilesWhenDry = field.tilesUsed(); }
    }
    if (!(dryAtStep > 3 && dryAtStep < 40)) std::fprintf(stderr, "foot: dry at step %u, load %.5f, tiles %u\n", dryAtStep, double(foot.loadMl), field.tilesUsed());
    CHECK(dryAtStep > 3 && dryAtStep < 40);
    CHECK(foot.loadMl == 0.f && field.tilesUsed() == tilesWhenDry);
    CHECK(std::fabs(field.totalMl() - all) < 0.02);
}

void test_a_recycled_place_is_told_to_the_picture() {
    field.clear();
    for (unsigned k = 0; k < tileLimit; ++k) {
        field.deposit(float(k % 32u) * 64.f + 5.f, float(k / 32u) * 64.f + 5.f, 1.f, 3.f);
        if (k % 8u == 7u) field.relax(1);
    }
    field.relax(1);
    field.dry(1e6f);
    unsigned told = 0;
    field.takeVacated([&](const Vacated&) { ++told; });
    CHECK(told == 0);
    field.deposit(-500.f, -500.f, 2.f);
    int tx = 99, tz = 99;
    field.takeVacated([&](const Vacated& v) { ++told; tx = v.tx; tz = v.tz; });
    CHECK(told == 1 && tx == 0 && tz == 0); // the oldest stain's place
    field.takeVacated([&](const Vacated&) { ++told; });
    CHECK(told == 1);
}

void test_wet_blood_never_gives_its_tile() {
    // Every tile holds wet blood, and passes went by. New blood at a new place finds no tile: it is counted as
    // lost, and no tile is recycled.
    field.clear();
    for (unsigned k = 0; k < tileLimit; ++k) field.deposit(float(k) * 64.f + 30.f, 30.f, 1.f, 2.f);
    field.relax(3);
    CHECK(field.tilesUsed() == tileLimit);
    field.deposit(-500.f, -500.f, 2.f);
    CHECK(std::fabs(field.lostMl() - 2.0) < 0.001 && field.recycledMl() == 0.0);
    CHECK(std::fabs(field.totalMl() - double(tileLimit)) < 0.01);
}

void test_blood_on_its_way_in_keeps_its_tile() {
    // One dried stain in tile X, which is the only tile without wet blood. A pool at the corner of four tiles
    // runs into X and into two tiles that do not exist, and only one tile is free. In that pass X holds blood
    // on its way in, so X must not give its tile: the blood for the last tile is counted as lost.
    field.clear();
    field.deposit(-30.f, 30.f, 1.f, 2.f); // X is the tile at (-1, 0)
    field.relax(1);
    field.dry(1e6f);
    for (unsigned k = 0; k < tileLimit - 3; ++k) field.deposit(float(k) * 64.f + 30.f, 3000.f, 1.f, 2.f);
    field.relax(700); // each tile comes to rest (a pass steps 24 tiles, so each tile needs its turns)
    CHECK(field.relax(1) == 0);
    field.deposit(0.5f, 0.5f, 35.f); // the cell at the corner, in the tile at (0, 0)
    CHECK(field.tilesUsed() == tileLimit - 1);
    const double all = 1.0 + double(tileLimit - 3) + 35.0;
    CHECK(field.relax(1) == 1); // only the pool's tile is awake
    CHECK(field.tilesUsed() == tileLimit);
    CHECK(field.dryAt(-30.f, 30.f) > 0.f); // X still holds its stain
    CHECK(field.recycledMl() == 0.0 && field.lostMl() > 0.0);
    CHECK(std::fabs(field.totalMl() + field.lostMl() - all) < 0.01);
}

void test_the_picture_follows_the_changes() {
    field.clear();
    field.deposit(0.f, 0.f, 1.f);
    unsigned seen = 0;
    CHECK(field.takeDirty([&](const Tile& t) { seen += t.used ? 1u : 0u; }) == 1 && seen == 1);
    CHECK(field.takeDirty([&](const Tile&) {}) == 0); // nothing changed since
    field.dry(1.f);
    CHECK(field.takeDirty([&](const Tile&) {}) == 1);
}

void test_a_full_field_counts_what_it_cannot_hold() {
    field.clear();
    for (int k = 0; k < int(tileLimit) + 10; ++k) field.deposit(float(k) * 64.f + 5.f, 5.f, 1.f);
    CHECK(field.tilesUsed() == tileLimit);
    CHECK(std::fabs(field.totalMl() + field.lostMl() - double(tileLimit + 10)) < 0.01);
    field.clear();
    CHECK(field.totalMl() == 0.0 && field.lostMl() == 0.0);
}
} // namespace

int main() {
    filmCm = filmDepthCm();
    test_a_pool_has_the_area_of_its_volume();
    test_two_near_pools_merge();
    test_a_drag_only_moves_blood();
    test_a_trail_is_not_even_across_its_width();
    test_a_dry_floor_gives_nothing();
    test_a_lifted_part_leaves_nothing_between();
    test_a_print_fades_from_step_to_step();
    test_blood_runs_downhill();
    test_a_full_field_counts_what_it_cannot_hold();
    test_liquid_at_rest_costs_nothing();
    test_blood_dries_to_a_stain_that_stays();
    test_a_full_field_gives_up_its_oldest_dry_stain();
    test_a_body_at_rest_leaves_its_pool_at_rest();
    test_a_jump_between_two_calls_draws_nothing();
    test_a_sweep_reports_what_it_took();
    test_a_bloody_foot_runs_dry();
    test_a_recycled_place_is_told_to_the_picture();
    test_wet_blood_never_gives_its_tile();
    test_blood_on_its_way_in_keeps_its_tile();
    test_the_picture_follows_the_changes();
    if (failures) {
        std::fprintf(stderr, "%d floor field check(s) failed\n", failures);
        return 1;
    }
    std::printf("[PASS] floor field: pools form and merge, a drag and a step only move blood, volume is constant\n");
    return 0;
}
