#pragma once
// Why a Settings row is greyed out. settings_model.h includes this file after the schema.
// A row that looks live but does nothing gets a reason here. The page shows the reason in place of the tip
// (native_settings.cpp), and a click on the row does nothing.
#include "settings_model.h"
namespace panel {
// Dependency hints are shown beside disabled controls; settings for the other
// perspective remain configurable so players can prepare either control set.
inline const wchar_t* ModSettings::inactiveReason(int row) const {
    if (const unsigned cap = rowCapability(row)) {
        if (faulted & cap) return L"Turned off after an error. Restart the game to retry.";
        if (unavailable & cap) return L"Not available on this game version.";
    }
    // Each reason names the other row by the label that the page shows (settingLabel).
    if ((row == setting::cueSize || row == setting::cueOpacity || row == setting::cueThrust) && !attackCue)
        return L"Enable Arc to use this setting.";
    if (row == setting::threatOpacity && threatMarkers == 0)
        return L"Needs Threat markers set to Combat only or Always.";
    // Slice power is the gain of the blade impact. Only Slicing and Deep stabs make that impact (blade.inl).
    if (row == setting::bladeGain && !bladeDrag && !stabSink) return L"Needs Slicing or Deep stabs on.";
    // The headset view does not move when a hit lands (wounds.inl).
    if (row == setting::hitReaction && headsetLive) return L"Not used while the VR headset shows the game.";
    // A drag picks the parry only while right mouse is the guard, and the Guard button is that guard on a
    // controller: with Block on Automatic these rows do nothing.
    if ((row == setting::parryDirection || row == setting::parryDeadZone || row == setting::padGuard) &&
        fpDefense != 1)
        return L"Needs Block set to Hold RMB.";
    // These read each surface's material from the game's own data; until a row's is decoded it stays off
    // (docs/render-assumptions.md, mod/material_ids.inl).
    if constexpr (!heldMaterialDataDecoded)
        if (row == setting::heldDetail) return L"Off until the game's own material data is decoded.";
    if constexpr (!armourMaterialDataDecoded)
        if (row == setting::armourDetail) return L"Off until the game's own material data is decoded.";
    if constexpr (!objectMaterialDataDecoded)
        if (row == setting::objectDetail) return L"Off until the game's own material data is decoded.";
    if (!helmetShapeDecoded && row == setting::helmetVisor)
        return L"Off until the helmet's own shape is used.";
    // Mirror mode replays one eye of the each-eye drawing; the depth modes draw the head once instead. A
    // mirrored frame shows the game's own full-size draw as the left eye, so no eye is drawn smaller.
    if (row == setting::vrMirror && vrRenderMode != 0) return L"Needs VR rendering set to Each eye.";
    if (row == setting::vrEyeScale && vrRenderMode != 0) return L"Needs VR rendering set to Each eye.";
    if (row == setting::vrEyeScale && vrMirror) return L"Not used while VR mirror mode is on.";
    // A hop plays the jump only in the Standing posture (xr_drive.inl).
    if (row == setting::vrJump && vrPosture != 0) return L"Needs VR posture set to Standing.";
    // The hip pouch calls the inventory functions of ScriptRuntime.dll (xr_stereo.inl trackedPouchReady).
    if (row == setting::vrPouch && !scriptRuntimeAvailable)
        return L"Needs ExanimaLua (ScriptRuntime.dll). It is not loaded.";
    return nullptr;
}
} // namespace panel
