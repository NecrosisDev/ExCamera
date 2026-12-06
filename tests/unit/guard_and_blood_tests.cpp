#include "active_guard.h"
#include "locomotion_policy.h"
#include "node_remove_fix.h"
#include "blood_policy.h"
#include "blood_surface_sim.h"
#include <algorithm>
#include <chrono>
#include <memory>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
int failures = 0;

void check(bool ok, const char* msg, int line) {
    if (!ok) {
        std::fprintf(stderr, "FAIL (%d): %s\n", line, msg);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

void test_guard_quat_and_axes_roundtrip() {
    const fp::guard::Quat samples[] = {
        {0.f, 0.f, 0.f, 1.f},
        {0.05f, 0.45f, -0.06f, 0.89f},
        {-0.29f, 0.47f, 0.17f, 0.82f},
        {0.12f, 0.67f, -0.03f, 0.73f},
        {0.71f, -0.70f, 0.f, 0.05f},
    };
    for (const auto& raw : samples) {
        const auto q = fp::guard::normalizeQuat(raw);
        float m[9]{};
        fp::guard::quatToAxes3x3(q, m);
        fp::guard::Quat back{};
        CHECK(fp::guard::axes3x3ToQuat(m, back));
        const float d = std::fabs(fp::guard::dotQuat(q, back));
        CHECK(d > 0.9995f);
    }

    // Non-rigid or reflected matrices must be rejected without throwing.
    float reflected[9] = {-1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f};
    fp::guard::Quat bad{};
    CHECK(!fp::guard::axes3x3ToQuat(reflected, bad));
    float nanMat[9] = {std::numeric_limits<float>::quiet_NaN(), 0, 0, 0, 1, 0, 0, 0, 1};
    CHECK(!fp::guard::axes3x3ToQuat(nanMat, bad));
}

void test_guard_steering_and_weights() {
    fp::guard::State s{};
    // Pressing RMB starts from center guard (0, 0) and ramps weight smoothly toward 1.
    for (int i = 0; i < 20; ++i) fp::guard::stepWeight(s, true, false, 1.f / 83.f);
    CHECK(s.holding);
    CHECK(s.weight > 0.90f && s.weight <= 1.f);
    CHECK(fp::guard::chosenMotion(s.gx, s.gy) == 0);

    // Center (0, 0) weights are left-right symmetric and positive across all 5 clips.
    const auto wCenter = fp::guard::poseWeights(0.f, 0.f);
    CHECK(std::fabs(wCenter[0] - wCenter[1]) < 1e-5f);
    CHECK(std::fabs(wCenter[3] - wCenter[4]) < 1e-5f);
    float sum = 0.f;
    for (float v : wCenter) {
        CHECK(v > 0.05f);
        sum += v;
    }
    CHECK(std::fabs(sum - 1.f) < 1e-5f);

    // Mouse left (-dx) selects Parry Left (20); immediate mouse right (+dx) reverses without lag.
    fp::guard::moveMouse(s, -150.f, 0.f, 40.f);
    CHECK(fp::guard::chosenMotion(s.gx, s.gy) == 20);
    const auto wLeft = fp::guard::poseWeights(s.gx, s.gy);
    CHECK(wLeft[0] > 0.70f);

    fp::guard::moveMouse(s, +240.f, 0.f, 40.f);
    CHECK(fp::guard::chosenMotion(s.gx, s.gy) == 21);

    // Mouse up (screen dy < 0 -> +gy) selects Parry Up (22).
    s.gx = s.gy = 0.f;
    fp::guard::moveMouse(s, 0.f, -120.f, 40.f);
    CHECK(fp::guard::chosenMotion(s.gx, s.gy) == 22);
    CHECK(fp::guard::poseWeights(s.gx, s.gy)[2] > 0.75f);

    // Down-left and down-right select 23 and 24.
    s.gx = s.gy = 0.f;
    fp::guard::moveMouse(s, -90.f, +100.f, 40.f);
    CHECK(fp::guard::chosenMotion(s.gx, s.gy) == 23);
    s.gx = s.gy = 0.f;
    fp::guard::moveMouse(s, +90.f, +100.f, 40.f);
    CHECK(fp::guard::chosenMotion(s.gx, s.gy) == 24);

    // Attack swing cancels guard weight rapidly.
    for (int i = 0; i < 10; ++i) fp::guard::stepWeight(s, true, true, 1.f / 83.f);
    CHECK(s.weight < 0.05f);

    // Mouse motion arriving on the input thread before the first physics step must not be wiped by stepWeight.
    fp::guard::State race{};
    fp::guard::moveMouse(race, +120.f, 0.f, 40.f);
    fp::guard::stepWeight(race, true, false, 1.f / 83.f);
    CHECK(race.gx > 0.8f);

    // Eligibility refuses attacks, kicks, staggers, and knockdowns.
    CHECK(fp::guard::poseAllowed(0u, 19, 1.f, 1.f, 1.f));
    CHECK(fp::guard::poseAllowed(8u, 20, 1.f, 1.f, 1.f));
    CHECK(!fp::guard::poseAllowed(0u, 5, 1.f, 1.f, 1.f));
    CHECK(!fp::guard::poseAllowed(0x8000u, 13, 1.f, 1.f, 1.f));
    CHECK(!fp::guard::poseAllowed(0x200u, 19, 1.f, 1.f, 1.f));
    CHECK(!fp::guard::poseAllowed(0u, 19, 1.f, 0.5f, 1.f));
}

void test_locomotion_policy() {
    // Key bits: 1=W, 2=A, 4=S, 8=D.
    CHECK(fp::exploreSidestep(true, true, 2u));   // pure A
    CHECK(fp::exploreSidestep(true, true, 8u));   // pure D
    CHECK(!fp::exploreSidestep(true, true, 10u)); // A+D cancel
    CHECK(!fp::exploreSidestep(true, true, 1u));  // W
    CHECK(!fp::exploreSidestep(true, true, 3u));  // W+A diagonal walks/runs forward
    CHECK(!fp::exploreSidestep(true, true, 9u));  // W+D diagonal walks/runs forward
    CHECK(!fp::exploreSidestep(true, true, 4u));  // S backstep
    CHECK(!fp::exploreSidestep(true, true, 6u));  // S+A backstep
    CHECK(!fp::exploreSidestep(false, true, 2u)); // Third person turns body instead

    // Exploration crouch-walking (both FP and TP, digital or stick) uses procedural steps instead of Walk clip.
    CHECK(fp::exploreProceduralStep(true, true, true, false, 1u));
    CHECK(fp::exploreProceduralStep(false, true, true, false, 4u));
    CHECK(fp::exploreProceduralStep(false, true, false, true, 0u));
    CHECK(!fp::exploreProceduralStep(true, false, true, false, 1u));
    CHECK(fp::exploreProceduralStep(true, false, true, false, 2u));

    // Third-person crouch-walking turns movementFacing smoothly toward the travel vector.
    float mf[3] = {0.f, 0.f, 1.f};
    const float travelLeft[3] = {-1.f, 0.f, 0.f};
    CHECK(!fp::exploreCrouchTurn(true, true, true, travelLeft, mf)); // FP leaves movementFacing to standingExploreTurn
    for (int i = 0; i < 25; ++i) fp::exploreCrouchTurn(true, false, true, travelLeft, mf);
    CHECK(mf[0] < -0.99f && std::fabs(mf[2]) < 0.05f);

    // Hard mouse flicks (>180 deg and full 360 deg right) never wrap into a left turn or a 0 deg no-op,
    // never slam past +-90 deg in FP, and reverse 1:1 immediately without stored wind-up whiplash.
    for (float flickDeg : {-220.f, -360.f, -540.f}) {
        float bodyYaw = 0.f, targetYaw = 0.f, yaw = 0.f;
        bool valid = false;
        int lastMode = -1;
        fp::stepCoupledYaw(bodyYaw, valid, lastMode, 0, 0.f, targetYaw, yaw, flickDeg * 0.0174532925f, false, false, 0.012f);
        const float fpLead = targetYaw - bodyYaw;
        CHECK(fpLead < -1.25f && fpLead > -1.37f); // strictly right (~-78 deg), < 90 deg clamp!
        // Immediate 1:1 reversal left (+15 deg) with zero deadband / wind-up debt:
        const float beforeRev = targetYaw;
        fp::stepCoupledYaw(bodyYaw, valid, lastMode, 0, 0.f, targetYaw, yaw, +15.f * 0.0174532925f, false, false, 0.012f);
        CHECK(std::fabs((targetYaw - beforeRev) - 15.f * 0.0174532925f) < 1e-4f);

        // Third-person standing / combat flicks also stay strictly right (< 180 deg) even on a -360 deg slam:
        float tpBody = 0.f, tpTarget = 0.f, tpYaw = 0.f;
        bool tpValid = false;
        int tpLast = -1;
        fp::stepCoupledYaw(tpBody, tpValid, tpLast, 1, 0.f, tpTarget, tpYaw, flickDeg * 0.0174532925f, true, false, 0.012f);
        const float tpLead = tpTarget - tpBody;
        CHECK(tpLead < -2.1f && tpLead > -2.46f); // strictly right (~-140 deg), never +left or 0!
    }

    // Continuous 360 deg sweep right in FP smoothly rotates the character without ever crossing +-90 deg lead.
    {
        float rawBody = 0.f, bodyYaw = 0.f, targetYaw = 0.f, yaw = 0.f;
        bool valid = false;
        int lastMode = -1;
        fp::StandingTurnState turn{};
        float moveFace[3] = {0.f, 0.f, 1.f}, charFace[3] = {0.f, 0.f, 1.f};
        for (int tick = 0; tick < 45; ++tick) {
            fp::stepCoupledYaw(bodyYaw, valid, lastMode, 0, rawBody, targetYaw, yaw, -11.f * 0.0174532925f, false, false, 0.012f);
            CHECK(std::fabs(yaw - bodyYaw) < 1.40f); // strictly < 90 deg (1.5708 rad)
            if (fp::standingBodyTurn(turn, 0x2000u, true, true, true, yaw, bodyYaw, rawBody, moveFace, charFace)) {
                const float mfYaw = std::atan2(moveFace[0], moveFace[2]);
                const float stepErr = fp::wrapAnglePi(mfYaw - rawBody);
                CHECK(stepErr < 0.f && stepErr >= -1.32f); // strictly right and <= 75 deg (< 90 deg 0x16C39B clamp)
                rawBody = fp::wrapAnglePi(rawBody - 0.065f);
            }
        }
        CHECK(bodyYaw < -2.4f); // smoothly turned > 135 deg right continuously
    }

    // Third-person sprinting toward the camera (S + Shift = 180 deg antipodal to bodyHeading):
    // 1) exploreAnalogSprintBit enables 0x40 sprint flag;
    // 2) steerExploreWalkInput picks one consistent turn side despite +-pi pelvis jitter and stays <= 72 deg;
    // 3) stabilizeCharacterGaze returns smoothly to 0 deg (bodyForward) near +-180 deg instead of +-65 deg neck whip!
    CHECK(fp::exploreAnalogSprintBit(true, false, false, 0x24u, 0x20u));
    CHECK(!fp::exploreAnalogSprintBit(true, true, false, 0x24u, 0x20u)); // FP backstep never sprints
    {
        fp::WasdTravelState ws{};
        float rawBody = 0.f;
        const float towardCam[3] = {0.f, 0.f, -1.f}; // yaw = pi (180 deg from +Z)
        float prevSign = 0.f;
        for (int tick = 0; tick < 30; ++tick) {
            float travel[3]{}, walkIn[3]{};
            const float jitteredBody = rawBody + ((tick & 1) ? 0.008f : -0.008f); // pelvis sway across 0!
            fp::smoothWasdTravel(ws, 0x3000u, true, towardCam, false, jitteredBody, 0.012f, travel);
            fp::steerExploreWalkInput(ws, true, false, 0.f, jitteredBody, travel, walkIn);
            const float wYaw = std::atan2(walkIn[0], walkIn[2]);
            const float rel = fp::wrapAnglePi(wYaw - jitteredBody);
            if (tick < 15) {
                const float sgn = rel >= 0.f ? 1.f : -1.f;
                if (prevSign != 0.f) CHECK(sgn == prevSign); // zero +-180 deg oscillation!
                prevSign = sgn;
                CHECK(std::fabs(rel) <= 1.27f); // <= 72 deg lead
            }
            rawBody = fp::wrapAnglePi(rawBody + std::clamp(rel, -0.10f, 0.10f));
        }
        CHECK(std::fabs(fp::wrapAnglePi(rawBody - 3.14159265f)) < 0.25f); // turned all the way to face camera!

        // Gaze when character faces camera (-Z) while TP camera looks +Z (+-179 deg jitter):
        const float bodyTowardCam[3] = {0.f, 0.f, -1.f};
        float gLeft[3] = {std::sin(0.015f), -0.35f, std::cos(0.015f)};
        float gRight[3] = {std::sin(-0.015f), -0.35f, std::cos(-0.015f)};
        fp::stabilizeCharacterGaze(gLeft, bodyTowardCam, false, true, 0.f, false);
        fp::stabilizeCharacterGaze(gRight, bodyTowardCam, false, true, 0.f, false);
        CHECK(gLeft[2] < -0.95f && gRight[2] < -0.95f); // both look cleanly forward along -Z!
        CHECK(std::fabs(gLeft[0] - gRight[0]) < 0.02f); // zero +-65 deg snap across +-180 deg!
    }

    // Subtle WASD direction interpolation: instant from rest, instant stop, smooth ~3-5 tick arc on 45/90 deg change.
    {
        fp::WasdTravelState ws{};
        const float fwd[3] = {0.f, 0.f, 1.f};
        const float diag[3] = {0.70710678f, 0.f, 0.70710678f};
        float out[3]{};
        CHECK(fp::smoothWasdTravel(ws, 0x4000u, true, fwd, true, 0.f, 0.012f, out));
        CHECK(std::fabs(out[0]) < 1e-5f && std::fabs(out[2] - 1.f) < 1e-5f); // 0 lag from rest
        CHECK(fp::smoothWasdTravel(ws, 0x4000u, true, diag, true, 0.f, 0.012f, out));
        const float firstStepAngle = std::atan2(out[0], out[2]);
        CHECK(firstStepAngle > 0.12f && firstStepAngle < 0.45f); // smoothly interpolated partway on tick 1
        CHECK(std::fabs(std::hypot(out[0], out[2]) - 1.f) < 1e-4f); // exact unit vector
        for (int i = 0; i < 8; ++i) fp::smoothWasdTravel(ws, 0x4000u, true, diag, true, 0.f, 0.012f, out);
        CHECK(std::fabs(std::atan2(out[0], out[2]) - 0.7853982f) < 0.03f); // settles cleanly within ~95 ms
        CHECK(!fp::smoothWasdTravel(ws, 0x4000u, false, diag, true, 0.f, 0.012f, out)); // instant stop on release
    }

    // Close-view obstacle walk continuation & TP S+Shift backing-mask suppression (0x212 = 2 | 0x10 | 0x200).
    CHECK((fp::nativeBackingGaitMask & 0x212u) == 0x212u);
    {
        const float pos[3] = {10.f, 0.f, 20.f};
        const float bodyFwd[3] = {0.f, 0.f, -1.f};
        const float travel[3] = {0.f, 0.f, -1.f};
        float clippedTarget[3] = {10.f, 0.f, -5.f}; // clipped 25 cm ahead by 0x0C04C7
        unsigned char clearFlag = 0u;
        unsigned gait = 0x10u; // obstacle slowdown set, 4|8 stripped by 0x0C0509
        fp::keepContinuousObstacleWalk(true, true, true, pos, bodyFwd, travel, clippedTarget, &clearFlag, &gait);
        CHECK(clearFlag == 1u);
        CHECK(std::fabs(clippedTarget[2] - (-100.f)) < 1e-3f); // restored 120 cm ahead
        CHECK((gait & 0x10u) == 0u && (gait & 0xCu) == 0xCu);  // slowdown cleared, run+sprint restored
    }

    // Unbounded scene-node removal (0xAAB60 replacement) handles 85+ nodes (body + 60 finger bones) without
    // overflowing Exanima's 32-slot stack worklist ("Error removing node.").
    {
        static unsigned lightReleasedCount = 0;
        lightReleasedCount = 0;
        auto fakeRelease = [](uintptr_t owner, uintptr_t entry) {
            if (owner == 0xCAFEu && entry != 0) ++lightReleasedCount;
        };
        std::vector<std::vector<unsigned char>> nodes(86, std::vector<unsigned char>(0x240, 0));
        std::vector<uintptr_t> rootChildren(25, 0), handChildren(60, 0);
        std::vector<unsigned char> oldSector(0x280, 0), parkSector(0x280, 0), world(0x1E00, 0),
                                   sceneGraph(0x40, 0), character(0x40, 0), behaviour(0x80, 0), lightTable(0x30, 0);
        *reinterpret_cast<uintptr_t*>(world.data() + 0x160) = reinterpret_cast<uintptr_t>(sceneGraph.data());
        *reinterpret_cast<uintptr_t*>(world.data() + 0x1d70) = reinterpret_cast<uintptr_t>(parkSector.data());
        *reinterpret_cast<uintptr_t*>(oldSector.data() + 0x220) = reinterpret_cast<uintptr_t>(world.data());
        for (size_t i = 0; i < nodes.size(); ++i) {
            *reinterpret_cast<uintptr_t*>(nodes[i].data() + 0x130) = reinterpret_cast<uintptr_t>(oldSector.data());
            *reinterpret_cast<unsigned*>(nodes[i].data() + 0xe0) = 7u;
            *reinterpret_cast<int*>(nodes[i].data() + 0x118) = -1;
        }
        // Node 1 is a mesh ((flags & 0x5F) == 9) with 1 active light link; Node 2 is a dynamic light ((flags & 0xFFF) == 5).
        *reinterpret_cast<unsigned*>(nodes[1].data() + 8) = 0x89u;
        *reinterpret_cast<int*>(nodes[1].data() + 0x1dc) = 0;
        *reinterpret_cast<uintptr_t*>(nodes[1].data() + 0x1e0) = reinterpret_cast<uintptr_t>(lightTable.data());
        *reinterpret_cast<int*>(lightTable.data() + 8) = -1;
        *reinterpret_cast<int*>(lightTable.data() + 0xc) = 1;
        *reinterpret_cast<uintptr_t*>(lightTable.data() + 0x10) = 0xCAFEu;
        *reinterpret_cast<unsigned*>(nodes[2].data() + 8) = 0x40005u;

        for (size_t k = 0; k < 25; ++k) rootChildren[k] = reinterpret_cast<uintptr_t>(nodes[1 + k].data());
        for (size_t k = 0; k < 60; ++k) handChildren[k] = reinterpret_cast<uintptr_t>(nodes[26 + k].data());
        *reinterpret_cast<int*>(nodes[0].data() + 0x118) = 24;
        *reinterpret_cast<uintptr_t*>(nodes[0].data() + 0x120) = reinterpret_cast<uintptr_t>(rootChildren.data());
        *reinterpret_cast<int*>(nodes[5].data() + 0x118) = 59; // 60 finger bone children on hand node!
        *reinterpret_cast<uintptr_t*>(nodes[5].data() + 0x120) = reinterpret_cast<uintptr_t>(handChildren.data());

        *reinterpret_cast<uintptr_t*>(character.data() + 0x18) = reinterpret_cast<uintptr_t>(nodes[0].data());
        *reinterpret_cast<uintptr_t*>(behaviour.data() + 0x28) = reinterpret_cast<uintptr_t>(character.data());
        *reinterpret_cast<unsigned*>(behaviour.data() + 0x50) = 1u;

        CHECK(fp::nodeRemoveBytesMatch(fp::nodeRemoveBody));
        CHECK(fp::nodeRemoveUnbounded(reinterpret_cast<uintptr_t>(behaviour.data()), fakeRelease, nullptr) == 0);
        CHECK(lightReleasedCount == 1);
        CHECK((*reinterpret_cast<unsigned*>(nodes[2].data() + 8) & 0x40000u) == 0u);
        for (size_t i = 0; i < nodes.size(); ++i) {
            CHECK(*reinterpret_cast<uintptr_t*>(nodes[i].data() + 0x130) == reinterpret_cast<uintptr_t>(parkSector.data()));
            CHECK(*reinterpret_cast<unsigned*>(nodes[i].data() + 0xe0) == 0u);
        }
        CHECK((*reinterpret_cast<unsigned*>(sceneGraph.data() + 0xc) & 0x400000u) == 0x400000u);
        CHECK((*reinterpret_cast<unsigned*>(oldSector.data() + 0x218) & 0x300000u) == 0x300000u);
        CHECK(*reinterpret_cast<unsigned*>(behaviour.data() + 0x50) == 0u);
    }
}

void test_blood_policy() {
    // Passive dripping tapers smoothly onto passiveResidualFloor (~0.38) and preserves light traces unchanged.
    float amt = 0.85f;
    for (int i = 0; i < 400; ++i) amt = fp::blood::drainWeaponAmount(amt, 0.01f, 1, false);
    CHECK(amt >= fp::blood::passiveResidualFloor);
    CHECK(amt > fp::blood::nativeStainCutoff);
    CHECK(std::fabs(fp::blood::drainWeaponAmount(0.06f, 0.01f, 1, false) - 0.06f) < 1e-6f);

    // Zero drain setting keeps weapon blood unchanged.
    CHECK(fp::blood::drainWeaponAmount(0.5f, 0.f, 5, true) == 0.5f);

    // Vigorous cast-off swings shed wet blood faster than passive drips.
    const float afterCast = fp::blood::drainWeaponAmount(0.5f, 0.01f, 4, true);
    const float afterDrip = fp::blood::drainWeaponAmount(0.5f, 0.01f, 4, false);
    CHECK(afterCast < afterDrip);
    CHECK(afterCast > 0.25f); // proportional, not instant zero

    // Weapon OBB (+Y shaft/blade axis per 0x1006FC) keeps spots on the blade and never spawns at {0,0,0} grip.
    const float centre[3] = {0.f, 48.f, 0.f};
    const float half[3] = {2.5f, 52.f, 1.2f};
    const auto box = fp::blood::resolveWeaponBox(centre, half);
    CHECK(box.longAxis == 1);
    float drifted[3] = {15.f, 140.f, 95.f};
    fp::blood::clampSpotToWeaponBox(box, drifted);
    CHECK(std::fabs(drifted[0] - 2.5f) < 1e-4f);
    CHECK(std::fabs(drifted[1] - 100.f) < 1e-4f);
    CHECK(std::fabs(drifted[2] - 1.2f) < 1e-4f);

    const float wposeUp[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 10.f, 120.f, -40.f};
    float seeded[3]{}, tipW[3]{};
    fp::blood::seedWeaponStainSpot(box, wposeUp, 0.8f, seeded);
    CHECK(seeded[1] > 40.f && seeded[1] <= 100.f); // distal blade head, never {0,0,0}
    fp::blood::weaponTipWorld(box, wposeUp, tipW);
    CHECK(tipW[1] > 200.f);

    // Wound basis stabilization produces unit orthogonal part-local normal & tangent even for straight-in blows.
    const float hitLocal[3] = {0.f, 4.f, 12.f};
    float nrm[3]{}, alongPerp[3] = {0.f, 0.8f, 2.4f}; // parallel to hitLocal!
    fp::blood::stabilizeWoundBasis(hitLocal, nrm, alongPerp, 0.37f);
    const float nLen = std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
    const float aLen = std::sqrt(alongPerp[0] * alongPerp[0] + alongPerp[1] * alongPerp[1] + alongPerp[2] * alongPerp[2]);
    const float dotNA = nrm[0] * alongPerp[0] + nrm[1] * alongPerp[1] + nrm[2] * alongPerp[2];
    CHECK(std::fabs(nLen - 1.f) < 1e-4f);
    CHECK(std::fabs(aLen - 1.f) < 1e-4f);
    CHECK(std::fabs(dotNA) < 1e-4f);

    // Garment classification distinguishes bare skin, cloth tunic, and steel armour.
    const float zero6[6] = {0, 0, 0, 0, 0, 0};
    const float tunic6[6] = {0.08f, 0.05f, 0.04f, 0, 0.06f, 0};
    const float plate6[6] = {0.65f, 0.40f, 0.50f, 0, 0.70f, 0};
    CHECK(fp::blood::classifyPartGarmentMaterial(zero6, zero6) == 0);
    CHECK(fp::blood::classifyPartGarmentMaterial(tunic6, zero6) == 1);
    CHECK(fp::blood::classifyPartGarmentMaterial(tunic6, plate6) == 12);

    // Airborne drop bounds sphere includes velocity streak.
    const float fA[4] = {10.f, 20.f, -150.f, 0.5f};
    const float fB[4] = {0.f, -900.f, 0.f, 0.f};
    float c[3]{}, r = 0.f;
    fp::blood::airDropBoundsSphere(fA, fB, c, r);
    CHECK(c[1] > 20.f);
    CHECK(r > 5.f);

    // Third-person near plane scales safely with distance while keeping FP untouched.
    CHECK(fp::blood::cameraNearPlane(0, 2.97f, 240.f) == 2.97f);
    CHECK(fp::blood::cameraNearPlane(1, 2.97f, 25.f) == 2.97f);
    const float tpNear = fp::blood::cameraNearPlane(1, 2.97f, 240.f);
    CHECK(tpNear > 14.f && tpNear <= 18.f);

    // Spatter profile spans fine mist specks (<0.65 cm), heavy globs (>4.0 cm), blunt splashes, and long whip streaks (>18 cm).
    float minAcross = 99.f, maxAcross = 0.f, minAspect = 99.f, maxAlong = 0.f;
    uint8_t maxStreak = 0;
    uint64_t seenSeeds = 0;
    for (uint32_t i = 0; i < 96; ++i) {
        float ac = 0.f, al = 0.f, th = 0.f;
        uint8_t st = 0, s6 = 0;
        fp::blood::sampleSpatterProfile(i * 2654435761u + 17u, 950.f, true, ac, al, th, st, s6);
        minAcross = (std::min)(minAcross, ac);
        maxAcross = (std::max)(maxAcross, ac);
        minAspect = (std::min)(minAspect, al / ac);
        maxAlong = (std::max)(maxAlong, al);
        maxStreak = (std::max)(maxStreak, st);
        seenSeeds |= (uint64_t(1) << (s6 & 63u));
        CHECK(th >= 0.20f && th <= 0.94f);
    }
    CHECK(minAcross < 0.65f && maxAcross > 4.0f);
    CHECK(minAspect < 2.3f && maxAlong > 18.f && maxStreak >= 6);
    CHECK(seenSeeds != 0 && (seenSeeds & (seenSeeds - 1)) != 0);

    // 23-bit IEEE-754 float drip word roundtrips wallHit, radius, dryness, seed6, and streakClass losslessly.
    for (bool wall : {false, true}) {
        const float w = fp::blood::packDripWord(3.7f, 0.42f, 51u, 6u, wall);
        CHECK((w < 0.f) == wall);
        bool outWall = false;
        float outRad = 0.f, outDry = 0.f;
        uint8_t outSeed = 0, outSt = 0;
        fp::blood::unpackDripWord(w, outWall, outRad, outDry, outSeed, outSt);
        CHECK(outWall == wall && std::fabs(outRad - 3.7f) < 1e-4f && std::fabs(outDry - 0.42f) < 0.01f);
        CHECK(outSeed == 51u && outSt == 6u);
    }

    // Cast-off admits attack swings, thrown/flung loose bloody weapons, and fast flourishes, and reaches walls >2.5 m away.
    CHECK(fp::blood::shouldEmitWeaponCastOff(true, true, 300.f, 120.f, 0.f));
    CHECK(fp::blood::shouldEmitWeaponCastOff(false, false, 290.f, 110.f, 0.f)); // flung/thrown weapon
    CHECK(fp::blood::shouldEmitWeaponCastOff(false, true, 450.f, 180.f, 0.f));  // fast held whip
    CHECK(!fp::blood::shouldEmitWeaponCastOff(false, true, 280.f, 110.f, 0.f));
    CHECK(!fp::blood::shouldEmitWeaponCastOff(true, true, 500.f, 200.f, 0.05f)); // on cooldown
    const float startTip[3] = {0.f, 120.f, 0.f}, tipVel[3] = {0.f, 0.f, 1100.f};
    float maxReachZ = 0.f;
    for (int j = 0; j < 8; ++j) {
        float endPt[3]{}, fl = 0.f;
        fp::blood::buildCastOffTrajectory(startTip, tipVel, 1100.f, 0x12345678u, j, endPt, fl);
        maxReachZ = (std::max)(maxReachZ, endPt[2]);
        CHECK(fl >= 0.10f && fl <= 0.48f);
    }
    CHECK(maxReachZ > 250.f);

    // Character body-part sphere catches cast-off before distant walls, but is occluded by a closer wall (maxFraction).
    const float segEnd[3] = {0.f, 115.f, 300.f}, chestPos[3] = {4.f, 118.f, 150.f};
    float hitFrac = 0.f, hitWorld[3]{};
    CHECK(fp::blood::segmentHitsBodySphere(startTip, segEnd, chestPos, 14.5f, 1.0f, hitFrac, hitWorld));
    CHECK(hitFrac > 0.45f && hitFrac < 0.55f);
    CHECK(!fp::blood::segmentHitsBodySphere(startTip, segEnd, chestPos, 14.5f, 0.30f, hitFrac, hitWorld)); // wall at 90 cm blocks it!

    // 40-bit non-object slot mask encodes cleanly across low20 and high20.
    float lo20 = 0.f, hi20 = 0.f;
    fp::blood::nonObjectSlotMaskPair(0xABCDE12345ull, false, lo20, hi20);
    CHECK(lo20 < 0.f && hi20 == 0.f);
    fp::blood::nonObjectSlotMaskPair((uint64_t(1) << 0) | (uint64_t(1) << 19) | (uint64_t(1) << 20) | (uint64_t(1) << 39), true, lo20, hi20);
    CHECK(uint32_t(lo20) == ((1u << 0) | (1u << 19)));
    CHECK(uint32_t(hi20) == ((1u << 0) | (1u << 19)));
}

void test_impact_spray_and_downed_pool() {
    using namespace fp::blood;

    // 1. Impact spray produces 1 procedural mist fan (kind 5) + sub-cm to mid drops/streaks:
    {
        const float hit[3] = {10.f, 115.f, 20.f}, dir[3] = {0.f, -0.2f, 1.f};
        EmittedSplat out[6]{};
        const unsigned n = buildImpactSpraySplats(hit, dir, 0.f, 0.75f, 0x9E3779B9u, out);
        CHECK(n >= 3 && n <= 6);
        CHECK(out[0].kind == splatMistFan && out[0].across > 15.f && out[0].along > 25.f);
        bool sawSmallDrop = false;
        for (unsigned k = 1; k < n; ++k)
            if (out[k].across < 1.0f) sawSmallDrop = true;
        CHECK(sawSmallDrop);
    }

    // 2. Wound-driven corpse pooling: zero while standing; pools reliably for 45..75s when killed instantly (nativeBleed == 0):
    {
        const auto standing = evaluateDownedPool(false, 5.f, 4.0f, 1.2f, 0.8f);
        CHECK(standing.flow == 0.f && standing.targetRadiusCm == 0.f);

        const auto earlyDead = evaluateDownedPool(true, 2.f, 0.f, 1.3f, 0.85f);
        const auto lateDead = evaluateDownedPool(true, 140.f, 0.f, 1.3f, 0.85f);  // the bleed-out's time constant is 60 s
        const auto finishedDead = evaluateDownedPool(true, 250.f, 0.f, 1.3f, 0.85f);
        CHECK(earlyDead.flow > 0.45f && earlyDead.durationSec >= 230.f && earlyDead.durationSec <= 250.f);
        // The radius follows from the volume now (blood_fluid.h): this wound has 312 mL in all, 282 mL of it on the
        // floor at 140 s, and 282 mL at a depth of 2 mm is a circle with a radius of 21 cm. It was 42 cm and more.
        CHECK(lateDead.targetRadiusCm > earlyDead.targetRadiusCm);
        CHECK(lateDead.volumeMl > 270.f && lateDead.volumeMl < 295.f);
        CHECK(lateDead.targetRadiusCm > 20.f && lateDead.targetRadiusCm < 22.5f);
        CHECK(finishedDead.flow == 0.f);
    }

}

void test_character_wound_and_backspatter_policy() {
    // 1. Shallow-bone anatomical gating: skull, ribs, shins, forearms, hands, feet expose bone; belly & thighs stay soft muscle:
    CHECK(fp::blood::isShallowBonePart(9));   // skull
    CHECK(fp::blood::isShallowBonePart(8));   // ribcage/sternum
    CHECK(fp::blood::isShallowBonePart(2));   // right shin
    CHECK(fp::blood::isShallowBonePart(12));  // right forearm
    CHECK(fp::blood::isShallowBonePart(16));  // right hand
    CHECK(!fp::blood::isShallowBonePart(7));  // belly (soft viscera/muscle)
    CHECK(!fp::blood::isShallowBonePart(1));  // right thigh (deep muscle)
    CHECK(!fp::blood::isShallowBonePart(4));  // left thigh
    CHECK(!fp::blood::isShallowBonePart(0));  // pelvis
    CHECK(!fp::blood::isShallowBonePart(-1)); // invalid/unmapped

    // 2. Concave hit-severity curve: nicks stay narrow, solid slashes open muscle, heavy cleaves reach bone (>= 0.75):
    const float nickSev = fp::blood::computeHitSeverity(0.15f, 0.01f, 1.0f);
    const float slashSev = fp::blood::computeHitSeverity(1.20f, 0.85f, 1.0f);
    const float cleaveSev = fp::blood::computeHitSeverity(2.50f, 3.00f, 1.0f);
    CHECK(nickSev >= 0.24f && nickSev < 0.36f);
    CHECK(slashSev > 0.52f && slashSev < 0.74f);
    CHECK(cleaveSev > 0.82f && cleaveSev <= 1.0f);
    CHECK(nickSev < slashSev && slashSev < cleaveSev);
    // NaN / degenerate healthMax resilience:
    const float nanSev = fp::blood::computeHitSeverity(std::numeric_limits<float>::quiet_NaN(), -1.0f, 0.0f);
    CHECK(std::isfinite(nanSev) && nanSev >= 0.24f && nanSev <= 0.25f);

    // 3. Split-skin head trauma: only heavy blunt (`woundKind == 2`) hits on unhelmeted heads (`partIndex == 9, mat == 0`):
    CHECK(fp::blood::shouldSplitHeadSkin(9, 0, 2, 1.8f, 0.02f));  // unhelmeted head mace blow -> splits brow/skin!
    CHECK(fp::blood::shouldSplitHeadSkin(9, 0, 2, 1.5f, 0.0f));   // solid blunt knockout without perm ceiling loss -> splits!
    CHECK(!fp::blood::shouldSplitHeadSkin(9, 20, 2, 2.5f, 0.5f)); // steel helmet (`mat == 20`) -> dents helmet, does not split skin!
    CHECK(!fp::blood::shouldSplitHeadSkin(8, 0, 2, 2.5f, 0.5f));  // bare chest (`partIndex == 8`) -> contusion only
    CHECK(!fp::blood::shouldSplitHeadSkin(9, 0, 1, 2.5f, 0.5f));  // sword cut (`woundKind == 1`) -> already an open cut!
    CHECK(!fp::blood::shouldSplitHeadSkin(9, 0, 2, 0.3f, 0.0f));  // light bump -> bruise only

    // 4. Close-quarters melee attacker back-spatter ray generation:
    const float hitPt[3] = {0.f, 135.f, 0.f};
    const float nearHand[3] = {15.f, 128.f, 82.f}; // ~83.6 cm away (in melee bind/slash reach)
    float endPt[3]{}, dir[3]{}, across = 0.f, along = 0.f;
    CHECK(fp::blood::buildAttackerBackSpatterRay(hitPt, nearHand, 0.18f, 0x9E3779B9u, 0, endPt, dir, across, along));
    const float dirLen = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    CHECK(std::fabs(dirLen - 1.0f) < 1e-3f);
    CHECK(dir[2] > 0.85f); // points back toward attacker's hand (+Z)
    CHECK(across > 0.45f && along > across);
    // Verify the ray actually intersects a 10.5 cm hand sphere centered at nearHand:
    float tHit = 0.f, sphereHit[3]{};
    CHECK(fp::blood::segmentHitsBodySphere(hitPt, endPt, nearHand, 10.5f, 1.0f, tHit, sphereHit));

    // Distant bystander/archer (> 235 cm) or bloodless tap (< 0.015 perm) receives zero melee back-spatter:
    const float farTarget[3] = {0.f, 135.f, 290.f};
    CHECK(!fp::blood::buildAttackerBackSpatterRay(hitPt, farTarget, 0.40f, 0x12345u, 0, endPt, dir, across, along));
    CHECK(!fp::blood::buildAttackerBackSpatterRay(hitPt, nearHand, 0.005f, 0x12345u, 0, endPt, dir, across, along));

    // 5. Multi-material garment classifier (bare skin = 0, cloth = 1, heavy leather = 8, steel plate/mail = 12):
    const float zeroArmour[6] = {0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
    const float clothArmour[6] = {0.06f, 0.04f, 0.03f, 0.0f, 0.02f, 0.0f};
    const float leatherArmour[6] = {0.20f, 0.14f, 0.12f, 0.05f, 0.16f, 0.0f};
    const float plateArmour[6] = {0.62f, 0.35f, 0.58f, 0.20f, 0.48f, 0.10f};
    CHECK(fp::blood::classifyPartGarmentMaterial(zeroArmour, zeroArmour) == 0);
    CHECK(fp::blood::classifyPartGarmentMaterial(clothArmour, zeroArmour) == 1);
    CHECK(fp::blood::classifyPartGarmentMaterial(clothArmour, leatherArmour) == 8);
    CHECK(fp::blood::classifyPartGarmentMaterial(leatherArmour, plateArmour) == 12);

    // 6. Kinetic impact severity for 0-damage blocked armour, shields, wooden crates/doors, and stone walls:
    CHECK(fp::blood::computeKineticImpactSeverity(1.2f) < 0.f); // gentle resting/bumping rejected
    const float lightBlock = fp::blood::computeKineticImpactSeverity(4.5f);
    const float heavyBlock = fp::blood::computeKineticImpactSeverity(18.0f);
    CHECK(lightBlock >= 0.24f && lightBlock < 0.45f);
    CHECK(heavyBlock > 0.80f && heavyBlock <= 0.96f);
    CHECK(lightBlock < heavyBlock);

    // 7. Exact float32 packing/unpacking of materialId (0..26), shallowBone, and bloodLoad (0..1):
    for (uint8_t matId : {uint8_t(0), uint8_t(1), uint8_t(8), uint8_t(15), uint8_t(17), uint8_t(26)}) {
        for (bool bony : {false, true}) {
            for (float bLoad : {0.0f, 0.37f, 1.0f}) {
                const float word = fp::blood::packWoundMaterialWord(matId, bony, bLoad);
                uint8_t outMat = 255;
                bool outBony = !bony;
                float outBlood = -1.f;
                fp::blood::unpackWoundMaterialWord(word, outMat, outBony, outBlood);
                CHECK(outMat == matId);
                CHECK(outBony == bony);
                CHECK(std::fabs(outBlood - bLoad) < 0.011f);
            }
        }
    }

    // 8. Anatomically fitted spatter radii keep hands/feet tighter than torso so marks sit on the surface:
    CHECK(fp::blood::spatterSphereRadiusForPart(16) < fp::blood::spatterSphereRadiusForPart(12));
    CHECK(fp::blood::spatterSphereRadiusForPart(12) < fp::blood::spatterSphereRadiusForPart(8));
}
} // namespace

int main() {
    test_guard_quat_and_axes_roundtrip();
    test_guard_steering_and_weights();
    test_locomotion_policy();
    test_blood_policy();
    test_impact_spray_and_downed_pool();
    test_character_wound_and_backspatter_policy();
    if (failures) return 1;
    std::puts("guard_and_blood_tests passed");
    return 0;
}
