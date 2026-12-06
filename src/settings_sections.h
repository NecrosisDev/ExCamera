#pragma once
// Where each of ExCamera's settings rows sits on the Mod Settings page: by category and subcategory, ahead of
// the runtime's mods. The game's Graphics and Controls tabs carry nothing of ExCamera's. Kept apart from the
// native form (native_settings.cpp builds the page from it) so the unit tests can read it.
#include "settings_model.h"
#include <iterator>

namespace panel {
// One section: a category, its title and its rows. A section holds at most ownSectionRows entries, sub-header
// lines included.
inline constexpr int ownSectionRows = 12;
struct OwnSection { const wchar_t* category; const wchar_t* title; int rows[ownSectionRows]; int count; };
// A row id at or below subHeader is a dimmed sub-header line: ownHeaders[subHeader - id].
inline constexpr int subHeader = -100;
inline constexpr const wchar_t* ownHeaders[] = {L"Framing", L"Behaviour", L"Light", L"Image", L"Damage", L"Mouse", L"Movement"};
namespace header {
inline constexpr int framing = subHeader, behaviour = subHeader - 1, light = subHeader - 2, image = subHeader - 3,
                     damage = subHeader - 4, mouse = subHeader - 5, movement = subHeader - 6;
}
// A row hidden by rowHidden stays listed here and is skipped when the page is built. The last four sections are
// the headset's: a build without the headset code leaves them out (ownVrSections).
inline constexpr int ownVrSections = 4;
inline constexpr OwnSection ownSections[] = {
    {L"1st view", L"Field of view", {setting::fov, setting::sprintFov}, 2},
    {L"1st view", L"Body and movement", {setting::hideHelmet, setting::helmetVisor,
                                  setting::fingerPoses, setting::hitReaction, setting::idleBreathing}, 5},
    {L"3rd view", L"Framing", { setting::tpFov, setting::tpDistance, setting::tpShoulder, setting::tpHeight,
                                  setting::tpCombat, setting::tpLookFollow}, 6},
    {L"3rd view", L"Camera movement", { setting::tpLag, setting::tpTight,
                                  setting::tpDown, setting::playerGhost}, 4},
    {L"Graphics", L"Screen effects", {header::light, setting::ambientOcclusion, setting::lightSmoothing,
                                      header::image, setting::depthOfField, setting::edgeSmoothing, header::damage,
                                      setting::conditionEffects, setting::woundMarks, setting::woundDebug}, 10},
    {L"Graphics", L"Performance", {setting::farRooms, setting::drawDistance, setting::objectLights}, 3},
    {L"Graphics", L"Surface detail", {setting::heldDetail, setting::armourDetail, setting::objectDetail, setting::textureReplacements}, 4},
    {L"Combat", L"Blocking and aim", {setting::fpDefense, setting::parryDirection, setting::parryDeadZone,
                                      setting::fpSwingSelection, setting::attackSideKey, setting::tpCombatAim,
                                      setting::indicator}, 7},
    {L"Combat", L"Wind-up arc", {setting::attackCue, setting::cueThrust, setting::cueSize, setting::cueOpacity}, 4},
    {L"Combat", L"Threat markers", {setting::threatMarkers, setting::threatOpacity}, 2},
    {L"Combat", L"Blades", {setting::bladeDrag, setting::stabSink, setting::bladeGain}, 3},
    {L"Controls", L"Switching views", {setting::f6Cycle, setting::fpKnockdown}, 2},
    {L"Controls", L"Keys", {setting::rotateHeldKey, setting::kickKey, setting::kickStyle, setting::jumpKey, setting::swapShoulderKey,
                            setting::diagnosticsKey, setting::slowMotionKey, setting::slowMotionOnKill}, 8},
    {L"Controls", L"Controller", {setting::padKick, setting::padJump, setting::padGuard, setting::padShoulder}, 4},
    {L"Controls", L"Mouse and movement", {header::mouse, setting::sensitivity, setting::invertY, setting::rawMouse,
                                          setting::flickCatchup, header::movement, setting::crouchMode}, 7},
    {L"Controls", L"Head tracking", {setting::tracking, setting::trackingKey}, 2},
    {L"VR", L"Headset", {setting::vrHeadset, setting::vrIpd, setting::vrScale, setting::vrRenderMode, setting::vrMirror,
                         setting::vrEyeScale, setting::vrEffects, setting::vrHands, setting::vrPosture, setting::vrGripAngle,
                         setting::vrHaptics}, 11},
    {L"VR", L"Menus", {setting::vrTitleMenu, setting::vrHandPanel, setting::vrPanelWidth, setting::vrPanelDistance}, 4},
    {L"VR", L"Controls", {setting::vrMainHand, setting::vrTurning, setting::vrTeleport, setting::vrJump, setting::vrPouch,
                          setting::vrWeaponWeight}, 6},
    {L"VR", L"Body and comfort", {setting::vrComfort, setting::vrBody, setting::vrHeight, setting::vrGrabTurn,
                                  setting::vrGripSlide, setting::vrKick, setting::vrFingerBones, setting::vrWeapons}, 8},
};
inline constexpr int ownSectionTotal = int(std::size(ownSections));
} // namespace panel
