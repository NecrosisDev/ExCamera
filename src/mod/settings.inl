// F8 settings: read and applied live, saved to first-person.ini.
// Part of first_person.cpp (one translation unit): included there, in order.
#include "../settings_model.h"
// The F8 settings live in the atomics the threads read; panel::ModSettings is their value as a whole, and
// panel::rowInfo says, per row, which field and which [section] key in first-person.ini. Reading, writing
// and comparing go through that table: a setting is described once.
// Revisions belong to settingsLock. Only the session worker writes INI rows;
// it snapshots one revision, releases the lock for disk I/O, then acknowledges
// that revision. An edit accepted during an old write remains pending.
// The Settings pane shows a symbol key ("/", ";") by the symbol of the player's keyboard layout.
static const bool keySymbolSourceSet = (panel::keySymbol = [](int key) -> wchar_t {
    const UINT symbol = MapVirtualKeyW(UINT(key), MAPVK_VK_TO_CHAR) & 0x7fffu; // the top bit marks a dead key
    return wchar_t(std::towupper(wchar_t(symbol)));
}, true);

static std::array<uint64_t, panel::setting::count> settingsRevision{}, savedSettingsRevision{};
static void queueFovSaveLocked() { ++settingsRevision[panel::setting::fov]; }
static void queueTpFovSaveLocked() { ++settingsRevision[panel::setting::tpFov]; }
// The mouse wheel in third person (window thread): Third person: Distance by the row's own step and range, wheel
// up closer. Published and queued as the FOV keys are; the session worker saves it.
static void wheelTpDistance(int wheelDelta) {
    static int carry = 0; // window thread only: part of a notch from a fine-stepped wheel
    const panel::SettingRange& range = panel::rowInfo(panel::setting::tpDistance).range;
    SettingsGuard guard;
    const int was = tpDistance.load();
    const int next = fp::wheelDistanceStep(was, wheelDelta, carry, range.min, range.max,
                                           range.actionStep ? range.actionStep : range.step);
    if (next != was) {
        tpDistance = next;
        ++settingsRevision[panel::setting::tpDistance];
    }
}
static bool settingsSavePendingLocked() {
    return settingsRevision != savedSettingsRevision;
}
static bool settingsSavePending() {
    SettingsGuard guard;
    return settingsSavePendingLocked();
}
// Which optional features this session lacks (the game build withheld or changed their code) or switched off
// after a fault, for the Settings rows that depend on them (panel::rowCapability). Flags the hooks already keep.
static void rowCapabilities(unsigned& unavailable, unsigned& faulted) {
    unavailable = faulted = 0;
    if (!nodeMoveHooked.load() || !nodeRemoveHooked.load() || !layout.optionalGroupAvailable("fingerBones")) unavailable |= panel::capFingers;
    if (trackedBoneFault.load() || skinMergeFault.load()) faulted |= panel::capFingers;
    if (!roomViewHooked.load()) unavailable |= panel::capFarRooms;
    if (!texrep::hooked.load()) unavailable |= panel::capTextures;
    // The screen effects: the hook, then what every effect needs (the OpenGL entry points, the frame copies; a
    // draw that faulted), then each effect's own shaders. A failed build stays failed until the game restarts;
    // the frame copies are retried a few times, and their flag clears when a frame draws again.
    const unsigned effects = viewEffectsUnavailable.load(std::memory_order_relaxed);
    if (effects & viewHookMissing) unavailable |= panel::capViewEffects | panel::capWoundDraw;
    if (effects & (viewFaulted | viewApiMissing | viewTargetsFailed)) faulted |= panel::capViewEffects | panel::capWoundDraw;
    if (effects & (viewAoFailed | viewCompositeFailed)) faulted |= panel::capAmbientOcclusion;
    if (effects & (viewDofFailed | viewDofCompositeFailed)) faulted |= panel::capFocusBlur;
    if (effects & viewFinishFailed) faulted |= panel::capFinish | panel::capWoundDraw;
    if (effects & viewWoundsFailed) faulted |= panel::capWoundDraw;
    // Smooth light: its own glShaderSource hook, put in once from the effects hook's first frame. So it is
    // missing where that hook is, and off after an error when its one attempt did not take, or when the effects
    // faulted before a frame ever made the attempt. Nothing else of the effects' touches it.
    const bool smoothTried = lightSmoothingHooked.load(std::memory_order_relaxed);
    if (effects & viewHookMissing) unavailable |= panel::capLightSmoothing;
    if (smoothTried ? originalShaderSource == nullptr : (effects & viewFaulted) != 0) faulted |= panel::capLightSmoothing;
    if (!originalBodyDamage && !originalPhysicalImpact) unavailable |= panel::capWounds;
    if (!bladeReady.load()) unavailable |= panel::capBlades;
    if (bladeFault.load()) faulted |= panel::capBlades;
    if (!layout.optionalGroupAvailable("kick")) unavailable |= panel::capKick | panel::capJump;
    if (!layout.optionalGroupAvailable("jump")) unavailable |= panel::capJump;
    if (motionKickFault.load()) faulted |= panel::capKick;
    if (!kickDriveReady.load()) unavailable |= panel::capAnimatedKick;
    if (kickDriveFault.load()) faulted |= panel::capAnimatedKick;
    if (motionJumpFault.load()) faulted |= panel::capJump;
    if (!slowMotionReady.load()) unavailable |= panel::capSlowMotion;
    const int defense = manualDefenseAvailability.load(); // 0 not decided yet, 1 ready, 5 changed after its hooks
    if (defense == 5) faulted |= panel::capManualDefense;
    else if (defense > 1) unavailable |= panel::capManualDefense;
}
static panel::ModSettings readLiveSettings() { // caller holds settingsLock
    panel::ModSettings s;
    s.fov = selectedFov.load();
    s.sensitivity = static_cast<int>(std::lround(sensitivity.load() / 0.0025f * 100.f));
    s.invertY = invertY.load();
    s.indicator = aimIndicator.load();
    // View effects keep a 0..1 strength (view_effects.inl); these rows store it as before.
    s.ambientOcclusion = int(std::lround(ambientOcclusion.load() * 100.f)); // percent, as the sliders store it
    s.depthOfField = int(std::lround(depthOfField.load() * 100.f));
    s.edgeSmoothing = edgeSmoothing.load() > 0.f;
    s.helmetVisor = helmetVisor.load() > 0.f;
    s.playerGhost = playerGhost.load() > 0.f;
    s.fingerPoses = fingerPoses.load() != 0;
    s.fingerPosesOthers = fingerPosesOthers.load() != 0;
    s.conditionEffects = conditionEffects.load() > 0.f;
    s.heldDetail = int(std::lround(heldDetail.load() * 100.f));
    s.armourDetail = int(std::lround(armourDetail.load() * 100.f));
    s.objectDetail = int(std::lround(objectDetail.load() * 100.f));
    s.drawDistance = drawDistanceM.load();
    s.objectLights = objectLightCap.load();
    s.woundMarks = woundMarks.load() > 0.f;
    s.woundDebug = woundDebug.load(std::memory_order_relaxed);
    s.lightSmoothing = lightSmoothing.load();
    s.textureReplacements = textureReplacements.load();
    s.farRooms = farRooms.load();
    s.f6Cycle = f6Cycle.load();
    s.fpKnockdown = fpKnockdown.load();
    s.kickStyle = kickStyle.load();
    s.parryDirection = parryDirectionMode.load();
    s.threatMarkers = threatMode.load();
    s.threatOpacity = threatOpacity.load();
    s.padKick = padKickButton.load();
    s.padJump = padJumpButton.load();
    s.padGuard = padGuardButton.load();
    s.padShoulder = padShoulderButton.load();
    s.hitReaction = hitReactionPercent.load();
    s.sprintFov = sprintFovSetting.load();
    s.idleBreathing = idleBreathing.load();
    s.rawMouse = rawMouse;
    s.rawMouseFallback = rawMouse && !rawWanted.load();
    s.hideHelmet = helmetMode.load() == fp::HelmetMode::hide;
    s.flickCatchup = flickCatchup.load();
    s.tpDistance = tpDistance.load();
    s.tpShoulder = tpShoulder.load();
    s.tpHeight = tpHeight.load();
    s.tpTight = tpTight.load();
    s.tpCombat = tpCombat.load();
    s.tpFov = tpFov.load();
    s.vrIpd = vrIpdMm.load();
    s.vrScale = vrUnitsPerMetre.load();
    s.vrRenderMode = vrRenderMode.load();
    s.vrHands = vrHandsDrawn.load();
    s.vrPosture = vrPosture.load();
    s.vrHeadset = vrHeadset.load();
    s.vrTurning = vrTurning.load();
    s.vrEffects = vrEffects.load();
    s.vrGripAngle = vrGripAngle.load();
    s.vrHaptics = vrHapticPercent.load();
    s.vrPanelWidth = vrPanelWidthCm.load();
    s.vrPanelDistance = vrPanelDistanceCm.load();
    s.vrComfort = vrComfort.load();
    s.vrBody = vrBodyHandsOnly.load();
    s.vrHeight = vrHeightCm.load();
    s.vrGripSlide = vrGripSlideCm.load();
    s.vrKick = vrKick.load();
    s.vrJump = vrJump.load();
    s.vrWeaponWeight = vrWeaponWeight.load();
    s.vrTeleport = vrTeleport.load();
    s.vrHandPanel = vrHandPanel.load();
    s.vrPouch = vrPouch.load();
    s.vrFingerBones = vrFingerBones.load();
    s.vrWeapons = vrWeapons.load();
    s.vrMainHand = vrMainHand.load();
    s.vrMirror = vrMirrorLeft.load();
    s.vrTitleMenu = vrTitleMenu.load();
    s.vrGrabTurn = vrGrabTurn.load();
    s.vrEyeScale = vrEyeScalePercent.load();
    s.tpLag = tpLag.load();
    s.tpDown = tpDown.load();
    s.tpLookFollow = tpLookFollow.load();
    s.tpCombatAimFree = tpCombatAimFree.load();
    s.attackCue = attackCue.load();
    s.bladeDrag = bladeDrag.load();
    s.stabSink = stabSink.load();
    s.bladeGainPercent = bladeGainPercent.load();
    s.cueSize = cueSize.load();
    s.cueOpacity = cueOpacity.load();
    s.cueThrust = cueThrust.load();
    s.fpDefense = fpManualGuard.load();
    s.fpSwingSelection = fpSwingSelection.load();
    s.manualDefenseAvailable = manualDefenseReady.load();
    rowCapabilities(s.unavailable, s.faulted);
    s.scriptRuntimeAvailable = scriptRuntime() != nullptr;
    s.headsetLive = stereoLive.load(); // wounds.inl: the hit reaction is 0 while this is set
    s.crouchMode = crouchMode.load();
    s.rotateHeldKey = rotateHeldKey.load();
    s.kickKey = kickKey.load();
    s.jumpKey = jumpKey.load();
    s.swapShoulderKey = swapShoulderKey.load();
    s.diagnosticsKey = diagnosticsKey.load();
    s.attackSideKey = attackSideKey.load();
    s.slowMotionKey = slowMotionKey.load();
    s.slowMotionOnKill = slowMotionOnKill.load();
    s.parryDeadZone = parryDragDeadZone.load();
    s.tracking = trackingEnabled.load();
    s.trackingKey = trackingRecenterKey.load();
    s.trackingStatus = static_cast<int>(trackingReceiver.status());
    if (s.trackingStatus == 2) {
        const auto sample = trackingReceiver.snapshot();
        const auto now = GetTickCount64();
        if (!sample.valid || now < sample.received || now - sample.received > fp::trackingStaleMs)
            s.trackingStatus = 1;
    }
    return s;
}
static panel::ModSettings currentSettings() { // a coherent display snapshot (any thread)
    SettingsGuard guard;
    return readLiveSettings();
}
static void writeLiveSettings(const panel::ModSettings& requested) {
    auto s = requested;
    s.normalize(); // also enforced for bulk/internal callers, not just UI and INI loading
    const bool policyChanged = fpManualGuard.load() != s.fpDefense || tpManualGuard.load() != s.fpDefense ||
                               rotateHeldKey.load() != s.rotateHeldKey ||
                               crouchMode.load() != s.crouchMode ||
                               fpSwingSelection.load() != s.fpSwingSelection ||
                               tpSwingSelection.load() != s.fpSwingSelection;
    fpManualGuard = s.fpDefense;
    tpManualGuard = s.fpDefense; // third person follows the first-person choice
    fpSwingSelection = s.fpSwingSelection;
    tpSwingSelection = s.fpSwingSelection;
    selectedFov.store(s.fov);
    sensitivity = 0.0025f * static_cast<float>(s.sensitivity) / 100.f;
    invertY = s.invertY;
    aimIndicator = s.indicator;
    ambientOcclusion = effectStrength(s.ambientOcclusion);
    depthOfField = effectStrength(s.depthOfField);
    edgeSmoothing = s.edgeSmoothing ? 0.5f : 0.f; // on/off rows: on is the old look, 0.5
    helmetVisor = s.helmetVisor ? 0.5f : 0.f;
    playerGhost = s.playerGhost ? 0.5f : 0.f;
    fingerPoses = s.fingerPoses ? 1 : 0;
    fingerPosesOthers = s.fingerPosesOthers ? 1 : 0;
    conditionEffects = s.conditionEffects ? 0.5f : 0.f;
    heldDetail = effectStrength(s.heldDetail);
    armourDetail = effectStrength(s.armourDetail);
    objectDetail = effectStrength(s.objectDetail);
    drawDistanceM = s.drawDistance;
    objectLightCap = s.objectLights;
    woundMarks = s.woundMarks ? 1.f : 0.f;
    woundDebug.store(s.woundDebug, std::memory_order_relaxed);
    lightSmoothing = s.lightSmoothing;
    textureReplacements = s.textureReplacements;
    farRooms = s.farRooms;
    f6Cycle = s.f6Cycle;
    fpKnockdown = s.fpKnockdown;
    kickStyle = s.kickStyle;
    parryDirectionMode = fp::parryAutomatic;
    threatMode = s.threatMarkers;
    threatOpacity = s.threatOpacity;
    padKickButton = s.padKick;
    padJumpButton = s.padJump;
    padGuardButton = s.padGuard;
    padShoulderButton = s.padShoulder;
    hitReactionPercent = s.hitReaction;
    sprintFovSetting = s.sprintFov;
    idleBreathing = s.idleBreathing;
    if (rawMouse != s.rawMouse) rawWanted = s.rawMouse;
    rawMouse = s.rawMouse;
    helmetMode = s.hideHelmet ? fp::HelmetMode::hide : fp::HelmetMode::show;
    idleCrosshairAlways = s.indicator == 2; // both follow Aim indicator: Always
    aimMarker = s.indicator == 2;
    flickCatchup = s.flickCatchup;
    tpDistance = s.tpDistance;
    tpShoulder = s.tpShoulder;
    tpHeight = s.tpHeight;
    tpTight = s.tpTight;
    tpCombat = s.tpCombat;
    tpFov = s.tpFov;
    tpLag = s.tpLag;
    vrIpdMm = s.vrIpd;
    vrUnitsPerMetre = s.vrScale;
    vrRenderMode = s.vrRenderMode;
    vrHandsDrawn = s.vrHands;
    vrPosture = s.vrPosture;
    if (!vrHeadset.exchange(s.vrHeadset) && s.vrHeadset) ++stereoRetryAsked; // Off to On: the VR build looks for the headset again at once
    vrTurning = s.vrTurning;
    vrEffects = s.vrEffects;
    vrGripAngle = s.vrGripAngle;
    vrHapticPercent = s.vrHaptics;
    vrPanelWidthCm = s.vrPanelWidth;
    vrPanelDistanceCm = s.vrPanelDistance;
    vrComfort = s.vrComfort;
    vrBodyHandsOnly = s.vrBody;
    vrHeightCm = s.vrHeight;
    vrGripSlideCm = s.vrGripSlide;
    vrKick = s.vrKick;
    vrJump = s.vrJump;
    vrWeaponWeight = s.vrWeaponWeight;
    vrTeleport = s.vrTeleport;
    vrHandPanel = s.vrHandPanel;
    vrPouch = s.vrPouch;
    vrFingerBones = s.vrFingerBones;
    vrWeapons = s.vrWeapons;
    vrMainHand = s.vrMainHand;
    vrMirrorLeft = s.vrMirror;
    vrTitleMenu = s.vrTitleMenu;
    vrGrabTurn = s.vrGrabTurn;
    vrEyeScalePercent = s.vrEyeScale;
    tpDown = s.tpDown;
    tpLookFollow = s.tpLookFollow;
    tpCombatAimFree = s.tpCombatAimFree;
    attackCue = s.attackCue;
    bladeDrag = s.bladeDrag;
    stabSink = s.stabSink;
    bladeGainPercent = s.bladeGainPercent;
    cueSize = s.cueSize;
    cueOpacity = s.cueOpacity;
    cueThrust = s.cueThrust;
    crouchMode = s.crouchMode;
    rotateHeldKey = s.rotateHeldKey;
    kickKey = s.kickKey;
    jumpKey = s.jumpKey;
    swapShoulderKey = s.swapShoulderKey;
    diagnosticsKey = s.diagnosticsKey;
    attackSideKey = s.attackSideKey;
    slowMotionKey = s.slowMotionKey;
    slowMotionOnKill = s.slowMotionOnKill;
    parryDragDeadZone = s.parryDeadZone;
    if (trackingEnabled.exchange(s.tracking) != s.tracking) {
        trackingAcceptAfter = GetTickCount64();
        ++trackingReset;
    }
    trackingRecenterKey = s.trackingKey;
    if (policyChanged) inputOwner.policyChanged();
}
static void makeLive(const panel::ModSettings& s) {
    SettingsGuard guard;
    writeLiveSettings(s);
}
// first-person.ini -> settings: a missing key, or a word the row does not know, keeps the default.
static panel::ModSettings readSettings(const wchar_t* path) {
    panel::ModSettings s;
    for (int r = 0; r < panel::setting::count; ++r) {
        const panel::RowInfo& i = panel::rowInfo(r);
        if (!i.key) continue;
        wchar_t text[64];
        GetPrivateProfileStringW(i.section, i.key, L"", text, 64, path);
        if (!text[0]) continue;
        int v = panel::badText;
        if (i.fromText)
            v = i.fromText(text);
        else {
            wchar_t* end = nullptr;
            const long n = wcstol(text, &end, 10);
            const bool parsed = end != text;
            while (end && (*end == L' ' || *end == L'\t')) ++end;
            if (parsed && end && !*end) v = static_cast<int>(n);
        }
        if (v == panel::badText) continue;
        if (i.value)
            s.*i.value = v;
        else if (i.flag)
            s.*i.flag = v != 0;
    }
    {
        wchar_t origin[160]{};
        GetPrivateProfileStringW(L"VR", L"RecenterOrigin", L"", origin, 160, path);
        float o[7]{};
        if (origin[0] && swscanf_s(origin, L"%f,%f,%f,%f,%f,%f,%f", &o[0], &o[1], &o[2], &o[3], &o[4], &o[5], &o[6]) == 7) {
            // A hand-edited or damaged line can hold nan/inf or a zero rotation, which the XR runtime rejects as an
            // invalid pose. Keep only finite values with a usable rotation, normalised; otherwise forget the origin.
            bool finite = true;
            for (const float v : o) finite = finite && std::isfinite(v);
            const float length = finite ? std::sqrt(o[3] * o[3] + o[4] * o[4] + o[5] * o[5] + o[6] * o[6]) : 0.0f;
            if (finite && std::isfinite(length) && length > 0.5f && length < 2.0f) {
                for (int k = 3; k < 7; ++k) o[k] /= length;
                memcpy(vrRecenterOrigin, o, sizeof o);
                vrRecenterOriginValid = true;
            }
        }
    }
    wchar_t indicatorText[24]{};
    GetPrivateProfileStringW(L"View", L"AimIndicator", L"", indicatorText, 24, path);
    if (!indicatorText[0]) {
        wchar_t legacy[24]{};
        GetPrivateProfileStringW(L"View", L"IdleCrosshair", L"", legacy, 24, path);
        s.indicator = panel::iniIs(legacy, L"always") ? 2 :
                      GetPrivateProfileIntW(L"Input", L"AimMarker", 1, path) ? 1 : 0;
    }
    // Prefer the FP policy when a legacy profile split the views; use TP only if FP is absent.
    for (const auto key : {L"Defense", L"SwingSelection"}) {
        wchar_t value[32]{};
        GetPrivateProfileStringW(L"FirstPerson", key, L"", value, 32, path);
        if (value[0]) continue;
        GetPrivateProfileStringW(L"ThirdPerson", key, L"", value, 32, path);
        if (!value[0]) continue;
        if (key[0] == L'D') s.fpDefense = fp::defenseModeFromText(value);
        else s.fpSwingSelection = panel::iniSwingSelection(value);
    }
    s.normalize();
    return s;
}
static void loadSettings(const wchar_t* path) {
    makeLive(readSettings(path));
}
// Safe start: the launcher kept the player's file as a backup and left one holding only [Safe] Reset=1.
// Every row takes its built-in default and is queued, so this worker writes the whole file out as usual;
// the marker goes now. Should the game stop before the rows are written, the file still reads as defaults.
static void applySafeReset(const wchar_t* path) {
    makeLive(panel::ModSettings{});
    {
        SettingsGuard guard;
        for (int r = 0; r < panel::setting::count; ++r)
            if (panel::rowInfo(r).key) ++settingsRevision[r];
    }
    WritePrivateProfileStringW(L"Safe", nullptr, nullptr, path);
}
static bool saveSetting(const wchar_t* section, const wchar_t* key, const wchar_t* value) {
    return settingsPath[0] && WritePrivateProfileStringW(section, key, value, settingsPath);
}
static bool saveRow(int r, const panel::ModSettings& s) {
    const panel::RowInfo& i = panel::rowInfo(r);
    if (!i.key) return true;
    const int v = i.value ? s.*i.value : (i.flag && s.*i.flag ? 1 : 0);
    if (i.toText) return saveSetting(i.section, i.key, i.toText(v));
    wchar_t t[16];
    swprintf_s(t, L"%d", v);
    return saveSetting(i.section, i.key, t);
}
// Caller owns settingsLock. Publish accepted state immediately; never perform
// disk I/O or wait for the session worker from a settings callback.
static bool commitSettings(const panel::ModSettings& s, const panel::ModSettings& was) {
    writeLiveSettings(s);
    for (int r = 0; r < panel::setting::count; ++r)
        if (panel::rowInfo(r).key && !panel::sameRow(r, s, was)) ++settingsRevision[r];
    return !settingsSavePendingLocked();
}
// Session worker only: the one persistence owner, including shutdown flushes.
// Never call this from Apply or from a second background writer.
// Returns whether a write was tried and how it went: 0 nothing to save, 1 written, -1 the write failed (the
// row stays queued).
static int persistSettingsRow(unsigned row) {
    panel::ModSettings snapshot;
    uint64_t revision;
    {
        SettingsGuard guard;
        revision = settingsRevision[row];
        if (revision == savedSettingsRevision[row]) return 0;
        snapshot = readLiveSettings();
    }
    const bool written = saveRow(static_cast<int>(row), snapshot); // no runtime lock across disk I/O
    if (written) {
        SettingsGuard guard;
        savedSettingsRevision[row] = revision; // not the potentially newer live revision
        if (row == panel::setting::fov) persistedFov = snapshot.fov;
    }
    return written ? 1 : -1;
}
// Session worker only. Writes that keep failing (a read-only folder, a file another program holds) would leave
// every edit unsaved without a word: after settingsSaveFailureMs of nothing but failures the player is told,
// once, and not again until a write has succeeded.
constexpr ULONGLONG settingsSaveFailureMs = 3000;
static void noteSettingsWrite(int result) {
    static ULONGLONG failingSince = 0; // worker-owned
    static bool told = false;
    if (!result) return;
    if (result > 0) {
        failingSince = 0;
        told = false;
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (!failingSince) failingSince = (std::max)(now, 1ull);
    if (told || now - failingSince < settingsSaveFailureMs) return;
    told = true;
    modMessage(NoticeKind::warning,
               FP_SHOWN_NAME L" can't save your settings: first-person.ini is read-only or in use.");
}
static void persistSettingsRows(unsigned budget) {
    if (!settingsPath[0] || !budget) return;
    noteSettingsWrite(persistSettingsRow(panel::setting::fov)); // preserve prompt FOV hotkey persistence
    static unsigned next = 0; // worker-owned round-robin cursor
    unsigned attempted = 0;
    for (unsigned scanned = 0; scanned < panel::setting::count && attempted < budget; ++scanned) {
        const unsigned row = next;
        next = (next + 1) % panel::setting::count;
        if (row == panel::setting::fov) continue;
        {
            SettingsGuard guard;
            if (settingsRevision[row] == savedSettingsRevision[row]) continue;
        }
        ++attempted;
        noteSettingsWrite(persistSettingsRow(row));
    }
}
static void acceptVrQuickSaves() {
    const unsigned rows = vrQuickSaves.exchange(0, std::memory_order_acq_rel);
    if (!rows) return;
    static constexpr std::pair<unsigned, int> map[] = {
        {vrQuickPosture, panel::setting::vrPosture}, {vrQuickTurning, panel::setting::vrTurning},
        {vrQuickHands, panel::setting::vrHands},     {vrQuickBody, panel::setting::vrBody},
        {vrQuickComfort, panel::setting::vrComfort}, {vrQuickHaptics, panel::setting::vrHaptics},
    };
    SettingsGuard guard;
    for (const auto& [bit, row] : map)
        if (rows & bit) ++settingsRevision[row];
}
static void flushSettings() {
    acceptVrQuickSaves();
    persistSettingsRows(panel::setting::count);
}
// The swap-shoulder key: Third person: shoulder negated and published like an Apply, so its revision is
// queued and the session worker saves it. The camera slides across (fp::shoulderSlide).
static void swapShoulder() {
    SettingsGuard guard;
    const auto live = readLiveSettings();
    auto swapped = live;
    swapped.tpShoulder = -live.tpShoulder;
    commitSettings(swapped, live);
}
// The diagnostics key: off -> neon wound marks -> blood diagnostics (what each blood test decided, as colours) ->
// off. The neon step is the Wound debug row's own value, published like an Apply so the row shows it and the
// session worker saves it; the blood diagnostics are this session's only. Returns the new step: 0, 1 or 2.
static int cycleDiagnostics() {
    SettingsGuard guard;
    const auto live = readLiveSettings();
    const bool wasDiag = bloodDiagnose.load(std::memory_order_relaxed);
    const bool neon = !live.woundDebug && !wasDiag, diag = live.woundDebug && !wasDiag;
    bloodDiagnose.store(diag, std::memory_order_relaxed);
    auto next = live;
    next.woundDebug = neon;
    commitSettings(next, live);
    return neon ? 1 : diag ? 2 : 0;
}
// Native Apply owns a draft. Merge only edited rows into the latest state so a
// menu opened before a FOV key or raw-input fallback cannot overwrite that work.
static void commitSettingsDraft(const panel::ModSettings& initial, const panel::ModSettings& draft) {
    SettingsGuard guard;
    const auto live = readLiveSettings();
    auto merged = live;
    for (int row = 0; row < panel::setting::count; ++row) {
        if (panel::sameRow(row, initial, draft)) continue;
        const auto& info = panel::rowInfo(row);
        if (!info.key) continue;
        if (info.value) merged.*info.value = draft.*info.value;
        if (info.flag) merged.*info.flag = draft.*info.flag;
    }
    merged.normalize();
    commitSettings(merged, live);
    // Registration remains asynchronous on its existing worker. GUI maintenance
    // must never wait for that worker while it owns the native Settings task.
}

