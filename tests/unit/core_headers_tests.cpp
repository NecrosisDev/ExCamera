#include <array>
#include "activation_status.h"
#include "camera_motion.h"
#include "engine_text.h"
#include "texture_formats.h"
#include "gamepad.h"
#include "held_object.h"
#include "hook_health.h"
#include "input_policy.h"
#include "supersampling_depth.h"
#include "native_contracts.h"
#include "pointer_set.h"
#include "status_json.h"
#include "tracking.h"
#include "xr/math.h"
#include "xr/session_policy.h"
#include "xr/upper_body.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <type_traits>

#include "../test_support.hpp"

namespace {

constexpr float kPi = 3.14159265f;

bool near_equal(float a, float b, float eps = 1e-4f) {
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

inline fp::HealthVerdict step_health(
    fp::HookHealth& h, bool inPlay, uint32_t clockMs, const uint32_t (&hits)[fp::healthHooks]
) {
    return fp::healthStep(h, inPlay, clockMs, hits);
}

bool input_button_handoff_and_raw_look() {
    fp::ButtonHandoff handoff;
    // Held across a UI/mode transition: button 1 stays blocked until released, while button 2 works.
    CHECK(handoff.sample(false, 1u) == 0u);
    CHECK(handoff.sample(true, 1u) == 0u);
    CHECK(handoff.sample(true, 3u) == 2u);
    CHECK(handoff.sample(true, 0u) == 0u);
    CHECK(handoff.sample(true, 1u) == 1u);

    // Absolute-only device without prior relative packets leaves take() inactive.
    fp::RawLook absoluteOnly;
    absoluteOnly.event(true, 16000, 9000, true);
    long rx = 0, ry = 0;
    CHECK(!absoluteOnly.take(rx, ry));

    // Spurious MOUSE_MOVE_ABSOLUTE packets must be ignored without wiping accumulated relative counts.
    fp::RawLook raw;
    raw.event(false, 12, -8, true);
    raw.event(true, 32000, 16000, true);
    raw.event(false, 3, 2, true);
    CHECK(raw.take(rx, ry));
    CHECK(rx == 15 && ry == -6);

    raw.event(false, 9, -4, true);
    raw.event(true, 4096, 2048, true);
    CHECK(raw.take(rx, ry));
    CHECK(rx == 9 && ry == -4);

    // Unowned relative motion does not accumulate gameplay look deltas.
    raw.event(false, 25, -15, false);
    CHECK(raw.take(rx, ry));
    CHECK(rx == 0 && ry == 0);
    return true;
}

bool input_angle_wrapping_and_vr_turning_text() {
    CHECK(near_equal(fp::wrapHeading(0.f), 0.f));
    CHECK(near_equal(fp::wrapHeading(3.5f * kPi), -0.5f * kPi, 1e-3f));
    CHECK(near_equal(fp::wrapHeading(-3.5f * kPi), 0.5f * kPi, 1e-3f));

    CHECK(near_equal(fp::angleDelta(10.f, 350.f), 20.f, 1e-3f));
    CHECK(near_equal(fp::angleDelta(350.f, 10.f), -20.f, 1e-3f));

    // Huge magnitudes and non-finite inputs must return promptly without hanging in a subtraction loop.
    const float hugePos = fp::wrapHeading(1.0e20f);
    const float hugeNeg = fp::wrapHeading(-1.0e20f);
    CHECK(std::isfinite(hugePos) && std::fabs(hugePos) <= kPi + 1e-3f);
    CHECK(std::isfinite(hugeNeg) && std::fabs(hugeNeg) <= kPi + 1e-3f);

    const float hugeDelta = fp::angleDelta(1.0e20f, -1.0e20f);
    CHECK(std::isfinite(hugeDelta) && std::fabs(hugeDelta) <= 180.01f);

    const float qnan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    (void)fp::wrapHeading(qnan);
    (void)fp::wrapHeading(inf);
    (void)fp::wrapHeading(-inf);
    (void)fp::angleDelta(qnan, 0.f);
    (void)fp::angleDelta(0.f, qnan);
    (void)fp::angleDelta(inf, 0.f);

    // Regression test for short L"sn" string (must never read past the NUL terminator at t[2]).
    CHECK(fp::vrTurningFromText(nullptr) == 1);
    CHECK(fp::vrTurningFromText(L"") == 1);
    CHECK(fp::vrTurningFromText(L"s") == 1);
    CHECK(fp::vrTurningFromText(L"sn") == 1);
    CHECK(fp::vrTurningFromText(L"sna") == 1);
    CHECK(fp::vrTurningFromText(L"snap") == 1);
    CHECK(fp::vrTurningFromText(L"snap30") == 1);
    CHECK(fp::vrTurningFromText(L"snap45") == 2);
    CHECK(fp::vrTurningFromText(L"SNAP45") == 2);
    CHECK(fp::vrTurningFromText(L"smooth") == 3);
    CHECK(fp::vrTurningFromText(L"off") == 0);
    CHECK(fp::vrTurningFromText(L"0") == 0);
    CHECK(fp::vrTurningFromText(L"2") == 2);
    CHECK(fp::vrTurningFromText(L"3") == 3);
    return true;
}

bool input_f6_cycle_policy() {
    using fp::F6Step;
    // The full cycle acts on the press, as before: first -> third -> overhead blend, then off once it settles.
    CHECK(fp::f6PressStep(false, true, 0, 9999) == F6Step::toThird);
    CHECK(fp::f6PressStep(false, true, 1, 9999) == F6Step::toOverhead);
    CHECK(fp::f6PressStep(false, true, 2, 100) == F6Step::none);
    CHECK(fp::f6PressStep(false, true, 2, fp::f6BlendSettleMs) == F6Step::toggle);
    CHECK(fp::f6PressStep(false, false, 0, 0) == F6Step::toggle);
    // Two-way: first and third wait for the release; off and the blend behave as in the full cycle.
    CHECK(fp::f6PressStep(true, true, 0, 9999) == F6Step::holdPending);
    CHECK(fp::f6PressStep(true, true, 1, 9999) == F6Step::holdPending);
    CHECK(fp::f6PressStep(true, true, 2, 100) == F6Step::none);
    CHECK(fp::f6PressStep(true, false, 1, 0) == F6Step::toggle);
    // A tap flips the two views; a hold of f6HoldMs or longer goes to the game's camera; never from the blend.
    CHECK(fp::f6ReleaseStep(120, 0) == F6Step::toThird);
    CHECK(fp::f6ReleaseStep(120, 1) == F6Step::toFirst);
    CHECK(fp::f6ReleaseStep(fp::f6HoldMs - 1, 1) == F6Step::toFirst);
    CHECK(fp::f6ReleaseStep(fp::f6HoldMs, 0) == F6Step::toOverhead);
    CHECK(fp::f6ReleaseStep(5000, 1) == F6Step::toOverhead);
    CHECK(fp::f6ReleaseStep(120, 2) == F6Step::none);
    // A two-way hold out to the game's camera comes back to the view it was held from; the full cycle does not.
    CHECK(fp::f6RememberView(F6Step::toOverhead, true, 1, -1) == 1);
    CHECK(fp::f6RememberView(F6Step::toOverhead, true, 0, -1) == 0);
    CHECK(fp::f6RememberView(F6Step::toOverhead, false, 1, -1) == -1);
    CHECK(fp::f6RememberView(F6Step::holdPending, true, 1, 1) == 1);
    CHECK(fp::f6RememberView(F6Step::none, true, 2, 1) == 1); // a press during the blend keeps it
    CHECK(fp::f6RememberView(F6Step::toFirst, true, 1, 1) == -1);
    CHECK(fp::f6RememberView(F6Step::toThird, true, 0, 0) == -1);
    CHECK(fp::f6ToggleView(true, 1) == 1 && fp::f6ToggleView(true, 0) == 0 && fp::f6ToggleView(true, -1) == 0);
    CHECK(fp::f6ToggleView(false, 1) == 0); // turning off is first person underneath, as before
    return true;
}

bool input_game_binding_keys() {
    // Modifier families: Alt, Ctrl and Shift match their left/right codes both ways; other keys only themselves.
    CHECK(fp::sameKey(VK_MENU, VK_MENU));
    CHECK(fp::sameKey(VK_MENU, VK_LMENU) && fp::sameKey(VK_RMENU, VK_MENU));
    CHECK(fp::sameKey(VK_CONTROL, VK_RCONTROL) && fp::sameKey(VK_LSHIFT, VK_SHIFT));
    CHECK(!fp::sameKey(VK_LMENU, VK_RMENU)); // two physical keys
    CHECK(!fp::sameKey(VK_MENU, VK_CONTROL));
    CHECK(!fp::sameKey(0, 0) && !fp::sameKey(VK_MENU, 0) && !fp::sameKey(300, 300));
    // Hunter's case: the game's alternate attack (the thrust modifier) is Alt, and Kick was bound to Alt.
    const unsigned bindings[10] = {'W', 'A', 'S', 'D', VK_SHIFT, 'X', VK_LMENU, 'C', VK_SPACE, 'E'};
    CHECK(fp::gameUsesKey(VK_MENU, bindings));
    CHECK(fp::gameUsesKey(VK_SPACE, bindings));
    CHECK(fp::gameUsesKey(VK_RSHIFT, bindings));
    CHECK(!fp::gameUsesKey(VK_CONTROL, bindings));
    CHECK(!fp::gameUsesKey('G', bindings));
    CHECK(!fp::gameUsesKey(0, bindings));
    return true;
}

bool input_motion_refusals() {
    using R = fp::MotionRefusal;
    constexpr R play = R::count;
    // The base state with balance plays, whatever the health, magic or stance (the game asks none of them).
    CHECK(fp::motionGate(false, false, 0, 1.f, 1.f) == play);
    CHECK(fp::motionGate(false, false, 0, .96f, 1.f) == play);
    // Each reason, in the checks' order.
    CHECK(fp::motionGate(true, true, 0x800, 0.f, 1.f) == R::cursorFree);
    CHECK(fp::motionGate(false, true, 0x800, 0.f, 1.f) == R::busy);
    CHECK(fp::motionGate(false, false, 0x800, 0.f, 1.f) == R::dead);
    // The proven standing values the notice names: a reactive defence motion, a power motion, the stagger, a stumble
    // recover. The game's own on-demand rule (0xA00 | 0x10203) lets them through; ours refuses each.
    CHECK(fp::motionGate(false, false, fp::reactiveDefenceState, 1.f, 1.f) == R::otherState);
    CHECK(fp::motionGate(false, false, fp::powerMotionState, 1.f, 1.f) == R::otherState);
    CHECK(fp::motionGate(false, false, 0xC0, 1.f, 1.f) == R::otherState);
    CHECK(fp::motionGate(false, false, fp::stumbleRecoverState, 1.f, 1.f) == R::otherState);
    static_assert(fp::reactiveDefenceState == 8 && fp::powerMotionState == 0x20 && fp::stumbleRecoverState == 0x100);
    static_assert(fp::reactionState(0xC0) && !fp::downState(0xC0));
    static_assert(!fp::busyStandingState(0) && !fp::busyStandingState(1) && !fp::busyStandingState(0x8000));
    // The jump's walking allowance (motions.inl passes state & ~1) changes none of them.
    for (unsigned s : {8u, 0x20u, 0xC0u, 0x100u}) CHECK(fp::motionGate(false, false, s & ~1u, 1.f, 1.f) == R::otherState);
    CHECK(fp::motionGate(false, false, 0x300, 1.f, 1.f) == R::otherState); // getting up
    CHECK(fp::motionGate(false, false, 0x600, 1.f, 1.f) == R::otherState); // a scripted lay-down
    CHECK(fp::motionGate(false, false, 0xA00, 1.f, 1.f) == R::dead);
    CHECK(fp::motionGate(false, false, 1, 1.f, 1.f) == play); // ordinary locomotion
    CHECK(fp::motionGate(false, false, 2, 1.f, 1.f) == R::otherState);
    CHECK(fp::motionGate(false, false, 0x10000, 1.f, 1.f) == R::otherState);
    CHECK(fp::motionGate(false, false, 0x200, 1.f, 1.f) == R::otherState); // down (0x16990A)
    CHECK(fp::motionGate(false, false, 0, .9f, 1.f) == R::balance); // below max - 0.05 the game starts its recover
    CHECK(fp::motionGate(false, false, 0, NAN, 1.f) == R::balance);
    // Notices: something to do for the player's reasons, silence for the others; kick and jump each name theirs.
    for (R r : {R::busy, R::otherState, R::balance, R::cursorFree, R::gameKey, R::unavailable, R::fault}) {
        CHECK(fp::motionRefusalNotice(false, r) != nullptr);
        CHECK(std::wcsncmp(fp::motionRefusalNotice(false, r), L"Kick", 4) == 0);
        CHECK(std::wcsncmp(fp::motionRefusalNotice(true, r), L"Jump", 4) == 0);
    }
    for (R r : {R::tooSoon, R::dead, R::notPlayer, R::count})
        CHECK(fp::motionRefusalNotice(false, r) == nullptr && fp::motionRefusalNotice(true, r) == nullptr);
    CHECK(std::wcsstr(fp::motionRefusalNotice(false, R::gameKey), L"Alt") != nullptr);
    CHECK(std::strcmp(fp::motionRefusalNames[size_t(R::otherState)], "state") == 0 && std::strcmp(fp::motionRefusalNames[size_t(R::balance)], "balance") == 0);
    return true;
}

bool input_cursor_panels() {
    CHECK(fp::cursorPanelOf(fp::windowInventory, false) == fp::cursorPanelInventory);
    CHECK(fp::cursorPanelOf(fp::windowLoot, false) == fp::cursorPanelInventory);
    CHECK(fp::cursorPanelOf(fp::windowContainer, false) == fp::cursorPanelInventory);
    CHECK(fp::cursorPanelOf(fp::windowShop, false) == fp::cursorPanelCommerce);
    CHECK(fp::cursorPanelOf(fp::windowArsenal, false) == fp::cursorPanelCommerce);
    CHECK(fp::cursorPanelOf(fp::windowMatches, false) == fp::cursorPanelArena);
    CHECK(fp::cursorPanelOf(fp::windowCompanyStatus, false) == fp::cursorPanelArena);
    CHECK(fp::cursorPanelOf(fp::windowDescription, false) == fp::cursorPanelDescription);
    CHECK(fp::cursorPanelOf(0x12345678u, false) == 0u);
    // The post-fight result form never frees the pointer by itself, whatever kind it carries: look stays.
    CHECK(fp::cursorPanelOf(fp::windowMatches, true) == 0u);
    CHECK(fp::cursorPanelOf(fp::windowInventory, true) == 0u);
    CHECK(fp::cursorPanelOf(0u, true) == 0u);
    return true;
}

bool input_combat_cues_cursor_and_ray_helpers() {
    fp::SwingGesture gesture;
    gesture.move(2.5f, 0.f, 1000.f);
    CHECK(gesture.side == 0);
    gesture.move(2.5f, 0.f, 1000.f);
    CHECK(gesture.side == 1);
    // Primarily vertical motion clears pending without flipping side.
    gesture.move(-2.f, 10.f, 1000.f);
    CHECK(gesture.side == 1 && gesture.pending == 0.f);
    gesture.move(-5.f, 0.f, 1000.f);
    CHECK(gesture.side == -1);

    fp::CueInputs cue{};
    CHECK(fp::originCue(cue) == fp::OriginCue::neutral);
    cue.owned = true;
    cue.combat = true;
    cue.upright = true;
    cue.clock = 500;
    cue.lastPress = 0;
    CHECK(fp::originCue(cue) == fp::OriginCue::defaultSide);
    cue.aimHeading = 0.5f;
    cue.bodyHeading = 0.f;
    CHECK(fp::originCue(cue) == fp::OriginCue::oppositeSide);
    cue.motion = 12;
    CHECK(fp::originCue(cue) == fp::OriginCue::overhead);
    cue.motion = 11;
    CHECK(fp::originCue(cue) == fp::OriginCue::neutral);

    CHECK(!fp::crosshairDrawn(false, false, false, false));
    CHECK(fp::crosshairDrawn(false, false, false, true));
    CHECK(fp::crosshairDrawn(false, false, false, false, true));
    CHECK(!fp::crosshairDrawn(false, false, false, true, false, true));
    CHECK(fp::crosshairDrawn(true, true, false, false));
    CHECK(!fp::crosshairDrawn(true, true, true, false));

    fp::RightMouseFree rmb{};
    bool changed = false;
    CHECK(!fp::rmbStep(rmb, fp::RmbEvent::down, false, changed) && !changed && !rmb.on); // not eligible: the game's
    CHECK(fp::rmbStep(rmb, fp::RmbEvent::down, true, changed) && changed && rmb.on);
    CHECK(fp::rmbStep(rmb, fp::RmbEvent::up, true, changed) && !changed && rmb.on);
    CHECK(fp::rmbStep(rmb, fp::RmbEvent::down, true, changed) && changed && !rmb.on); // the second press ends it
    CHECK(fp::rmbStep(rmb, fp::RmbEvent::up, true, changed) && !changed && !rmb.on);
    CHECK(fp::rmbStep(rmb, fp::RmbEvent::down, true, changed) && changed && rmb.on);
    CHECK(!fp::rmbStep(rmb, fp::RmbEvent::focusLost, true, changed) && changed && !rmb.on && !rmb.swallowUp);

    fp::SwapWatch watch{};
    CHECK(!fp::swapWatchStep(watch, 0, 10, true));  // initial baseline at swaps=10
    CHECK(!fp::swapWatchStep(watch, 25, 10, true)); // flat 1
    CHECK(!fp::swapWatchStep(watch, 50, 10, true)); // flat 2
    CHECK(fp::swapWatchStep(watch, 75, 10, true));  // flat 3 -> starved!
    CHECK(!fp::swapWatchStep(watch, 100, 10, true)); // reported once

    // The stop's wait for the camera: 2 s once frames are presented or while the window is there to draw;
    // the minute only while the window is minimised or hidden.
    CHECK(!fp::restoreWaitOver(1999, 1999, true, false, 2000, 60000));
    CHECK(fp::restoreWaitOver(2000, 2000, true, false, 2000, 60000));   // frames came, the callbacks did not finish
    CHECK(fp::restoreWaitOver(2000, 2000, false, false, 2000, 60000));  // no frames, window shown: the hook is starved
    CHECK(!fp::restoreWaitOver(30000, 0, false, true, 2000, 60000));    // minimised: wait for the player
    CHECK(fp::restoreWaitOver(60000, 0, false, true, 2000, 60000));     // but not for ever
    CHECK(!fp::restoreWaitOver(30500, 500, false, false, 2000, 60000)); // just back: the first frames get their turn
    CHECK(fp::restoreWaitOver(32000, 2000, false, false, 2000, 60000));
    CHECK(fp::restoreWaitOver(30000, 0, true, true, 2000, 60000));      // minimised yet presenting: as before
    // The stop line's hand-off to the frame hook.
    CHECK(fp::messageHandoffOver(0, false, false));  // nothing queued (delivered, or no engine log)
    CHECK(!fp::messageHandoffOver(50, true, false));
    CHECK(fp::messageHandoffOver(fp::messageHandoffIdleMs, true, false)); // no frame: nobody to deliver it
    CHECK(!fp::messageHandoffOver(fp::messageHandoffIdleMs, true, true));
    CHECK(fp::messageHandoffOver(fp::messageHandoffMs, true, true));

    const float origin[3] = {0.f, 0.f, 0.f};
    const float dirZ[3] = {0.f, 0.f, 1.f};
    const float missOrigin[3] = {20.f, 0.f, 0.f};
    CHECK(near_equal(fp::rayInSphere(origin, dirZ, origin, 10.f), 10.f));
    CHECK(fp::rayInSphere(missOrigin, dirZ, origin, 5.f) < 0.f);

    const float eye[3] = {0.f, 10.f, 0.f};
    const float angledRay[3] = {0.f, -0.6f, 0.8f};
    const float floorPlane[4] = {0.f, 1.f, 0.f, 0.f};
    float planePoint[3]{};
    CHECK(fp::heldPointOnPlane(eye, angledRay, 50.f, floorPlane, planePoint));
    CHECK(near_equal(planePoint[0], 0.f) && near_equal(planePoint[1], 0.f) && near_equal(planePoint[2], 50.f, 1e-3f));
    const float normalRay[3] = {0.f, -1.f, 0.f};
    CHECK(!fp::heldPointOnPlane(eye, normalRay, 50.f, floorPlane, planePoint));
    return true;
}

bool camera_motion_fov_aimbox_nearplane_and_eye_stabilization() {
    CHECK(fp::clampFov(5) == fp::fovMin);
    CHECK(fp::clampFov(85) == 85);
    CHECK(fp::clampFov(500) == fp::fovMax);

    CHECK(near_equal(fp::resolveCameraFov(0, 75.f, 95.f), 75.f));
    CHECK(near_equal(fp::resolveCameraFov(1, 75.f, 0.f), 75.f));
    CHECK(near_equal(fp::resolveCameraFov(1, 75.f, 95.f), 95.f));

    // Soft-edge aimBoxStep: feathers outward motion smoothly between cursor and camera.
    fp::AimBox soft{};
    float sdx = 40.f, sdy = 0.f;
    fp::aimBoxStep(soft, sdx, sdy, 100.f, 100.f, 100);
    CHECK(soft.x > 0.f && soft.x < 40.f);
    CHECK(sdx > 0.f && near_equal(soft.x + sdx, 40.f));

    // aimBoxFrame: a resize that dropped the capture keeps the aim (held to the new oval); other losses reset.
    using ABF = fp::AimBoxFrame;
    CHECK(fp::aimBoxFrame(true, true, true, false, false) == ABF::keep);
    CHECK(fp::aimBoxFrame(true, true, true, false, true) == ABF::clamp);
    CHECK(fp::aimBoxFrame(true, true, false, true, false) == ABF::clamp);
    CHECK(fp::aimBoxFrame(true, true, false, true, true) == ABF::clamp);
    CHECK(fp::aimBoxFrame(true, true, false, false, false) == ABF::reset);
    CHECK(fp::aimBoxFrame(true, true, false, false, true) == ABF::reset);
    CHECK(fp::aimBoxFrame(false, true, false, true, true) == ABF::reset);
    CHECK(fp::aimBoxFrame(true, false, true, true, true) == ABF::reset);
    fp::AimBox resizedBox{80.f, 0.f};
    fp::aimBoxClamp(resizedBox, 40.f, 40.f);
    CHECK(near_equal(resizedBox.x, 40.f) && near_equal(resizedBox.y, 0.f));

    // NearPlane: tightens immediately on wall approach and widens smoothly on retreat.
    fp::NearPlane nearPlane;
    CHECK(near_equal(nearPlane.update(10.f, 0.016f, 1.f, 4.f), 4.f));
    CHECK(near_equal(nearPlane.update(3.f, 0.016f, 1.f, 4.f), 1.5f));
    const float widened = nearPlane.update(10.f, 0.05f, 1.f, 4.f);
    CHECK(widened > 1.5f && widened < 4.f);
    CHECK(near_equal(nearPlane.update(-1.f, 0.016f, 1.f, 4.f), 1.f));

    // stabilizeEyeRotation: full compensation inside inner 10-degree cone, bounded beyond 40 degrees.
    float physical[12]{};
    fp::basis(0.f, 0.08f, physical);
    physical[9] = 10.f;
    physical[10] = 20.f;
    physical[11] = -30.f;
    float desired[12]{};
    fp::basis(0.f, 0.f, desired);
    fp::stabilizeEyeRotation(physical, 0.f, 0.f);
    for (int i = 0; i < 9; ++i) CHECK(near_equal(physical[i], desired[i], 1e-3f));
    CHECK(near_equal(physical[9], 10.f) && near_equal(physical[10], 20.f) && near_equal(physical[11], -30.f));

    float knocked[12]{};
    fp::basis(0.f, 1.0f, knocked);
    fp::stabilizeEyeRotation(knocked, 0.f, 0.f);
    CHECK(std::fabs(knocked[7] - desired[7]) > 0.1f); // capped at 40 degrees, not fully snapped
    return true;
}

bool camera_motion_shoulder_slide() {
    // The pure slide: eased, finished after shoulderSlideSeconds, never past its target.
    float left = fp::shoulderSlideSeconds;
    const float first = fp::shoulderSlide(1.f, -1.f, left, 0.016f);
    CHECK(first < 1.f && first > 0.95f);
    const float half = fp::shoulderSlide(1.f, -1.f, left, fp::shoulderSlideSeconds / 2.f - 0.016f);
    CHECK(near_equal(half, 0.f, 1e-3f));
    CHECK(near_equal(fp::shoulderSlide(1.f, -1.f, left, 1.f), -1.f));
    CHECK(left == 0.f);
    CHECK(near_equal(fp::shoulderSlide(1.f, -1.f, left, NAN), -1.f));

    // ThirdPerson: a change of the chosen side slides the camera across in both modes, where it used to jump.
    auto open = [](const float*, const float*, float length) { return length; };
    for (bool tight : {false, true}) {
        fp::ThirdPerson tp;
        const float eye[3] = {0.f, 100.f, 0.f};
        float pose[12]{};
        for (int i = 0; i < 30; ++i) tp.update(eye, 0.f, 0.f, 250.f, 40.f, 0.f, 0.016f, open, pose, tight);
        const float before = pose[9];
        CHECK(std::fabs(before) > 30.f);
        tp.update(eye, 0.f, 0.f, 250.f, -40.f, 0.f, 0.016f, open, pose, tight);
        CHECK(std::fabs(pose[9] - before) < 0.1f * std::fabs(before)); // one frame in: barely moved
        for (int i = 0; i < 30; ++i) tp.update(eye, 0.f, 0.f, 250.f, -40.f, 0.f, 0.016f, open, pose, tight);
        CHECK(near_equal(pose[9], -before, 1.f)); // across, mirrored (the boom length itself eases)
        if (tight) CHECK(tp.swapHold > 0.f || tp.side == -1.f);
    }
    // A fresh camera starts on its side at once.
    fp::ThirdPerson fresh;
    const float eye[3] = {0.f, 100.f, 0.f};
    float pose[12]{};
    fresh.update(eye, 0.f, 0.f, 250.f, -40.f, 0.f, 0.016f, open, pose, false);
    CHECK(pose[9] > 30.f);
    return true;
}

bool camera_motion_look_follow_framing() {
    // Pitch is positive looking up: down gives a positive look, saturating at the full angle.
    CHECK(near_equal(fp::lookFollowTarget(0.f), 0.f));
    CHECK(near_equal(fp::lookFollowTarget(-fp::lookFollowFullPitch), 1.f));
    CHECK(near_equal(fp::lookFollowTarget(-3.f), 1.f));
    CHECK(near_equal(fp::lookFollowTarget(fp::lookFollowFullPitch / 2.f), -0.5f));
    CHECK(near_equal(fp::lookFollowTarget(NAN), 0.f));
    float scale = 0.f, height = 0.f;
    fp::lookFollowFraming(0.f, scale, height);
    CHECK(near_equal(scale, 1.f) && near_equal(height, 0.f));
    fp::lookFollowFraming(1.f, scale, height); // full down: a quarter farther, 30 cm up
    CHECK(near_equal(scale, 1.25f) && near_equal(height, 30.f));
    fp::lookFollowFraming(-1.f, scale, height); // full up: a fifth closer, lower
    CHECK(near_equal(scale, 0.8f) && height < 0.f);
    fp::lookFollowFraming(5.f, scale, height);
    CHECK(near_equal(scale, 1.25f));
    fp::lookFollowFraming(NAN, scale, height);
    CHECK(near_equal(scale, 1.f) && near_equal(height, 0.f));
    // Continuous through level: no jump between a little up and a little down.
    float up = 0.f, down = 0.f, hu = 0.f, hd = 0.f;
    fp::lookFollowFraming(-1e-4f, up, hu);
    fp::lookFollowFraming(1e-4f, down, hd);
    CHECK(near_equal(up, down, 1e-3f) && near_equal(hu, hd, 1e-2f));

    // A camera pinned by a wall keeps its distance while the wanted length grows: no pumping.
    auto wall = [](const float*, const float*, float length) { return std::fmin(length, 120.f); };
    fp::ThirdPerson tp;
    const float eye[3] = {0.f, 100.f, 0.f};
    float pose[12]{};
    for (int i = 0; i < 60; ++i) tp.update(eye, 0.f, 0.f, 250.f, 0.f, 0.f, 0.016f, wall, pose);
    const float pinned = tp.distance;
    for (int i = 0; i < 60; ++i) tp.update(eye, 0.f, 0.f, 250.f * 1.25f, 0.f, 0.f, 0.016f, wall, pose);
    CHECK(near_equal(tp.distance, pinned, 0.5f));
    return true;
}

bool parry_drag_direction() {
    fp::ParryDrag d;
    CHECK(d.pose(40.f) == 0);
    d.move(10.f, -10.f, 40.f);
    CHECK(d.pose(40.f) == 0); // inside the dead zone: the game's choice
    d.reset();
    d.move(0.f, -60.f, 40.f);
    CHECK(d.pose(40.f) == 22); // up
    d.reset();
    d.move(-60.f, 0.f, 40.f);
    CHECK(d.pose(40.f) == 20); // left: Parry Left, the defender's own left (docs/GAME-FIELDS-AUDIT.md section 7)
    d.reset();
    d.move(60.f, 5.f, 40.f);
    CHECK(d.pose(40.f) == 21); // right
    d.reset();
    d.move(-40.f, 50.f, 40.f);
    CHECK(d.pose(40.f) == 23); // down and left
    d.reset();
    d.move(40.f, 50.f, 40.f);
    CHECK(d.pose(40.f) == 24); // down and right
    d.reset();
    d.move(-1000.f, 0.f, 40.f);
    d.move(300.f, 0.f, 40.f); // held to three dead zones, so a reversal turns it round
    CHECK(d.pose(40.f) == 21);
    d.move(NAN, 0.f, 40.f);
    CHECK(d.pose(40.f) == 21);
    CHECK(fp::parryStrictMatch(22, 22));
    CHECK(!fp::parryStrictMatch(0, 22));
    CHECK(!fp::parryStrictMatch(21, 20));
    CHECK(!fp::parryStrictMatch(-1, -1));
    {
        fp::StrictRefusal r;
        CHECK(!fp::strictRefusalStep(r, true, 0x1000, 7, .5f)); // nothing refused yet
        fp::strictRefusalRemember(r, 0x1000, 7, .30f);
        CHECK(fp::strictRefusalStep(r, true, 0x1000, 7, .30f)); // the same swing continues: still refused
        CHECK(fp::strictRefusalStep(r, true, 0x1000, 7, .45f));
        CHECK(fp::strictRefusalStep(r, true, 0x1000, 7, .80f));
        // The same motion again: its progress is past the refusal's but below the newest seen.
        CHECK(!fp::strictRefusalStep(r, true, 0x1000, 7, .35f));
        CHECK(r.opponent == 0);
        CHECK(!fp::strictRefusalStep(r, true, 0x1000, 7, .90f)); // cleared: the new swing is never refused by it
        fp::strictRefusalRemember(r, 0x1000, 7, .30f);
        CHECK(!fp::strictRefusalStep(r, true, 0x1000, 8, .40f)); // another motion
        CHECK(r.opponent == 0);
        fp::strictRefusalRemember(r, 0x1000, 7, .30f);
        CHECK(!fp::strictRefusalStep(r, true, 0x2000, 7, .40f)); // another opponent
        CHECK(r.opponent == 0);
        fp::strictRefusalRemember(r, 0x1000, 7, .30f);
        CHECK(!fp::strictRefusalStep(r, false, 0, -1, 0.f)); // no opponent to read
        CHECK(r.opponent == 0);
        fp::strictRefusalRemember(r, 0x1000, 7, .30f);
        CHECK(!fp::strictRefusalStep(r, true, 0x1000, 7, NAN));
        CHECK(r.opponent == 0);
        // Guard released after a refusal, then held again while the same motion plays further on: a new attempt.
        fp::strictRefusalRemember(r, 0x1000, 7, .30f);
        fp::strictRefusalGuard(r, true); // still held: the refusal stands
        CHECK(fp::strictRefusalStep(r, true, 0x1000, 7, .40f));
        fp::strictRefusalGuard(r, false);
        CHECK(r.opponent == 0);
        CHECK(!fp::strictRefusalStep(r, true, 0x1000, 7, .60f));
        fp::strictRefusalRemember(r, 0, 7, .30f);
        CHECK(r.opponent == 0);
        fp::strictRefusalRemember(r, 0x1000, 7, NAN);
        CHECK(r.opponent == 0);
    }
    CHECK(fp::parryDirectionFromText(L"Strict") == fp::parryStrict);
    CHECK(fp::parryDirectionFromText(L"assisted") == fp::parryAssisted);
    CHECK(fp::parryDirectionFromText(L"x") == fp::parryAutomatic);
    CHECK(fp::parryDirectionFromText(fp::parryDirectionText(fp::parryStrict)) == fp::parryStrict);
    return true;
}
bool camera_motion_knockdown_view() {
    using Step = fp::KnockdownViewStep;
    const bool knocked = true, dead = true;
    // Down in first person: third person at once, first person again after the settle, not before.
    fp::KnockdownView k;
    CHECK(fp::knockdownViewStep(k, true, 0, false, false, 0, 1000) == Step::none);
    CHECK(fp::knockdownViewStep(k, true, 0, knocked, false, 0, 1100) == Step::toThird);
    CHECK(fp::knockdownViewStep(k, true, 1, knocked, false, 0, 1200) == Step::none);
    CHECK(fp::knockdownViewStep(k, true, 1, false, false, 0, 2000) == Step::none);
    CHECK(fp::knockdownViewStep(k, true, 1, knocked, false, 0, 2100) == Step::none); // down again: no flicker
    CHECK(fp::knockdownViewStep(k, true, 1, false, false, 0, 2200) == Step::none);
    CHECK(fp::knockdownViewStep(k, true, 1, false, false, 0, 2200 + fp::knockdownViewSettleMs - 1) == Step::none);
    CHECK(fp::knockdownViewStep(k, true, 1, false, false, 0, 2200 + fp::knockdownViewSettleMs) == Step::toFirst);
    CHECK(fp::knockdownViewStep(k, true, 0, false, false, 0, 5000) == Step::none);

    // Off, or already in third person: nothing.
    fp::KnockdownView off;
    CHECK(fp::knockdownViewStep(off, false, 0, knocked, false, 0, 100) == Step::none);
    fp::KnockdownView third;
    CHECK(fp::knockdownViewStep(third, true, 1, knocked, false, 0, 100) == Step::none);
    CHECK(fp::knockdownViewStep(third, true, 1, false, false, 0, 1000) == Step::none);
    CHECK(fp::knockdownViewStep(third, true, 1, false, false, 0, 2000) == Step::none);

    // F6 during the knockdown is the player's choice: no switch back, and no switch again.
    fp::KnockdownView manual;
    CHECK(fp::knockdownViewStep(manual, true, 0, knocked, false, 4, 100) == Step::toThird);
    CHECK(fp::knockdownViewStep(manual, true, 0, knocked, false, 5, 200) == Step::none); // F6 back to first
    CHECK(fp::knockdownViewStep(manual, true, 0, knocked, false, 5, 300) == Step::none);
    CHECK(fp::knockdownViewStep(manual, true, 0, false, false, 5, 400) == Step::none);
    CHECK(fp::knockdownViewStep(manual, true, 0, false, false, 5, 2000) == Step::none);
    CHECK(fp::knockdownViewStep(manual, true, 0, knocked, false, 5, 3000) == Step::toThird); // a new knockdown

    // Death never switches to third person.
    fp::KnockdownView death;
    CHECK(fp::knockdownViewStep(death, true, 0, knocked, dead, 0, 100) == Step::none);
    CHECK(fp::knockdownViewStep(death, true, 0, knocked, dead, 0, 200) == Step::none);
    // A death after the switch goes back to first person at once (the next life must not start in third),
    // and only once.
    fp::KnockdownView fell;
    CHECK(fp::knockdownViewStep(fell, true, 0, knocked, false, 0, 100) == Step::toThird);
    CHECK(fp::knockdownViewStep(fell, true, 1, knocked, dead, 0, 200) == Step::toFirst);
    CHECK(fp::knockdownViewStep(fell, true, 0, knocked, dead, 0, 300) == Step::none);
    CHECK(fp::knockdownViewStep(fell, true, 0, false, false, 0, 2000) == Step::none);
    // ...but not when the player chose third person with F6 during the knockdown.
    fp::KnockdownView chose;
    CHECK(fp::knockdownViewStep(chose, true, 0, knocked, false, 0, 100) == Step::toThird);
    CHECK(fp::knockdownViewStep(chose, true, 0, knocked, false, 1, 150) == Step::none); // F6 to first
    CHECK(fp::knockdownViewStep(chose, true, 1, knocked, false, 2, 180) == Step::none); // F6 to third
    CHECK(fp::knockdownViewStep(chose, true, 1, knocked, dead, 2, 200) == Step::none);
    return true;
}

bool sample_depth_keeps_the_games_small_nudges() {
    // An infinite-far perspective (0x1DD50's form) at our near, against the game's stock near: P14 = -2 near,
    // the unbiased P10 = -1. The three authored nudges the game adds to P10: the weapon stain's +1e-5 (0x100925),
    // the camera pass's +2e-5 (0x4F94E) and +0.002 (0x4F8F5).
    const float stockNear = 100.f, ourNear = 3.f;
    auto projection = [&](float p10) {
        std::array<float, 16> m{};
        m[0] = 1.2f, m[5] = 1.6f, m[10] = p10, m[11] = -1.f, m[14] = -2.f * ourNear;
        return m;
    };
    std::array<float, 16> out{};
    // No nudge: nothing changes.
    auto plain = projection(-1.f);
    CHECK(!fp::correctSampleDepth(plain.data(), stockNear, 0.f, false, 0.f, 1.f, out.data()));
    // +1e-5: scaled by 3/100 it would fall to 3e-7 (about one depth step); it keeps its authored 1e-5.
    auto stain = projection(-1.f + 1e-5f);
    CHECK(!fp::correctSampleDepth(stain.data(), stockNear, 0.f, false, 0.f, 1.f, out.data()));
    CHECK(out[10] == stain[10]);
    // +2e-5: scaled to 6e-7, raised to the 1e-5 floor, never above what was authored.
    auto pass = projection(-1.f + 2e-5f);
    CHECK(fp::correctSampleDepth(pass.data(), stockNear, 0.f, false, 0.f, 1.f, out.data()));
    CHECK(std::fabs((out[10] + 1.f) - 1e-5f) < 2e-7f);
    // +0.002: scaled as before, to 6e-5 (above the floor), so it does not reach metres further at our near.
    auto big = projection(-1.f + .002f);
    CHECK(fp::correctSampleDepth(big.data(), stockNear, 0.f, false, 0.f, 1.f, out.data()));
    CHECK(std::fabs((out[10] + 1.f) - 6e-5f) < 2e-7f);
    // A negative nudge keeps its sign.
    auto down = projection(-1.f - 2e-5f);
    CHECK(fp::correctSampleDepth(down.data(), stockNear, 0.f, false, 0.f, 1.f, out.data()));
    CHECK(out[10] < -1.f && std::fabs((out[10] + 1.f) + 1e-5f) < 2e-7f);
    return true;
}

bool settings_open_only_on_f8() {
    // The mask bits as state.inl defines them: F8's own, Cursor Look's, an open game window's.
    const unsigned f8 = 1u << 0, cursorLook = 1u << 1, window = 1u << 2;
    CHECK(fp::settingsWindowWanted(f8, f8, true, false));
    CHECK(fp::settingsWindowWanted(f8, f8, false, true));             // at the title
    CHECK(!fp::settingsWindowWanted(f8, f8, false, false));           // neither in play nor at the title
    CHECK(!fp::settingsWindowWanted(window, f8, true, false));         // the inventory open
    CHECK(!fp::settingsWindowWanted(cursorLook, f8, true, false));     // Cursor Look
    CHECK(!fp::settingsWindowWanted(window | cursorLook, f8, true, true));
    CHECK(fp::settingsWindowWanted(window | f8, f8, true, false));     // F8 with the inventory open
    return true;
}

bool camera_motion_jump_push() {
    // One takeoff speed from the game's gravity: v = sqrt(2 g h).
    const float v = fp::jumpTakeoffSpeed(), hz = 83.f;
    CHECK(near_equal(v, std::sqrt(2.f * 980.665f * fp::jumpPeakCm)));
    static_assert(fp::jumpPeakCm < fp::jumpInAirMarginCm); // under the game's in-air rule
    auto p = fp::JumpPush::start(0x1000, 0x2000, 100, 50.f);
    CHECK(p.active && p.tracking && p.left == fp::jumpPushSteps);
    CHECK(fp::jumpPushStep(p, true, 0x1000, 0x2000, 100, 50.f, 0, false, hz) == 0.f); // no new step yet
    // Still at rest a step later (the motors took it): topped back up to v, never more.
    CHECK(near_equal(fp::jumpPushStep(p, true, 0x1000, 0x2000, 101, 50.f, 0, false, hz), v));
    // Rising at half of v: only what the rest of the climb still needs, sqrt(2 g (peak - rise)) less the speed now.
    const float half = v * .5f / hz;
    const float need = std::sqrt(2.f * 980.665f * (fp::jumpPeakCm - half));
    CHECK(near_equal(fp::jumpPushStep(p, true, 0x1000, 0x2000, 102, 50.f + half, 0x10004, false, hz), need - v * .5f, .05f));
    CHECK(p.predicted < fp::jumpPeakCm);
    // At v: nothing more, and the push is over; the peak is still followed.
    CHECK(fp::jumpPushStep(p, true, 0x1000, 0x2000, 103, 50.f + half + v / hz, 0, false, hz) == 0.f);
    CHECK(!p.active && p.tracking);
    CHECK(fp::jumpPushStep(p, true, 0x1000, 0x2000, 110, 60.f, 0, false, hz) == 0.f); // a late poll stops it
    CHECK(!p.tracking);
    // The peak is kept until he is back down.
    auto q = fp::JumpPush::start(0x1000, 0x2000, 0, 0.f);
    float y = 0.f;
    for (unsigned s = 1; q.tracking && s < 200; ++s) {
        y = 14.f - (float(s) - 20.f) * (float(s) - 20.f) * .035f;
        fp::jumpPushStep(q, true, 0x1000, 0x2000, s, y, 0, false, hz);
    }
    CHECK(!q.tracking && near_equal(q.peak, 14.f, .1f));
    // The game's own state tests: down (& 0xA00) and the reactions it does not interrupt (& 0xAC0).
    for (unsigned s : {0x200u, 0x300u, 0x600u, 0x800u, 0xA00u}) CHECK(fp::downState(s) && fp::reactionState(s));
    for (unsigned s : {0u, 1u, 2u, 8u, 0x20u, 0x100u, 0x8000u, 0x10000u, 0x10004u}) CHECK(!fp::downState(s) && !fp::reactionState(s));
    CHECK(!fp::downState(0xC0) && fp::reactionState(0xC0)); // the standing stagger
    CHECK(fp::deadState(0x800) && fp::deadState(0xA00) && !fp::deadState(0x200) && !fp::deadState(0x300));
    // Each cancel: not owned, another character or scene, death, a knockdown, a long gap, a bad height.
    struct Case { bool owned; uintptr_t root, scene; unsigned step; float y; unsigned state; bool dead; };
    const Case cancels[] = {{false, 0x1000, 0x2000, 1, 0.f, 0, false}, {true, 0x1001, 0x2000, 1, 0.f, 0, false},
                            {true, 0x1000, 0x2001, 1, 0.f, 0, false},  {true, 0x1000, 0x2000, 1, 0.f, 0, true},
                            {true, 0x1000, 0x2000, 1, 0.f, 0x80, false}, {true, 0x1000, 0x2000, 1, 0.f, 0x800, false},
                            {true, 0x1000, 0x2000, 1 + fp::jumpStepGap, 0.f, 0, false},
                            {true, 0x1000, 0x2000, 1, NAN, 0, false}};
    for (const Case& c : cancels) {
        auto r = fp::JumpPush::start(0x1000, 0x2000, 0, 0.f);
        CHECK(fp::jumpPushStep(r, c.owned, c.root, c.scene, c.step, c.y, c.state, c.dead, hz) == 0.f);
        CHECK(!r.active && !r.tracking);
    }
    CHECK(!fp::JumpPush::start(0x1000, 0x2000, 0, NAN).active);
    // Travelling, the hop is sized to the game's margin 30 x +410, less the slack, between the standing hop and 40 cm.
    CHECK(near_equal(fp::jumpRunPeak(1.f), 25.f));
    CHECK(near_equal(fp::jumpRunPeak(2.f), fp::jumpRunPeakCm));
    CHECK(near_equal(fp::jumpRunPeak(.3f), fp::jumpPeakCm));
    CHECK(near_equal(fp::jumpRunPeak(NAN), fp::jumpPeakCm));
    auto run = fp::JumpPush::start(0x1000, 0x2000, 0, 0.f, 25.f);
    CHECK(near_equal(run.target, std::sqrt(2.f * 980.665f * 25.f)) && near_equal(run.peakCm, 25.f));
    // Ordinary locomotion (DF4 == 1) permits starting both Kick and Jump; defensive/busy states still refuse.
    CHECK(fp::motionGate(false, false, 1u, 1.f, 1.f) == fp::MotionRefusal::count);
    CHECK(fp::motionGate(false, false, 2u, 1.f, 1.f) == fp::MotionRefusal::otherState);
    return true;
}

bool hook_health_menu_immunity_and_stalled_poll_input() {
    fp::HookHealth health{};
    uint32_t hits[fp::healthHooks] = {5, 5, 5, 5, 5, 5};

    // Menu / out-of-play ticks must never fail pollInput even across many seconds.
    CHECK(step_health(health, false, 1000, hits) == fp::HealthVerdict::watching);
    CHECK(step_health(health, false, 20000, hits) == fp::HealthVerdict::watching);
    CHECK(!health.decided);

    // Entering live play starts the observation window; stalled pollInput fails past healthWindowMs.
    CHECK(step_health(health, true, 21000, hits) == fp::HealthVerdict::watching);
    for (unsigned i = 1; i < fp::healthHooks; ++i) hits[i] += 60; // pollInput (index 0) stays stalled
    CHECK(step_health(health, true, 21000 + fp::healthWindowMs - 1, hits) == fp::HealthVerdict::watching);
    CHECK(step_health(health, true, 21000 + fp::healthWindowMs, hits) == fp::HealthVerdict::failed);
    CHECK(health.decided && health.silent == int(fp::HealthHook::pollInput));

    // When every hook advances during live play, healthStep passes.
    fp::HookHealth healthy{};
    uint32_t liveHits[fp::healthHooks] = {1, 1, 1, 1, 1, 1};
    CHECK(step_health(healthy, true, 500, liveHits) == fp::HealthVerdict::watching);
    for (unsigned i = 0; i < fp::healthHooks; ++i) liveHits[i] += 10;
    CHECK(step_health(healthy, true, 500 + fp::healthWindowMs, liveHits) == fp::HealthVerdict::passed);
    CHECK(healthy.decided && healthy.silent == -1);
    return true;
}

bool pointer_set_and_status_json_formatting() {
    fp::PointerSet set;
    set.reset(64);
    for (uintptr_t i = 1; i <= 32; ++i) {
        const uintptr_t ptr = 0x140000000ull + i * 16;
        CHECK(set.insert(ptr));
        CHECK(!set.insert(ptr));
    }
    set.reset(64);
    CHECK(set.insert(0x140000010ull));

    const auto tempPath = std::filesystem::temp_directory_path() / "excamera_status_json_unit_test.json";
    FILE* file = nullptr;
    CHECK(fopen_s(&file, tempPath.string().c_str(), "wb") == 0 && file != nullptr);
    {
        fp::JsonOut json(file);
        const char unterminated[4] = {'A', 'B', 'C', 'D'};
        const float coords[2] = {1.5f, -2.25f};
        const float mixed[3] = {1.f, std::numeric_limits<float>::quiet_NaN(), -std::numeric_limits<float>::infinity()};
        json.num("signed", -42)
            .unum("unsigned", 99)
            .fixed("rate", 3.5, 2)
            .boolean("ok", true)
            .null("empty")
            .hex("addr", 0x12ABull)
            .str("escaped", "a\"b\\c\n")
            .str("bounded", unterminated, 3)
            .reals("coords", coords, 2)
            .real("not_finite", std::numeric_limits<double>::quiet_NaN())
            .real("too_big", std::numeric_limits<double>::infinity())
            .fixed("fixed_big", -std::numeric_limits<double>::infinity(), 2)
            .fixed("fixed_bad", std::numeric_limits<double>::quiet_NaN(), 1)
            .reals("mixed", mixed, 3)
            .object("nested")
            .boolean("inner", false)
            .finish();
    }
    std::fclose(file);

    std::ifstream in(tempPath, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    in.close();
    std::error_code ec;
    std::filesystem::remove(tempPath, ec);

    const std::string out = buffer.str();
    CHECK(!out.empty() && out.front() == '{' && out.back() == '\n');
    CHECK(out.find("\"signed\":-42") != std::string::npos);
    CHECK(out.find("\"unsigned\":99") != std::string::npos);
    CHECK(out.find("\"rate\":3.50") != std::string::npos);
    CHECK(out.find("\"ok\":true") != std::string::npos);
    CHECK(out.find("\"empty\":null") != std::string::npos);
    CHECK(out.find("\"addr\":\"0x12ab\"") != std::string::npos);
    CHECK(out.find("\"escaped\":\"a\\\"b\\\\c\\u000a\"") != std::string::npos);
    CHECK(out.find("\"bounded\":\"ABC\"") != std::string::npos);
    CHECK(out.find("\"coords\":[1.5,-2.25]") != std::string::npos);
    CHECK(out.find("\"nested\":{\"inner\":false}}") != std::string::npos);
    // A value that is not finite is null, never nan or inf (neither is JSON).
    CHECK(out.find("\"not_finite\":null") != std::string::npos);
    CHECK(out.find("\"too_big\":null") != std::string::npos);
    CHECK(out.find("\"fixed_big\":null") != std::string::npos);
    CHECK(out.find("\"fixed_bad\":null") != std::string::npos);
    CHECK(out.find("\"mixed\":[1,null,null]") != std::string::npos);
    CHECK(out.find("nan") == std::string::npos && out.find("inf") == std::string::npos &&
          out.find("ind") == std::string::npos);
    return true;
}

bool status_file_reader_and_safe_start() {
    // The launcher's strict reader skips fields it does not need: a null number there is accepted, and so is
    // the new mod_faults field; nan is still refused.
    const char* head = "{\"pid\":7,\"revision\":3,\"build\":\"b\",\"process_started\":11,\"activation_request\":5,"
                       "\"activation_state\":\"running\"";
    auto reads = [&](const char* tail) {
        const std::string text = std::string(head) + tail;
        fp::ActivationStatus status;
        return fp::readActivationStatus(text.data(), text.size(), status) && status.pid == 7 && status.request == 5 &&
               status.phase == fp::ActivationPhase::running;
    };
    CHECK(reads("}"));
    CHECK(reads(",\"yaw\":null,\"target\":[1.5,null,null],\"faults_seen\":12,\"mod_faults\":0}\n"));
    CHECK(!reads(",\"yaw\":nan}"));
    CHECK(!reads(",\"yaw\":-nan(ind)}"));
    CHECK(!reads(",\"yaw\":inf}"));
    {
        const std::string text = "{\"pid\":null,\"revision\":3,\"build\":\"b\",\"process_started\":11,"
                                 "\"activation_request\":5,\"activation_state\":\"running\"}";
        fp::ActivationStatus status;
        CHECK(!fp::readActivationStatus(text.data(), text.size(), status)); // a field it needs must be a number
    }
    // A JsonOut file with non-finite values passes the strict reader.
    const auto tempPath = std::filesystem::temp_directory_path() / "excamera_status_reader_unit_test.json";
    FILE* file = nullptr;
    CHECK(fopen_s(&file, tempPath.string().c_str(), "wb") == 0 && file != nullptr);
    {
        fp::JsonOut json(file);
        const float point[3] = {std::numeric_limits<float>::quiet_NaN(), 2.f, std::numeric_limits<float>::infinity()};
        json.unum("pid", 7).unum("revision", 3).str("build", "b").unum("process_started", 11)
            .unum("activation_request", 5).str("activation_state", "running")
            .real("yaw", std::numeric_limits<double>::quiet_NaN()).reals("target", point, 3)
            .fixed("rate", std::numeric_limits<double>::infinity(), 2).num("faults_seen", 4).num("mod_faults", 0)
            .finish();
    }
    std::fclose(file);
    std::ifstream in(tempPath, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    in.close();
    std::error_code ec;
    std::filesystem::remove(tempPath, ec);
    const std::string written = buffer.str();
    fp::ActivationStatus status;
    CHECK(fp::readActivationStatus(written.data(), written.size(), status) && status.pid == 7);
    CHECK(!fp::statusReportsFault(written.c_str())); // the process saw exceptions, none of them the mod's

    // Safe start asks for the mod's own faults, not for every exception in the process.
    CHECK(!fp::statusReportsFault(nullptr));
    CHECK(!fp::statusReportsFault(""));
    CHECK(!fp::statusReportsFault("{\"faults_seen\":0,\"mod_faults\":0,\"settings_fault_at\":\"0x0\"}"));
    CHECK(!fp::statusReportsFault("{\"faults_seen\":37,\"mod_faults\":0,\"settings_fault_at\":\"0x0\"}"));
    CHECK(fp::statusReportsFault("{\"faults_seen\":37,\"mod_faults\":2,\"settings_fault_at\":\"0x0\"}"));
    CHECK(fp::statusReportsFault("{\"faults_seen\":0,\"mod_faults\":0,\"settings_fault_at\":\"0x1a2b\"}"));
    // An older DLL's file has no mod_faults: faults_seen decides, as before.
    CHECK(fp::statusReportsFault("{\"faults_seen\":37,\"settings_fault_at\":\"0x0\"}"));
    CHECK(!fp::statusReportsFault("{\"faults_seen\":0,\"settings_fault_at\":\"0x0\"}"));
    CHECK(!fp::statusReportsFault("{\"state\":\"stopped\"}"));
    return true;
}

bool held_object_throw_deadline_and_inventory_drag() {
    // 250 ms wherever twelve steps fit in it; longer at slow physics rates, never more than a second.
    CHECK(fp::flingDeadlineMs(83) == 250);
    CHECK(fp::flingDeadlineMs(60) == 250);
    CHECK(fp::flingDeadlineMs(1000) == 250);
    CHECK(fp::flingDeadlineMs(48) == 250);
    CHECK(fp::flingDeadlineMs(47) == 256);
    CHECK(fp::flingDeadlineMs(36) == 334);
    CHECK(fp::flingDeadlineMs(30) == 400);
    CHECK(fp::flingDeadlineMs(12) == 1000);
    CHECK(fp::flingDeadlineMs(11) == 1000);
    CHECK(fp::flingDeadlineMs(0) == 250 && fp::flingDeadlineMs(-5) == 250);
    for (int hz = 11; hz <= 1000; ++hz) { // the nine integrate steps always fit
        const unsigned long long nine = (9 * 1000ull + static_cast<unsigned long long>(hz) - 1) / static_cast<unsigned long long>(hz);
        CHECK(fp::flingDeadlineMs(hz) >= nine);
        CHECK(fp::flingDeadlineMs(hz) >= 250 && fp::flingDeadlineMs(hz) <= 1000);
    }

    // An inventory drag resets the hold once: at its start, and again only for another object or admission,
    // or when the hold generation moved on.
    CHECK(fp::inventoryDragBegins(true, 0x1000, 4, 9, 0, 0, 0));
    CHECK(!fp::inventoryDragBegins(true, 0x1000, 4, 9, 0x1000, 4, 9));
    CHECK(fp::inventoryDragBegins(true, 0x2000, 4, 9, 0x1000, 4, 9));
    CHECK(fp::inventoryDragBegins(true, 0x1000, 5, 9, 0x1000, 4, 9));
    CHECK(fp::inventoryDragBegins(true, 0x1000, 4, 10, 0x1000, 4, 9));
    // Admissions not counted (the optional group is absent, so the counter stays 0): every placement resets.
    CHECK(fp::inventoryDragBegins(false, 0x1000, 0, 9, 0x1000, 0, 9));
    return true;
}

bool xr_math_standalone_types_and_transforms() {
    XrVector2f thumbstick{0.25f, -0.75f};
    XrTime sampleTime = XrTime(123456789);
    CHECK(near_equal(thumbstick.x, 0.25f) && near_equal(thumbstick.y, -0.75f));
    CHECK(sampleTime == XrTime(123456789));

    const XrQuaternionf qYaw90 = fp::xr::yawQuaternion(kPi * 0.5f);
    const XrVector3f rotated = fp::xr::rotate(qYaw90, {0.f, 0.f, -1.f});
    CHECK(near_equal(rotated.x, -1.f, 1e-4f) && near_equal(rotated.y, 0.f, 1e-4f) && near_equal(rotated.z, 0.f, 1e-4f));

    float extractedYaw = 0.f;
    CHECK(fp::xr::headingYaw(qYaw90, extractedYaw));
    CHECK(near_equal(extractedYaw, kPi * 0.5f, 1e-4f));

    const XrPosef pose{qYaw90, {1.5f, 1.7f, -0.5f}};
    const XrPosef roundTrip = fp::xr::compose(pose, fp::xr::inverse(pose));
    CHECK(fp::xr::valid(roundTrip));
    CHECK(near_equal(roundTrip.position.x, 0.f, 1e-4f));
    CHECK(near_equal(roundTrip.position.y, 0.f, 1e-4f));
    CHECK(near_equal(roundTrip.position.z, 0.f, 1e-4f));
    CHECK(near_equal(std::fabs(roundTrip.orientation.w), 1.f, 1e-4f));

    const XrQuaternionf align = fp::xr::directionRotation({0.f, 0.f, -1.f}, {1.f, 0.f, 0.f});
    const XrVector3f aligned = fp::xr::rotate(align, {0.f, 0.f, -1.f});
    CHECK(near_equal(aligned.x, 1.f, 1e-4f) && near_equal(aligned.z, 0.f, 1e-4f));

    const auto mat = fp::xr::poseMatrix(pose);
    CHECK(near_equal(mat[12], 1.5f) && near_equal(mat[13], 1.7f) && near_equal(mat[14], -0.5f) && near_equal(mat[15], 1.f));

    const XrFovf symFov{-0.7f, 0.7f, 0.6f, -0.6f};
    const auto infProj = fp::xr::projection(symFov, 1.f, 0.f);
    CHECK(near_equal(infProj[10], -1.f) && near_equal(infProj[14], -2.f));

    fp::xr::HeadCamera cam;
    CHECK(cam.recenter({{0.f, 0.f, 0.f, 1.f}, {1.f, 1.6f, 2.f}}));
    const XrPosef eyeWorld = cam.eye(
        {{0.f, 0.f, 0.f, 1.f}, {100.f, 170.f, 200.f}},
        {{0.f, 0.f, 0.f, 1.f}, {1.2f, 1.6f, 1.9f}},
        100.f
    );
    CHECK(near_equal(eyeWorld.position.x, 120.f, 1e-3f));
    CHECK(near_equal(eyeWorld.position.y, 170.f, 1e-3f));
    CHECK(near_equal(eyeWorld.position.z, 190.f, 1e-3f));
    return true;
}

bool all_signatures_and_native_contracts_parse() {
    fp::Pattern pat;
    for (const auto& sig : fp::sig::signatures) {
        CHECK(sig.pattern != nullptr);
        CHECK(fp::parsePattern(sig.pattern, pat));
        CHECK(!pat.bytes.empty());
        CHECK(pat.anchor < pat.bytes.size());
        CHECK(pat.mask[pat.anchor] == 0xFF);
    }
    size_t largePatterns = 0;
    for (const auto& owner : fp::contract::owners) {
        CHECK(owner.pattern != nullptr);
        CHECK(fp::parsePattern(owner.pattern, pat));
        CHECK(!pat.bytes.empty());
        CHECK(pat.anchor < pat.bytes.size());
        CHECK(pat.mask[pat.anchor] == 0xFF);
        if (pat.bytes.size() > fp::PatternBytes::inlineCapacity) ++largePatterns;
    }
    for (const auto& field : fp::contract::fields) {
        CHECK(field.pattern != nullptr);
        CHECK(fp::parsePattern(field.pattern, pat));
        CHECK(!pat.bytes.empty());
        if (pat.bytes.size() > fp::PatternBytes::inlineCapacity) ++largePatterns;
    }
    CHECK(largePatterns > 0); // verifies multi-kilobyte contracts (up to 4956 bytes) exercise SBO overflow
    char* exeEnv = nullptr;
    size_t exeLen = 0;
    if (_dupenv_s(&exeEnv, &exeLen, "EXCAMERA_TEST_GAME_EXE") == 0 && exeEnv && *exeEnv) {
        const std::filesystem::path exePath(exeEnv);
        std::free(exeEnv);
        std::ifstream in(exePath, std::ios::binary | std::ios::ate);
        CHECK(in.good());
        const auto sz = static_cast<size_t>(in.tellg());
        in.seekg(0);
        std::vector<uint8_t> raw(sz), mapped;
        CHECK(bool(in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(sz))));
        fp::ImageView view;
        CHECK(fp::mapPeFile(raw.data(), raw.size(), mapped, view));
        fp::Layout layout;
        fp::ResolveReport resolveRep;
        CHECK(fp::resolveLayout(view, layout, resolveRep));
        fp::ContractReport contractRep;
        CHECK(fp::validateNativeContracts(view, layout, contractRep));
    } else if (exeEnv) {
        std::free(exeEnv);
    }
    return true;
}

bool fpc_rtti_vmt_and_shifted_slot_introspection() {
    std::vector<uint8_t> image(0x3000, 0);
    const uint64_t imageBase = 0x140000000ull;
    fp::ImageView view{image.data(), image.size(), imageBase, 0x1000u, 0x2000u};

    auto put64 = [&](size_t rva, uint64_t val) { std::memcpy(image.data() + rva, &val, sizeof val); };
    auto puti64 = [&](size_t rva, int64_t val) { std::memcpy(image.data() + rva, &val, sizeof val); };

    // Pascal ShortString "\x07T3DNode" in .rdata at 0x2100.
    const char name[] = "\x07T3DNode";
    std::memcpy(image.data() + 0x2100, name, 8);

    // Free Pascal x64 VMT at 0x2200.
    puti64(0x2200 + 0x00, 0x1C8);
    puti64(0x2200 + 0x08, -0x1C8);
    put64(0x2200 + 0x10, 0);
    put64(0x2200 + 0x18, imageBase + 0x2100ull);
    put64(0x2200 + 0x60, imageBase + 0x1100ull); // vDestroy in .text
    put64(0x2200 + 0x68, imageBase + 0x1200ull); // virtual slot 1
    put64(0x2200 + 0x70, imageBase + 0x1300ull); // virtual slot 2

    uint32_t instSize = 0;
    CHECK(fp::rtti::readVmtInstanceSize(image.data() + 0x2200, 16, instSize));
    CHECK(instSize == 0x1C8u);

    fp::rtti::VmtInfo vmt{};
    CHECK(fp::rtti::findClassVmt(view, "T3DNode", vmt));
    CHECK(vmt.rva == 0x2200u && vmt.instanceSize == 0x1C8u && vmt.nameRva == 0x2100u);

    uint32_t slotRva = 0;
    CHECK(fp::rtti::findMethodSlot(view, vmt.rva, 0x1200u, slotRva, 0x68u));
    CHECK(slotRva == 0x2268u);

    // Simulate a base-class virtual method insertion at +0x68 shifting 0x1200 -> +0x70.
    put64(0x2200 + 0x68, imageBase + 0x1180ull);
    put64(0x2200 + 0x70, imageBase + 0x1200ull);
    put64(0x2200 + 0x78, imageBase + 0x1300ull);
    CHECK(fp::rtti::findMethodSlot(view, vmt.rva, 0x1200u, slotRva, 0x68u));
    CHECK(slotRva == 0x2270u);

    // Ambiguous duplicate virtual method pointer in two slots fails closed.
    put64(0x2200 + 0x78, imageBase + 0x1200ull);
    CHECK(!fp::rtti::findMethodSlot(view, vmt.rva, 0x1200u, slotRva, 0x68u));
    put64(0x2200 + 0x78, imageBase + 0x1300ull);

    // Ambiguous duplicate class VMT fails closed.
    std::memcpy(image.data() + 0x2500, image.data() + 0x2200, 0x80);
    CHECK(!fp::rtti::findClassVmt(view, "T3DNode", vmt));
    return true;
}

size_t gSyntheticLiveField = 0x2A0;
size_t gSyntheticLiveDerived = 0x2B8;
void resetSyntheticLive() {
    gSyntheticLiveField = 0x2A0;
    gSyntheticLiveDerived = 0x2B8;
}
void commitSyntheticLive() {
    gSyntheticLiveDerived = gSyntheticLiveField + 0x18;
}

bool hde64_dynamic_offset_adaptation_and_conflict_guard() {
    std::vector<uint8_t> image(0x2000, 0x90);
    fp::ImageView view{image.data(), image.size(), 0x140000000ull, 0x1000u, 0x1800u};

    const uint8_t prologue[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20};
    std::memcpy(image.data() + 0x1100, prologue, sizeof prologue);

    // Shifted disp32: both witnesses access [rcx + 0x2B0] instead of baseline 0x2A0.
    const uint8_t load2B0[] = {0xF3, 0x0F, 0x10, 0x81, 0xB0, 0x02, 0x00, 0x00};
    const uint8_t store2B0[] = {0xF3, 0x0F, 0x11, 0x81, 0xB0, 0x02, 0x00, 0x00};
    std::memcpy(image.data() + 0x1110, load2B0, sizeof load2B0);
    std::memcpy(image.data() + 0x1120, store2B0, sizeof store2B0);

    fp::Layout layout{};
    layout.resolved = true;
    layout.rva[fp::sig::pollInput] = 0x1100u;

    const fp::ContractOwner owners[] = {
        {"synthOwner", fp::sig::pollInput, "48 89 5C 24 08 57 48 83 EC 20", 0},
    };
    const fp::FieldContract fields[] = {
        {"synth::load", 0u, 0x10u, "F3 0F 10 81 A0 02 00 00", nullptr},
        {"synth::store", 0u, 0x20u, "F3 0F 11 81 A0 02 00 00", nullptr},
    };
    const fp::FieldOffsetBinding bindings[] = {
        {0u, 0u, 0x2A0, false, 0x2A0u, &gSyntheticLiveField},
        {1u, 0u, 0x2A0, false, 0x2A0u, &gSyntheticLiveField},
    };

    fp::ContractReport report{};
    CHECK(fp::detail::validateContractTables(view, layout, report, owners, 1, fields, 2, bindings, 2,
                                             &resetSyntheticLive, &commitSyntheticLive));
    CHECK(gSyntheticLiveField == 0x2B0u);
    CHECK(gSyntheticLiveDerived == 0x2C8u);
    CHECK(report.adaptedFields >= 1u);

    // Disagreeing witnesses (0x2B0 vs 0x2C0) must fail closed and reset live offsets to baseline.
    image[0x1120 + 4] = 0xC0;
    CHECK(!fp::detail::validateContractTables(view, layout, report, owners, 1, fields, 2, bindings, 2,
                                              &resetSyntheticLive, &commitSyntheticLive));
    CHECK(report.firstRequiredReason == fp::ContractFailure::changed);
    CHECK(gSyntheticLiveField == 0x2A0u && gSyntheticLiveDerived == 0x2B8u);

    // Opcode mutation (addss 0x58 instead of movss 0x10) must never adapt even with matching disp32.
    image[0x1120 + 4] = 0xB0;
    image[0x1110 + 2] = 0x58;
    CHECK(!fp::detail::validateContractTables(view, layout, report, owners, 1, fields, 2, bindings, 2,
                                              &resetSyntheticLive, &commitSyntheticLive));
    return true;
}

bool call_graph_closure_and_scoped_degradation() {
    std::vector<uint8_t> image(0x3000, 0xCC);
    const uint64_t imageBase = 0x140000000ull;
    fp::ImageView view{image.data(), image.size(), imageBase, 0x1000u, 0x2000u};

    // Owner at 0x1100: sub rsp, 0x28; call 0x1300; add rsp, 0x28; ret
    const uint8_t ownerBytes[] = {0x48, 0x83, 0xEC, 0x28, 0xE8, 0xF7, 0x01, 0x00, 0x00, 0x48, 0x83, 0xC4, 0x28, 0xC3};
    // Callee at 0x1300
    const uint8_t calleeBytes[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9, 0x48, 0x83, 0xC4, 0x20, 0x5B, 0xC3};
    std::memcpy(image.data() + 0x1100, ownerBytes, sizeof ownerBytes);
    std::memcpy(image.data() + 0x1300, calleeBytes, sizeof calleeBytes);

    // VMT slot at 0x2200 + 0xD8 holding imageBase + 0x1300.
    const uint64_t slotVa = imageBase + 0x1300ull;
    std::memcpy(image.data() + 0x2200 + 0xD8, &slotVa, sizeof slotVa);

    fp::Layout layout{};
    layout.resolved = true;
    layout.rva[fp::sig::pollInput] = 0x1100u;
    for (unsigned t = 0; t < fp::sig::targetCount; ++t) {
        if (!fp::sig::targetOptionalGroups[t]) continue;
        if (std::strcmp(fp::sig::targetOptionalGroups[t], "nativeSettings") == 0)
            layout.rva[t] = 0x1500u;
        else if (std::strcmp(fp::sig::targetOptionalGroups[t], "heldThrow") == 0)
            layout.rva[t] = 0x1100u;
    }
    layout.rva[fp::sig::heldBodyMetadata] = 0x2200u;

    const fp::ContractOwner owners[] = {
        {"closureOwner", fp::sig::pollInput, "48 83 EC 28 E8 ?? ?? ?? ?? 48 83 C4 28 C3", 0},
    };
    const fp::FieldContract fields[] = {
        {"core::ok", 0u, 0u, "48 83 EC 28", nullptr},
        {"settings::broken", 0u, 0u, "48 83 EC 38", "nativeSettings"},
        {"heldThrow::body", 0u, 0u, "48 83 EC 28 E8 ?? ?? ?? ?? 48 83 C4 28 C3", "heldThrow"},
    };

    // 1. Scoped degradation: broken nativeSettings witness withholds nativeSettings without failing core.
    fp::ContractReport report{};
    CHECK(fp::detail::validateContractTables(view, layout, report, owners, 1, fields, 3));
    CHECK(report.optionalFailures == 1u);
    CHECK(!layout.optionalGroupAvailable("nativeSettings"));
    CHECK(layout.optionalGroupAvailable("heldThrow"));
    CHECK(layout.rva[fp::sig::pollInput] == 0x1100u);

    // 2. Relocation-aware call-graph + VMT closure check against simulated ASLR live memory.
    const fp::ClosureCallee callees[] = {
        {"callee_1300", "40 53 48 83 EC 20 48 8B D9 48 83 C4 20 5B C3"},
    };
    const fp::ClosureBranch branches[] = {
        {"heldThrow", 2u, 5u, 9u, fp::ClosureKind::callee, 0},
    };
    const fp::ClosureVmtSlot vmtSlots[] = {
        {"heldThrow", fp::sig::heldBodyMetadata, 0xD8u, fp::ClosureKind::callee, 0u},
    };

    std::vector<uint8_t> liveRam = image;
    const uintptr_t liveBase = reinterpret_cast<uintptr_t>(liveRam.data());
    const uintptr_t relocatedSlotVa = liveBase + 0x1300u;
    std::memcpy(liveRam.data() + 0x2200 + 0xD8, &relocatedSlotVa, sizeof relocatedSlotVa);

    CHECK(fp::detail::validateClosureTables(view, layout, "heldThrow", owners, 1, fields, 3,
                                            callees, 1, branches, 1, vmtSlots, 1, liveBase));

    // Mutating unrelated .text/.rdata bytes outside the closure still passes!
    image[0x1700] ^= 0xFF;
    liveRam[0x1700] ^= 0xFF;
    CHECK(fp::detail::validateClosureTables(view, layout, "heldThrow", owners, 1, fields, 3,
                                            callees, 1, branches, 1, vmtSlots, 1, liveBase));

    // Retargeting the E8 rel32 call fails closed.
    image[0x1100 + 5] = 0x07;
    liveRam[0x1100 + 5] = 0x07;
    CHECK(!fp::detail::validateClosureTables(view, layout, "heldThrow", owners, 1, fields, 3,
                                             callees, 1, branches, 1, vmtSlots, 1, liveBase));
    image[0x1100 + 5] = 0xF7;
    liveRam[0x1100 + 5] = 0xF7;

    // Retargeting the live VMT slot in RAM fails closed.
    const uintptr_t hookedSlotVa = liveBase + 0x1400u;
    std::memcpy(liveRam.data() + 0x2200 + 0xD8, &hookedSlotVa, sizeof hookedSlotVa);
    CHECK(!fp::detail::validateClosureTables(view, layout, "heldThrow", owners, 1, fields, 3,
                                             callees, 1, branches, 1, vmtSlots, 1, liveBase));
    return true;
}

bool real_binary_resilience_simulations() {
    char* exeEnv = nullptr;
    size_t exeLen = 0;
    if (_dupenv_s(&exeEnv, &exeLen, "EXCAMERA_TEST_GAME_EXE") != 0 || !exeEnv || !*exeEnv) {
        if (exeEnv) std::free(exeEnv);
        return true;
    }
    const std::filesystem::path exePath(exeEnv);
    std::free(exeEnv);

    std::ifstream in(exePath, std::ios::binary | std::ios::ate);
    CHECK(in.good());
    const auto sz = static_cast<size_t>(in.tellg());
    in.seekg(0);
    std::vector<uint8_t> raw(sz), mapped;
    CHECK(bool(in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(sz))));
    fp::ImageView baseView;
    CHECK(fp::mapPeFile(raw.data(), raw.size(), mapped, baseView));

    fp::Layout baseLayout;
    fp::ResolveReport resolveRep;
    CHECK(fp::resolveLayout(baseView, baseLayout, resolveRep));

    // 1. Free Pascal x64 RTTI matches resolved VMT targets and T3DNode instance size.
    fp::rtti::VmtInfo nodeVmt{}, heldVmt{}, charVmt{}, navVmt{}, playerVmt{};
    CHECK(fp::rtti::findClassVmt(baseView, "T3DNode", nodeVmt));
    CHECK(nodeVmt.rva == baseLayout.rva[fp::sig::nodeVmt] && nodeVmt.instanceSize == 0x1C8u);
    CHECK(fp::rtti::findClassVmt(baseView, "TTetraRBD", heldVmt));
    CHECK(heldVmt.rva == baseLayout.rva[fp::sig::heldBodyMetadata]);
    CHECK(fp::rtti::findClassVmt(baseView, "TMotileDynamics", charVmt));
    CHECK(charVmt.rva == baseLayout.rva[fp::sig::characterMetadata]);
    CHECK(fp::rtti::findClassVmt(baseView, "TNavCameraControl", navVmt));
    CHECK(fp::rtti::findClassVmt(baseView, "TPlayerBehaviour", playerVmt));

    // 2. Hellmode / hotfix simulation: mutating unrelated header/data bytes breaks whole-EXE SHA-256
    // yet all 4 call-graph closure capabilities remain admitted!
    std::vector<uint8_t> hellmodeImg = mapped;
    hellmodeImg[0x40] ^= 0x5Au;
    fp::ImageView hellmodeView = baseView;
    hellmodeView.data = hellmodeImg.data();
    CHECK(fp::validateOptionalClosure(baseView, baseLayout, "savedBlood")); // the DLL's own admit of saved blood, on the real file
    CHECK(fp::validateOptionalClosure(hellmodeView, baseLayout, "attackVariants"));
    CHECK(fp::validateOptionalClosure(hellmodeView, baseLayout, "physicsOwnership"));
    CHECK(fp::validateOptionalClosure(hellmodeView, baseLayout, "heldThrow"));
    CHECK(fp::validateOptionalClosure(hellmodeView, baseLayout, "headwearRender"));

    auto findWitnessRva = [&](const char* witnessName) -> uint32_t {
        for (const auto& f : fp::contract::fields) {
            if (std::strcmp(f.name, witnessName) == 0) {
                const auto& ow = fp::contract::owners[f.owner];
                fp::Pattern pat;
                uint32_t at = 0;
                if (!fp::parsePattern(ow.pattern, pat)) return 0;
                if (fp::findPattern(baseView, pat, baseView.textBegin, baseView.textEnd, &at) != 1) return 0;
                return static_cast<uint32_t>(static_cast<int64_t>(at) + ow.entryOffset) + f.offset;
            }
        }
        return 0;
    };

    // 3. Call-graph tamper detection: retargeting a single attackVariants rel32 fails attackVariants only,
    // and corrupting a TTetraRBD VMT slot fails heldThrow only.
    for (const auto& br : fp::contract::closureBranches) {
        if (std::strcmp(br.group, "attackVariants") == 0) {
            const auto& wf = fp::contract::fields[br.witnessIndex];
            const uint32_t wRva = findWitnessRva(wf.name);
            CHECK(wRva != 0);
            std::vector<uint8_t> tampered = mapped;
            tampered[wRva + br.dispOffset] ^= 0x20u;
            fp::ImageView tamperedView = baseView;
            tamperedView.data = tampered.data();
            CHECK(!fp::validateOptionalClosure(tamperedView, baseLayout, "attackVariants"));
            CHECK(fp::validateOptionalClosure(tamperedView, baseLayout, "headwearRender"));
            break;
        }
    }
    {
        std::vector<uint8_t> vmtTampered = mapped;
        vmtTampered[baseLayout.rva[fp::sig::heldBodyMetadata] + 0xD8u] ^= 0x10u;
        fp::ImageView vmtView = baseView;
        vmtView.data = vmtTampered.data();
        CHECK(!fp::validateOptionalClosure(vmtView, baseLayout, "heldThrow"));
        CHECK(fp::validateOptionalClosure(vmtView, baseLayout, "attackVariants"));
    }

    // 4. Scoped degradation: corrupting inventory::completionCurrentOwner or optionsForm::applied
    // withholds only inventoryReach or nativeSettings while keeping core ExCamera healthy!

    const uint32_t invWitnessRva = findWitnessRva("inventory::completionCurrentOwner");
    CHECK(invWitnessRva != 0);
    {
        std::vector<uint8_t> invMod = mapped;
        invMod[invWitnessRva] ^= 0xFFu;
        fp::ImageView invView = baseView;
        invView.data = invMod.data();
        fp::Layout invLayout = baseLayout;
        fp::ContractReport invRep;
        CHECK(fp::validateNativeContracts(invView, invLayout, invRep));
        CHECK(!invLayout.optionalGroupAvailable("inventoryReach"));
        CHECK(invLayout.optionalGroupAvailable("nativeSettings"));
        CHECK(invLayout.rva[fp::sig::pollInput] != 0);
    }

    const uint32_t optWitnessRva = findWitnessRva("optionsForm::applied");
    CHECK(optWitnessRva != 0);
    {
        std::vector<uint8_t> optMod = mapped;
        optMod[optWitnessRva] ^= 0xFFu;
        fp::ImageView optView = baseView;
        optView.data = optMod.data();
        fp::Layout optLayout = baseLayout;
        fp::ContractReport optRep;
        CHECK(fp::validateNativeContracts(optView, optLayout, optRep));
        CHECK(!optLayout.optionalGroupAvailable("nativeSettings"));
        CHECK(optLayout.optionalGroupAvailable("inventoryReach"));
        CHECK(optLayout.rva[fp::sig::pollInput] != 0);
    }

    // 5. Real-binary hde64 struct-offset adaptation: shift bodyPart::pose 0x2A0 -> 0x2B0.
    const uint32_t poseWitnessRva = findWitnessRva("bodyPart::pose");
    CHECK(poseWitnessRva != 0);
    {
        std::vector<uint8_t> poseMod = mapped;
        CHECK(poseMod[poseWitnessRva + 17] == 0xA0u && poseMod[poseWitnessRva + 18] == 0x02u);
        poseMod[poseWitnessRva + 17] = 0xB0u;
        fp::ImageView poseView = baseView;
        poseView.data = poseMod.data();
        fp::Layout poseLayout = baseLayout;
        fp::ContractReport poseRep;
        CHECK(fp::validateNativeContracts(poseView, poseLayout, poseRep));
        CHECK(poseRep.adaptedFields == 1u);
        CHECK(fp::game::live::bodyPart::pose == 0x2B0u);
        CHECK(fp::game::live::bodyPart::poseForward == 0x2C8u);
        CHECK(fp::game::live::bodyPart::poseOrigin == 0x2D4u);
        fp::game::live::resetLiveOffsets();
        fp::game::live::recomputeDerivedOffsets();
        CHECK(fp::game::live::bodyPart::pose == 0x2A0u);
    }

    return true;
}

bool engine_text_ascii_line() {
    char out[64];
    // The old F12 line: '%', '[', ']' and '|' are kept as they are (the engine formats nothing).
    CHECK(fp::engineAscii(L"Blood: 40% | Hands: [L:Open R:Hilt]", out, sizeof out) == 35);
    CHECK(std::strcmp(out, "Blood: 40% | Hands: [L:Open R:Hilt]") == 0);
    // One line: CR/LF (the engine's line breaks) and tabs become spaces; typographic dashes and quotes ASCII.
    fp::engineAscii(L"a\r\nb\tc \x2014 \x201Cq\x201D \x2019", out, sizeof out);
    CHECK(std::strcmp(out, "a  b c - \"q\" '") == 0);
    // Anything else outside ASCII is '?', and the result always fits and ends.
    fp::engineAscii(L"\x00E9\x4E2D", out, sizeof out);
    CHECK(std::strcmp(out, "??") == 0);
    char small[4];
    CHECK(fp::engineAscii(L"abcdef", small, sizeof small) == 3 && std::strcmp(small, "abc") == 0);
    CHECK(fp::engineAscii(nullptr, small, sizeof small) == 0 && small[0] == 0);
    return true;
}

bool xr_retry_pause_doubles_to_a_minute_and_resets_on_success() {
    fp::xr::RetryBackoff retry;
    CHECK(!retry.waiting(0) && !retry.waiting(123456)); // nothing pending: a host is tried at once
    uint64_t now = 1000;
    const uint64_t expected[] = {5000, 10000, 20000, 40000, 60000, 60000, 60000};
    for (const uint64_t pause : expected) {
        retry.failed(now);
        CHECK(retry.waiting(now) && retry.waiting(now + pause - 1));
        CHECK(!retry.waiting(now + pause)); // the pause is over: one more try
        now += pause;
        retry.elapsed();
        CHECK(!retry.waiting(now)); // and no second wait without a second failure
    }
    retry.failed(now);
    retry.succeeded(); // a frame reached the headset
    CHECK(!retry.waiting(now) && retry.delayMs == fp::xr::RetryBackoff::firstMs);
    retry.failed(now);
    CHECK(retry.waiting(now + 4999) && !retry.waiting(now + 5000)); // the short pause again
    // Elapsing alone keeps the longer pause: only a delivered frame shortens it.
    retry.elapsed();
    retry.failed(now);
    CHECK(retry.waiting(now + 9999) && !retry.waiting(now + 10000));
    fp::xr::RetryBackoff atZero;
    atZero.delayMs = 0;
    atZero.failed(0);
    CHECK(atZero.at != 0); // a pending pause is never mistaken for none
    return true;
}

bool xr_no_headset_pause_grows_to_ten_minutes_and_a_request_retries_at_once() {
    fp::xr::RetryBackoff retry;
    uint64_t now = 1000;
    // No headset or no runtime: the same start, then on past the minute up to ten.
    const uint64_t absent[] = {5000, 10000, 20000, 40000, 80000, 160000, 320000, 600000, 600000, 600000};
    for (const uint64_t pause : absent) {
        retry.failed(now, true);
        CHECK(retry.waiting(now + pause - 1) && !retry.waiting(now + pause));
        now += pause;
        retry.elapsed();
    }
    // A real error (or a lost runtime) after that waits the minute at most, and stays there.
    for (int i = 0; i < 3; ++i) {
        retry.failed(now);
        CHECK(retry.waiting(now + 59999) && !retry.waiting(now + 60000));
        now += 60000;
        retry.elapsed();
    }
    // And a missing headset after real errors grows on from the minute.
    retry.failed(now, true);
    CHECK(retry.waiting(now + 59999) && !retry.waiting(now + 60000));
    retry.elapsed();
    retry.failed(now, true);
    CHECK(retry.waiting(now + 119999) && !retry.waiting(now + 120000));
    // The player asks for a try: no wait is left, and the next failure starts at the short pause again.
    retry.asked();
    CHECK(!retry.waiting(now) && retry.delayMs == fp::xr::RetryBackoff::firstMs);
    retry.failed(now, true);
    CHECK(retry.waiting(now + 4999) && !retry.waiting(now + 5000));
    // Mixed failures below the minute follow one doubling: the kind only sets the ceiling.
    fp::xr::RetryBackoff mixed;
    mixed.failed(0, true);
    mixed.failed(0);
    mixed.failed(0, true);
    CHECK(mixed.waiting(19999) && !mixed.waiting(20000));
    return true;
}

bool xr_origin_restore_is_owed_until_it_takes_or_ten_seconds_pass() {
    using fp::xr::OriginRestore;
    OriginRestore restore;
    CHECK(!restore.due(0)); // nothing owed before a host began
    restore.hostBegan(1000, false, false);
    CHECK(!restore.due(1000)); // nothing remembered
    restore.hostBegan(1000, true, true);
    CHECK(!restore.due(1000)); // the player's own recenter is waiting to be saved: it wins
    // Owed: tried on every begun frame until it takes.
    restore.hostBegan(1000, true, false);
    CHECK(restore.due(1000) && restore.due(1016) && restore.due(1000 + OriginRestore::giveUpMs - 1));
    restore.settled();
    CHECK(!restore.due(1032) && !restore.owed);
    // Never locatable: given up after the time, and not owed again on this host.
    restore.hostBegan(50000, true, false);
    CHECK(restore.due(50000 + OriginRestore::giveUpMs - 1));
    CHECK(!restore.due(50000 + OriginRestore::giveUpMs) && !restore.owed);
    CHECK(!restore.due(50001));
    // A recenter by the player while it is owed replaces it.
    restore.hostBegan(90000, true, false);
    CHECK(restore.owed);
    restore.settled();
    CHECK(!restore.due(90001));
    // The next host owes it afresh.
    restore.hostBegan(200000, true, false);
    CHECK(restore.due(200000));
    return true;
}

bool xr_start_failures_tell_no_headset_from_errors() {
    using namespace fp::xr;
    CHECK(headsetAbsent(-35) && headsetAbsent(-51)); // XR_ERROR_FORM_FACTOR_UNAVAILABLE, XR_ERROR_RUNTIME_UNAVAILABLE
    for (int result : {0, -1, -2, -6, -12, -13, -34, -38}) CHECK(!headsetAbsent(result)); // success and real errors (-34: form factor unsupported)
    // The render target: the first refusing test names the reason, and an admitted target names none.
    CHECK(targetRefusal(0, 0, 0, 24) == TargetRefusal::none && targetRefusal(1, 0, 2, 16) == TargetRefusal::none && targetRefusal(1, 0, 0, 32) == TargetRefusal::none);
    CHECK(targetRefusal(4, 8, 1, 0) == TargetRefusal::antiAliasing);
    CHECK(targetRefusal(1, 8, 1, 0) == TargetRefusal::stencil);
    CHECK(targetRefusal(1, 0, 1, 0) == TargetRefusal::coreProfile);
    CHECK(targetRefusal(1, 0, 2, 0) == TargetRefusal::depthFormat);
    CHECK(std::strcmp(targetRefusalState(TargetRefusal::none), "") == 0);
    const TargetRefusal reasons[] = {TargetRefusal::antiAliasing, TargetRefusal::stencil, TargetRefusal::coreProfile, TargetRefusal::depthFormat};
    for (const TargetRefusal a : reasons) {
        CHECK(std::strstr(targetRefusalState(a), "refused_") == targetRefusalState(a) && std::strstr(targetRefusalState(a), "_retrying") != nullptr);
        for (const TargetRefusal b : reasons) CHECK((a == b) == (std::strcmp(targetRefusalState(a), targetRefusalState(b)) == 0));
    }
    // The status names a real headset's frames plainly; the emulator keeps the names its probes read.
    CHECK(std::strcmp(frameState(false, false, false), "stereo") == 0 && std::strcmp(frameState(false, false, true), "stereo_mirror") == 0);
    CHECK(std::strcmp(frameState(false, true, false), "reconstruction") == 0 && std::strcmp(frameState(false, true, true), "reconstruction") == 0);
    CHECK(std::strcmp(frameState(true, false, false), "emulated_stereo") == 0 && std::strcmp(frameState(true, false, true), "emulated_stereo_mirror") == 0);
    CHECK(std::strcmp(frameState(true, true, false), "emulated_reconstruction") == 0);
    return true;
}

bool xr_comfort_ring_sits_on_the_eye_rectangle() {
    using fp::xr::eyeRectangle;
    const auto whole = eyeRectangle(1920, 1080, 0, 0); // eye scale 100 %: the eye is the whole target
    CHECK(whole.x == 0 && whole.y == 0 && whole.width == 1920 && whole.height == 1080);
    const auto half = eyeRectangle(1920, 1080, 960, 540); // 50 %: the corner at the origin, where the eye is drawn and copied from
    CHECK(half.x == 0 && half.y == 0 && half.width == 960 && half.height == 540);
    CHECK(half.x + half.width / 2 == 480 && half.y + half.height / 2 == 270); // the ring's centre is the eye's
    CHECK(half.width * 1080 == half.height * 1920);                           // and its aspect the eye's
    const auto same = eyeRectangle(1920, 1080, 1920, 1080);
    CHECK(same.width == 1920 && same.height == 1080);
    // A rectangle that is not inside the target is not an eye rectangle: the whole target, never outside it.
    for (const auto bad : {eyeRectangle(1920, 1080, 4000, 540), eyeRectangle(1920, 1080, 960, 4000), eyeRectangle(1920, 1080, -5, 540), eyeRectangle(1920, 1080, 960, 0)})
        CHECK(bad.x == 0 && bad.y == 0 && bad.width == 1920 && bad.height == 1080);
    return true;
}

bool xr_handedness_mirrors_one_sided_roles() {
    constexpr auto right = fp::xr::handedness(false), left = fp::xr::handedness(true);
    CHECK(right.main == 1u && right.off() == 0u && right.offSide() < 0);
    CHECK(left.main == 0u && left.off() == 1u && left.offSide() > 0);
    CHECK(fp::vrMainHandFromText(L"left") == 1 && fp::vrMainHandFromText(L"Left") == 1 && fp::vrMainHandFromText(L"1") == 1);
    CHECK(fp::vrMainHandFromText(L"right") == 0 && fp::vrMainHandFromText(L"") == 0 && fp::vrMainHandFromText(nullptr) == 0);
    CHECK(fp::vrMainHandFromText(fp::vrMainHandText(1)) == 1 && fp::vrMainHandFromText(fp::vrMainHandText(0)) == 0);
    // The panel follows whichever hand is asked for, placed the same way in that hand's grip frame.
    fp::xr::BodySample sample{};
    sample.head = {{0, 0, 0, 1}, {0, 1.6f, 0}};
    sample.hands[0] = {};
    sample.hands[0].tracked = true;
    sample.hands[0].grip = {{0, 0, 0, 1}, {-.2f, 1.2f, -.3f}};
    sample.hands[1] = sample.hands[0];
    sample.hands[1].grip.position.x = .2f;
    XrPosef a{}, b{};
    CHECK(fp::xr::handPanelPose(sample, a, 0) && fp::xr::handPanelPose(sample, b, 1));
    CHECK(std::fabs(a.position.x + b.position.x) < 1e-5f && std::fabs(a.position.y - b.position.y) < 1e-5f && std::fabs(a.position.z - b.position.z) < 1e-5f);
    CHECK(!fp::xr::handPanelPose(sample, a, 2));
    sample.hands[1].tracked = false;
    CHECK(fp::xr::handPanelPose(sample, a, 0) && !fp::xr::handPanelPose(sample, b, 1));
    return true;
}

} // namespace

bool controller_buttons_and_stick_parry() {
    fp::PadState pad;
    pad.buttons = 0x8000 | 0x0080; // Y and the right-stick click (XINPUT_GAMEPAD_Y, _RIGHT_THUMB)
    pad.rightDown = true; // a trigger is a button once padTriggerDown says so
    CHECK(fp::padHeld(fp::padY, pad) && fp::padHeld(fp::padRS, pad) && !fp::padHeld(fp::padA, pad));
    CHECK(!fp::padHeld(fp::padLT, pad) && fp::padHeld(fp::padRT, pad) && !fp::padHeld(fp::padNone, pad));
    CHECK(!fp::padHeld(99, pad) && !fp::padHeld(-1, pad));
    // A trigger: pressed from 40, released at 25 or under, unchanged between (no chatter around one level).
    CHECK(!fp::padTriggerDown(false, 0) && !fp::padTriggerDown(false, 30) && !fp::padTriggerDown(false, 39));
    CHECK(fp::padTriggerDown(false, 40) && fp::padTriggerDown(false, 255));
    CHECK(fp::padTriggerDown(true, 39) && fp::padTriggerDown(true, 26));
    CHECK(!fp::padTriggerDown(true, 25) && !fp::padTriggerDown(true, 0));
    {
        bool down = false;
        int changes = 0;
        for (uint8_t v : {uint8_t(29), uint8_t(31), uint8_t(29), uint8_t(31), uint8_t(41), uint8_t(29), uint8_t(31),
                          uint8_t(38), uint8_t(26), uint8_t(24), uint8_t(31)}) {
            const bool now = fp::padTriggerDown(down, v);
            changes += now != down;
            down = now;
        }
        CHECK(changes == 2 && !down); // one press at 41, one release at 24
    }
    // Several pads as one: an idle pad hides nothing, buttons add up, the furthest trigger and stick win.
    {
        fp::PadState all, idle, played, other;
        played.buttons = 0x1000; // A
        played.leftTrigger = 200;
        played.rightX = 20000;
        played.rightY = -100;
        other.buttons = 0x2000; // B
        other.leftTrigger = 10;
        other.rightTrigger = 90;
        other.rightX = -3000;
        other.rightY = 3000;
        other.rightDown = true;
        fp::padMerge(all, idle);
        fp::padMerge(all, played);
        fp::padMerge(all, other);
        fp::padMerge(all, idle);
        CHECK(all.buttons == 0x3000 && all.leftTrigger == 200 && all.rightTrigger == 90);
        CHECK(all.rightX == 20000 && all.rightY == -100 && all.rightDown && !all.leftDown);
        CHECK(fp::padHeld(fp::padA, all) && fp::padHeld(fp::padB, all) && fp::padHeld(fp::padRT, all));
        // A pad that comes back holding a button: merged into the state before, it makes no new press.
        fp::PadState before, now = played;
        CHECK(fp::padHeld(fp::padA, now) && !fp::padHeld(fp::padA, before));
        fp::padMerge(before, played);
        CHECK(!(fp::padHeld(fp::padA, now) && !fp::padHeld(fp::padA, before)));
    }
    CHECK(fp::padButtonFromText(L"Back") == fp::padBack && fp::padButtonFromText(L"none") == fp::padNone);
    CHECK(fp::padButtonFromText(L"bogus") < 0 && fp::padButtonFromText(nullptr) < 0);
    for (int b = 0; b < fp::padButtonCount; ++b) CHECK(fp::padButtonFromText(fp::padButtonText(b)) == b);
    // The stick picks as a drag would: up, right, down-right, down-left, left; a small push picks nothing.
    CHECK(fp::padParryPose(0, 32767) == 22);
    CHECK(fp::padParryPose(32767, 0) == 21);
    CHECK(fp::padParryPose(20000, -20000) == 24);
    CHECK(fp::padParryPose(-20000, -20000) == 23);
    CHECK(fp::padParryPose(-32767, 0) == 20);
    CHECK(fp::padParryPose(8000, 0) == 0);
    return true;
}

// Every format word the level textures carry (export index.csv), and the one whose second byte misleads: the
// block layout comes from the game's table, never from the word's bytes.
static bool texture_formats_from_the_game_table() {
    using fp::Block;
    struct Case { uint32_t word; Block withLatc, withoutLatc; };
    const Case cases[] = {
        {0x813BC600, Block::bc1, Block::bc1}, {0x823BC600, Block::bc1, Block::bc1},
        {0x813BE601, Block::bc1, Block::bc1}, // byte 0xE6, yet DXT1 (GL_COMPRESSED_RGBA_S3TC_DXT1)
        {0x817BE608, Block::bc3, Block::bc3}, {0x827BE608, Block::bc3, Block::bc3}, {0x827BA408, Block::bc3, Block::bc3},
        {0x813B4200, Block::bc4, Block::bc4}, // LATC1 with LATC, RGTC1 without: both BC4 blocks
        {0x927B8400, Block::bc5, Block::bc5}, {0x817B8400, Block::bc5, Block::bc5},
        {0x817B6208, Block::none, Block::none}, // LATC2: luminance-alpha, not replaced
        {0x01002008, Block::none, Block::none}, {0x0100C600, Block::none, Block::none}, {0x01114200, Block::none, Block::none},
    };
    for (const Case& c : cases) {
        CHECK(fp::blockForGlInternal(fp::compressedInternalFor(c.word, true)) == c.withLatc);
        CHECK(fp::blockForGlInternal(fp::compressedInternalFor(c.word, false)) == c.withoutLatc);
    }
    CHECK(fp::blockForGlInternal(0x8C4D) == Block::bc1); // the sRGB forms 0x72AD0 may pick
    CHECK(fp::blockForGlInternal(0x8C4F) == Block::bc3);
    return true;
}

// A hit's view jolt: the hit side accumulates, the camera side takes it all exactly once and fades it; one hit
// in first person moves the view as the old shared value did (value x decay per frame). The damage flash
// fades by the clock at the old rate for 60 calls a second, whatever the call rate.
static bool exploration_facing_by_view() {
    for (unsigned keys : {1u, 2u, 4u, 8u, 3u, 6u, 9u, 12u}) {
        for (float yaw : {0.f, 1.7f, -2.8f}) {
            float travel[3], heading[3];
            CHECK(fp::travel(keys, yaw, travel));
            CHECK(fp::exploreFacing(true, yaw, travel, heading) == bool(keys & 4));
            CHECK(std::abs(heading[0] - std::sin(yaw)) < 1e-5f && std::abs(heading[2] - std::cos(yaw)) < 1e-5f);
            CHECK(!fp::exploreFacing(false, yaw, travel, heading));
            CHECK(heading[0] == travel[0] && heading[2] == travel[2]);
        }
    }
    return true;
}

static bool camera_motion_hit_jolt_and_damage_flash() {
    std::atomic<float> pending{0.f};
    float shown = 0.f;
    const float decay = std::exp(-(1.f / 60.f) / 0.08f);
    fp::impactAdd(pending, 0.04f, 0.10f);
    CHECK(near_equal(fp::impactTake(pending, shown, 0.10f, decay), 0.04f * decay, 1e-6f));
    CHECK(pending.load() == 0.f);
    CHECK(near_equal(fp::impactTake(pending, shown, 0.10f, decay), 0.04f * decay * decay, 1e-6f)); // nothing new: it fades
    // Two hits between frames both count, held within the limit on either side.
    shown = 0.f;
    fp::impactAdd(pending, 0.03f, 0.10f);
    fp::impactAdd(pending, 0.03f, 0.10f);
    CHECK(near_equal(pending.load(), 0.06f, 1e-6f));
    fp::impactAdd(pending, 0.08f, 0.10f);
    CHECK(near_equal(pending.load(), 0.10f, 1e-6f));
    fp::impactAdd(pending, -0.5f, 0.10f);
    CHECK(near_equal(pending.load(), -0.10f, 1e-6f));
    shown = -0.08f;
    CHECK(near_equal(fp::impactTake(pending, shown, 0.10f, 1.f), -0.10f, 1e-6f));
    // Under a ten-thousandth it is nothing.
    shown = 0.00012f;
    CHECK(fp::impactTake(pending, shown, 0.10f, 0.5f) == 0.f && shown == 0.f);

    CHECK(near_equal(fp::damageFlashDecay(1.f, 1.f / 60.f), 1.f - 0.045f, 1e-5f)); // the old step at 60 a second
    float at60 = 1.f, at240 = 1.f;
    for (int i = 0; i < 12; ++i) at60 = fp::damageFlashDecay(at60, 1.f / 60.f);
    for (int i = 0; i < 48; ++i) at240 = fp::damageFlashDecay(at240, 1.f / 240.f);
    CHECK(near_equal(at60, at240, 1e-3f) && near_equal(at60, 1.f - 2.7f * 0.2f, 1e-3f));
    CHECK(fp::damageFlashDecay(0.5f, 0.f) == 0.5f);      // a second view of the same frame
    CHECK(fp::damageFlashDecay(0.5f, -1.f) == 0.5f);
    CHECK(fp::damageFlashDecay(0.5f, std::numeric_limits<float>::quiet_NaN()) == 0.5f);
    CHECK(fp::damageFlashDecay(0.02f, 1.f / 60.f) == 0.f); // never below nothing
    CHECK(near_equal(fp::damageFlashDecay(1.f, 30.f), 1.f - 2.7f * 0.25f, 1e-5f)); // a long gap counts as a quarter second
    return true;
}

bool camera_motion_off_balance_level() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    // Nothing from 0.8 of the maximum up, everything from 0.4 down, a smooth rise between; any maximum.
    CHECK(fp::windedTarget(1.f, 1.f) == 0.f && fp::windedTarget(0.8f, 1.f) == 0.f && fp::windedTarget(7.f, 5.f) == 0.f);
    CHECK(fp::windedTarget(0.4f, 1.f) == 1.f && fp::windedTarget(0.f, 1.f) == 1.f && fp::windedTarget(-2.f, 1.f) == 1.f);
    CHECK(near_equal(fp::windedTarget(0.6f, 1.f), 0.5f, 1e-5f));
    CHECK(near_equal(fp::windedTarget(30.f, 50.f), 0.5f, 1e-5f));
    CHECK(fp::windedTarget(0.7f, 1.f) > 0.f && fp::windedTarget(0.7f, 1.f) < fp::windedTarget(0.5f, 1.f));
    // Smooth at both ends: next to nothing just under 0.8, next to everything just over 0.4.
    CHECK(fp::windedTarget(0.79f, 1.f) < 0.01f && fp::windedTarget(0.41f, 1.f) > 0.99f);
    // Values that are not a share of anything read as steady.
    CHECK(fp::windedTarget(nan, 1.f) == 0.f && fp::windedTarget(0.2f, nan) == 0.f);
    CHECK(fp::windedTarget(0.2f, 0.f) == 0.f && fp::windedTarget(0.2f, -1.f) == 0.f);
    // With the player's state: standing values keep the target (the stagger and a stumble recover are when it
    // shows), dead or down has none.
    for (unsigned standing : {0u, 1u, 2u, 8u, 0x20u, 0xC0u, 0x100u, 0x8000u, 0x10004u})
        CHECK(fp::windedTargetFor(0.4f, 1.f, standing) == 1.f);
    for (unsigned lying : {0x200u, 0x300u, 0x600u, 0x800u, 0xA00u}) CHECK(fp::windedTargetFor(0.f, 1.f, lying) == 0.f);
    CHECK(fp::windedTargetFor(1.f, 1.f, 0) == 0.f && fp::windedTargetFor(nan, 1.f, 0) == 0.f);

    // The ease: the same after the same time at any frame rate, up fast and down slowly.
    float up60 = 0.f, up240 = 0.f, down60 = 1.f, down240 = 1.f;
    for (int i = 0; i < 9; ++i) up60 = fp::windedEase(up60, 1.f, 1.f / 60.f);
    for (int i = 0; i < 36; ++i) up240 = fp::windedEase(up240, 1.f, 1.f / 240.f);
    for (int i = 0; i < 36; ++i) down60 = fp::windedEase(down60, 0.f, 1.f / 60.f);
    for (int i = 0; i < 144; ++i) down240 = fp::windedEase(down240, 0.f, 1.f / 240.f);
    CHECK(near_equal(up60, up240, 1e-3f) && near_equal(up60, 1.f - std::exp(-1.f), 1e-3f)); // 0.15 s: one rise time
    CHECK(near_equal(down60, down240, 1e-3f) && near_equal(down60, std::exp(-1.f), 1e-3f)); // 0.6 s: one fall time
    CHECK(fp::windedEase(0.f, 1.f, 1.f / 60.f) > 1.f - fp::windedEase(1.f, 0.f, 1.f / 60.f)); // rises faster than it falls
    // One frame of a wobble moves it only a little: no flicker.
    CHECK(fp::windedEase(0.f, 1.f, 1.f / 60.f) < 0.12f);
    // No time, a second view of the same frame, or a time that is not a number: unchanged.
    CHECK(fp::windedEase(0.5f, 1.f, 0.f) == 0.5f && fp::windedEase(0.5f, 1.f, -1.f) == 0.5f);
    CHECK(fp::windedEase(0.5f, 1.f, nan) == 0.5f);
    // A long gap counts as a quarter second; the result stays within 0..1 and ends at exactly nothing.
    CHECK(near_equal(fp::windedEase(0.f, 1.f, 30.f), 1.f - std::exp(-0.25f / 0.15f), 1e-4f));
    CHECK(fp::windedEase(2.f, 5.f, 0.1f) <= 1.f && fp::windedEase(-1.f, 0.f, 0.1f) == 0.f);
    CHECK(fp::windedEase(nan, 0.f, 0.1f) == 0.f && fp::windedEase(0.3f, nan, 0.f) == 0.3f);
    float fade = 1.f;
    for (int i = 0; i < 600; ++i) fade = fp::windedEase(fade, 0.f, 1.f / 60.f);
    CHECK(fade == 0.f);

    // The pulse: never more than the level, never less than (1 - depth) of it, back where it began each period.
    CHECK(fp::windedPulse(0.f, 1.0) == 0.f && fp::windedPulse(-1.f, 1.0) == 0.f && fp::windedPulse(nan, 1.0) == 0.f);
    CHECK(near_equal(fp::windedPulse(1.f, 0.0), 1.f, 1e-5f));
    CHECK(near_equal(fp::windedPulse(1.f, fp::windedPulseSeconds * 0.5), 1.f - fp::windedPulseDepth, 1e-4f));
    CHECK(near_equal(fp::windedPulse(0.5f, 100.0 * fp::windedPulseSeconds + 0.7), fp::windedPulse(0.5f, 0.7), 1e-3f));
    for (int i = 0; i < 48; ++i) {
        const float p = fp::windedPulse(0.8f, i * 0.05);
        CHECK(p <= 0.8f + 1e-6f && p >= 0.8f * (1.f - fp::windedPulseDepth) - 1e-6f);
    }
    CHECK(fp::windedPulse(3.f, 0.0) <= 1.f);
    CHECK(near_equal(fp::windedPulse(1.f, std::numeric_limits<double>::infinity()), 1.f, 1e-5f));
    return true;
}

bool camera_motion_view_fov_keys_wheel_and_boom() {
    // Sprint offset: the same after the same time at any frame rate, never past the row's degrees, back to nothing.
    const float row = float(fp::sprintFovDefault);
    float at30 = 0.f, at60 = 0.f, at240 = 0.f;
    for (int i = 0; i < 6; ++i) at30 = fp::sprintFovStep(at30, true, 1.f / 30.f, row);
    for (int i = 0; i < 12; ++i) at60 = fp::sprintFovStep(at60, true, 1.f / 60.f, row);
    for (int i = 0; i < 48; ++i) at240 = fp::sprintFovStep(at240, true, 1.f / 240.f, row);
    CHECK(near_equal(at30, at60, 1e-3f) && near_equal(at60, at240, 1e-3f));
    CHECK(near_equal(at60, row * (1.f - std::exp(-fp::sprintFovRate * 0.2f)), 1e-3f));
    CHECK(fp::sprintFovStep(3.9f, true, 10.f, row) <= row);
    CHECK(fp::sprintFovStep(99.f, true, 0.f, row) == float(fp::sprintFovMax)); // never past the row's range
    CHECK(fp::sprintFovStep(2.f, false, 0.f, row) == 2.f && fp::sprintFovStep(2.f, false, 1.f / 60.f, row) < 2.f);
    CHECK(fp::sprintFovStep(2.f, true, std::numeric_limits<float>::quiet_NaN(), row) == 2.f);
    CHECK(fp::sprintFovStep(std::numeric_limits<float>::quiet_NaN(), false, 0.1f, row) == 0.f);
    // The row's value is the target: 8 goes further than 4, 0 never widens, and one lowered mid-sprint eases down.
    CHECK(near_equal(fp::sprintFovStep(0.f, true, 10.f, 8.f), 8.f, 1e-3f));
    CHECK(near_equal(fp::sprintFovStep(0.f, true, 10.f, 4.f), 4.f, 1e-3f));
    CHECK(fp::sprintFovStep(0.f, true, 10.f, 0.f) == 0.f);
    CHECK(fp::sprintFovStep(0.f, true, 10.f, 99.f) == float(fp::sprintFovMax));
    CHECK(fp::sprintFovStep(0.f, true, 10.f, -3.f) == 0.f);
    CHECK(fp::sprintFovStep(0.f, true, 10.f, std::numeric_limits<float>::quiet_NaN()) == 0.f);
    const float lowered = fp::sprintFovStep(8.f, true, 1.f / 60.f, 2.f);
    CHECK(lowered < 8.f && lowered > 2.f);
    // Sprinting follows the game: the Run key, travelling, a run or sprint gait flag and the run gait, all four.
    CHECK(fp::sprintingNow(true, true, 4u) && fp::sprintingNow(true, true, 4u | 8u));
    CHECK(!fp::sprintingNow(true, true, 8u)); // Run held while stepping in combat: the game walks
    CHECK(!fp::sprintingNow(false, true, 4u | 8u)); // the game runs on its own (cursor far): not the key
    CHECK(!fp::sprintingNow(true, false, 4u | 8u)); // key held, standing still
    CHECK(!fp::sprintingNow(true, true, 0u) && !fp::sprintingNow(true, true, 2u)); // walking, backing
    CHECK(!fp::sprintingNow(true, true, 2u | 4u) && !fp::sprintingNow(true, true, 0x10u | 4u)); // backing, walk gait

    // One field of view for the drawn frame and the aim: the sprint offset is first person's, capped at fovMax.
    CHECK(near_equal(fp::viewFov(0, 75.f, 95.f, 0.f), 75.f));
    CHECK(near_equal(fp::viewFov(0, 75.f, 95.f, 4.f), 79.f));
    CHECK(near_equal(fp::viewFov(0, 128.f, 0.f, 4.f), float(fp::fovMax)));
    CHECK(near_equal(fp::viewFov(0, float(fp::fovMax), 0.f, 4.f), float(fp::fovMax)));
    CHECK(near_equal(fp::viewFov(1, 75.f, 95.f, 4.f), 95.f)); // third person: its own, no sprint offset
    CHECK(near_equal(fp::viewFov(1, 75.f, 0.f, 4.f), 75.f));
    CHECK(near_equal(fp::viewFov(2, 75.f, 95.f, 4.f), 75.f));
    CHECK(near_equal(fp::viewFov(0, 75.f, 0.f, std::numeric_limits<float>::quiet_NaN()), 75.f));

    // F9/F10/F11 act on the field of view the view on screen uses.
    auto key = fp::fovKeyStep(0, 75, 95, 5, false);
    CHECK(key.selected == 80 && key.thirdPerson == 95);
    key = fp::fovKeyStep(1, 75, 0, -5, false); // third person without its own: the selected one
    CHECK(key.selected == 70 && key.thirdPerson == 0);
    key = fp::fovKeyStep(1, 75, 95, 5, false); // third person's own
    CHECK(key.selected == 75 && key.thirdPerson == 100);
    key = fp::fovKeyStep(1, 75, fp::fovMax, 5, false);
    CHECK(key.selected == 75 && key.thirdPerson == fp::fovMax);
    key = fp::fovKeyStep(1, 75, fp::fovMin, -5, false); // never down to 0 by a step: that is F11's
    CHECK(key.selected == 75 && key.thirdPerson == fp::fovMin);
    key = fp::fovKeyStep(1, 60, 95, 0, true); // F11: back to "same as first person"
    CHECK(key.selected == 60 && key.thirdPerson == 0);
    key = fp::fovKeyStep(1, 60, 0, 0, true);
    CHECK(key.selected == fp::fovDefault && key.thirdPerson == 0);
    key = fp::fovKeyStep(0, 60, 95, 0, true);
    CHECK(key.selected == fp::fovDefault && key.thirdPerson == 95);

    // The wheel: a notch is one step, up is closer, within the row's range; part notches add up.
    int carry = 0;
    CHECK(fp::wheelDistanceStep(250, fp::wheelNotch, carry, 50, 1200, 25) == 225 && carry == 0);
    CHECK(fp::wheelDistanceStep(250, -fp::wheelNotch, carry, 50, 1200, 25) == 275);
    CHECK(fp::wheelDistanceStep(250, 3 * fp::wheelNotch, carry, 50, 1200, 25) == 175);
    CHECK(fp::wheelDistanceStep(60, fp::wheelNotch, carry, 50, 1200, 25) == 50);
    CHECK(fp::wheelDistanceStep(1190, -fp::wheelNotch, carry, 50, 1200, 25) == 1200);
    CHECK(fp::wheelDistanceStep(250, 40, carry, 50, 1200, 25) == 250 && carry == 40);
    CHECK(fp::wheelDistanceStep(250, 40, carry, 50, 1200, 25) == 250 && carry == 80);
    CHECK(fp::wheelDistanceStep(250, 40, carry, 50, 1200, 25) == 225 && carry == 0);
    carry = 80;
    CHECK(fp::wheelDistanceStep(250, -40, carry, 50, 1200, 25) == 250 && carry == -40); // a turn back starts afresh

    // The chosen distance: longer at once (the boom eases out to it), shorter eased in over the boom's own time.
    CHECK(fp::tpChosenDistanceStep(-1.f, 250.f, 40.f, 1.f / 60.f) == 250.f);
    CHECK(fp::tpChosenDistanceStep(250.f, 275.f, 40.f, 1.f / 60.f) == 275.f);
    CHECK(fp::tpChosenDistanceStep(250.f, 225.f, 40.f, 2.f) == 225.f); // a hitch: no easing across it
    const float first = fp::tpChosenDistanceStep(250.f, 225.f, 40.f, 1.f / 60.f);
    CHECK(first < 250.f && first > 249.f);
    float slow = 250.f, fast = 250.f;
    for (int i = 0; i < 30; ++i) slow = fp::tpChosenDistanceStep(slow, 225.f, 40.f, 1.f / 60.f);
    for (int i = 0; i < 120; ++i) fast = fp::tpChosenDistanceStep(fast, 225.f, 40.f, 1.f / 240.f);
    CHECK(near_equal(slow, fast, 0.05f));
    CHECK(near_equal(slow, 225.f + 25.f * std::exp(-0.5f / fp::tpBoomEaseSeconds(40.f)), 0.05f));
    for (int i = 0; i < 600; ++i) slow = fp::tpChosenDistanceStep(slow, 225.f, 40.f, 1.f / 60.f);
    CHECK(slow == 225.f); // it arrives
    CHECK(near_equal(fp::tpBoomEaseSeconds(0.f), 0.35f) && near_equal(fp::tpBoomEaseSeconds(500.f), 0.75f));
    return true;
}

bool tracking_packets_keep_the_view_upright_and_retries_back_off() {
    auto packet = [](double yaw, double pitch, double roll, unsigned char* bytes) {
        const double axes[6] = {0, 0, 0, yaw, pitch, roll};
        std::memcpy(bytes, axes, sizeof axes);
    };
    unsigned char bytes[48];
    float rotation[12];
    packet(30, 45, -20, bytes);
    CHECK(fp::decodeTracking(bytes, sizeof bytes, rotation));
    packet(400, 90, -90, bytes); // yaw wraps; straight up and fully on its side are still usable
    CHECK(fp::decodeTracking(bytes, sizeof bytes, rotation));
    packet(0, 370, 0, bytes); // one turn round is the same pitch
    CHECK(fp::decodeTracking(bytes, sizeof bytes, rotation));
    packet(0, 91, 0, bytes); // past straight up the view would turn over: dropped
    CHECK(!fp::decodeTracking(bytes, sizeof bytes, rotation));
    packet(0, -150, 0, bytes);
    CHECK(!fp::decodeTracking(bytes, sizeof bytes, rotation));
    packet(0, 0, 120, bytes); // upside down
    CHECK(!fp::decodeTracking(bytes, sizeof bytes, rotation));
    packet(0, 0, -180, bytes);
    CHECK(!fp::decodeTracking(bytes, sizeof bytes, rotation));
    packet(0, std::numeric_limits<double>::quiet_NaN(), 0, bytes);
    CHECK(!fp::decodeTracking(bytes, sizeof bytes, rotation));

    fp::TrackingRetry retry;
    CHECK(!retry.waiting(0) && !retry.waiting(5000)); // the first try is at once
    uint64_t now = 10000;
    const uint64_t expected[] = {1000, 2000, 4000, 8000, 16000, 32000, 60000, 60000};
    for (const uint64_t pause : expected) { // a port that stays taken: longer pauses, up to a minute
        retry.failed(now, false);
        CHECK(retry.waiting(now + pause - 1) && !retry.waiting(now + pause));
        now += pause;
    }
    retry.failed(now, true); // it listened, then failed: back to a second
    CHECK(retry.waiting(now + 999) && !retry.waiting(now + 1000));
    retry.failed(now, false);
    CHECK(!retry.waiting(now + 2000));
    retry.reset(); // tracking switched off: the next switch-on tries at once
    CHECK(!retry.waiting(now) && retry.delayMs == fp::TrackingRetry::firstMs);
    return true;
}

int main() {
    return run_tests({
        {"tracking packets keep the view upright and retries back off",
         tracking_packets_keep_the_view_upright_and_retries_back_off},
        {"exploration facing by view", exploration_facing_by_view},
        {"camera motion hit jolt and damage flash", camera_motion_hit_jolt_and_damage_flash},
        {"sample depth keeps the game's small nudges", sample_depth_keeps_the_games_small_nudges},
        {"settings open only on F8", settings_open_only_on_f8},
        {"controller buttons and stick parry", controller_buttons_and_stick_parry},
        {"input ButtonHandoff and RawLook", input_button_handoff_and_raw_look},
        {"input angle wrapping and vrTurningFromText", input_angle_wrapping_and_vr_turning_text},
        {"input combat cues, cursor, and ray helpers", input_combat_cues_cursor_and_ray_helpers},
        {"input F6 cycle policy", input_f6_cycle_policy},
        {"input cursor panels", input_cursor_panels},
        {"input motion refusals", input_motion_refusals},
        {"input game binding keys", input_game_binding_keys},
        {"camera motion FOV, AimBox, NearPlane, and eye stabilization",
         camera_motion_fov_aimbox_nearplane_and_eye_stabilization},
        {"camera motion shoulder slide", camera_motion_shoulder_slide},
        {"camera motion look-follow framing", camera_motion_look_follow_framing},
        {"camera motion view FOV, FOV keys, wheel distance and boom", camera_motion_view_fov_keys_wheel_and_boom},
        {"camera motion off-balance level, ease and pulse", camera_motion_off_balance_level},
        {"camera motion knockdown view", camera_motion_knockdown_view},
        {"parry drag direction", parry_drag_direction},
        {"camera motion jump push", camera_motion_jump_push},
        {"hook health menu immunity and stalled pollInput",
         hook_health_menu_immunity_and_stalled_poll_input},
        {"PointerSet and JsonOut formatting", pointer_set_and_status_json_formatting},
        {"status file strict reader and safe-start question", status_file_reader_and_safe_start},
        {"held object throw deadline and inventory drag", held_object_throw_deadline_and_inventory_drag},
        {"xr/math.h standalone types and transforms", xr_math_standalone_types_and_transforms},
        {"xr handedness mirrors one-sided roles", xr_handedness_mirrors_one_sided_roles},
        {"xr retry pause doubles to a minute and resets on success", xr_retry_pause_doubles_to_a_minute_and_resets_on_success},
        {"xr no-headset pause grows to ten minutes and a request retries at once", xr_no_headset_pause_grows_to_ten_minutes_and_a_request_retries_at_once},
        {"xr origin restore is owed until it takes or ten seconds pass", xr_origin_restore_is_owed_until_it_takes_or_ten_seconds_pass},
        {"xr start failures tell no headset from errors", xr_start_failures_tell_no_headset_from_errors},
        {"xr comfort ring sits on the eye rectangle", xr_comfort_ring_sits_on_the_eye_rectangle},
        {"all signatures and native contract patterns parse", all_signatures_and_native_contracts_parse},
        {"Free Pascal x64 RTTI VMT and shifted slot introspection",
         fpc_rtti_vmt_and_shifted_slot_introspection},
        {"hde64 dynamic struct-offset adaptation and conflict guard",
         hde64_dynamic_offset_adaptation_and_conflict_guard},
        {"call-graph closure verification and scoped subsystem degradation",
         call_graph_closure_and_scoped_degradation},
        {"real Exanima.exe resilience simulations", real_binary_resilience_simulations},
        {"engine log text: one ASCII line, nothing escaped", engine_text_ascii_line},
        {"texture formats from the game's table", texture_formats_from_the_game_table},
    });
}
