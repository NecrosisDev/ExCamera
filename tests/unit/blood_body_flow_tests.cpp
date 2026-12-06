// Blood that runs down a body (blood_body_flow.h): it leaves the body at its lowest point, and no blood is made or lost.
#include "blood_body_flow.h"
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

using namespace fp::bodyflow;

enum Part { pelvis, rThigh, rShin, rFoot, lThigh, lShin, lFoot, belly, chest, head, rShoulder, rUpperArm, rForearm, lShoulder, lUpperArm, lForearm, rHand, lHand };

// A man who stands with his arms down: the height of each part's middle (cm).
const float standing[partCount] = {100.f, 75.f, 35.f, 5.f, 75.f, 35.f, 5.f, 115.f, 135.f, 165.f, 145.f, 125.f, 100.f, 145.f, 125.f, 100.f, 80.f, 80.f};

bool near(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

struct Run {
    double left[partCount]{};
    double firstLeaveSec = -1.0;
    unsigned drops = 0;
};
// A wound on `part` gives `mlPerSec` for `bleedSec`; the body is stepped for `totalSec` in steps of `dt`.
Run run(Body& body, const float* height, int part, float mlPerSec, float bleedSec, float totalSec, float dt = 0.1f) {
    Run r;
    for (float t = 0.f; t < totalSec; t += dt) {
        if (t < bleedSec) add(body, part, mlPerSec * dt);
        Leave leaves[16];
        const unsigned n = step(body, height, dt, leaves, 16);
        for (unsigned i = 0; i < n; ++i) {
            r.left[leaves[i].part] += double(leaves[i].ml);
            ++r.drops;
            if (r.firstLeaveSec < 0.0) r.firstLeaveSec = double(t);
        }
    }
    return r;
}
double leftAll(const Run& r) {
    double sum = 0.0;
    for (double v : r.left) sum += v;
    return sum;
}

void test_a_cut_forearm_drips_from_its_hand() {
    Body body;
    const Run r = run(body, standing, rForearm, 0.1f, 60.f, 120.f);
    CHECK(r.left[rHand] > 2.0);            // most of 6 mL came off the hand
    CHECK(leftAll(r) == r.left[rHand]);    // and from no other part
    CHECK(body.wet[rUpperArm] == 0.f && body.dry[rUpperArm] == 0.f && body.wet[lHand] == 0.f && body.wet[chest] == 0.f); // blood does not run up
    CHECK(body.dry[rForearm] > 0.f && body.dry[rHand] > 0.f); // the run that stays on the arm dries
}

void test_a_cut_chest_runs_down_both_legs() {
    Body body;
    const Run r = run(body, standing, chest, 0.3f, 120.f, 400.f);
    CHECK(r.left[rFoot] > 1.0 && r.left[lFoot] > 1.0);
    CHECK(near(r.left[rFoot], r.left[lFoot], 0.11)); // the two legs are at one height: each gets a half (to two drops)
    CHECK(near(leftAll(r), r.left[rFoot] + r.left[lFoot], 1e-9));
    for (int p : {belly, pelvis, rThigh, rShin, rFoot, lThigh, lShin, lFoot}) CHECK(body.wet[p] + body.dry[p] > 0.f); // its way is bloody
    for (int p : {head, rShoulder, lShoulder, rHand, lHand}) CHECK(body.wet[p] + body.dry[p] == 0.f);
}

void test_a_raised_arm_sends_the_blood_to_the_body() {
    float raised[partCount];
    for (int i = 0; i < partCount; ++i) raised[i] = standing[i];
    raised[rUpperArm] = 160.f; raised[rForearm] = 185.f; raised[rHand] = 205.f; // the right arm is up
    Body body;
    const Run r = run(body, raised, rForearm, 0.3f, 120.f, 500.f);
    CHECK(r.left[rHand] == 0.0 && body.wet[rHand] == 0.f && body.hanging[rHand] == 0.f);
    CHECK(body.wet[rUpperArm] + body.dry[rUpperArm] > 0.f && body.wet[chest] + body.dry[chest] > 0.f);
    CHECK(r.left[rFoot] + r.left[lFoot] > 1.0 && near(leftAll(r), r.left[rFoot] + r.left[lFoot], 1e-9));
}

void test_a_body_that_lies_flat_drips_where_the_wound_is() {
    float flat[partCount];
    for (int i = 0; i < partCount; ++i) flat[i] = 12.f + 0.1f * float(i % 3); // each part within 2 cm of the others
    Body body;
    const Run r = run(body, flat, belly, 0.3f, 60.f, 120.f);
    CHECK(r.left[belly] > 10.0 && leftAll(r) == r.left[belly]);
    for (int p = 0; p < partCount; ++p)
        if (p != belly) CHECK(body.wet[p] == 0.f && body.dry[p] == 0.f);
}

void test_a_little_blood_stays_as_a_run() {
    Body body;
    const float hold = holdMl(rForearm);
    CHECK(hold > 0.2f && hold < 1.f); // 26 cm * 0.8 cm * 0.02 cm
    add(body, rForearm, 0.5f * hold);
    Leave leaves[4];
    unsigned drops = 0;
    for (int i = 0; i < 100; ++i) drops += step(body, standing, 0.1f, leaves, 4);
    CHECK(drops == 0 && body.wet[rHand] == 0.f && body.hanging[rForearm] == 0.f);
    CHECK(body.wet[rForearm] > 0.f && body.dry[rForearm] > 0.f); // after 10 s it is drying, not gone
    for (int i = 0; i < 6000; ++i) step(body, standing, 0.1f, leaves, 4);
    CHECK(body.wet[rForearm] == 0.f && near(body.dry[rForearm], 0.5 * double(hold), 1e-5)); // after 10 minutes it is dry, and all there
    // Dried blood does not move, also when the arm is turned over.
    float raised[partCount];
    for (int i = 0; i < partCount; ++i) raised[i] = standing[i];
    raised[rForearm] = 185.f; raised[rHand] = 205.f; raised[rUpperArm] = 160.f;
    for (int i = 0; i < 600; ++i) drops += step(body, raised, 0.1f, leaves, 4);
    CHECK(drops == 0 && near(body.dry[rForearm], 0.5 * double(hold), 1e-5) && body.wet[rUpperArm] == 0.f);
}

void test_no_blood_is_made_or_lost() {
    Body body;
    // A fight: three wounds, and the body moves from standing to flat and back.
    float pose[partCount];
    double left = 0.0;
    for (int tick = 0; tick < 4000; ++tick) {
        const float lie = 0.5f + 0.5f * std::sin(float(tick) * 0.01f);
        for (int i = 0; i < partCount; ++i) pose[i] = standing[i] * (1.f - lie) + 12.f * lie;
        if (tick < 2500) { add(body, chest, 0.02f); add(body, lForearm, 0.01f); add(body, head, 0.004f); }
        Leave leaves[16];
        const unsigned n = step(body, pose, 0.05f, leaves, 16);
        for (unsigned i = 0; i < n; ++i) left += double(leaves[i].ml);
    }
    CHECK(near(body.inMl, 2500.0 * 0.034, 1e-2));
    CHECK(near(left, body.leftMl, 1e-6));
    CHECK(near(body.inMl, body.onBodyMl() + body.leftMl, 1e-3 * body.inMl));
    for (int i = 0; i < partCount; ++i) CHECK(body.wet[i] >= 0.f && body.dry[i] >= 0.f && body.hanging[i] >= 0.f);
}

void test_blood_takes_time_and_leaves_as_whole_drops() {
    const float dropMl = fp::blood::tune(fp::blood::Tune::dropMl);
    Body fromHand, fromShoulder;
    const Run a = run(fromHand, standing, rHand, 0.1f, 300.f, 300.f), b = run(fromShoulder, standing, rShoulder, 0.1f, 300.f, 300.f);
    // A wound on the hand drips after the hand's own hold is full. From the shoulder the blood has three more parts to wet.
    CHECK(a.firstLeaveSec > 1.0 && a.firstLeaveSec < 20.0);
    CHECK(b.firstLeaveSec > a.firstLeaveSec + 10.0 && b.left[rHand] > 0.0);
    // (A shoulder is joined to the arm and to the chest, and both are lower: a share of its blood goes down the trunk.)
    CHECK(fromShoulder.wet[chest] + fromShoulder.dry[chest] > 0.f && b.left[rHand] > b.left[rFoot] + b.left[lFoot]);
    CHECK(near(a.left[rHand], double(a.drops) * double(dropMl), 1e-6) && fromHand.hanging[rHand] < dropMl);
    // A caller with room for one drop gets one; the others wait on the body and leave later.
    Body body;
    add(body, rHand, holdMl(rHand) + 10.f * dropMl);
    Leave one[1];
    unsigned drops = 0, most = 0;
    for (int i = 0; i < 400; ++i) {
        const unsigned n = step(body, standing, 0.1f, one, 1);
        drops += n;
        most = n > most ? n : most;
    }
    CHECK(most == 1 && drops >= 9 && near(body.inMl, body.onBodyMl() + body.leftMl, 1e-5));
}

void test_the_size_of_the_step_does_not_change_the_result() {
    Body coarse, fine;
    const Run a = run(coarse, standing, chest, 0.3f, 60.f, 240.f, 0.5f), b = run(fine, standing, chest, 0.3f, 60.f, 240.f, 0.02f);
    CHECK(near(coarse.inMl, fine.inMl, 0.02));
    CHECK(near(leftAll(a), leftAll(b), 0.15 * coarse.inMl)); // a frame of 500 ms and one of 20 ms: the same blood leaves, to 15%
    // One step of a minute moves no more than the blood that is above the hold.
    Body minute;
    add(minute, chest, 5.f);
    Leave many[16];
    step(minute, standing, 60.f, many, 16);
    for (int i = 0; i < partCount; ++i) CHECK(minute.wet[i] >= 0.f && minute.hanging[i] >= 0.f);
    CHECK(minute.wet[chest] + minute.dry[chest] >= holdMl(chest) * 0.99f && near(minute.inMl, minute.onBodyMl() + minute.leftMl, 1e-4));
    // A step of no time, or of a time that is not a number, does nothing.
    Leave leaves[4];
    const double before = coarse.onBodyMl();
    CHECK(step(coarse, standing, 0.f, leaves, 4) == 0 && step(coarse, standing, std::nanf(""), leaves, 4) == 0 && coarse.onBodyMl() == before);
}

// The mod's own feed: a wound's flow is its severity, falling with WoundOozeTauSec; while the flow is above 0.12 the
// wound gives 2.2 x flow drops a second (wounds.inl), each of DropMl. One wound on a body that stands for 15 minutes.
struct Real { double in, left, firstSec, onWay; };
Real realWound(int part, float severity) {
    Body body;
    Real r{0.0, 0.0, -1.0, 0.0};
    float drip = 0.f;
    const float dt = 1.f / 30.f, dropMl = fp::blood::tune(fp::blood::Tune::dropMl);
    for (float t = 0.f; t < 900.f; t += dt) {
        const float flow = fp::blood::woundOozeFlow(severity, t);
        if (flow > 0.12f) drip += dt * flow * 2.2f;
        while (drip >= 1.f) { drip -= 1.f; add(body, part, dropMl); }
        Leave leaves[8];
        const unsigned n = step(body, standing, dt, leaves, 8);
        for (unsigned i = 0; i < n; ++i) r.left += double(leaves[i].ml);
        if (n && r.firstSec < 0.0) r.firstSec = double(t);
    }
    r.in = body.inMl;
    r.onWay = body.onBodyMl();
    return r;
}

void test_the_mods_own_wounds() {
    // What a real wound of the mod gives, and how much of it leaves the body. These numbers are the look of slice 1.
    const struct { const char* name; int part; float severity; } cases[] = {
        {"hand, light", rHand, 0.5f}, {"forearm, light", rForearm, 0.5f}, {"forearm, deep", rForearm, 1.f},
        {"head, light", head, 0.5f},  {"chest, light", chest, 0.5f},     {"chest, deep", chest, 1.f},
    };
    Real got[6];
    for (int i = 0; i < 6; ++i) {
        got[i] = realWound(cases[i].part, cases[i].severity);
        std::printf("  real wound: %-15s gives %5.2f mL, %5.2f mL leaves the body, first drop after %4.0f s\n", cases[i].name, got[i].in,
                    got[i].left, got[i].firstSec);
        CHECK(near(got[i].in, got[i].onWay + got[i].left, 1e-3 * got[i].in));
    }
    // A light wound gives about 6 mL and a deep one about 14 mL (330 x (severity - 0.12) drops of 0.05 mL).
    CHECK(near(got[0].in, 6.3, 0.4) && near(got[2].in, 14.5, 0.6));
    // An arm wound drips from the hand: most of the blood of a light wound leaves, the first drop within the first minute.
    CHECK(got[0].left > 0.6 * got[0].in && got[0].firstSec < 20.0);
    CHECK(got[1].left > 0.5 * got[1].in && got[1].firstSec < 60.0);
    CHECK(got[2].left > 0.7 * got[2].in);
    // A deep chest wound reaches the feet, late. A light wound of the trunk or the head stays on the body as a run.
    CHECK(got[5].left > 1.0 && got[5].firstSec > 60.0);
    CHECK(got[3].left < 0.3 * got[3].in && got[4].left < 0.3 * got[4].in);
}

void test_a_part_that_cannot_be_read() {
    float pose[partCount];
    for (int i = 0; i < partCount; ++i) pose[i] = standing[i];
    pose[rHand] = std::nanf(""); // the hand cannot be read: the forearm is the low point
    Body body;
    const Run r = run(body, pose, rForearm, 0.1f, 60.f, 120.f);
    CHECK(r.left[rForearm] > 2.0 && leftAll(r) == r.left[rForearm] && body.wet[rHand] == 0.f);
    // Blood on the part that cannot be read stays there: it does not move and does not leave.
    Body onHand;
    const Run h = run(onHand, pose, rHand, 0.1f, 60.f, 120.f);
    CHECK(h.drops == 0 && onHand.wet[rForearm] == 0.f && near(onHand.wet[rHand] + onHand.dry[rHand], onHand.inMl, 1e-4));
    // A wound on a part that is not a part gives nothing; so does a volume that is not a volume.
    Body none;
    add(none, -1, 1.f); add(none, partCount, 1.f); add(none, chest, -1.f); add(none, chest, std::nanf(""));
    CHECK(!none.any() && none.inMl == 0.0);
    // The joints: each part but the pelvis has one part on the side of the pelvis, and the hands are on the forearms.
    CHECK(joined(rHand, rForearm) && joined(lHand, lForearm) && !joined(rHand, lHand) && joined(pelvis, belly) && !joined(head, belly));
}
} // namespace

int main() {
    test_a_cut_forearm_drips_from_its_hand();
    test_a_cut_chest_runs_down_both_legs();
    test_a_raised_arm_sends_the_blood_to_the_body();
    test_a_body_that_lies_flat_drips_where_the_wound_is();
    test_a_little_blood_stays_as_a_run();
    test_no_blood_is_made_or_lost();
    test_blood_takes_time_and_leaves_as_whole_drops();
    test_the_size_of_the_step_does_not_change_the_result();
    test_a_part_that_cannot_be_read();
    test_the_mods_own_wounds();
    if (failures) {
        std::fprintf(stderr, "%d body flow check(s) failed\n", failures);
        return 1;
    }
    std::printf("[PASS] body flow: blood runs to the lowest part and leaves there as drops, a little stays as a run, volume is constant\n");
    return 0;
}
