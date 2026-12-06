#pragma once
// Settings schema and persistence identity, independent of a presentation backend.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <algorithm>
#include <array>
#include <cmath>
#include <climits>
#include <cwctype>
#include "camera_motion.h"
#include "input_policy.h"
#include "gamepad.h"
#include "held_object.h"
namespace panel {
// The first-person mod's own settings: shown on the F8 panel's Settings page, applied
// live and saved by the mod to first-person.ini.
// The Settings rows. A row's number is its place here; rowInfo holds what is generic about it (control,
// the value it edits, its ini key), ModSettings::step what is particular. Labels, shown values and tips are
// settings_presentation.cpp's.
namespace setting {
enum : int {
    fov,
    sensitivity,
    rawMouse,
    hideHelmet,
    tpDistance,
    tpShoulder,
    tpHeight,
    tpTight,
    tpCombat,
    tpFov,
    tpLag,
    tpDown,
    attackCue,
    cueSize,
    cueOpacity,
    cueThrust,
    bladeDrag,
    stabSink,
    bladeGain,
    flickCatchup,
    crouchMode,
    tpCombatAim,
    rotateHeldKey,
    kickKey,
    jumpKey,
    fpDefense,
    fpSwingSelection,
    tracking,
    trackingKey,
    invertY,
    indicator,
    vrIpd,
    vrScale,
    vrRenderMode,
    vrHands,
    vrPosture,
    vrHeadset,
    vrTurning,
    vrEffects,
    vrGripAngle,
    vrHaptics,
    vrPanelWidth,
    vrPanelDistance,
    vrComfort,
    vrBody,
    vrHeight,
    vrGrabTurn,
    vrEyeScale,
    vrGripSlide,
    vrKick,
    vrJump,
    vrWeaponWeight,
    vrTeleport,
    vrHandPanel,
    vrPouch,
    vrFingerBones,
    vrWeapons,
    vrMainHand,
    vrMirror,
    vrTitleMenu,
    ambientOcclusion,
    depthOfField,
    edgeSmoothing,
    helmetVisor,
    playerGhost,
    fingerPoses,
    fingerPosesOthers,
    conditionEffects,
    heldDetail,
    armourDetail,
    objectDetail,
    woundMarks,
    woundDebug,
    drawDistance,
    objectLights,
    lightSmoothing,
    farRooms,
    f6Cycle,
    hitReaction,
    swapShoulderKey,
    tpLookFollow,
    fpKnockdown,
    kickStyle,
    parryDirection,
    threatMarkers,
    threatOpacity,
    padKick,
    padJump,
    padGuard,
    padShoulder,
    textureReplacements,
    sprintFov,
    idleBreathing,
    diagnosticsKey,
    attackSideKey,
    parryDeadZone,
    slowMotionKey, slowMotionOnKill,
    count
};
}
// Held-item, armour and object detail take each pixel's material from the game's own item composer
// (mod/material_ids.inl, docs/render-assumptions.md); an object whose textures the composer did not build gets
// none. (Level detail is removed: the game keeps no per-surface material for level geometry.)
inline constexpr bool heldMaterialDataDecoded = true;
inline constexpr bool armourMaterialDataDecoded = true;
inline constexpr bool objectMaterialDataDecoded = true;
// Whether the helmet view is shaped by the helmet's own geometry; until it is, Helmet view is inactive (it had
// treated anything within 18 cm of the eye as helmet).
inline constexpr bool helmetShapeDecoded = false;
inline constexpr bool parryAimEnabled = false;
// A row kept in the model (an old ini still loads its key) but left out of its section, and so out of that
// section's Defaults: a control that could never be used is not shown.
inline constexpr bool rowHidden(int row) {
    return (row == setting::helmetVisor && !helmetShapeDecoded) ||
           ((row == setting::parryDirection || row == setting::parryDeadZone) && !parryAimEnabled);
}
// The second saved row a row's control edits, or -1: Finger grip steps Off, You, Everyone over two switches.
// Whatever resets or copies a row by its control takes this one with it.
inline constexpr int rowCompanion(int row) {
    return row == setting::fingerPoses ? setting::fingerPosesOthers : -1;
}
// Features this game build or a fault can take away, for rows that would otherwise look live and do nothing.
// ModSettings::unavailable and ::faulted carry them at runtime (never saved).
enum : unsigned {
    capFingers = 1u << 0, capFarRooms = 1u << 1, capViewEffects = 1u << 2, capWounds = 1u << 3,
    capBlades = 1u << 4, capKick = 1u << 5, capJump = 1u << 6, capManualDefense = 1u << 7,
    capAnimatedKick = 1u << 8, capTextures = 1u << 9,
    // One screen effect's own shaders (view_effects.inl): contact shadows, focus blur, the finishing pass the
    // other image effects share, and the wound drawing inside that pass. capViewEffects is the hook and the
    // frame copies under all of them.
    capAmbientOcclusion = 1u << 10, capFocusBlur = 1u << 11, capFinish = 1u << 12, capWoundDraw = 1u << 13,
    // Smooth light is a hook of its own on the driver's glShaderSource (view_effects.inl installLightSmoothing):
    // it needs neither the frame copies nor the effects' OpenGL entry points, so their failures leave it alone.
    capLightSmoothing = 1u << 14, capSlowMotion = 1u << 15, // slow_motion.inl: its two hooks
};
inline unsigned rowCapability(int row) {
    switch (row) {
    // VR finger bones use the same bone hooks and the same bone group as Grip animation (xr_bones.inl).
    case setting::fingerPoses: case setting::fingerPosesOthers: case setting::vrFingerBones: return capFingers;
    case setting::farRooms: return capFarRooms;
    case setting::textureReplacements: return capTextures;
    case setting::ambientOcclusion: return capViewEffects | capAmbientOcclusion;
    case setting::depthOfField: return capViewEffects | capFocusBlur;
    case setting::edgeSmoothing: case setting::helmetVisor: case setting::playerGhost:
    case setting::conditionEffects: case setting::heldDetail:
    case setting::armourDetail: case setting::objectDetail:
        return capViewEffects | capFinish;
    case setting::lightSmoothing: return capLightSmoothing;
    // Wounds are recorded by the damage hooks and drawn in the finishing pass; the neon view and the key that
    // cycles it show nothing without both. The hit reaction is computed where a wound is recorded.
    case setting::woundMarks: case setting::woundDebug: case setting::diagnosticsKey:
        return capWounds | capWoundDraw;
    case setting::hitReaction: return capWounds;
    case setting::bladeDrag: case setting::stabSink: case setting::bladeGain: return capBlades;
    case setting::kickKey: case setting::padKick: return capKick;
    // Kick style changes a kick, so it also needs the kick: the leg drive can be ready without the kick group.
    case setting::kickStyle: return capAnimatedKick | capKick;
    case setting::slowMotionKey: case setting::slowMotionOnKill: return capSlowMotion;
    case setting::jumpKey: case setting::padJump: return capJump;
    case setting::fpDefense: case setting::parryDirection: case setting::parryDeadZone: case setting::padGuard:
        return capManualDefense;
    // The threat markers read each character after the game's combat update, hooked with manual defense.
    case setting::threatMarkers: case setting::threatOpacity: return capManualDefense;
    default: return 0;
    }
}

struct ModSettings;
inline bool stepSchema(ModSettings& settings,int row,int delta);

struct ModSettings {
    bool invertY = false;
    int indicator = 1;
    int ambientOcclusion = 0; // optional screen-space contact shading
    int depthOfField = 0; // optional first-person depth-aware texture softening
    bool edgeSmoothing = false, helmetVisor = false, playerGhost = false; // optional finishing effects
    bool fingerPoses = true; // finger bones on the skeleton posed to what each hand holds; on by default, as asked
    bool fingerPosesOthers = true; // the same for other characters in the level
    bool bladeDrag = true;   // a blade edge drawn across a body deals damage through the game's own impact
    bool stabSink = true;    // a thrust sinks into a soft target instead of stopping at its surface; experimental, on as asked
    int bladeGainPercent = 100; // the gain on the draw velocity handed to the game's impact, 10..400
    bool conditionEffects = false; // optional: colour drains at low health, edges darken and pulse off balance
    int heldDetail = 50; // procedural surface detail on held items, percent; half (the old Subtle) by default (owner's request)
    int armourDetail = 35; // the same on worn armour and clothing, percent; 35 by default (frame cost)
    int objectDetail = 0; // the same on loose items and placed objects near you, percent; off by default: thin dark lines on furniture
    int drawDistance = 60; // metres beyond which small props and far characters are not drawn; 0 draws everything
    int objectLights = 4;  // lights each mesh takes of the game's six; the strongest are kept
    bool lightSmoothing = true; // the game's light grid read smoothly (shader rewrite at compile time); on by default
    bool textureReplacements = true; // .dds files in the textures folder uploaded in place of the game's; on by default
    bool farRooms = true; // draw one more room through doorways than the game does (first and third person)
    int hitReaction = 100; // percent of the first-person view's kick when a hit lands; 100 as before
    int sprintFov = fp::sprintFovDefault; // degrees first person widens by while sprinting, 0..sprintFovMax; 0 off
    bool idleBreathing = true; // first person: the small breathing bob and sway while standing still
    int f6Cycle = 0;
    int kickStyle = 0; // 0: the game's own kick; 1: its leg moved as the baked Mixamo kick (pose_drive.inl)
    int fpKnockdown = 1; // 1: knocked down in first person shows third person until you are up; 0 stays first // 0: F6 steps first, third, the game's camera; 1: first and third, the game's camera held
    bool woundMarks = true; // cuts, bruises and running blood where weapons got through; on by default (owner's request)
    bool woundDebug = false; // neon debug highlight for wounds, blade blood and spatters
    bool tracking = false;
    int trackingKey = 0;
    int trackingStatus = 0; // runtime only: off/waiting/receiving/unavailable
    int fov = fp::fovDefault, sensitivity = 100;
    bool rawMouse = false, hideHelmet = false;
    bool rawMouseFallback = false;        // runtime status, not a saved preference
    int tpDistance = 250, tpShoulder = 40,
        tpHeight = 15;   // third person: cm behind, cm to the right (negative: left), cm above the eye
    bool tpTight = true; // in tight spaces the shoulder swaps to the open side and the framing closes in
    bool tpCombat = true;
    int tpFov = 0;
    bool attackCue = true, cueThrust = true;
    int cueSize = 100, cueOpacity = 100;            // the attack wind-up arc
    int fpDefense = 0;               // automatic default, manual holds RMB
    int fpSwingSelection = 1; // mouse direction, or native facing
    int threatMarkers = 1, threatOpacity = 35; // 0 off, 1 in combat stance only, 2 always; the markers' opacity
    int parryDirection = 0; // fp::ParryDirection: the game's parry, a right-mouse drag's, or the drag's only when it matches
    // Controller buttons (fp::PadButton) for the mod's own actions, all unbound until the player picks one, like the
    // Kick and Jump keys (Y and the right-stick click do nothing in the Combat set of Steam's layout for Exanima).
    int padKick = fp::padNone, padJump = fp::padNone, padGuard = fp::padNone, padShoulder = fp::padNone;
    bool manualDefenseAvailable = false;            // runtime capability, not a saved row
    unsigned unavailable = 0, faulted = 0; // runtime: cap* features missing on this game build, or off after a fault
    bool scriptRuntimeAvailable = false;            // runtime capability: ScriptRuntime.dll is loaded
    bool headsetLive = false;                       // runtime status: the headset draws the game (never saved)
    int crouchMode = 2; // 2=toggle crouch (checkbox on), 1=hold crouch (off); legacy 0 maps to hold
    int vrIpd = 0;        // mm between the eyes; 0 keeps the headset's own eye poses
    int vrScale = 100;    // game units per metre of tracked motion
    int vrRenderMode = 0; // 0 draws each eye; 1 draws the head once and reconstructs both eyes; 2 the same with holes filled
    int vrHands = 0;      // 1 draws the mod's articulated hands over tracked fingers; off by default
    int vrPosture = 0;    // 0 standing (room walking and tracked legs); 1 seated (the game's own legs, stick only)
    int vrHeadset = 0;    // 1 starts the real OpenXR runtime at the next game start; 0 leaves VR off
    int vrTurning = 1;    // 0 off, 1 snap 30, 2 snap 45, 3 smooth: the right stick turns the body as the mouse does
    int vrEffects = 0;    // 1 runs the View page's ambient occlusion on each headset eye; never depth of field
    int vrGripAngle = 0;  // degrees of pitch added to a controller grip, -45..45
    int vrHaptics = 100;  // pulse strength in percent, 0..200
    int vrPanelWidth = 120, vrPanelDistance = 150; // the head-locked UI quad, centimetres
    int vrComfort = 0;    // 0 off, 1 edges darken while turning smoothly, 2 also while walking on the stick
    int vrBody = 0;       // 1 hides the character below the head in the headset; hands and held items stay
    int vrHeight = 0;     // centimetres added to the game head, -50..50
    int vrGrabTurn = 0;   // 1 lets an empty squeezing hand sweep the body round; off by default, since it rides the pickup squeeze
    int vrEyeScale = 100; // percent of the native size each eye is drawn at, 50..100
    int vrGripSlide = 0;  // centimetres the hand slides along a held weapon's hilt, -10..10
    int vrWeaponWeight = 1; // 1: the hands lag a heavy weapon by its own heft
    int vrJump = 1;       // 1 lets a physical hop play the game's jump clip with an upward push; on, as asked
    int vrTeleport = 1;   // 1: right stick forward aims a teleport arc, release moves there
    int vrHandPanel = 1;  // 1: the inventory and every open menu are held in the left hand
    int vrPouch = 1;      // 1: the left hip puts items away and takes them back (ScriptRuntime inventory exports)
    int vrKick = 0;       // 1 lets the stick click play the game's kick clip; experimental, off by default
    int vrFingerBones = 0; // 1 adds finger bones to the game's own skeleton for the tracked joints; experimental, off by default
    int vrWeapons = 0;    // 1: a wielded weapon is driven by the tracked hands; experimental, off by default
    int vrMainHand = 0;   // 0 right, 1 left: the left-handed controls mirror every one-sided role
    int vrMirror = 0;     // 1: the game's own draw is the left eye and the screen shows it; only the right eye is drawn again
    int vrTitleMenu = 1;  // 1: the title screen is drawn in the headset with the menu on a panel standing in its level
    int flickCatchup =
        50; // the crosshair while the head catches up; how much a flick's lead is eased // how much head wobble on each axis stiffens the neck (0 = not at all)
    int tpLag = 40;
    bool tpDown = true;
    bool tpLookFollow = true; // third person: the camera rises and backs off looking down, comes in looking up
    bool tpCombatAimFree = true;
    int kickKey = 0, jumpKey = 0; // the kick (motion 0xD) and the jump push (virtual-key codes; 0 unbound, the default)
    int swapShoulderKey = 0; // third person: puts the camera over the other shoulder (virtual-key code; 0 unbound)
    int diagnosticsKey = 0; // cycles the wound and blood diagnostics (virtual-key code; 0 unbound, the default)
    int slowMotionKey = 0; bool slowMotionOnKill = false; // the 0.25x toggle key (0 unbound) and slow motion on each kill
    int attackSideKey = 0; // held as you attack: the swing starts from the other side (never a mouse button; 0 unbound)
    int parryDeadZone = 40; // mouse counts a right-mouse drag travels before it picks a parry direction, 5..400
    int rotateHeldKey =
        0x02; // the key that turns a held object (virtual-key code; 0 unbound) // in combat the crosshair moves inside a box; the view turns at its edge // camera lag, hide what is in the way, knockdown follow // closer and centred in combat; third person's own field of view (0 = as first person)
    bool operator==(const ModSettings& o) const; // every row's value
    // One click on a row's control: numbers step by delta (within range), switches flip. Rows with a flag or a
    // range are stepSchema's; the cases here are the choices and the inherited third-person FOV. Key rows are
    // bound by capture (SettingsDraft::capture), never stepped.
    bool step(int row, int delta) {
        const ModSettings before = *this;
        if (row == setting::fingerPoses) { // Off, You, Everyone: one row over the two saved switches
            const int next = ((!fingerPoses ? 0 : fingerPosesOthers ? 2 : 1) + (delta < 0 ? 2 : 1)) % 3;
            fingerPoses = next > 0;
            fingerPosesOthers = next == 2;
            return !(*this == before);
        }
        if (stepSchema(*this,row,delta)) return !(*this == before);
        switch (row) {
        case setting::indicator: indicator = (indicator + (delta < 0 ? 2 : 1)) % 3; break;
        case setting::f6Cycle: f6Cycle = f6Cycle ? 0 : 1; break;
        case setting::fpKnockdown: fpKnockdown = fpKnockdown ? 0 : 1; break;
        case setting::kickStyle: kickStyle = kickStyle ? 0 : 1; break;
        case setting::parryDirection: parryDirection = (parryDirection + (delta < 0 ? 2 : 1)) % 3; break;
        case setting::threatMarkers: threatMarkers = (threatMarkers + (delta < 0 ? 2 : 1)) % 3; break;
        case setting::padKick: case setting::padJump: case setting::padGuard: case setting::padShoulder: {
            // A click goes to the next button that no other of these rows holds (fp::padNextFree).
            int* const pads[] = {&padKick, &padJump, &padGuard, &padShoulder};
            int& button = *pads[row - setting::padKick];
            int others[std::size(pads)], held = 0;
            for (int* pad : pads) if (pad != &button) others[held++] = *pad;
            button = fp::padNextFree(button, delta, others, held);
            break;
        }
        case setting::fpDefense:
            fpDefense = fpDefense == 1 ? 0 : 1;
            break;
        case setting::fpSwingSelection:
            fpSwingSelection = fpSwingSelection == 1 ? 0 : 1;
            break;
        case setting::crouchMode:
            crouchMode = crouchMode == 2 ? 1 : 2;
            break; // toggle crouch or hold to crouch
        case setting::vrRenderMode:
            vrRenderMode = (vrRenderMode + 1) % 3;
            break;
        case setting::vrHands:
            vrHands = vrHands ? 0 : 1;
            break;
        case setting::vrPosture:
            vrPosture = vrPosture ? 0 : 1;
            break;
        case setting::vrHeadset:
            vrHeadset = vrHeadset ? 0 : 1;
            break;
        case setting::vrTurning:
            vrTurning = (vrTurning + 1) % 4;
            break;
        case setting::vrEffects:
            vrEffects = vrEffects ? 0 : 1;
            break;
        case setting::vrComfort:
            vrComfort = (vrComfort + 1) % 3;
            break;
        case setting::vrBody:
            vrBody = vrBody ? 0 : 1;
            break;
        case setting::vrGrabTurn:
            vrGrabTurn = vrGrabTurn ? 0 : 1;
            break;
        case setting::vrKick:
            vrKick = vrKick ? 0 : 1;
            break;
        case setting::vrJump:
            vrJump = vrJump ? 0 : 1;
            break;
        case setting::vrWeaponWeight:
            vrWeaponWeight = vrWeaponWeight ? 0 : 1;
            break;
        case setting::vrTeleport:
            vrTeleport = vrTeleport ? 0 : 1;
            break;
        case setting::vrHandPanel:
            vrHandPanel = vrHandPanel ? 0 : 1;
            break;
        case setting::vrPouch:
            vrPouch = vrPouch ? 0 : 1;
            break;
        case setting::vrFingerBones:
            vrFingerBones = vrFingerBones ? 0 : 1;
            break;
        case setting::vrWeapons:
            vrWeapons = vrWeapons ? 0 : 1;
            break;
        case setting::vrMainHand:
            vrMainHand = vrMainHand ? 0 : 1;
            break;
        case setting::vrMirror:
            vrMirror = vrMirror ? 0 : 1;
            break;
        case setting::vrTitleMenu:
            vrTitleMenu = vrTitleMenu ? 0 : 1;
            break;
        case setting::tpFov:
            tpFov = tpFov == 0 ? (delta == 0 ? 0 : fp::clampFov(fov + delta * 5))
                               : (tpFov + delta * 5 < fp::fovMin ? 0 : fp::clampFov(tpFov + delta * 5));
            break; // below the minimum: back to "as first person"
        default:
            return false;
        }
        return !(*this == before);
    }
    static constexpr int rows = setting::count;
    // Dependency hints are shown beside disabled controls; settings for the other
    // perspective remain configurable so players can prepare either control set.
    const wchar_t* inactiveReason(int row) const; // settings_availability.h
    // Every value in its range (an ini can hold anything): numbers clamped as their - and + do, unknown choices
    // back to the default.
    void normalize();
};

// The ini words of the rows that are not plain integers.
inline constexpr int badText = INT_MIN;
inline bool iniIs(const wchar_t* t, const wchar_t* w) {
    if (!t || !w) return false; while (*t == L' ') ++t;
    for (; *w; ++t, ++w)
        if (!*t || (*t | 0x20) != *w) return false;
    while (*t == L' ') ++t;
    return !*t;
}
inline int iniFov(const wchar_t* t) {
    wchar_t* end = nullptr;
    const long v = wcstol(t, &end, 10);
    const bool parsed = end != t;
    while (end && (*end == L' ' || *end == L'\t')) ++end;
    return !parsed || !end || *end ? badText : int(v);
}
inline int iniHelmet(const wchar_t* t) {
    return fp::helmetModeFromText(t) == fp::HelmetMode::hide;
}
inline const wchar_t* iniHelmetText(int v) {
    return v ? L"hide" : L"show";
}
inline int iniPadButton(const wchar_t* t) {
    const int button = fp::padButtonFromText(t);
    return button < 0 ? badText : button;
}
inline int iniFree(const wchar_t* t) {
    return iniIs(t, L"centre") || iniIs(t, L"center") ? 0 : iniIs(t, L"free") ? 1 : badText;
}
inline const wchar_t* iniFreeText(int v) {
    return v ? L"free" : L"centre";
}
inline int iniF6Cycle(const wchar_t* text) {
    return iniIs(text, L"two") ? 1 : iniIs(text, L"three") ? 0 : badText;
}
inline const wchar_t* iniF6CycleText(int mode) {
    return mode ? L"two" : L"three";
}
inline int iniKnockdownView(const wchar_t* text) {
    return iniIs(text, L"third") ? 1 : iniIs(text, L"first") ? 0 : badText;
}
inline const wchar_t* iniKnockdownViewText(int mode) {
    return mode ? L"third" : L"first";
}
inline int iniThreatMarkers(const wchar_t* text) {
    return iniIs(text, L"off") ? 0 : iniIs(text, L"combat") ? 1 : iniIs(text, L"always") ? 2 : badText;
}
inline const wchar_t* iniThreatMarkersText(int mode) {
    return mode == 0 ? L"off" : mode == 2 ? L"always" : L"combat";
}
inline int iniKickStyle(const wchar_t* text) {
    return iniIs(text, L"animated") ? 1 : iniIs(text, L"classic") ? 0 : badText;
}
inline const wchar_t* iniKickStyleText(int mode) {
    return mode ? L"animated" : L"classic";
}
inline int iniSwingSelection(const wchar_t* text) {
    return iniIs(text, L"mouse") ? 1 : iniIs(text, L"native") ? 0 : badText;
}
inline const wchar_t* iniSwingSelectionText(int mode) {
    return mode ? L"mouse" : L"native";
}
// An on/off row: "on" or 1, "off" or 0. A different word is badText, so the row keeps its default.
inline int iniSwitch(const wchar_t* t) {
    return iniIs(t, L"on") || iniIs(t, L"1") ? 1 : iniIs(t, L"off") || iniIs(t, L"0") ? 0 : badText;
}
struct SettingRange {
    int min=0, max=0, step=0, count=0;
    bool inherit=false;
    int actionStep=0; // zero uses step; legacy row actions may be coarser than a slider
};
struct RowInfo {
    int row;
    enum Kind {
        number,
        toggle,
        choice,
        keyList
    } kind; // number: a slider; keyList: a key bound by capture; others: a switch or a button stepping its choices
    int ModSettings::* value;
    bool ModSettings::* flag; // what it edits (neither: a row kept in a nested struct)
    // first-person.ini: [section] key. Without fromText the value is an integer (switches 1/0); fromText returns
    // badText for a word it does not know (the default is used). Without toText it is written as an integer.
    const wchar_t* section;
    const wchar_t* key;
    int (*fromText)(const wchar_t*);
    const wchar_t* (*toText)(int);
    SettingRange range{};
    bool editable() const { return row >= 0; }
    // Two-way rows whose two states have names (Headwear, Knockdown, Aim style, Crouch, Finger grip) are buttons
    // that step through them, not checkboxes.
    bool checkbox() const {
        return editable() && flag && row != setting::hideHelmet && row != setting::tpDown && row != setting::tpCombatAim &&
               row != setting::fingerPoses;
    }
};
inline const RowInfo& rowInfo(int row) {
    static const RowInfo table[setting::count] = {
        {setting::fov, RowInfo::number, &ModSettings::fov, nullptr,
         L"Camera", L"FOV", iniFov, nullptr, {fp::fovMin,fp::fovMax,5,(fp::fovMax-fp::fovMin)/5}},
        {setting::sensitivity, RowInfo::number, &ModSettings::sensitivity, nullptr,
         L"Input", L"SensitivityPercent", nullptr, nullptr, {10,400,10,39}},
        {setting::rawMouse, RowInfo::toggle, nullptr, &ModSettings::rawMouse, L"Input", L"RawMouse", nullptr, nullptr},
        {setting::hideHelmet, RowInfo::toggle, nullptr, &ModSettings::hideHelmet,
         L"View", L"Helmet", iniHelmet, iniHelmetText},
        {setting::tpDistance, RowInfo::number, &ModSettings::tpDistance, nullptr,
         L"ThirdPerson", L"Distance", nullptr, nullptr, {fp::tpDistanceMin,fp::tpDistanceMax,25,(fp::tpDistanceMax-fp::tpDistanceMin)/25}},
        {setting::tpShoulder, RowInfo::number, &ModSettings::tpShoulder, nullptr,
         L"ThirdPerson", L"Shoulder", nullptr, nullptr, {-fp::tpShoulderMax,fp::tpShoulderMax,10,2*fp::tpShoulderMax/10}},
        {setting::tpHeight, RowInfo::number, &ModSettings::tpHeight, nullptr,
         L"ThirdPerson", L"Height", nullptr, nullptr, {fp::tpHeightMin,fp::tpHeightMax,5,(fp::tpHeightMax-fp::tpHeightMin)/5,false,10}},
        {setting::tpTight, RowInfo::toggle, nullptr, &ModSettings::tpTight,
         L"ThirdPerson", L"TightSpaces", nullptr, nullptr},
        {setting::tpCombat, RowInfo::toggle, nullptr, &ModSettings::tpCombat,
         L"ThirdPerson", L"CombatFraming", nullptr, nullptr},
        {setting::tpFov, RowInfo::number, &ModSettings::tpFov, nullptr,
         L"ThirdPerson", L"Fov", iniFov, nullptr, {0,fp::fovMax,5,1+(fp::fovMax-fp::fovMin)/5,true}},
        {setting::tpLag, RowInfo::number, &ModSettings::tpLag, nullptr,
         L"ThirdPerson", L"Lag", nullptr, nullptr, {0,100,10,10}},
        {setting::tpDown, RowInfo::toggle, nullptr, &ModSettings::tpDown,
         L"ThirdPerson", L"KnockdownFollow", nullptr, nullptr},
        {setting::attackCue, RowInfo::toggle, nullptr, &ModSettings::attackCue,
         L"View", L"AttackCue", nullptr, nullptr},
        {setting::bladeDrag, RowInfo::toggle, nullptr, &ModSettings::bladeDrag,
         L"Combat", L"BladeDrag", nullptr, nullptr},
        {setting::stabSink, RowInfo::toggle, nullptr, &ModSettings::stabSink, L"Combat", L"StabSink", nullptr, nullptr},
        {setting::bladeGain, RowInfo::number, &ModSettings::bladeGainPercent, nullptr,
         L"Combat", L"BladeDrawGainPercent", nullptr, nullptr, {10,400,10,39}},
        {setting::cueSize, RowInfo::number, &ModSettings::cueSize, nullptr,
         L"View", L"CueSize", nullptr, nullptr, {50,200,10,15}},
        {setting::cueOpacity, RowInfo::number, &ModSettings::cueOpacity, nullptr,
         L"View", L"CueOpacity", nullptr, nullptr, {20,100,10,8}},
        {setting::cueThrust, RowInfo::toggle, nullptr, &ModSettings::cueThrust,
         L"View", L"CueThrust", nullptr, nullptr},
        {setting::flickCatchup, RowInfo::number, &ModSettings::flickCatchup, nullptr,
         L"Input", L"FlickCatchup", nullptr, nullptr, {0,100,10,10}},
        {setting::crouchMode, RowInfo::choice, &ModSettings::crouchMode, nullptr,
         L"Input", L"Crouch", fp::crouchModeFromText, fp::crouchModeText},
        {setting::tpCombatAim, RowInfo::toggle, nullptr, &ModSettings::tpCombatAimFree,
         L"ThirdPerson", L"CombatAim", iniFree, iniFreeText},
        {setting::kickKey, RowInfo::keyList, &ModSettings::kickKey, nullptr,
         L"Input", L"KickKey", fp::heldKeyFromText, nullptr},
        {setting::jumpKey, RowInfo::keyList, &ModSettings::jumpKey, nullptr,
         L"Input", L"JumpKey", fp::heldKeyFromText, nullptr},
        {setting::slowMotionKey, RowInfo::keyList, &ModSettings::slowMotionKey, nullptr,
         L"Input", L"SlowMotionKey", fp::heldKeyFromText, nullptr},
        {setting::slowMotionOnKill, RowInfo::toggle, nullptr, &ModSettings::slowMotionOnKill,
         L"Input", L"SlowMotionOnKill", nullptr, nullptr},
        {setting::rotateHeldKey, RowInfo::keyList, &ModSettings::rotateHeldKey, nullptr,
         L"Input", L"RotateHeldKey", fp::heldKeyFromText, nullptr},
        {setting::fpDefense, RowInfo::choice, &ModSettings::fpDefense, nullptr,
         L"FirstPerson", L"Defense", fp::defenseModeFromText, fp::defenseModeText},
        {setting::fpSwingSelection, RowInfo::choice, &ModSettings::fpSwingSelection, nullptr,
         L"FirstPerson", L"SwingSelection", iniSwingSelection, iniSwingSelectionText},
        {setting::tracking, RowInfo::toggle, nullptr, &ModSettings::tracking, L"Input", L"Tracking", nullptr, nullptr},
        {setting::trackingKey, RowInfo::keyList, &ModSettings::trackingKey, nullptr,
         L"Input", L"TrackingRecenterKey", nullptr, nullptr},
        {setting::invertY, RowInfo::toggle, nullptr, &ModSettings::invertY, L"Input", L"InvertY", nullptr, nullptr},
        {setting::indicator, RowInfo::choice, &ModSettings::indicator, nullptr,
         L"View", L"AimIndicator", nullptr, nullptr},
        {setting::vrIpd, RowInfo::number, &ModSettings::vrIpd, nullptr,
         L"VR", L"IpdMillimetres", nullptr, nullptr, {0,100,1,100}},
        {setting::vrScale, RowInfo::number, &ModSettings::vrScale, nullptr,
         L"VR", L"UnitsPerMetre", nullptr, nullptr, {50,200,5,30}},
        {setting::vrRenderMode, RowInfo::choice, &ModSettings::vrRenderMode, nullptr,
         L"VR", L"RenderMode", fp::vrRenderModeFromText, fp::vrRenderModeText},
        {setting::vrHands, RowInfo::choice, &ModSettings::vrHands, nullptr,
         L"VR", L"Hands", fp::vrHandsFromText, fp::vrHandsText},
        {setting::vrPosture, RowInfo::choice, &ModSettings::vrPosture, nullptr,
         L"VR", L"Posture", fp::vrPostureFromText, fp::vrPostureText},
        {setting::vrHeadset, RowInfo::choice, &ModSettings::vrHeadset, nullptr,
         L"VR", L"Headset", fp::vrHeadsetFromText, fp::vrHeadsetText},
        {setting::vrTurning, RowInfo::choice, &ModSettings::vrTurning, nullptr,
         L"VR", L"Turning", fp::vrTurningFromText, fp::vrTurningText},
        {setting::vrEffects, RowInfo::choice, &ModSettings::vrEffects, nullptr,
         L"VR", L"Effects", fp::vrEffectsFromText, fp::vrEffectsText},
        {setting::vrGripAngle, RowInfo::number, &ModSettings::vrGripAngle, nullptr,
         L"VR", L"GripAngleDegrees", nullptr, nullptr, {-45,45,5,18}},
        {setting::vrHaptics, RowInfo::number, &ModSettings::vrHaptics, nullptr,
         L"VR", L"HapticPercent", nullptr, nullptr, {0,200,10,20}},
        {setting::vrPanelWidth, RowInfo::number, &ModSettings::vrPanelWidth, nullptr,
         L"VR", L"PanelWidthCentimetres", nullptr, nullptr, {60,200,10,14}},
        {setting::vrPanelDistance, RowInfo::number, &ModSettings::vrPanelDistance, nullptr,
         L"VR", L"PanelDistanceCentimetres", nullptr, nullptr, {80,300,10,22}},
        {setting::vrComfort, RowInfo::choice, &ModSettings::vrComfort, nullptr,
         L"VR", L"Comfort", fp::vrComfortFromText, fp::vrComfortText},
        {setting::vrBody, RowInfo::choice, &ModSettings::vrBody, nullptr,
         L"VR", L"Body", fp::vrBodyFromText, fp::vrBodyText},
        {setting::vrHeight, RowInfo::number, &ModSettings::vrHeight, nullptr,
         L"VR", L"HeightCentimetres", nullptr, nullptr, {-50,50,5,20}},
        {setting::vrGrabTurn, RowInfo::choice, &ModSettings::vrGrabTurn, nullptr,
         L"VR", L"GrabTurn", fp::vrGrabTurnFromText, fp::vrGrabTurnText},
        {setting::vrEyeScale, RowInfo::number, &ModSettings::vrEyeScale, nullptr,
         L"VR", L"EyeScalePercent", nullptr, nullptr, {50,100,10,5}},
        {setting::vrGripSlide, RowInfo::number, &ModSettings::vrGripSlide, nullptr,
         L"VR", L"GripSlideCentimetres", nullptr, nullptr, {-10,10,1,20}},
        {setting::vrKick, RowInfo::choice, &ModSettings::vrKick, nullptr,
         L"VR", L"Kick", iniSwitch, fp::vrKickText},
        {setting::vrJump, RowInfo::choice, &ModSettings::vrJump, nullptr,
         L"VR", L"Jump", iniSwitch, fp::vrKickText},
        {setting::vrWeaponWeight, RowInfo::choice, &ModSettings::vrWeaponWeight, nullptr,
         L"VR", L"WeaponWeight", iniSwitch, fp::vrKickText},
        {setting::vrTeleport, RowInfo::choice, &ModSettings::vrTeleport, nullptr,
         L"VR", L"Teleport", iniSwitch, fp::vrKickText},
        {setting::vrHandPanel, RowInfo::choice, &ModSettings::vrHandPanel, nullptr,
         L"VR", L"HandPanel", iniSwitch, fp::vrKickText},
        {setting::vrPouch, RowInfo::choice, &ModSettings::vrPouch, nullptr,
         L"VR", L"HipPouch", iniSwitch, fp::vrKickText},
        {setting::vrFingerBones, RowInfo::choice, &ModSettings::vrFingerBones, nullptr,
         L"VR", L"FingerBones", fp::vrFingerBonesFromText, fp::vrFingerBonesText},
        {setting::ambientOcclusion, RowInfo::choice, &ModSettings::ambientOcclusion, nullptr,
         L"View", L"AmbientOcclusion", nullptr, nullptr, {0,100,5,20}},
        {setting::depthOfField, RowInfo::choice, &ModSettings::depthOfField, nullptr,
         L"View", L"DepthOfField", nullptr, nullptr, {0,100,5,20}},
        {setting::edgeSmoothing, RowInfo::toggle, nullptr, &ModSettings::edgeSmoothing,
         L"View", L"EdgeSmoothing", nullptr, nullptr},
        {setting::helmetVisor, RowInfo::toggle, nullptr, &ModSettings::helmetVisor,
         L"View", L"HelmetView", nullptr, nullptr},
        {setting::playerGhost, RowInfo::toggle, nullptr, &ModSettings::playerGhost,
         L"View", L"PlayerGhost", nullptr, nullptr},
        {setting::heldDetail, RowInfo::choice, &ModSettings::heldDetail, nullptr,
         L"View", L"HeldItemDetail", nullptr, nullptr, {0,100,5,20}},
        {setting::armourDetail, RowInfo::choice, &ModSettings::armourDetail, nullptr,
         L"View", L"ArmourDetail", nullptr, nullptr, {0,100,5,20}},
        {setting::drawDistance, RowInfo::number, &ModSettings::drawDistance, nullptr,
         L"View", L"DrawDistance", nullptr, nullptr, {0,200,10,20}},
        {setting::objectLights, RowInfo::number, &ModSettings::objectLights, nullptr,
         L"View", L"LightsPerObject", nullptr, nullptr, {1,6,1,5}},
        {setting::objectDetail, RowInfo::choice, &ModSettings::objectDetail, nullptr,
         L"View", L"ObjectDetail", nullptr, nullptr, {0,100,5,20}},
        {setting::fingerPoses, RowInfo::toggle, nullptr, &ModSettings::fingerPoses,
         L"View", L"FingerPoses", nullptr, nullptr},
        {setting::fingerPosesOthers, RowInfo::toggle, nullptr, &ModSettings::fingerPosesOthers,
         L"View", L"FingerPosesOthers", nullptr, nullptr},
        {setting::conditionEffects, RowInfo::toggle, nullptr, &ModSettings::conditionEffects,
         L"View", L"ConditionEffects", nullptr, nullptr},
        {setting::lightSmoothing, RowInfo::toggle, nullptr, &ModSettings::lightSmoothing,
         L"View", L"SmoothLighting", nullptr, nullptr},
        {setting::woundMarks, RowInfo::toggle, nullptr, &ModSettings::woundMarks, L"View", L"Wounds", nullptr, nullptr},
        {setting::woundDebug, RowInfo::toggle, nullptr, &ModSettings::woundDebug,
         L"View", L"WoundDebug", nullptr, nullptr},
        {setting::textureReplacements, RowInfo::toggle, nullptr, &ModSettings::textureReplacements,
         L"View", L"TextureReplacements", nullptr, nullptr},
        {setting::farRooms, RowInfo::toggle, nullptr, &ModSettings::farRooms, L"View", L"FarRooms", nullptr, nullptr},
        {setting::f6Cycle, RowInfo::choice, &ModSettings::f6Cycle, nullptr,
         L"Camera", L"F6Cycle", iniF6Cycle, iniF6CycleText},
        {setting::hitReaction, RowInfo::number, &ModSettings::hitReaction, nullptr,
         L"Camera", L"HitReaction", nullptr, nullptr, {0,100,10,10}},
        {setting::swapShoulderKey, RowInfo::keyList, &ModSettings::swapShoulderKey, nullptr,
         L"Input", L"SwapShoulderKey", fp::heldKeyFromText, nullptr},
        {setting::tpLookFollow, RowInfo::toggle, nullptr, &ModSettings::tpLookFollow,
         L"ThirdPerson", L"FollowLookAngle", nullptr, nullptr},
        {setting::fpKnockdown, RowInfo::choice, &ModSettings::fpKnockdown, nullptr,
         L"FirstPerson", L"Knockdown", iniKnockdownView, iniKnockdownViewText},
        {setting::kickStyle, RowInfo::choice, &ModSettings::kickStyle, nullptr,
         L"Input", L"KickStyle", iniKickStyle, iniKickStyleText},
        {setting::threatMarkers, RowInfo::choice, &ModSettings::threatMarkers, nullptr,
         L"View", L"ThreatMarkers", iniThreatMarkers, iniThreatMarkersText},
        {setting::threatOpacity, RowInfo::number, &ModSettings::threatOpacity, nullptr,
         L"View", L"ThreatOpacity", nullptr, nullptr, {10,100,5,18}},
        {setting::parryDirection, RowInfo::choice, &ModSettings::parryDirection, nullptr,
         L"FirstPerson", L"ParryDirection", fp::parryDirectionFromText, fp::parryDirectionText},
        {setting::padKick, RowInfo::choice, &ModSettings::padKick, nullptr,
         L"Controller", L"Kick", iniPadButton, fp::padButtonText},
        {setting::padJump, RowInfo::choice, &ModSettings::padJump, nullptr,
         L"Controller", L"Jump", iniPadButton, fp::padButtonText},
        {setting::padGuard, RowInfo::choice, &ModSettings::padGuard, nullptr,
         L"Controller", L"Guard", iniPadButton, fp::padButtonText},
        {setting::padShoulder, RowInfo::choice, &ModSettings::padShoulder, nullptr,
         L"Controller", L"SwapShoulder", iniPadButton, fp::padButtonText},
        {setting::sprintFov, RowInfo::number, &ModSettings::sprintFov, nullptr,
         L"Camera", L"SprintFovDegrees", nullptr, nullptr, {0,fp::sprintFovMax,1,fp::sprintFovMax}},
        {setting::idleBreathing, RowInfo::toggle, nullptr, &ModSettings::idleBreathing,
         L"Camera", L"IdleBreathing", nullptr, nullptr},
        {setting::diagnosticsKey, RowInfo::keyList, &ModSettings::diagnosticsKey, nullptr,
         L"Input", L"DiagnosticsKey", fp::heldKeyFromText, nullptr},
        {setting::attackSideKey, RowInfo::keyList, &ModSettings::attackSideKey, nullptr,
         L"Input", L"AttackSideKey", fp::heldKeyFromText, nullptr},
        {setting::parryDeadZone, RowInfo::number, &ModSettings::parryDeadZone, nullptr,
         L"Input", L"ParryDragDeadZone", nullptr, nullptr, {5,400,5,79}},
        {setting::vrWeapons, RowInfo::choice, &ModSettings::vrWeapons, nullptr,
         L"VR", L"WeaponsFollowHands", iniSwitch, fp::vrKickText},
        {setting::vrMainHand, RowInfo::choice, &ModSettings::vrMainHand, nullptr,
         L"VR", L"MainHand", fp::vrMainHandFromText, fp::vrMainHandText},
        {setting::vrMirror, RowInfo::choice, &ModSettings::vrMirror, nullptr,
         L"VR", L"Mirror", iniSwitch, fp::vrKickText},
        {setting::vrTitleMenu, RowInfo::choice, &ModSettings::vrTitleMenu, nullptr,
         L"VR", L"MainMenu", iniSwitch, fp::vrKickText},
    };
    static const RowInfo none{-1, RowInfo::toggle, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    static const auto persisted = [&] {
        std::array<RowInfo, setting::count> rows;
        rows.fill(none); // placed by row id, so the table's order cannot misroute a row
        for (const RowInfo& info : table)
            if (info.row >= 0 && info.row < setting::count) rows[size_t(info.row)] = info;
        return rows;
    }();
    return row >= 0 && row < setting::count ? persisted[size_t(row)] : none;
}
// Member identity, switch semantics and numeric bounds have one schema owner.
// Inherited FOV retains its historical relative-to-base action in ModSettings::step.
inline bool stepSchema(ModSettings& settings,int row,int delta) {
    const auto& info=rowInfo(row);
    if (!info.editable()) return false;
    if (info.flag) { settings.*(info.flag)=!(settings.*(info.flag)); return true; }
    const auto& range=info.range;
    if (!range.count || range.inherit || !info.value) return false;
    settings.*(info.value)=std::clamp(settings.*(info.value)+delta*
        (range.actionStep ? range.actionStep : range.step),range.min,range.max);
    return true;
}
inline bool sameRow(int row, const ModSettings& a, const ModSettings& b) {
    const RowInfo& i = rowInfo(row);
    return !(i.value && a.*i.value != b.*i.value) && !(i.flag && a.*i.flag != b.*i.flag);
}
// Shared by interactive capture and INI normalization for active bindings. F6-F11 are the mod's fixed keys; F12
// is an ordinary key. The attack-side key is held while the attack button is pressed, so never a mouse button.
inline bool validSettingBinding(int row, int key) {
    return key >= 0 && key <= 255 && key != VK_LBUTTON && !(key >= VK_F6 && key <= VK_F11) &&
        !(row == setting::trackingKey && key > 0 && key < 8) &&
        !(row == setting::attackSideKey && key > 0 && !fp::attackSideKeyValid(key));
}
// A key row that takes its key from the game entirely: each key row but Turn item, which shares the game's
// right mouse button. Settings refuses a key of the game's own Controls for such a row.
inline bool wholeKeyRow(int row) {
    return rowInfo(row).kind == RowInfo::keyList && row != setting::rotateHeldKey;
}
inline void ModSettings::normalize() {
    if (!validSettingBinding(setting::trackingKey, trackingKey)) trackingKey = 0;
    if (!validSettingBinding(setting::rotateHeldKey, rotateHeldKey)) rotateHeldKey = 0;
    if (!validSettingBinding(setting::kickKey, kickKey)) kickKey = 0;
    if (!validSettingBinding(setting::jumpKey, jumpKey)) jumpKey = 0;
    if (!validSettingBinding(setting::swapShoulderKey, swapShoulderKey)) swapShoulderKey = 0;
    if (!validSettingBinding(setting::diagnosticsKey, diagnosticsKey)) diagnosticsKey = 0;
    if (!validSettingBinding(setting::attackSideKey, attackSideKey)) attackSideKey = 0;
    if (!validSettingBinding(setting::slowMotionKey, slowMotionKey)) slowMotionKey = 0;
    // One key, one of the mod's actions (Settings refuses a taken key; an ini can hold anything): a later
    // duplicate in this order is unbound.
    int* const keys[] = {&rotateHeldKey, &kickKey, &jumpKey, &swapShoulderKey, &trackingKey, &diagnosticsKey,
                         &attackSideKey, &slowMotionKey};
    for (size_t i = 1; i < std::size(keys); ++i)
        for (size_t j = 0; j < i; ++j)
            if (*keys[i] && *keys[i] == *keys[j]) *keys[i] = 0;
    if (fpDefense != 1) fpDefense = 0;
    if (fpSwingSelection != 0) fpSwingSelection = 1;
    if (f6Cycle != 1) f6Cycle = 0;
    if (fpKnockdown != 0) fpKnockdown = 1;
    if (kickStyle != 1) kickStyle = 0;
    // One button, one of the mod's actions: a later duplicate in this order is unbound.
    int* const pads[] = {&padKick, &padJump, &padGuard, &padShoulder};
    for (size_t i = 0; i < std::size(pads); ++i) {
        if (*pads[i] < fp::padNone || *pads[i] >= fp::padButtonCount) *pads[i] = fp::padNone;
        for (size_t j = 0; j < i; ++j)
            if (*pads[i] && *pads[i] == *pads[j]) *pads[i] = fp::padNone;
    }
    const ModSettings defaults;
    for (int r = 0; r < setting::count; ++r) {
        const RowInfo& i = rowInfo(r);
        if (i.kind == RowInfo::number)
            step(r, 0);
        else if (i.kind == RowInfo::choice && i.range.count) {
            // An effect strength in percent; the old Subtle and Strong (1 and 2) are 50 and 100.
            int& v = this->*i.value;
            v = v == 1 ? 50 : v == 2 ? 100 : std::clamp(v, 0, 100);
        } else if (i.kind == RowInfo::choice && i.fromText != iniPadButton &&
                   (this->*i.value < 0 || this->*i.value > (r == setting::vrTurning ? 3 : 2)))
            this->*i.value = defaults.*i.value;
    }
    if (crouchMode != 2) crouchMode = 1;
}
inline bool ModSettings::operator==(const ModSettings& o) const {
    for (int r = 0; r < setting::count; ++r)
        if (!sameRow(r, *this, o)) return false;
    return true;
}
} // namespace panel
#include "settings_availability.h"
