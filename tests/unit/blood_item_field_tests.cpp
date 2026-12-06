// Blood on an item as a liquid with a volume (blood_item_field.h).
#include "blood_item_field.h"
#include <chrono>
#include <cstdio>
#include <vector>

namespace {
int failures = 0;

void check(bool ok, const char* msg, int line) {
    if (!ok) {
        std::fprintf(stderr, "FAIL (%d): %s\n", line, msg);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

using namespace fp::itemfield;

// A sword as the game has it: long along Y, wide along X, thin along Z. The grip from Y = 0 to 18 (2.4 cm wide),
// the guard from 18 to 20 (18 cm wide), the blade from 20 to 112 (3.2 cm wide). Two faces for each part.
std::vector<float> sword() {
    std::vector<float> v;
    auto vertex = [&](float x, float y, float z) { v.insert(v.end(), {0.f, 0.f, x, y, z}); };
    auto part = [&](float halfWide, float y0, float y1) {
        for (float z : {0.3f, -0.3f}) {
            vertex(-halfWide, y0, z); vertex(halfWide, y0, z); vertex(halfWide, y1, z);
            vertex(-halfWide, y0, z); vertex(halfWide, y1, z); vertex(-halfWide, y1, z);
        }
    };
    part(1.2f, 0.f, 18.f);
    part(9.f, 18.f, 20.f);
    part(1.6f, 20.f, 112.f);
    return v;
}

const float tipDown[3] = {0.f, gravityCmS2, 0.f}, tipUp[3] = {0.f, -gravityCmS2, 0.f}, edgeDown[3] = {gravityCmS2, 0.f, 0.f};

bool build(Field& field) {
    const std::vector<float> mesh = sword();
    return field.build(mesh.data(), mesh.size() / 5, 1);
}
double total(const Field& f) { return f.wetMl() + f.dryMl() + f.hangMl() + f.droppedMl() + f.beadDryMl(); }
bool kept(const Field& f) { return std::fabs(total(f) - f.inMl()) < 1e-4 * (std::max)(f.inMl(), 1.0); }

struct Run {
    unsigned drops = 0;
    float minY = 1e9f, maxY = -1e9f, minX = 1e9f, maxX = -1e9f, smallest = 1e9f, largest = 0.f;
};
Run run(Field& field, const float accel[3], float seconds, float dt = 1.f / 60.f) {
    Run r;
    for (float t = 0.f; t < seconds; t += dt)
        r.drops += field.step(dt, accel, [&](const Drop& d) {
            r.minY = (std::min)(r.minY, d.local[1]); r.maxY = (std::max)(r.maxY, d.local[1]);
            r.minX = (std::min)(r.minX, d.local[0]); r.maxX = (std::max)(r.maxX, d.local[0]);
            r.smallest = (std::min)(r.smallest, d.ml); r.largest = (std::max)(r.largest, d.ml);
        });
    return r;
}
float maxWet(const Field& f) {
    float most = 0.f;
    for (int i = 0; i < f.along(); ++i)
        for (int j = 0; j < f.across(); ++j) most = (std::max)(most, f.wet(i, j));
    return most;
}
const float cut[3] = {0.4f, 70.f, 0.3f}; // a cut on the blade, 70 cm from the pommel

void test_the_grid_comes_from_the_mesh() {
    Field field;
    CHECK(build(field));
    CHECK(field.longAxis() == 1 && field.wideAxis() == 0 && field.thinAxis() == 2);
    CHECK(field.cellCm() == baseCellCm && field.along() >= 448 && field.across() >= 72);
    int i = 0, j = 0;
    const float onBlade[3] = {0.f, 60.f, 0.f}, beside[3] = {5.f, 60.f, 0.f}, guardEnd[3] = {8.f, 19.f, 0.f}, grip[3] = {0.f, 9.f, 0.f};
    CHECK(field.cellOf(onBlade, i, j) && field.solid(i, j));
    CHECK(field.cellOf(beside, i, j) && !field.solid(i, j)); // air beside the blade
    CHECK(field.cellOf(guardEnd, i, j) && field.solid(i, j));
    CHECK(field.cellOf(grip, i, j) && field.solid(i, j));
    const float outside[3] = {0.f, 150.f, 0.f};
    CHECK(!field.cellOf(outside, i, j));
    // No hint: the long axis is the largest size.
    Field guess;
    const std::vector<float> mesh = sword();
    CHECK(guess.build(mesh.data(), mesh.size() / 5, -1) && guess.longAxis() == 1 && guess.wideAxis() == 0);
    // Bad input makes no grid.
    Field bad;
    CHECK(!bad.build(nullptr, 6, 1) && !bad.built());
    CHECK(!bad.build(mesh.data(), 2, 1));
    std::vector<float> nan = mesh;
    nan[3] = NAN;
    CHECK(!bad.build(nan.data(), nan.size() / 5, 1));
}

void test_a_hit_lands_as_its_volume() {
    Field field;
    CHECK(build(field));
    CHECK(field.deposit(cut, 6.f, 1.5f, 1.f) == 1.f);
    CHECK(std::fabs(field.wetMl() - 1.0) < 1e-4 && field.inMl() == 1.0 && kept(field));
    // All of it is on the blade: no cell beside the blade has blood.
    int i = 0, j = 0;
    const float beside[3] = {2.2f, 70.f, 0.f};
    CHECK(field.cellOf(beside, i, j) && field.wet(i, j) == 0.f);
    // A hit point beside the blade (as a play log had) goes to the nearest cell of the blade.
    const float off[3] = {3.f, 50.1f, 0.f};
    CHECK(field.deposit(off, 0.2f, 0.2f, 0.25f) == 0.25f && kept(field));
    const float edge[3] = {1.5f, 50.1f, 0.f};
    CHECK(field.cellOf(edge, i, j) && field.wet(i, j) > 0.f);
    // A point far from the item has no place: nothing lands, and nothing is counted.
    const float far[3] = {0.f, 135.f, 0.f};
    CHECK(field.deposit(far, 1.f, 1.f, 0.5f) == 0.f && std::fabs(field.inMl() - 1.25) < 1e-9);
    // Bad input.
    const float nan[3] = {NAN, 0.f, 0.f};
    CHECK(field.deposit(nan, 1.f, 1.f, 1.f) == 0.f && field.deposit(cut, 1.f, 1.f, -1.f) == 0.f && field.deposit(cut, 1.f, 1.f, NAN) == 0.f);
}

void test_tip_down_the_blood_runs_to_the_tip_and_drips_there() {
    Field field;
    CHECK(build(field));
    field.deposit(cut, 6.f, 1.5f, 1.5f);
    const Run first = run(field, tipDown, 30.f);
    CHECK(first.drops >= 3 && first.minY > 110.f); // each drop leaves at the tip
    CHECK(kept(field));
    // One drop from a weapon under gravity is the tuning value (0.04 mL; measured drops are 0.037 to 0.122 mL).
    CHECK(std::fabs(first.smallest - fp::blood::tune(fp::blood::Tune::bladeDropMl)) < 1e-6f && first.largest == first.smallest);
    // The run left a film on its way: the blade between the cut and the tip is wet, and no deeper than the film that stays.
    int i = 0, j = 0;
    const float below[3] = {0.4f, 95.f, 0.f};
    CHECK(field.cellOf(below, i, j) && field.wet(i, j) > 0.3f * holdCm);
    // With no drying a thin film drains for many minutes (h goes down as 1 / sqrt(time)): drops still leave.
    Field noDry;
    CHECK(build(noDry));
    noDry.deposit(cut, 6.f, 1.5f, 1.5f);
    run(noDry, tipDown, 120.f, 1.f / 30.f);
    CHECK(maxWet(noDry) > 1.65f * holdCm + flowEps && !noDry.atRest());
    // The blood dries while it runs, and that ends it: the time of the last drop comes out of the model.
    float lastDropAt = 0.f;
    unsigned late = 0;
    for (int second = 30; second < 300; ++second) {
        const unsigned drops = run(field, tipDown, 1.f, 1.f / 30.f).drops;
        field.dry(1.f);
        if (drops) lastDropAt = float(second + 1);
        if (second >= 240) late += drops;
    }
    std::printf("[INFO] blade liquid: 1.5 mL at 70 cm, tip down: %.0f%% fell as drops, the last drop at %.0f s\n",
                100.0 * field.droppedMl() / field.inMl(), double(lastDropAt));
    CHECK(late == 0);
    // The deep places are still wet at 300 s. When all of it is dry, nothing runs and no step does work.
    field.dry(100000.f);
    run(field, tipDown, 0.5f);
    CHECK(field.atRest() && field.wetMl() == 0.0);
    CHECK(lastDropAt < 240.f);
    CHECK(field.droppedMl() > 0.2 && field.droppedMl() < field.inMl() && field.dryMl() > 0.3 && kept(field));
}

void test_tip_up_the_blood_runs_down_to_the_guard_and_the_grip() {
    Field field;
    CHECK(build(field));
    field.deposit(cut, 6.f, 1.5f, 3.f);
    const Run r = run(field, tipUp, 120.f, 1.f / 30.f);
    // It leaves from the lower side of the guard (where the guard is wider than the grip) and from the pommel end,
    // where the hand is. Nothing leaves from the blade.
    CHECK(r.drops >= 2 && r.maxY < 18.5f && r.minY < 1.f);
    CHECK(kept(field));
    int i = 0, j = 0;
    const float above[3] = {0.4f, 95.f, 0.f};
    CHECK(field.cellOf(above, i, j) && field.wet(i, j) == 0.f); // nothing ran up the blade
}

void test_a_level_blade_drips_from_its_lower_edge() {
    Field field;
    CHECK(build(field));
    field.deposit(cut, 6.f, 1.5f, 1.5f);
    const Run r = run(field, edgeDown, 30.f);
    CHECK(r.drops >= 3 && r.minX > 1.2f && r.maxX < 1.8f); // the edge that is down
    CHECK(r.minY > 70.f - 8.f && r.maxY < 70.f + 8.f);    // below the cut, not at an end
    CHECK(kept(field));
}

void test_a_long_edge_makes_drops() {
    // Blood along 16 cm of a level blade: each cell of the edge holds much less than one drop. The liquid that
    // hangs collects into beads, so drops leave. (With no collecting, 80% of the blood hung and no drop left.)
    Field field;
    CHECK(build(field));
    field.deposit(cut, 8.f, 1.5f, 1.f);
    const Run r = run(field, edgeDown, 30.f);
    CHECK(r.drops >= 10 && field.hangMl() < 0.4 && kept(field));
}

void test_the_film_that_stays_is_not_even() {
    Field field;
    CHECK(build(field));
    field.deposit(cut, 6.f, 1.5f, 1.5f);
    for (int second = 0; second < 90; ++second) { run(field, tipDown, 1.f, 1.f / 30.f); field.dry(1.f); }
    field.dry(100000.f);
    CHECK(field.wetMl() == 0.0);
    // The stain that the run left between the cut and the tip: its depth changes from place to place, and the run
    // did not paint all of the blade's width there (it went on as runs, not as one front).
    float least = 1e9f, most = 0.f;
    unsigned stained = 0, clean = 0;
    for (float y = 80.f; y < 100.f; y += 0.25f)
        for (float x = -1.4f; x < 1.5f; x += 0.25f) {
            int i = 0, j = 0;
            const float at[3] = {x, y, 0.f};
            if (!field.cellOf(at, i, j) || !field.solid(i, j)) continue;
            const float d = field.dried(i, j);
            if (!(d > 0.f)) { ++clean; continue; }
            ++stained;
            least = (std::min)(least, d);
            most = (std::max)(most, d);
        }
    CHECK(stained > 40 && clean > 40 && most > 1.6f * least);
}

void test_no_blood_no_drops() {
    Field field;
    CHECK(build(field));
    CHECK(run(field, tipDown, 5.f).drops == 0 && field.inMl() == 0.0 && field.version() == 0);
    // A film that is no deeper than the film that stays does not run, and it does not drip.
    field.deposit(cut, 8.f, 1.5f, 0.004f);
    CHECK(maxWet(field) < 0.35f * holdCm);
    CHECK(run(field, tipDown, 60.f).drops == 0 && field.droppedMl() == 0.0 && field.atRest());
    const float nan[3] = {NAN, 0.f, 0.f};
    CHECK(field.step(0.016f, nan, [](const Drop&) {}) == 0 && field.step(0.f, tipDown, [](const Drop&) {}) == 0);
}

void test_a_swing_throws_small_drops_from_the_tip() {
    Field still, swung;
    CHECK(build(still) && build(swung));
    const float nearTip[3] = {0.2f, 104.f, 0.f};
    still.deposit(nearTip, 5.f, 1.4f, 1.f);
    swung.deposit(nearTip, 5.f, 1.4f, 1.f);
    const float swing[3] = {0.f, 30.f * gravityCmS2, 0.f}; // 30 g along the blade to the tip
    const Run a = run(still, tipDown, 0.3f), b = run(swung, swing, 0.3f);
    CHECK(b.drops > a.drops + 5 && b.minY > 110.f);
    CHECK(b.largest < 0.25f * fp::blood::tune(fp::blood::Tune::bladeDropMl) && b.smallest >= dropMinMl);
    CHECK(kept(swung) && swung.droppedMl() > still.droppedMl());
}

void test_dry_blood_stays() {
    Field field;
    CHECK(build(field));
    field.deposit(cut, 6.f, 1.5f, 1.f);
    run(field, tipDown, 2.f); // some of it hangs at no edge yet; some film is on the blade
    const double wetBefore = field.wetMl();
    // Half of the time in which the floor's film dries: the item's thin film (30 micrometres) is dry, deep blood is not.
    field.dry(0.5f * fp::blood::tune(fp::blood::Tune::floorFilmDrySec));
    CHECK(field.dryMl() > 0.0 && field.wetMl() < wetBefore && field.wetMl() > 0.0 && kept(field));
    field.dry(100000.f);
    CHECK(field.wetMl() == 0.0 && field.hangMl() == 0.0 && kept(field));
    const double dryNow = field.dryMl();
    const uint32_t version = field.version();
    CHECK(run(field, tipDown, 10.f).drops == 0 && field.dryMl() == dryNow && field.version() == version); // a stain does not move
    // A clean takes all of it.
    field.clear();
    CHECK(field.dryMl() == 0.0 && field.inMl() == 0.0 && field.version() != version);
}

void test_a_hanging_drop_goes_back_when_the_item_turns() {
    Field field;
    CHECK(build(field));
    const float nearTip[3] = {0.f, 110.f, 0.f};
    field.deposit(nearTip, 1.5f, 1.f, 0.05f);
    float t = 0.f;
    while (field.hangMl() < 0.005 && t < 20.f) { run(field, tipDown, 0.1f); t += 0.1f; }
    CHECK(field.hangMl() >= 0.005 && field.droppedMl() < 0.05);
    const double hung = field.hangMl(), dropped = field.droppedMl();
    run(field, tipUp, 0.1f);
    CHECK(field.hangMl() < hung * 0.01 && field.droppedMl() == dropped && kept(field));
}

void test_a_dried_bead_is_counted() {
    Field field;
    CHECK(build(field));
    const float nearTip[3] = {0.f, 111.f, 0.f};
    field.deposit(nearTip, 1.f, 1.f, 0.03f); // less than one drop
    run(field, tipDown, 30.f);
    CHECK(field.droppedMl() == 0.0 && field.hangMl() > 0.0);
    field.dry(100000.f);
    CHECK(field.hangMl() == 0.0 && field.beadDryMl() > 0.0 && kept(field));
}

void test_the_push_from_the_tip_motion() {
    const float g = 981.f;
    auto size = [](const float v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); };
    float push[3];
    // At rest, and at a steady speed with frames of uneven length: gravity only.
    Motion still;
    const float at[3] = {10.f, 120.f, 5.f};
    for (int k = 0; k < 20; ++k) pushFromMotion(still, at, 0.016f, push);
    CHECK(std::fabs(push[1] + g) < 1.f && std::fabs(push[0]) < 1.f && still.known);
    Motion walk;
    float x = 0.f;
    float worst = 0.f;
    for (int k = 0; k < 200; ++k) {
        const float dt = (k % 3 == 0) ? 0.021f : (k % 3 == 1) ? 0.012f : 0.0167f;
        x += 150.f * dt; // 1.5 m/s
        const float tip[3] = {x, 120.f, 0.f};
        const float accel = pushFromMotion(walk, tip, dt, push);
        if (k > 5) worst = (std::max)(worst, accel);
    }
    CHECK(worst < 0.05f * g && std::fabs(push[1] + g) < 1.f);
    // A steady acceleration of 20 g along X: the push goes to -20 g there, and gravity stays.
    Motion swing;
    float px = 0.f, v = 0.f;
    for (int k = 0; k < 40; ++k) {
        v += 20.f * g * 0.0167f;
        px += v * 0.0167f;
        const float tip[3] = {px, 120.f, 0.f};
        if (v > 5000.f) break; // a tip is not faster than this
        pushFromMotion(swing, tip, 0.0167f, push);
    }
    CHECK(push[0] < -15.f * g && push[0] > -21.f * g && std::fabs(push[1] + g) < 0.05f * g);
    // A jump of the tip (the item was picked up): no push from it, in that frame and in the frames after it.
    Motion jump;
    pushFromMotion(jump, at, 0.016f, push);
    pushFromMotion(jump, at, 0.016f, push);
    const float far[3] = {410.f, 120.f, 5.f};
    CHECK(pushFromMotion(jump, far, 0.016f, push) == 0.f && std::fabs(push[1] + g) < 1e-3f && push[0] == 0.f);
    for (int k = 0; k < 5; ++k) CHECK(pushFromMotion(jump, far, 0.016f, push) < 1.f);
    // A hard jolt that is not a jump (80 cm in one frame, then still): the push is held to 40 g, and it is gone soon.
    Motion jolt;
    pushFromMotion(jolt, at, 0.016f, push);
    pushFromMotion(jolt, at, 0.016f, push);
    const float near[3] = {90.f, 120.f, 5.f};
    CHECK(pushFromMotion(jolt, near, 0.016f, push) <= pushMostCmS2 + 1.f && size(push) <= pushMostCmS2 + g + 1.f);
    float after = 0.f;
    for (int k = 0; k < 12; ++k) after = pushFromMotion(jolt, near, 0.016f, push);
    CHECK(after < 1.f * g);
    // A first frame, a frame of no time, a pause, and bad input: gravity only, and the motion starts again.
    Motion fresh;
    CHECK(pushFromMotion(fresh, at, 0.016f, push) == 0.f && fresh.known && push[1] == -g);
    CHECK(pushFromMotion(fresh, near, 0.f, push) == 0.f && pushFromMotion(fresh, at, 1.f, push) == 0.f);
    const float bad[3] = {NAN, 0.f, 0.f};
    CHECK(pushFromMotion(fresh, bad, 0.016f, push) == 0.f && !fresh.known && push[1] == -g);
    CHECK(pushFromMotion(fresh, nullptr, 0.016f, push) == 0.f);
}

void test_texel() {
    Field field;
    CHECK(build(field));
    field.deposit(cut, 6.f, 1.5f, 1.f);
    int i = 0, j = 0;
    uint16_t texel[4];
    CHECK(field.cellOf(cut, i, j));
    field.texel(i, j, texel);
    CHECK(texel[2] == 65535 && texel[1] == 0 && std::fabs(float(texel[3]) / 65535.f * depthFullCm - field.wet(i, j)) < 2e-5f);
    field.dry(100000.f);
    field.texel(i, j, texel);
    CHECK(texel[1] == 65535 && texel[3] > 0);
    const float beside[3] = {5.f, 60.f, 0.f};
    CHECK(field.cellOf(beside, i, j));
    field.texel(i, j, texel);
    CHECK(texel[2] == 0 && texel[3] == 0);
}

void test_cost() {
    Field field;
    CHECK(build(field));
    for (float y : {40.f, 60.f, 80.f, 100.f}) {
        const float at[3] = {0.f, y, 0.f};
        field.deposit(at, 8.f, 1.5f, 1.f);
    }
    const float tilted[3] = {0.3f * gravityCmS2, 0.95f * gravityCmS2, 0.f};
    const auto t0 = std::chrono::steady_clock::now();
    for (int k = 0; k < 600; ++k) field.step(1.f / 60.f, tilted, [](const Drop&) {});
    const double movingUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 600.0;
    field.dry(100000.f); // slow lines of a thick film drain for a long time; dry blood does not run
    run(field, tilted, 0.5f);
    CHECK(field.atRest());
    const auto t1 = std::chrono::steady_clock::now();
    for (int k = 0; k < 6000; ++k) field.step(1.f / 60.f, tilted, [](const Drop&) {});
    const double restUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t1).count() / 6000.0;
    std::printf("[PERF] blade liquid: %.1f us a step while 4 mL runs, %.3f us a step at rest\n", movingUs, restUs);
    // Limits that hold on a PC that also runs other heavy jobs at low priority (230 us and 0.005 us were measured alone).
    CHECK(movingUs < 3000.0 && restUs < 20.0);
}
} // namespace

int main() {
    test_the_grid_comes_from_the_mesh();
    test_a_hit_lands_as_its_volume();
    test_tip_down_the_blood_runs_to_the_tip_and_drips_there();
    test_tip_up_the_blood_runs_down_to_the_guard_and_the_grip();
    test_a_level_blade_drips_from_its_lower_edge();
    test_a_long_edge_makes_drops();
    test_the_film_that_stays_is_not_even();
    test_no_blood_no_drops();
    test_a_swing_throws_small_drops_from_the_tip();
    test_dry_blood_stays();
    test_a_hanging_drop_goes_back_when_the_item_turns();
    test_a_dried_bead_is_counted();
    test_the_push_from_the_tip_motion();
    test_texel();
    test_cost();
    if (failures) {
        std::fprintf(stderr, "%d blade liquid check(s) failed\n", failures);
        return 1;
    }
    std::printf("[PASS] blade liquid: blood on an item runs, drips, dries, and keeps its volume\n");
    return 0;
}
