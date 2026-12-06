// Picture gym: a run of blood on a body (src/blood_body_flow.h, src/blood_body_trail.h). Each case runs the mod's own
// engine-free store and trail for a wound on the right forearm, and writes <dir>/body_<case>.txt:
//   bar <part> <centre xyz> <unit direction xyz> <half length>     for each part of the right arm and the chest
//   piece <part> <older end xyz> <out xyz> <newer end xyz> <out xyz> <bar direction xyz> <wet share>
// tools/body_gym.py draws an arm on these bars with the game's own shaders and the pieces as the run.
#include "blood_body_trail.h"
#include <cstdio>
#include <string>

namespace {
using namespace fp::bodytrail;
enum Part { pelvis, rThigh, rShin, rFoot, lThigh, lShin, lFoot, belly, chest, head, rShoulder, rUpperArm, rForearm, lShoulder, lUpperArm, lForearm, rHand, lHand };
std::string outDir = ".";

// A man who stands. x: to his left, y: up, z: to his front.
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
// The forearm held out to the front, a little down (a guard).
Pose guard() {
    Pose p = standing();
    p.centre[rUpperArm][1] = 128.f;
    p.centre[rForearm][0] = -22.f; p.centre[rForearm][1] = 118.f; p.centre[rForearm][2] = 19.f;
    p.centre[rHand][0] = -22.f; p.centre[rHand][1] = 112.f; p.centre[rHand][2] = 40.f;
    return p;
}

void emit(const char* name, const Pose& pose, const float wound[3], float bleedSec, float restSec) {
    fp::bodyflow::Body body;
    Trail trail;
    const float dt = 1.f / 30.f;
    float height[partCount];
    for (int i = 0; i < partCount; ++i) height[i] = pose.centre[i][1];
    // The mod's own feed of a deep wound (wounds.inl): flow = severity * exp(-t / WoundOozeTauSec), 2.2 x flow drops a second.
    float drip = 0.f;
    for (float t = 0.f; t < bleedSec + restSec; t += dt) {
        const float flow = t < bleedSec ? fp::blood::woundOozeFlow(1.f, t) : 0.f;
        if (flow > 0.12f) drip += dt * flow * 2.2f;
        while (drip >= 1.f) {
            drip -= 1.f;
            fp::bodyflow::add(body, rForearm, fp::blood::tune(fp::blood::Tune::dropMl));
            start(trail, pose, 1, rForearm, wound);
        }
        fp::bodyflow::Leave leaves[8];
        fp::bodyflow::step(body, height, dt, leaves, 8);
        advance(trail, body, pose, dt);
    }
    const std::string path = outDir + "/body_" + name + ".txt";
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "w") || !f) return;
    for (int part : {chest, rShoulder, rUpperArm, rForearm, rHand}) {
        float axis[3];
        if (axisOf(pose, part, axis))
            std::fprintf(f, "bar %d %g %g %g %g %g %g %g\n", part, pose.centre[part][0], pose.centre[part][1], pose.centre[part][2], axis[0], axis[1],
                         axis[2], halfLength(part));
    }
    Piece pieces[pointLimit];
    const int n = show(trail, body, pose, pieces, pointLimit);
    for (int i = 0; i < n; ++i) {
        const Piece& p = pieces[i];
        float axis[3]{};
        axisOf(pose, p.part, axis);
        std::fprintf(f, "piece %d %g %g %g %g %g %g %g %g %g %g %g %g %g %g %g %g\n", p.part, p.barA[0], p.barA[1], p.barA[2], p.outA[0], p.outA[1],
                     p.outA[2], p.barB[0], p.barB[1], p.barB[2], p.outB[0], p.outB[1], p.outB[2], axis[0], axis[1], axis[2], p.wet);
    }
    std::fclose(f);
    std::printf("[body_cases] %s: %d points, %d pieces, forearm %.2f mL wet %.2f mL dry, hand %.2f wet %.2f dry, left the body %.2f mL\n", name,
                trail.count, n, body.wet[rForearm], body.dry[rForearm], body.wet[rHand], body.dry[rHand], body.leftMl);
}
} // namespace

int main(int argc, char** argv) {
    if (argc > 1) outDir = argv[1];
    const float front[3] = {-23.f, 108.f, 6.f};  // the front of the forearm that hangs, near its top
    const float top[3] = {-22.f, 125.f, 12.f};   // the top of the forearm in the guard
    emit("hang_none", standing(), front, 0.f, 1.f);
    emit("hang_fresh", standing(), front, 40.f, 0.f);
    emit("hang_dry", standing(), front, 60.f, 900.f);
    emit("guard_fresh", guard(), top, 40.f, 0.f);
    return 0;
}
