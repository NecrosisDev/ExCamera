#include "locomotion_policy.h"
#include "emtk_settings.h"
#include "held_object.h"
#include "native_scroll_coordinates.h"
#include "xr/native_pose.h"
#include <cmath>
#include <cstdio>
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

void test_standing_explore_turn_and_gaze_clamp() {
    fp::StandingTurnState st{};
    float mf[3] = {0.f, 0.f, 1.f}; // facing +Z (yaw = 0)

    // Small head look (25 deg = 0.436 rad) stays inside deadband without shuffling feet.
    CHECK(!fp::standingExploreTurn(st, 0x1000u, true, true, 0.436f, mf));
    CHECK(!st.turning);
    CHECK(std::fabs(mf[0]) < 1e-6f && std::fabs(mf[2] - 1.f) < 1e-6f);

    // 90 deg look (1.5707963f rad) immediately engages turn-in-place and caps lag <= 42 deg on tick 1.
    CHECK(fp::standingExploreTurn(st, 0x1000u, true, true, 1.5707963f, mf));
    CHECK(st.turning);
    const float firstYaw = std::atan2(mf[0], mf[2]);
    CHECK(std::fabs(fp::wrapAnglePi(1.5707963f - firstYaw)) <= 0.74f);

    // Continued ticks smoothly bring movementFacing to 90 deg and release the latch within 5 deg.
    for (int i = 0; i < 20; ++i) fp::standingExploreTurn(st, 0x1000u, true, true, 1.5707963f, mf);
    const float settledYaw = std::atan2(mf[0], mf[2]);
    CHECK(std::fabs(fp::wrapAnglePi(1.5707963f - settledYaw)) <= 0.09f);
    CHECK(!st.turning);

    // 180 deg flick across +/-pi wraps cleanly and converges to -pi/+pi.
    mf[0] = 0.f;
    mf[1] = 0.f;
    mf[2] = 1.f;
    for (int i = 0; i < 30; ++i) fp::standingExploreTurn(st, 0x1000u, true, true, 3.10f, mf);
    CHECK(std::fabs(fp::wrapAnglePi(3.10f - std::atan2(mf[0], mf[2]))) <= 0.09f);

    // Walking resets standing-turn latch immediately.
    st.turning = true;
    CHECK(!fp::standingExploreTurn(st, 0x1000u, false, true, 2.0f, mf));
    CHECK(!st.turning);

    // Gaze horizontal clamp leaves <= 65 deg untouched and clamps 110 deg cleanly while keeping pitch/unit norm.
    const float bodyFwd[3] = {0.f, 0.f, 1.f};
    float okGaze[3] = {std::sin(0.8f), 0.f, std::cos(0.8f)};
    CHECK(!fp::clampGazeHorizontal(okGaze, bodyFwd));

    float wideGaze[3] = {std::sin(1.92f) * 0.93f, -0.36756f, std::cos(1.92f) * 0.93f};
    CHECK(fp::clampGazeHorizontal(wideGaze, bodyFwd));
    const float clampedAz = std::atan2(wideGaze[0], wideGaze[2]);
    CHECK(std::fabs(clampedAz - 1.134464f) < 1e-3f);
    const float norm = std::sqrt(wideGaze[0] * wideGaze[0] + wideGaze[1] * wideGaze[1] + wideGaze[2] * wideGaze[2]);
    CHECK(std::fabs(norm - 1.f) < 1e-4f);
    CHECK(wideGaze[1] < -0.30f);
}

void test_soft_verlet_pose_orthonormalization() {
    // Stretched + slightly sheared soft-body Verlet part matrix (rejected by strict checkRigid, accepted by orthonormal).
    fp::xr::NativePose soft = {
        1.07f, 0.04f, 0.0f,
        0.03f, 0.95f, 0.02f,
        0.01f, -0.02f, 1.04f,
        120.f, 85.f, -240.f,
    };
    XrPosef strictOut{}, orthoOut{};
    CHECK(!fp::xr::tryNativePoseMetres(soft, strictOut, 100.f));
    CHECK(fp::xr::tryOrthonormalPoseMetres(soft, orthoOut, 100.f));
    CHECK(fp::xr::valid(orthoOut));
    CHECK(std::fabs(orthoOut.position.x - 1.20f) < 1e-4f);
    CHECK(std::fabs(orthoOut.position.y - 0.85f) < 1e-4f);
    CHECK(std::fabs(orthoOut.position.z - (-2.40f)) < 1e-4f);

    // Reflected, collapsed, and NaN matrices must return false without throwing.
    fp::xr::NativePose reflected = {-1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    CHECK(!fp::xr::tryOrthonormalPoseMetres(reflected, orthoOut, 100.f));
    fp::xr::NativePose collapsed = {0.02f, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    CHECK(!fp::xr::tryOrthonormalPoseMetres(collapsed, orthoOut, 100.f));
    fp::xr::NativePose nanPose = soft;
    nanPose[4] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!fp::xr::tryOrthonormalPoseMetres(nanPose, orthoOut, 100.f));
}

void test_emtk_settings_toml_roundtrip() {
    fp::emtk::Values v{};
    v.headTracking = true;
    v.headTrackingPort = 5555;
    v.startInThirdPerson = true;
    v.allowOtherHooks = true;

    const std::string cfg = fp::emtk::renderConfigToml("0.4.0", v, true);
    fp::emtk::Values parsedCfg{};
    CHECK(fp::emtk::parseToml(cfg, parsedCfg));
    CHECK(parsedCfg == v);
    CHECK(cfg.find("vr_headset") == std::string::npos);

    const std::string launcher = fp::emtk::renderLauncherSettingsToml(v);
    fp::emtk::Values parsedLauncher{};
    CHECK(fp::emtk::parseToml(launcher, parsedLauncher));
    CHECK(parsedLauncher == v);
    CHECK(launcher.find("VR Headset") == std::string::npos);

    // Port bounds clamping and string/bool updates.
    CHECK(fp::emtk::applyInt(parsedCfg, "head_tracking_port", 80));
    CHECK(parsedCfg.headTrackingPort == 1024);
    CHECK(fp::emtk::applyText(parsedCfg, "OpenTrack UDP Port", "\"70000\""));
    CHECK(parsedCfg.headTrackingPort == 65535);
    CHECK(fp::emtk::applyBool(parsedCfg, "vr_headset", true));
    CHECK(parsedCfg.vrHeadset);
}

void test_native_scrollbar_scaled_geometry_and_alignment() {
    // Exact x64 instruction window from Exanima.exe guiFormElements (0x2B2D7..0x2B2F7):
    //   8B 43 60              mov eax, [rbx + 0x60]
    //   25 00 40 00 00        and eax, 0x4000
    //   75 0A                 jne +0x0A
    //   48 89 D9              mov rcx, rbx
    //   E8 D7 09 00 00        call 0x2BCC0
    //   EB 0C                 jmp +0x0C
    //   48 89 D9              mov rcx, rbx
    //   48 8B 03              mov rax, [rbx]
    //   FF 90 08 01 00 00     call qword ptr [rax + 0x108]
    //   90                    nop
    const uint8_t validCode[] = {
        0x8B, 0x43, 0x60,
        0x25, 0x00, 0x40, 0x00, 0x00,
        0x75, 0x0A,
        0x48, 0x89, 0xD9,
        0xE8, 0xD7, 0x09, 0x00, 0x00,
        0xEB, 0x0C,
        0x48, 0x89, 0xD9,
        0x48, 0x8B, 0x03,
        0xFF, 0x90, 0x08, 0x01, 0x00, 0x00,
        0x90,
    };
    uint32_t vmtOff = 0;
    CHECK(panel::extractScaledFormGeometryVmtOffset(validCode, sizeof(validCode), vmtOff));
    CHECK(vmtOff == 0x108u);

    // Fail closed on truncated, unaligned, out-of-range, or contradictory dispatches.
    CHECK(!panel::extractScaledFormGeometryVmtOffset(validCode, 12, vmtOff));
    uint8_t unaligned[sizeof(validCode)]{};
    for (size_t i = 0; i < sizeof(validCode); ++i) unaligned[i] = validCode[i];
    unaligned[28] = 0x0Au; // 0x10A (not 8-byte aligned)
    CHECK(!panel::extractScaledFormGeometryVmtOffset(unaligned, sizeof(unaligned), vmtOff));

    uint8_t tooSmall[sizeof(validCode)]{};
    for (size_t i = 0; i < sizeof(validCode); ++i) tooSmall[i] = validCode[i];
    tooSmall[28] = 0x20u;
    tooSmall[29] = 0x00u; // 0x020 (< 0x60 FPC VMT header)
    CHECK(!panel::extractScaledFormGeometryVmtOffset(tooSmall, sizeof(tooSmall), vmtOff));

    uint8_t conflicting[sizeof(validCode) * 2]{};
    for (size_t i = 0; i < sizeof(validCode); ++i) {
        conflicting[i] = validCode[i];
        conflicting[sizeof(validCode) + i] = validCode[i];
    }
    conflicting[sizeof(validCode) + 28] = 0x10u; // 0x110 != 0x108
    CHECK(!panel::extractScaledFormGeometryVmtOffset(conflicting, sizeof(conflicting), vmtOff));

    // At 150% UI scale (uiScale = 6, 1440p), calling unscaled 0x2BCC0 clobbered contentLeft from 6 -> 4
    // and set contentRight = W - 12 (shifting thumb/arrows +6 px right to 23.5 vs 17.64 capsule center).
    int32_t badLeft = 6;
    const int32_t badRight = panel::nativeFormScrollbarContentRight(23, 0u, badLeft, 4, 6);
    CHECK(badLeft == 4 && badRight == 11);
    const float capsule6 = panel::nativeOrnateCapsuleCenter(23, 6);
    const float badThumb6 = panel::nativeOrnateScrollbarThumbCenter(badRight, 6);
    CHECK(badThumb6 - capsule6 > 5.5f);

    // Scaled vmt[+0x108] (stateFlags & 0x4000) keeps contentLeft = uiScale and centers the scrollbar
    // thumb and arrows inside the ornate track capsule within < 1 px across all supported UI scales.
    for (int32_t u : {4, 5, 6, 7, 8}) {
        int32_t left = u;
        const int32_t w = 120 * u;
        const int32_t right = panel::nativeFormScrollbarContentRight(w, 0x4000u, left, 4, u);
        CHECK(left == u);
        CHECK(right == w - 3 * u);
        const float err = std::fabs(panel::nativeOrnateScrollbarThumbCenter(right, u) -
                                    panel::nativeOrnateCapsuleCenter(w, u));
        CHECK(err < 1.0f);
    }
}

void test_held_object_rmb_rotate_free_and_captured() {
    // Captured look and free-cursor modes (V Cursor Look / open Inventory) both admit Turn item (RMB),
    // while Mod Settings (F8) or holding nothing refuses it.
    CHECK(fp::heldRotateEligible(false, true, true, false));
    CHECK(fp::heldRotateEligible(false, false, true, true));
    CHECK(!fp::heldRotateEligible(false, false, false, false));
    CHECK(!fp::heldRotateEligible(true, true, true, true));

    bool anchored = false;
    long ax = 0, ay = 0;
    float dx = 99.f, dy = 99.f;
    // Initial RMB-down frame latches the cursor anchor with zero rotation jump.
    CHECK(fp::stepFreeCursorRotateDelta(true, 640, 400, false, 0, 0, anchored, ax, ay, dx, dy));
    CHECK(anchored && ax == 640 && ay == 400 && dx == 0.f && dy == 0.f);
    // Subsequent frames measure displacement from the pinned anchor (or raw input when available).
    CHECK(fp::stepFreeCursorRotateDelta(true, 668, 385, false, 0, 0, anchored, ax, ay, dx, dy));
    CHECK(dx == 28.f && dy == -15.f && ax == 640 && ay == 400);
    CHECK(fp::stepFreeCursorRotateDelta(true, 640, 400, true, -19, 11, anchored, ax, ay, dx, dy));
    CHECK(dx == -19.f && dy == 11.f);
    // Releasing RMB drops the anchor cleanly.
    CHECK(!fp::stepFreeCursorRotateDelta(false, 640, 400, false, 0, 0, anchored, ax, ay, dx, dy));
    CHECK(!anchored && dx == 0.f && dy == 0.f);
}

void test_held_object_momentum_and_wheel_throw() {
    fp::HeldMomentumTracker tracker;
    const float p0[3] = {120.f, 85.f, -210.f};
    CHECK(tracker.sample(0xABCDu, 0x10u, 1ull, p0, 1.000));
    CHECK(tracker.vel[0] == 0.f && tracker.vel[1] == 0.f && tracker.vel[2] == 0.f);

    // Holding steady or micro-trembling (< 45 cm/s) drops gently with zero release throw.
    const float pSlow[3] = {120.2f, 85.0f, -209.9f};
    CHECK(tracker.sample(0xABCDu, 0x10u, 1ull, pSlow, 1.016));
    float outVel[3]{};
    CHECK(!fp::combineHeldThrowVelocity(tracker.vel, true, nullptr, 0.f, false, outVel));
    CHECK(outVel[0] == 0.f && outVel[1] == 0.f && outVel[2] == 0.f);

    // Deliberate 3D cursor/camera whip (e.g. 420 cm/s lateral, 180 cm/s upward, 300 cm/s forward) over 4 frames:
    float pos[3] = {pSlow[0], pSlow[1], pSlow[2]};
    double t = 1.016;
    for (int step = 0; step < 5; ++step) {
        t += 0.016;
        pos[0] += 420.f * 0.016f;
        pos[1] += 180.f * 0.016f;
        pos[2] += 300.f * 0.016f;
        CHECK(tracker.sample(0xABCDu, 0x10u, 1ull, pos, t));
    }
    // Realistic 24 ms finger lift pause at the end of the flick still preserves crisp 3D throw velocity:
    t += 0.024;
    CHECK(tracker.sample(0xABCDu, 0x10u, 1ull, pos, t));
    CHECK(fp::combineHeldThrowVelocity(tracker.vel, true, nullptr, 0.f, false, outVel));
    CHECK(outVel[0] > 250.f && outVel[1] > 100.f && outVel[2] > 180.f);

    // Pausing steady for ~240 ms to place an item on a table decays below flingMinSpeed (gentle drop, no throw):
    for (int holdStep = 0; holdStep < 15; ++holdStep) {
        t += 0.016;
        CHECK(tracker.sample(0xABCDu, 0x10u, 1ull, pos, t));
    }
    CHECK(!fp::combineHeldThrowVelocity(tracker.vel, true, nullptr, 0.f, false, outVel));

    // Rapid outward scroll-wheel notches chain within 250 ms, stay fresh up to 450 ms, and cancel on inward scroll:
    const float w1 = fp::wheelAccumulateThrowSpeed(0.f, 0ull, 1000ull, 160.f, 120);
    const float w2 = fp::wheelAccumulateThrowSpeed(w1, 1000ull, 1040ull, 179.f, 120);
    CHECK(w1 > 180.f && w2 > w1 + 180.f);
    CHECK(fp::wheelAccumulateThrowSpeed(w2, 1040ull, 1090ull, 179.f, -120) == 0.f);
    CHECK(fp::flingFreshMs >= 400ull);

    // Combining wheel push along +Z with existing +Z travel does not double-count forward travel, while keeping lateral whip:
    const float diagMotion[3] = {300.f, 0.f, 200.f};
    const float rayDir[3] = {0.f, 0.f, 1.f};
    CHECK(fp::combineHeldThrowVelocity(diagMotion, true, rayDir, 360.f, true, outVel));
    CHECK(std::fabs(outVel[0] - 300.f) < 1.f);
    CHECK(std::fabs(outVel[2] - 360.f) < 1.f);

    // Grabbing a new object or incrementing holdGeneration clears previous flick momentum:
    CHECK(tracker.sample(0xDCBAu, 0x10u, 2ull, pos, t + 0.016));
    CHECK(tracker.vel[0] == 0.f && tracker.vel[1] == 0.f && tracker.vel[2] == 0.f);
}
} // namespace

int main() {
    test_standing_explore_turn_and_gaze_clamp();
    test_soft_verlet_pose_orthonormalization();
    test_emtk_settings_toml_roundtrip();
    test_native_scrollbar_scaled_geometry_and_alignment();
    test_held_object_rmb_rotate_free_and_captured();
    test_held_object_momentum_and_wheel_throw();
    if (failures) return 1;
    std::puts("playtest_regressions_tests passed");
    return 0;
}
