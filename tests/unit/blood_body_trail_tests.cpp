// The trail of blood on a body (blood_body_trail.h): a run goes down from the wound, a laid point does not move.
#include "blood_body_trail.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
int failures = 0;

void check(bool ok, const char* msg, int line) {
    if (!ok) {
        std::fprintf(stderr, "FAIL (%d): %s\n", line, msg);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

using namespace fp::bodytrail;
using fp::bodyflow::Body;

enum Part { pelvis, rThigh, rShin, rFoot, lThigh, lShin, lFoot, belly, chest, head, rShoulder, rUpperArm, rForearm, lShoulder, lUpperArm, lForearm, rHand, lHand };

bool near(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

// A man who stands with his arms down. x: to his left, y: up, z: to his front. Each part's own axes are the world's.
Pose standing() {
    Pose p;
    const float c[partCount][3] = {{0, 100, 0},  {-10, 75, 0},  {-10, 35, 0},  {-10, 5, 5},   {10, 75, 0},  {10, 35, 0},
                                   {10, 5, 5},   {0, 115, 0},   {0, 135, 0},   {0, 165, 0},   {-15, 145, 0}, {-22, 125, 0},
                                   {-23, 100, 0}, {15, 145, 0}, {22, 125, 0},  {23, 100, 0},  {-23, 80, 0},  {23, 80, 0}};
    for (int i = 0; i < partCount; ++i) {
        for (int k = 0; k < 3; ++k) p.centre[i][k] = c[i][k];
        p.basis[i][0] = p.basis[i][4] = p.basis[i][8] = 1.f;
        p.ok[i] = true;
    }
    return p;
}

// A wound on `part` at `at` bleeds `mlPerSec` for `seconds`; the store and the trail are stepped 30 times a second.
void bleed(Body& body, Trail& trail, const Pose& pose, int part, const float at[3], float mlPerSec, float seconds, uint32_t key = 1) {
    const float dt = 1.f / 30.f;
    for (float t = 0.f; t < seconds; t += dt) {
        fp::bodyflow::add(body, part, mlPerSec * dt);
        start(trail, pose, key, part, at);
        fp::bodyflow::Leave leaves[8];
        float height[partCount];
        for (int i = 0; i < partCount; ++i) height[i] = pose.ok[i] ? pose.centre[i][1] : std::nanf("");
        fp::bodyflow::step(body, height, dt, leaves, 8);
        advance(trail, body, pose, dt);
    }
}
int pointsOn(const Trail& t, int part) {
    int n = 0;
    for (int i = 0; i < t.count; ++i) n += t.points[i].part == part ? 1 : 0;
    return n;
}

void test_a_run_goes_down_the_arm_to_the_hand() {
    const Pose pose = standing();
    Body body;
    Trail trail;
    const float wound[3] = {-23.f, 104.f, 6.f}; // the front of the right forearm, a little above its middle
    bleed(body, trail, pose, rForearm, wound, 0.2f, 60.f);
    CHECK(trail.count > 10 && trail.count < pointLimit && trail.full == 0);
    CHECK(pointsOn(trail, rForearm) >= 6 && pointsOn(trail, rHand) >= 4 && pointsOn(trail, rUpperArm) == 0 && pointsOn(trail, chest) == 0);
    // The forearm's bar goes from the upper arm to the hand: down. The run starts at the wound and goes to the hand's end.
    float axis[3];
    CHECK(axisOf(pose, rForearm, axis) && axis[1] < -0.95f);
    CHECK(trail.points[0].part == rForearm && near(trail.points[0].along, -4.0, 0.3) && trail.points[0].before == -1);
    float lastAlong = trail.points[0].along;
    for (int i = 1; i < trail.count; ++i) {
        const Point& p = trail.points[i];
        if (p.part != rForearm) continue;
        CHECK(p.along > lastAlong && p.along <= halfLength(rForearm) + 1e-3f && p.before >= 0);
        CHECK(p.out[2] > 0.99f); // a limb that hangs straight down: the run stays on the side of the wound (the front)
        lastAlong = p.along;
    }
    CHECK(near(lastAlong, halfLength(rForearm), 0.01));
    // The run ended at the low point of the body (the hand's far end), and it is not on its way any more.
    bool live = false;
    for (const Stream& s : trail.streams) live = live || s.live;
    CHECK(!live);
    const Point& end = trail.points[trail.count - 1];
    CHECK(end.part == rHand && near(end.along, halfLength(rHand), 0.01));
    // The length of the runs is the length of the way: 17 cm of forearm under the wound, and the hand.
    CHECK(near(trail.laidCm[rForearm], 17.0, 0.2) && near(trail.laidCm[rHand], 18.0, 0.2));
    // For the picture, a run that goes straight down a part is one piece: one for the forearm, one for the hand.
    Piece pieces[pointLimit];
    CHECK(show(trail, body, pose, pieces, pointLimit) == 2 && pieces[0].part == rForearm && pieces[1].part == rHand);
    CHECK(near(pieces[0].barA[1], 104.0, 0.3) && near(pieces[0].barB[1], 87.0, 0.3)); // from the wound's height to the forearm's lower end
}

void test_a_laid_point_does_not_move() {
    Pose pose = standing();
    Body body;
    Trail trail;
    const float wound[3] = {-23.f, 104.f, 6.f};
    bleed(body, trail, pose, rForearm, wound, 0.2f, 8.f);
    const int laid = trail.count;
    CHECK(laid >= 3);
    Point before[pointLimit];
    std::memcpy(before, trail.points, sizeof before);
    // The arm swings up to the front and the run goes on.
    pose.centre[rForearm][1] = 128.f; pose.centre[rForearm][2] = 22.f;
    pose.centre[rHand][1] = 131.f; pose.centre[rHand][2] = 42.f;
    bleed(body, trail, pose, rForearm, wound, 0.2f, 8.f);
    CHECK(trail.count > laid);
    for (int i = 0; i < laid; ++i)
        CHECK(std::memcmp(&before[i], &trail.points[i], sizeof(Point)) == 0);
}

void test_the_picture_follows_the_part() {
    Pose pose = standing();
    Body body;
    Trail trail;
    const float wound[3] = {-23.f, 104.f, 6.f};
    bleed(body, trail, pose, rForearm, wound, 0.2f, 6.f);
    Piece a[pointLimit], b[pointLimit];
    const int n = show(trail, body, pose, a, pointLimit);
    CHECK(n >= 2 && a[0].part == rForearm && a[0].wet > 0.5f);
    CHECK(near(a[0].barA[0], -23.0, 0.3) && near(a[0].barA[1], 104.0, 0.3) && near(a[0].barA[2], 0.0, 0.1)); // on the bar, at the wound's height
    CHECK(a[0].outA[2] > 0.99f && a[0].barB[1] < a[0].barA[1]);                                              // out to the front; the newer end is lower
    float forearmBar[3];
    CHECK(axisOf(pose, rForearm, forearmBar) && forearmBar[1] < -0.95f);
    CHECK(near(a[0].bar[0], forearmBar[0], 1e-6) && near(a[0].bar[1], forearmBar[1], 1e-6) && near(a[0].bar[2], forearmBar[2], 1e-6)); // the piece has its part's bar
    // The whole arm moves 50 cm to the side, and the forearm turns a quarter about the line of the arm: the run is
    // at the same place of the forearm, and it points to where the forearm's front now points.
    for (int p : {rUpperArm, rForearm, rHand}) pose.centre[p][0] -= 50.f;
    const float turned[9] = {0, 0, 1, 0, 1, 0, -1, 0, 0}; // the part's own x is now the world's z, its own z the world's -x
    std::memcpy(pose.basis[rForearm], turned, sizeof turned);
    CHECK(show(trail, body, pose, b, pointLimit) == n);
    CHECK(near(b[0].barA[0], a[0].barA[0] - 50.0, 0.3) && near(b[0].barA[1], a[0].barA[1], 0.3));
    CHECK(b[0].outA[0] < -0.99f);
    // Dried blood shows as dry.
    Body dry = body;
    for (int i = 0; i < partCount; ++i) { dry.dry[i] += dry.wet[i]; dry.wet[i] = 0.f; }
    show(trail, dry, pose, b, pointLimit);
    CHECK(b[0].wet == 0.f);
}

void test_a_run_on_a_level_arm_turns_to_its_low_side() {
    Pose pose = standing();
    // The forearm is held out to the front, a little down.
    pose.centre[rUpperArm][1] = 128.f;
    pose.centre[rForearm][0] = -22.f; pose.centre[rForearm][1] = 124.f; pose.centre[rForearm][2] = 20.f;
    pose.centre[rHand][0] = -22.f; pose.centre[rHand][1] = 121.f; pose.centre[rHand][2] = 42.f;
    Body body;
    Trail trail;
    const float wound[3] = {-22.f, 130.f, 14.f}; // on the top of the forearm
    bleed(body, trail, pose, rForearm, wound, 0.3f, 40.f);
    CHECK(trail.points[0].out[1] > 0.9f); // the wound is on top
    int lastOnForearm = -1;
    for (int i = 0; i < trail.count; ++i)
        if (trail.points[i].part == rForearm) lastOnForearm = i;
    CHECK(lastOnForearm > 2 && trail.points[lastOnForearm].out[1] < -0.8f); // the run went round to the under side
    CHECK(pointsOn(trail, rHand) > 0);                                      // and on to the hand, which is lower
    // A run that turns is not one straight piece: the picture gets some pieces for the forearm, each a small turn.
    Piece pieces[pointLimit];
    const int shown = show(trail, body, pose, pieces, pointLimit);
    int onForearm = 0;
    for (int i = 0; i < shown; ++i) {
        if (pieces[i].part != rForearm) continue;
        ++onForearm;
        CHECK(pieces[i].outA[0] * pieces[i].outB[0] + pieces[i].outA[1] * pieces[i].outB[1] + pieces[i].outA[2] * pieces[i].outB[2] > -0.5f); // under a third of a turn
    }
    CHECK(onForearm >= 3 && onForearm < pointsOn(trail, rForearm) - 2); // more than one piece, and fewer pieces than points
}

void test_the_run_is_as_long_as_the_blood_lets_it() {
    const Pose pose = standing();
    Body body;
    Trail trail;
    const float wound[3] = {-23.f, 112.f, 6.f}; // near the top of the forearm
    CHECK(start(trail, pose, 1, rForearm, wound) && trail.count == 1);
    advance(trail, body, pose, 10.f);
    CHECK(trail.count == 1 && trail.laidCm[rForearm] == 0.f); // no blood: the wound's own point only
    fp::bodyflow::add(body, rForearm, 0.5f * fp::bodyflow::holdMl(rForearm));
    for (int i = 0; i < 600; ++i) advance(trail, body, pose, 0.1f);
    CHECK(near(trail.laidCm[rForearm], 13.0, 0.05)); // half the hold: half of the forearm's 26 cm
    CHECK(pointsOn(trail, rHand) == 0 && trail.streams[0].live);
    const int laid = trail.count;
    for (int i = 0; i < 100; ++i) advance(trail, body, pose, 0.1f);
    CHECK(trail.count == laid); // it waits for more blood
    // A step of no time does nothing; a second start of the same wound makes no second run.
    advance(trail, body, pose, 0.f);
    CHECK(start(trail, pose, 1, rForearm, wound) && trail.count == laid);
}

void test_a_raised_arm_and_a_part_that_cannot_be_read() {
    Pose pose = standing();
    pose.centre[rUpperArm][1] = 160.f; pose.centre[rForearm][1] = 185.f; pose.centre[rHand][1] = 205.f;
    Body body;
    Trail trail;
    const float wound[3] = {-23.f, 185.f, 6.f};
    bleed(body, trail, pose, rForearm, wound, 0.3f, 60.f);
    CHECK(pointsOn(trail, rHand) == 0 && pointsOn(trail, rUpperArm) > 0 && lowerNeighbour(pose, rForearm) == rUpperArm);
    CHECK(lowerNeighbour(pose, rHand) == rForearm && lowerNeighbour(standing(), rHand) == -1 && lowerNeighbour(standing(), pelvis) == rThigh);
    // A part that cannot be read: its run waits, and the picture has no piece of it.
    Pose blind = standing();
    Body b2;
    Trail t2;
    const float w2[3] = {-23.f, 104.f, 6.f};
    bleed(b2, t2, blind, rForearm, w2, 0.2f, 3.f);
    const int laid = t2.count;
    blind.ok[rForearm] = false;
    fp::bodyflow::add(b2, rForearm, 5.f);
    for (int i = 0; i < 100; ++i) advance(t2, b2, blind, 0.1f);
    CHECK(t2.count == laid);
    Piece pieces[pointLimit];
    CHECK(show(t2, b2, blind, pieces, pointLimit) == 0);
    float axis[3];
    CHECK(!axisOf(blind, rForearm, axis) && !axisOf(blind, -1, axis) && !axisOf(blind, partCount, axis));
    CHECK(!start(t2, blind, 9, rForearm, w2));
}

void test_the_ceilings() {
    const Pose pose = standing();
    Body body;
    Trail trail;
    // Six wounds run; a seventh has no room.
    const int parts[7] = {chest, belly, rThigh, lThigh, rUpperArm, lUpperArm, head};
    for (int k = 0; k < 7; ++k) {
        const float at[3] = {pose.centre[parts[k]][0], pose.centre[parts[k]][1], pose.centre[parts[k]][2] + 8.f};
        CHECK(start(trail, pose, uint32_t(100 + k), parts[k], at) == (k < streamLimit));
    }
    // With blood without end, the points stop at the ceiling and the rest is counted.
    float height[partCount];
    for (int i = 0; i < partCount; ++i) height[i] = pose.centre[i][1];
    for (int tick = 0; tick < 3000; ++tick) {
        for (int k = 0; k < streamLimit; ++k) fp::bodyflow::add(body, parts[k], 0.02f);
        fp::bodyflow::Leave leaves[16];
        fp::bodyflow::step(body, height, 0.1f, leaves, 16);
        advance(trail, body, pose, 0.1f);
    }
    CHECK(trail.count == pointLimit && trail.full > 0);
    Piece pieces[pointLimit];
    const int shown = show(trail, body, pose, pieces, pointLimit);
    CHECK(shown > 30 && shown <= trail.count);
    CHECK(show(trail, body, pose, pieces, 5) == 5); // a caller with room for 5 gets 5
    // Each piece is on one part: its two ends are within that part's length of each other.
    for (int i = 0; i < shown; ++i) {
        const float d[3] = {pieces[i].barA[0] - pieces[i].barB[0], pieces[i].barA[1] - pieces[i].barB[1], pieces[i].barA[2] - pieces[i].barB[2]};
        CHECK(std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) <= pointEveryCm * 2.5f);
    }
}
} // namespace

int main() {
    test_a_run_goes_down_the_arm_to_the_hand();
    test_a_laid_point_does_not_move();
    test_the_picture_follows_the_part();
    test_a_run_on_a_level_arm_turns_to_its_low_side();
    test_the_run_is_as_long_as_the_blood_lets_it();
    test_a_raised_arm_and_a_part_that_cannot_be_read();
    test_the_ceilings();
    if (failures) {
        std::fprintf(stderr, "%d body trail check(s) failed\n", failures);
        return 1;
    }
    std::printf("[PASS] body trail: a run goes down to the low point, a laid point does not move, the run is as long as its blood\n");
    return 0;
}
