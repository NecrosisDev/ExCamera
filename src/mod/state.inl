// Shared state: the resolved game layout, settings, the status file, notices, faults, input release, drag queries.
// Part of first_person.cpp (one translation unit): included there, in order.
#include "../input_ownership.h"
// Threads. Each hook runs on whichever game thread calls the function it replaces. By role (several roles
// may share one OS thread; the status file's nav_thread, swap_thread and sector_thread say which):
// - render thread: swap (once a frame), cursorPosition, the picks, sectorUpdate, the view features;
// - camera: nav (the replaced sampler; navThread), the game's frame logic;
// - physics: poseBuilder, partSettle;
// - input: input (polling), behavior and its cursorAim/explore/combatStep (the player's behaviour tick);
// - window thread: windowProc (keys, mouse, focus);
// - this mod's worker: runSession (activation, F7/F6, notices, the status file, the hook health check);
// - native GUI maintenance: native settings create/update/retirement on the game GUI owner.
// Values one thread writes and others read are atomics or Interlocked, or sit behind a lock below; the
// rest is used by one thread (most of it says which in its comment).
// Reviewed nested acquisitions (SRW, never recursive):
// cameraLock -> aimLock; aimLock -> rawLock, worldPointerLock
// cameraLock -> reticleLock, hideLock, reachHeadLock, crouchLock, heldThrowLock, rawLock
// cameraLock or settingsLock -> TrackingUdp's sample lock (copy-only leaf).
// worldPointerLock and handNamesLock are leaf publication locks: no nested locks or native calls.
// reachHeadLock, crouchLock and guardLock only copy publications; no other lock or native call is entered under them.
// cursorHoldLock serializes pointer-hold edges; it may take reticleLock,
// heldThrowLock and rawLock through offset/input retirement, never cameraLock.
// heldThrowLock owns gesture/ticket cancellation and the final staged history delta. Native queue,
// release, integration and destruction calls run after releasing it; it takes no other mod lock.
// settingsLock serializes UI actions, FOV keys and persistence acknowledgements. Apart from the
// tracking sample copy, it does not nest these locks; raw registration and waits occur after release.
// cueWglLock serializes core WGL binding/deletion and scoped deletion borrows; it may take cueLock.
// Same-thread WGL nesting uses cueWglDepth rather than recursively acquiring the SRW lock.
// cueLock owns resources and retirement; it never takes game-state locks or cueWglLock.
// Native WGL calls run after releasing cueLock. cueGlDepth rejects WGL reentry from our GL work.
// cameraLock (CameraGuard) guards camera publication, saved stock values and restoration, including
// the reviewed native sampler/math calls. Retirement polling releases owner locks before sleeping:
// awaitRestore uses TryAcquire for its snapshot, and pose/cue waits run outside cameraLock.
// The session worker drains native hook suspension debt before cancellation or callback-retirement waits.
static uintptr_t base;
// Where each game target is in this game build (game_layout.h). Until activation resolves it, the
// source build's addresses, which the offline suites' fake memory is laid out by.
static fp::Layout layout;
// File-image admission finishes before hooks are created. This report is immutable during a session.
static fp::ContractReport nativeContracts;
static bool manualDefenseFieldMismatch = false;
static uintptr_t optionalGameAt(fp::sig::Target t) { return layout.rva[t] ? base + layout.rva[t] : 0; }
static uintptr_t gameAt(fp::sig::Target t) {
    return base + layout.rva[t];
}
// Calls into the hooks every game tick reaches (fp::HookHealth): the live check that they work.
static std::atomic<uint32_t> healthHits[fp::healthHooks]{};
// Only the worker decides the verdict. Counters remain enabled through menus,
// paused clocks and interrupted windows, and reopen before any hook is re-armed.
static std::atomic<bool> healthRecording{true};
static void healthHit(fp::HealthHook h) {
    if (healthRecording.load(std::memory_order_relaxed))
        healthHits[static_cast<unsigned>(h)].fetch_add(1, std::memory_order_relaxed);
}
static HMODULE module;
using Nav = uintptr_t (*)(void*, float);
static Nav originalNav;
static uintptr_t nav(void*, float);
static volatile LONG stopping = 0, restored = 0;
static volatile LONG pendingRestore = 0;
// Admitted viewport presentations finish their sampled projections before hook removal.
static volatile LONG renderScopesInFlight = 0;
static volatile LONG active = 0;
static volatile LONG protectionFailure = 0;
static uintptr_t savedCamera = 0, savedView = 0, savedController = 0;
// Gameplay identity when the saved frame was committed: controlled root and scene.
static uintptr_t savedRoot = 0, savedScene = 0;
// Parked: first person released the camera because gameplay was
// left (title screen, death-screen EXIT). Hooks stay armed; nav re-attaches once
// parkStep allows. Guarded by cameraLock.
// live parks too (no-menu swaps, bad head frames); repeated live parks
// in one gameplay back off (fp::recordLivePark) instead of stopping.
struct Park {
    bool active = false, unverified = false, left = false, rearmPending = false;
    uintptr_t root = 0, scene = 0;
    unsigned stable = 0;
    fp::LiveParks recent{};
    ULONGLONG backoffUntil = 0;
};
static Park park;
// A released camera that may still be alive: restored if it is ever the current
// camera again with our values still in it (fov we wrote, near 1). cameraLock.
// root/scene: the gameplay it was released in; left latches once that gameplay
// is gone (a stop while it is still current cannot claim restoration).
// several records, so a second release
// in the same gameplay cannot silently drop the first; when all are taken by
// unresolved records of the current gameplay, restoration becomes unknown.
struct Retired {
    uintptr_t camera = 0, root = 0, scene = 0;
    bool left = false;
    float pose[12]{}, fov = 0, nearPlane = 0, writtenFov = 0, writtenNear = 1;
};
static constexpr unsigned retiredSlots = 4;
static Retired retired[retiredSlots];
static std::atomic<unsigned> parks{0}, rearms{0}, reclaims{0}, parkBackoffs{0};
// Diagnostics, incremented by the owning code paths: hook faults (a nonzero value is a regression signal,
// not a normal operating condition), and the inventory placement and held-pick counters the status file
// reports under "held".
static std::atomic<int> inventoryPlacementLastResult{0};
static std::atomic<unsigned> inventoryPlacementCancels{0};
static std::atomic<unsigned> cameraFaults{0}, swapFaults{0}, behaviorFaults{0},
    poseFaults{0}, windowFaults{0}, cursorFaults{0}, roomViewFaults{0}, nodeMoveFaults{0},
    inventoryPlacementAttempts{0},
    inventoryPlacementSuccesses{0}, inventoryPlacementFailures{0}, heldPickFailures{0};
// Faults that are the mod's (status mod_faults): raised inside this DLL's image (recordFault, session.inl) or
// counted at one of its hook boundaries below. faultCountedOurs: this thread's current exception is already
// in that count (recordFault runs first and clears it for each new exception), so none is counted twice.
static volatile LONG modFaults = 0;
static thread_local bool faultCountedOurs = false;
static void countModFault() {
    if (faultCountedOurs) return;
    faultCountedOurs = true;
    InterlockedIncrement(&modFaults);
}
// Count a fault while letting it propagate to the game's own handler.
static int countFaultAndContinue(std::atomic<unsigned>* counter) {
    if (counter) counter->fetch_add(1, std::memory_order_relaxed);
    countModFault();
    return EXCEPTION_CONTINUE_SEARCH;
}
// Count a fault this path contains; the caller takes its documented safe fallback.
static int countFaultAndHandle(std::atomic<unsigned>* counter) {
    if (counter) counter->fetch_add(1, std::memory_order_relaxed);
    countModFault();
    return EXCEPTION_EXECUTE_HANDLER;
}
// Bad head frames: nav thread, cameraLock. Mirrored for status.
static fp::HeadHold headHold;
static std::atomic<unsigned> heldFrames{0}, holds{0}, maxHold{0}, holdParks{0}, holdingNow{0};
static void publishHold() {
    heldFrames = headHold.heldFrames;
    holds = headHold.holds;
    maxHold = headHold.maxHold;
    holdParks = headHold.parks;
    holdingNow = headHold.run;
}
// F7 hold-to-stop: tick of the first key-down / key-up seen by the
// window procedure; the worker decides (fp::stopKeyStep). F6 re-arms after a clean stop.
static std::atomic<ULONGLONG> stopPress{0}, stopRelease{0};
static std::atomic<unsigned> stopTaps{0}, stopRearms{0};
static std::atomic<ULONGLONG> rearmedAt{0}; // tick of the last F6 re-arm (fp::rearmF6Accepted)
static std::atomic<int> parkKind{0};        // fp::OwnerChange of the last park, 0 none.
static volatile LONG parkedNow = 0;
// Restoration uncertainty is sticky: pointer equality later is not lifetime proof.
static volatile LONG restorationUnknown = 0, cameraReady = 0;
static void markRestorationUnknown() { InterlockedExchange(&restorationUnknown, 1); }
static void releaseInput();
static volatile LONG nativeSettingsInFlight = 0, nativeSettingsThread = 0; // mod/panel.inl, read by mod/input.inl
static void swapShoulder(); // mod/settings.inl: the swap-shoulder key, through the settings revisions
static int cycleDiagnostics(); // mod/settings.inl: the diagnostics key, through the settings revisions
static bool gameplayOwnsPointer();
static float stockNear = 100;
static std::atomic<unsigned> samples{0};
static float lastCamera[12]{};
// Head origin in the camera's (global) frame, paired with lastCamera: the
// start of the native line of sight (0x246610 uses the head part).
static float lastHeadGlobal[3]{};
// Grab reach uses the head origin (not the eye setback). Picking may run apart from nav and cannot
// recursively take cameraLock, so publish a coherent copy with a separate short-lived lock.
static SRWLOCK reachHeadLock = SRWLOCK_INIT;
static float reachHeadGlobal[3]{};
static void publishReachHead(const float* head) {
    AcquireSRWLockExclusive(&reachHeadLock);
    memcpy(reachHeadGlobal, head, sizeof reachHeadGlobal);
    ReleaseSRWLockExclusive(&reachHeadLock);
}
static void readReachHead(float* head) {
    AcquireSRWLockShared(&reachHeadLock);
    memcpy(head, reachHeadGlobal, sizeof reachHeadGlobal);
    ReleaseSRWLockShared(&reachHeadLock);
}
static SRWLOCK aimLock = SRWLOCK_INIT;
struct Aim {
    uintptr_t root = 0, head = 0;
    fp::InputStamp attentionStamp;
    float point[3]{}, origin[3]{}, anchor[3]{}, travel[3]{}, yaw = 0, pitch = 0, targetYaw = 0,
                                                             targetPitch = 0;
    float rayYaw = 0;
    bool rayValid = false;
    fp::SwingGesture swing;
    unsigned swingGeneration = 0, swingPolicy = 0;
    int swingView = -1;
    bool swingCombat = false;
    unsigned revision = 0;
    float entryYaw = 0.f; // aimLock: one spawn seed shared with the input owner
    float bodyYaw = 0.f;
    int coupledMode = -1;
    bool entryPending = false, bodyYawValid = false, cameraTurned = false;
    bool valid = false, travelValid = false, backstep = false;
};
static Aim aim;
// Optional external viewing input; never written into Aim or native physics.
static fp::TrackingUdp trackingReceiver;
static std::atomic<bool> trackingEnabled{false};
static std::atomic<int> trackingRecenterKey{0};
// The head-tracking receiver's neutral pose is taken again whenever this moves (camera.inl, TrackingView): the
// recenter key, head tracking switched, and every input release (releaseInput: Esc, a game window, lost focus).
static std::atomic<unsigned> trackingReset{0};
// The player's own recenter, and nothing else: the recenter key, the VR wrist menu's Recenter line and the long
// hold of a controller's menu button. Only this recentres the VR origin (xr_stereo.inl) and saves it; an input
// release moves trackingReset alone, so Esc, a game window or a lost focus leave the headset's origin as it was.
static std::atomic<unsigned> vrRecenterAsked{0};
// The player asked the VR build to look for the headset again now instead of waiting out its pause (xr_stereo.inl):
// the VR headset row turned from Off to On, or the recenter key pressed (counted apart from trackingReset, which
// also moves when input is released). Nothing else reads it.
static std::atomic<unsigned> stereoRetryAsked{0};
static std::atomic<ULONGLONG> trackingAcceptAfter{0};
static fp::TrackingView trackingView; // cameraLock
static bool trackingPresented = false; // cameraLock: includes loss/disable fade-out
static fp::TrackingSample readTrackingSample() { return trackingReceiver.snapshot(); }
static fp::TrackingSample (*trackingSnapshot)() = readTrackingSample;
static volatile LONG mouseCaptured = 0;
// The window moved or changed size while the pointer was captured: the capture is taken again without
// recentring the aim (updateAim). Any other loss of capture clears it.
static volatile LONG captureResized = 0;
// Unified cursor-free state: one atomic bitset replaces the three independent flags.
static constexpr unsigned cursorFreeBit = 1u << 0;
// Native Controls > Cursor Look toggles the free pointer in close view.
static constexpr unsigned rmbFreeBit = 1u << 1;
// Selected native panels own an automatic cursor-free state, independent of Cursor Look.
static constexpr unsigned windowFreeBit = 1u << 2;
static std::atomic<unsigned> cursorFreeMask{0};
// Crouch: the input thread polls the native duck key, the render thread publishes
// a request, and poseBuilder admits it only for the same eligible character.
static std::atomic<int> crouchMode{2};                      // 0 off, 1 hold, 2 toggle
static std::atomic<bool> duckKey{false}, crouchHeld{false}; // held is a status mirror
static std::atomic<unsigned> crouchTicks{0};
static constexpr unsigned duckKeyBit = 0x10;
// Run/Sprint (binding slot 5, left Shift by default) in the game's key word (docs/GAME-FIELDS-AUDIT.md section 7);
// the input thread publishes it with duckKey, the camera's Sprint widening reads it (fp::sprintingNow).
static constexpr unsigned runKeyBit = 0x20;
static std::atomic<bool> runKey{false};
struct CrouchRequest {
    uintptr_t root = 0, head = 0, scene = 0;
    int mode = 0;
    bool held = false;
};
static SRWLOCK crouchLock = SRWLOCK_INIT;
static CrouchRequest crouchRequest;
static bool crouchAppliesTo(uintptr_t root);
static bool cursorFreeBitSet(unsigned bit) {
    return (cursorFreeMask.load(std::memory_order_relaxed) & bit) != 0;
}
static void setCursorFreeBit(unsigned bit, bool on) {
    if (on) cursorFreeMask.fetch_or(bit, std::memory_order_relaxed);
    else cursorFreeMask.fetch_and(~bit, std::memory_order_relaxed);
}
static bool cursorFreeNow() {
    return cursorFreeMask.load(std::memory_order_relaxed) != 0;
}
// Settings (F8) or a game panel has the cursor. The shown cursor (Cursor Look) alone does not stop play.
static bool cursorBlocksPlay() { return !fp::aimOwnedWithCursor(cursorFreeMask.load(std::memory_order_relaxed), rmbFreeBit); }
static volatile LONG inputEnabled = 0;
static constexpr unsigned movementBits = 15u; // forward, left, back, right in the game's key word (0x49CDC0)
static unsigned nativeBinding(size_t index) {
    if (!base || index >= field::bindings::count) return 0;
    const size_t offset = index * field::bindings::stride;
    const uintptr_t entry = gameAt(fp::sig::movementKeys) + offset;
    // Native interaction reads a WORD; the other reviewed slots read DWORDs.
    return offset == field::bindings::interact ? *reinterpret_cast<const uint16_t*>(entry) : *reinterpret_cast<const uint32_t*>(entry);
}
static void movementKeys(unsigned* keys) {
    const unsigned fallback[4] = {'W', 'A', 'S', 'D'};
    for (unsigned i = 0; i < 4; ++i)
        keys[i] = base ? nativeBinding(i) : fallback[i];
}
static unsigned keyMask(WPARAM key) {
    unsigned keys[4];
    movementKeys(keys);
    return fp::movementKey(static_cast<unsigned>(key), keys);
}
// All actions polled by 0xAA080, including crouch/run/alternate attack.
// A mod-owned rotate binding must not also trigger its native action.
static unsigned actionMask(WPARAM key) {
    if (!base) return keyMask(key);
    const unsigned bits[7] = {1, 2, 4, 8, 0x10, 0x20, 0x80};
    unsigned mask = 0;
    for (unsigned i = 0; i < 7; ++i) {
        const unsigned bound = nativeBinding(i);
        if (bound && key == bound) mask |= bits[i];
    }
    return mask;
}
// The movement keys physically held now (the tests replace the keyboard).
static SHORT(WINAPI* keyState)(int) = GetAsyncKeyState;
static unsigned physicalMovement() {
    unsigned keys[4];
    movementKeys(keys);
    unsigned held = 0;
    for (unsigned k : keys)
        if (k > 0 && k < 256 && (keyState(static_cast<int>(k)) & 0x8000)) held |= fp::movementKey(k, keys);
    return held;
}
using InputOwner = fp::InputOwnership<field::bindings::count>;
static InputOwner inputOwner;
static std::atomic<float> sensitivity{
    0.0025f}; // [Input] SensitivityPercent; the F8 settings page changes it live
// Fixed value: the crosshair stays shown during an accepted swing.
static std::atomic<bool> hideSwingCrosshair{false};
// [View] IdleCrosshair=rmb|always: out of combat the crosshair shows only while Cursor Look frees the cursor.
static std::atomic<bool> idleCrosshairAlways{false};
static std::atomic<bool> woundDebug{false};
// The diagnostics key a second time: the blood passes paint what they tested instead of blood (see woundShader's
// diagnostics). Runtime only, never saved.
static std::atomic<bool> bloodDiagnose{false};
// Polish features & diagnostics state
static std::atomic<unsigned> trackedPlayerVerticesLeft{0}, trackedPlayerVerticesRight{0};
static std::atomic<int> trackedPlayerPoseLeft{0}, trackedPlayerPoseRight{0};
static std::atomic<bool> trackedPlayerGlovedLeft{false}, trackedPlayerGlovedRight{false};
static std::atomic<bool> trackedPlayerGrippedLeft{false}, trackedPlayerGrippedRight{false};
static std::atomic<bool> trackedPlayerFittedLeft{false}, trackedPlayerFittedRight{false};

static std::atomic<float> playerDamageFlash{0.f};
// A hit's view jolt (first person only). The hit's thread adds to the pending values (wounds.inl,
// fp::impactAdd); the camera hook takes them each frame into the shown values, which only it reads and writes
// (camera.inl, fp::impactTake), and outside first person discards both.
static std::atomic<float> cameraImpactPendingPitch{0.f}, cameraImpactPendingYaw{0.f}, cameraImpactPendingRoll{0.f};
static float cameraImpactPitch = 0.f, cameraImpactYaw = 0.f, cameraImpactRoll = 0.f; // camera hook only
constexpr float cameraImpactTurnLimit = 0.10f, cameraImpactRollLimit = 0.06f;
// [Camera] HitReaction: percent of those kicks a hit adds (wounds.inl), 0..100.
static std::atomic<int> hitReactionPercent{100};
// A headset session is live (xr_stereo.inl; never set in builds without OpenXR). Its anchor takes the camera's
// yaw, so a hit's kick would turn the headset's view: none are added while it is.
static std::atomic<bool> stereoLive{false};
// [Camera] SprintFovDegrees: how far first person widens while sprinting, 0..fp::sprintFovMax (0 off).
static std::atomic<int> sprintFovSetting{fp::sprintFovDefault};
// [Camera] IdleBreathing: the breathing bob and sway while standing still in first person.
static std::atomic<bool> idleBreathing{true};
static float sprintFovOffset = 0.f; // camera hook only (cameraLock)
// The sprint offset the camera drew its last frame with, for the aim's cursor maths (viewFovNow).
static std::atomic<float> sprintFovShown{0.f};
static float idleBreathePhase = 0.f;
static float idleBreatheWeight = 0.f;

static std::atomic<unsigned> activeWoundsCount{0};
static std::atomic<unsigned> activeDripsCount{0};
static std::atomic<float> activeWeaponBloodMax{0.f};
// [Input] AimMarker=1 shows the crosshair at the aim while the head catches up; FlickCatchup 0..100 (fp::flickGain).
static std::atomic<bool> aimMarker{true};
static std::atomic<int> flickCatchup{50};
// which view F6 shows while the mod owns the camera: 0 first person, 1 third person (F6 cycles
// first -> third -> the game's overhead). [ThirdPerson] Distance / Shoulder / Height in first-person.ini.
static std::atomic<int> viewMode{0}, tpDistance{250}, tpShoulder{40}, tpHeight{15};
// [Camera] F6Cycle: 0 first, third and the game's camera; 1 first and third, the game's camera on a held F6
// (fp::f6PressStep). f6HoldStart: the tick of a two-way press not yet decided (0 none), window procedure and
// worker.
static std::atomic<int> f6Cycle{0};
static std::atomic<ULONGLONG> f6HoldStart{0};
// The view a two-way hold left for the game's camera (0 first, 1 third, -1 none): F6's next toggle comes back
// in it (fp::f6RememberView, fp::f6ToggleView). Window procedure and worker.
static std::atomic<int> f6HeldView{-1};
// Every view change F6 made (fp::knockdownViewStep reads it as the player's choice), and [FirstPerson] Knockdown:
// 1 shows third person while knocked down in first person. The camera asks, the worker switches:
// knockdownViewRequest 1 to third person, 2 back to first, 0 nothing pending.
static std::atomic<unsigned> f6Presses{0};
static std::atomic<int> fpKnockdown{1}, knockdownViewRequest{0};
// Third person is the knockdown switch's doing, not the player's: set when the worker applies it, cleared by any
// F6 view change and by the switch back. While set, a new character or scene goes back to first person.
static std::atomic<bool> knockdownOwnsView{false};
// [VR] rows: eye separation in mm (0: the headset's own), game units per metre, render mode.
static std::atomic<uintptr_t> nativeSettingsFaultAt{0};
static std::atomic<unsigned> nativeSettingsDispatches{0}, nativeSettingsSteps{0}, nativeSettingsRefused{0};
static std::atomic<bool> nativeSettingsWidened{false}; // the Settings form carries the five-tab width
// root x, y, width, height; Graphics, Controls, Controller widths; frame scale in hundredths; UI scale.
static std::array<std::atomic<int>, 9> nativeSettingsFrames{};
static std::atomic<int> vrIpdMm{0}, vrUnitsPerMetre{100}, vrRenderMode{0}, vrHandsDrawn{0}, vrPosture{0}, vrHeadset{0}, vrTurning{1}, vrEffects{0}, vrGripAngle{0}, vrHapticPercent{100}, vrPanelWidthCm{120}, vrPanelDistanceCm{150}, vrComfort{0}, vrBodyHandsOnly{0}, vrTitleMenu{1}, vrPointer{1}, vrRecenterMemory{1}, vrWristMenu{1}, vrHaftGrip{1}, vrHeightCm{0}, vrGrabTurn{0}, vrFrameTime{0}, vrEyeScalePercent{100}, vrHandMesh{1}, vrTrackedGrab{1}, vrGripSlideCm{0}, vrKick{0}, vrFingerBones{0}, vrJump{1}, vrWeaponWeight{1}, vrTeleport{1}, vrHandPanel{1}, vrPouch{1}, vrWeapons{0}, vrMainHand{0}, vrMirrorLeft{0};
// ExanimaLua's runtime (ScriptRuntime.dll), optional. Fire, stone skin, the mend/burn/severed-limb marks, the
// hosted Settings tabs (and the VR hip pouch, which keeps its own lookup in xr_stereo.inl) read its exports and do
// nothing without it. It may load after this mod, so the session worker asks once a second until it is found
// (scriptRuntimeDetect); everything per frame reads the published handle (scriptRuntime), one atomic load. The
// module is pinned when found, so the handle and every export address taken from it stay valid for the process:
// once found it stays found.
static std::atomic<HMODULE> scriptRuntimeModule{nullptr};
static HMODULE scriptRuntime() { return scriptRuntimeModule.load(std::memory_order_acquire); }
// Any thread; the loader call is made only while the runtime has not been found yet.
static HMODULE scriptRuntimeDetect() {
    if (const HMODULE known = scriptRuntime()) return known;
    HMODULE found = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"ScriptRuntime.dll", &found) || !found) return nullptr;
    scriptRuntimeModule.store(found, std::memory_order_release);
    return found;
}
static std::atomic<bool> farRooms{true}; // view.inl: one more room through doorways
static std::atomic<int> drawDistanceM{60}, objectLightCap{4}; // the draw cutoff (m, 0 off); lights per mesh (6: the game's)
static std::atomic<int> fingerPoses{1}; // the held-item finger poses through the bones, every build
static std::atomic<int> fingerPosesOthers{1}; // the same for every character the world lists
// Always on, no row: the title in the headset, the pointer, the remembered recenter, the wrist menu, the haft grip, the
// game's hand mesh and the closing grab; the frame-time line stays off. Each keeps its switch for the emulation ini.
// The last recentred origin in the headset's room-fixed space: position, then quaternion x y z w. Written on
// recenter, read at start, kept in the settings ini beside the rows.
static float vrRecenterOrigin[7]{0, 0, 0, 0, 0, 0, 1};
static std::atomic<bool> vrRecenterOriginValid{false};
static bool saveSetting(const wchar_t* section, const wchar_t* key, const wchar_t* value);
// Hands only without hands would be nothing: that mode draws the mod hands as if the hands row were on.
inline bool trackedHandsWanted() { return vrHandsDrawn.load(std::memory_order_relaxed) || vrBodyHandsOnly.load(std::memory_order_relaxed); }
// Requested modes persist independently. The complete optional hook group must
// be admitted before either can become effective.
static std::atomic<int> fpManualGuard{0}, tpManualGuard{0};
// Parry direction & active RMB guard (active_guard.h): input steers (gx, gy), combatUpdate steps weight.
static std::atomic<int> parryDirectionMode{0}, parryDragPose{0}, parryDragDeadZone{40};
static std::atomic<bool> parryDragHeld{false};
static SRWLOCK activeGuardLock = SRWLOCK_INIT;
static fp::guard::State activeGuardState;
static std::atomic<unsigned> parryAssisted{0}, parryStrictMatches{0}, parryStrictRefusals{0}, activeGuardSteps{0};
static std::atomic<bool> manualDefenseReady{false};
struct GuardRequest {
    fp::InputStamp stamp;
    bool held = false;
};
// Native input publishes; native actor callbacks read. No native call under this lock.
static SRWLOCK guardLock = SRWLOCK_INIT;
static GuardRequest guardRequest;
static std::atomic<unsigned> guardDenied{0}, guardWithdrawals{0};
static bool ordinaryCombat(uintptr_t root, uintptr_t bh);
static bool manualCombat(uintptr_t root, uintptr_t bh);
static void combatInput(uintptr_t root, uintptr_t bh, bool owned, const InputOwner::Sample& sample);
static std::atomic<bool> tpTight{true};
// Combat framing (closer and centred while in combat mode), the third-person FOV (0 = as first person) and
// the third -> overhead blend (viewMode 2 = blending out, ends in the game's view).
static std::atomic<bool> tpCombat{true};
static std::atomic<int> tpFov{0};
// camera lag 0..100, hiding what stands between the
// camera and the player instead of pulling in (walls still pull in), and the knockdown follow.
static std::atomic<int> tpLag{40};
static std::atomic<bool> tpDown{true};
// [ThirdPerson] FollowLookAngle: looking down lifts and pulls the camera back, up brings it in (camera.inl).
static std::atomic<bool> tpLookFollow{true};
static std::atomic<ULONGLONG> tpBlendStart{0};
static float tpCombatK = 0.f; // swap shoulder / closer framing in tight spaces
static float tpFightK = 0.f;  // the game's combat mode eased, whatever Combat framing says (cameraLock)
// A TP hit belongs to the exact input geometry that the camera sampled. The
// input tick revision advances even without mouse motion, so it cannot serve
// as this cache key. sequence advances only when geometry or ownership changes.
// All request/sample members and the cached point are protected by aimLock.
struct TpAimRequest {
    uintptr_t root = 0, head = 0, sector = 0, worldScene = 0;
    uint32_t generation = 0;
    unsigned policy = 0;
    uint64_t sequence = 0;
    float yaw = 0, pitch = 0, x = 0, y = 0, fov = 0;
    int width = 0, height = 0;
    bool free = false, valid = false;
};
static bool sameTpAimGeometry(const TpAimRequest& a, const TpAimRequest& b) {
    return a.valid && b.valid && a.root == b.root && a.head == b.head && a.sector == b.sector &&
           a.worldScene == b.worldScene && a.generation == b.generation && a.policy == b.policy &&
           a.yaw == b.yaw && a.pitch == b.pitch && a.x == b.x && a.y == b.y && a.fov == b.fov &&
           a.width == b.width && a.height == b.height && a.free == b.free;
}
static bool sameTpAimRequest(const TpAimRequest& a, const TpAimRequest& b) {
    return a.sequence == b.sequence && sameTpAimGeometry(a, b);
}
static TpAimRequest tpAimRequest, tpAimSample;
static float tpAimLocal[3]{};
static bool tpAimSet = false;
static fp::ThirdPerson thirdPerson;          // cameraLock
static std::atomic<unsigned> tpPropPulls{0}; // frames a prop pulled the third-person camera in
// [ThirdPerson] CombatAim=free: in combat the crosshair moves inside a box, the view turns at its edge.
static std::atomic<bool> tpCombatAimFree{true};
// Third-person diagnostics for the status file: the eye's height above the character's reference position, and
// what the camera decided last frame (fp::ThirdPerson).
// Fixed value (fp::eyePoint): cm the viewpoint and the aim's origin sit behind the eyes. The camera is intentionally
// mounted at the head's center (16 cm setback) for clearance; visibility must be fixed with first-person-only head
// rendering, NOT by moving the camera.
static std::atomic<int> eyeSetback{16};
// The physics head's points in its own frame (status: where its middle is and how far its points reach), cm.
static std::atomic<float> headMid2{0}, headMid3{0}, headReach{0};
// Diagnostic (camera.inl noteCameraSectorOrigin; render-assumptions.md "Coordinate space of render positions"):
// camera frames checked, those whose head sector origin was nonzero, and the last nonzero origin (cm; each
// component its own atomic, so a reader may mix two frames' values).
static std::atomic<unsigned> cameraSectorOriginFrames{0}, cameraSectorOriginNonzero{0};
static std::atomic<float> cameraSectorOriginLastX{0}, cameraSectorOriginLastY{0}, cameraSectorOriginLastZ{0};
// Coalesced status demand, consumed only after the native callback's current
// head/scene/pose checks. No game pointer or readability result crosses samples.
static std::atomic<bool> headDiagnosticRequested{true};
static std::atomic<float> tpDrop{0}, tpCeilingRoom{-1}, tpLostHeight{0}, tpPivotPulled{0}, tpAllowed{0};
static std::atomic<bool> tpDownNow{false};
// The free combat crosshair: its offset from the window centre (px; aim thread writes, render thread reads) and
// whether it is in use.
static fp::AimBox tpAimBox; // aim thread
static std::atomic<float> tpAimX{0}, tpAimY{0};
// Fixed values: the aim oval's half extents (percent of the screen) and its edge softness.
static std::atomic<int> fpDeadzoneX{fp::fixedAimHalfExtent}, fpDeadzoneY{fp::fixedAimHalfExtent},
    tpDeadzoneX{fp::fixedAimHalfExtent}, tpDeadzoneY{fp::fixedAimHalfExtent};
static std::atomic<int> aimEdgeSoftness{fp::defaultAimEdgeSoftness};
// Message thread queues a one-shot click; the game input tick consumes it.
static std::atomic<unsigned> recenterClicks{0};
// When the controlled character went away (0 while there is one). Written by the worker's atTitle.
static std::atomic<ULONGLONG> noPlayerSince{0};
static std::atomic<int> fpSwingSelection{1}, tpSwingSelection{1}; // 1 mouse direction, 0 native facing; third follows first
static void releaseInteractionInput();
static std::atomic<bool> tpAimFree{false};
// Fixed values: head stabilisation and its roll, pitch and yaw strengths, percent.
static std::atomic<int> headSteadyRoll{fp::fixedHeadStabilization}, headSteadyPitch{fp::fixedHeadStabilization},
    headSteadyYaw{fp::fixedHeadStabilization};
static std::atomic<int> headSteady{fp::fixedHeadStabilization};
static std::atomic<bool> swinging{false}; // an ordinary attack the game accepted is under way (publishCue)
static std::atomic<unsigned> swingHides{0};
static std::atomic<unsigned> headRejects
    [8]{}; // why head frames were refused: no head, not the root's, mesh, non-finite, scale, scene, target, pose
static std::atomic<bool> rawWanted{
    false};                      // [Input] RawMouse; the worker registers / removes raw input to match
static HWND rawTarget = nullptr; // the window raw input is registered for (worker thread)
static std::atomic<bool> invertY{false};
static std::atomic<int> aimIndicator{1};
// [Input] RawMouse=1 opts into relative WM_INPUT counts (no pointer acceleration).
// Default off: the cursor-delta path is the accepted feel,
// and raw counts changed effective turn rate enough to upset head stabilization.
static bool rawMouse = false;
// [Input] AttackSideKey=<virtual-key code>, the Flip swing side row. Optional held binding that switches
// the ordinary attack side for presses made while it is held. 0 = unassigned.
static std::atomic<int> attackSideKey{0};
static std::atomic<unsigned> sideFlips{0};
// [View] AttackCue=1: the wind-up arc around the combat crosshair. CueSize/CueOpacity are percentages;
// CueThrust=1 draws thrusts below the crosshair.
static std::atomic<bool> attackCue{true}, cueThrust{true};
static std::atomic<bool> bladeDrag{true}, stabSink{true}; // blade.inl: the drawn edge cuts; a thrust sinks into a soft target
static std::atomic<int> bladeGainPercent{100};           // the gain on the draw velocity handed to the game's impact
static std::atomic<int> cueSize{100}, cueOpacity{100};
// Published on the behaviour tick (publishCue), read by the frame thread only through these.
static std::atomic<int> cueArcSide{0}, cueArcPhase{0};
static std::atomic<float> cueArcFill{0};
static std::atomic<unsigned long long> cueArcFade{0}, cueArcPublished{0};
static std::atomic<int> cueState{0};  // fp::OriginCue, published by behavior.
static std::atomic<int> cueOrigin{0}; // fp::CueSide before roll, from the swinging weapon's hand.
// Last hand resolution (diagnostic): slot, hand, expected hand, hand side, grip class.
static std::atomic<int> handSlot{-1}, handIndex{-1}, handExpected{-1}, handSideSeen{0}, handGrip{-1},
    handCount{-1};
// Hand mesh names are published together after native reads and sanitization finish.
struct HandNamesStatus {
    char names[2][16]{};
};
static SRWLOCK handNamesLock = SRWLOCK_INIT;
static HandNamesStatus handNamesStatus;
static void publishHandNames(const HandNamesStatus& names) {
    AcquireSRWLockExclusive(&handNamesLock);
    handNamesStatus = names;
    ReleaseSRWLockExclusive(&handNamesLock);
}
static HandNamesStatus readHandNamesStatus() {
    AcquireSRWLockShared(&handNamesLock);
    const auto names = handNamesStatus;
    ReleaseSRWLockShared(&handNamesLock);
    return names;
}
static std::atomic<unsigned> cueDraws{0}, uiReticleReads{0};
// Diagnostic: does the pick ray's camera (viewport+0x1C0, read by 0x8F460 for
// near/pose) equal the camera first person writes? -1 unknown, 0 no, 1 yes.
static std::atomic<int> pickCamera{-1};
static std::atomic<int> cueGl{0}; // 0 untried, 1 drawing, -1 unavailable on this context.
// Last on-screen reticle the native gameplay cursor was drawn at (client px).
// Leaf lock: never held while calling anything else.
static SRWLOCK reticleLock = SRWLOCK_INIT;
static LONG reticleX = 0, reticleY = 0, reticleFrame = -1;
static ULONGLONG reticleTick = 0;
// Pick clearance for that reticle: 1 clear, 0 level geometry between the head
// and the pick origin, -1 not determined (no level collision, no camera).
static int reticleClear = -1;
static std::atomic<unsigned> pickBlocked{0}, pickChecks{0}, clearanceQueries{0};
static std::atomic<int> lastClearance{-1};
// Native level ray queries (RVA 0x1430F0, 0x1431C0), as 0x2462F0 calls them:
// (level grid, global origin, unit direction, length) -> hit. Read-only.
using LevelRay = bool (*)(uintptr_t, const float*, const float*, float);
static LevelRay levelRay, levelRay2;
static volatile LONG rawRegistered = 0;
static fp::RawLook rawLook; // Guarded by rawLock.
static SRWLOCK rawLock = SRWLOCK_INIT;
// One managed subclass installation. Callback-local copies survive retirement/replacement.
// Never hold this lock across a window API or a native procedure call.
struct WindowInstallation {
    HWND window = nullptr;
    WNDPROC previous = nullptr;
    uint64_t generation = 0;
    bool retired = false;
};
static SRWLOCK windowInstallationLock = SRWLOCK_INIT;
static WindowInstallation windowInstallation;
static std::atomic<HWND> hookedWindow{nullptr};
static float stockPose[12]{}, stockFov = 30;
static std::atomic<int> selectedFov{fp::fovDefault};
// UI actions and FOV keys publish under one settings lock. Disk I/O never owns it. This lock
// is never nested with camera/input locks or held while waiting for raw input.
static SRWLOCK settingsLock = SRWLOCK_INIT;
struct SettingsGuard {
    SettingsGuard() { AcquireSRWLockExclusive(&settingsLock); }
    ~SettingsGuard() { ReleaseSRWLockExclusive(&settingsLock); }
    SettingsGuard(const SettingsGuard&) = delete;
    SettingsGuard& operator=(const SettingsGuard&) = delete;
};
static void queueFovSaveLocked();   // mod/settings.inl; caller owns settingsLock
static void queueTpFovSaveLocked(); // the same for third person's own FOV
static void wheelTpDistance(int wheelDelta); // mod/settings.inl: the mouse wheel in third person (window thread)
// F9, F10, F11: the field of view of the view on screen (fp::fovKeyStep), queued for the worker to save.
static void adjustFov(int delta, bool reset = false) {
    SettingsGuard guard;
    const fp::FovKeyResult next = fp::fovKeyStep(viewMode.load(), selectedFov.load(), tpFov.load(), delta, reset);
    if (next.selected != selectedFov.load()) {
        selectedFov = next.selected;
        queueFovSaveLocked();
    }
    if (next.thirdPerson != tpFov.load()) {
        tpFov = next.thirdPerson;
        queueTpFovSaveLocked();
    }
}
// The field of view the view is drawn with, for the aim's cursor ray and recentre: the same fp::viewFov the
// camera commits, with the sprint offset it last published (so up to one frame behind while that eases).
static float viewFovNow(int mode) {
    return fp::viewFov(mode, static_cast<float>(selectedFov.load()), static_cast<float>(tpFov.load()),
                       sprintFovShown.load(std::memory_order_relaxed));
}
static std::atomic<int> nearClip{10}; // fixed value: the dynamic near plane's floor, tenths of a cm
static float renderedFov = 75;   // Protected by cameraLock, paired with lastCamera.
static float renderedNear = 1.f; // the near plane first person wrote (cameraLock)
static float writtenPose[12]{};  // the pose first person last wrote into the camera (cameraLock); see admitSupersampleRender
// the view's heading as last drawn (render thread), so an aim that (re)starts begins where
// the view looks instead of snapping to the body's heading and level pitch.
static std::atomic<uintptr_t> viewRoot{0};
static std::atomic<float> viewYaw{0}, viewPitch{0};
// first-person.ini. Long enough for any Windows path: a portable copy in a folder past MAX_PATH keeps its settings
// beside it under the \\?\ form (moduleFolder), which the profile functions take.
static wchar_t settingsPath[fp::longPathChars]{};
// A loaded module's file (nullptr: the game's exe), whatever its length, exactly as Windows gives it. Empty when
// unknown.
static std::wstring loadedModulePath(HMODULE of) {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        SetLastError(ERROR_SUCCESS);
        const DWORD length = GetModuleFileNameW(of, path.data(), DWORD(path.size()));
        if (!length) return {};
        if (length < path.size() && GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
            path.resize(length);
            return path;
        }
        if (path.size() >= fp::longPathChars) return {};
        path.resize((std::min)(path.size() * 2, fp::longPathChars));
    }
}
// This DLL's folder, ending in a separator, whatever its length: exactly as Windows gives it for an ordinary
// install, in the \\?\ form (fp::longPathForm) once the files beside it would pass MAX_PATH. Empty when unknown.
static std::wstring moduleFolder() {
    std::wstring path = loadedModulePath(module);
    const size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos) return {};
    path.resize(slash + 1);
    return fp::longPathForm(path);
}
// Settings live in one per-user file that outlives release folders (userSettingsDir: Documents\ExCamera).
// The release ships no first-person.ini: the defaults are compiled in. When the user file does not exist
// yet it starts as a copy of the most recently edited ini an older release left (the releases before the
// per-user file sit in sibling ExanimaFirstPerson-* folders; edited = written after its folder's DLL, so a
// build's packed defaults never win over the player's), else of an ini beside this DLL when there is one,
// else empty. moduleIni: the ini path beside this DLL; userDir: empty keeps the settings beside the DLL.
static std::wstring userSettingsFile(const std::wstring& moduleIni, const std::wstring& userDir) {
    if (userDir.empty()) return moduleIni;
    const std::wstring user = userDir + L"\\first-person.ini";
    if (GetFileAttributesW(user.c_str()) != INVALID_FILE_ATTRIBUTES) return user;
    SHCreateDirectoryExW(nullptr, userDir.c_str(), nullptr);
    std::wstring source = moduleIni;
    const size_t folderEnd = moduleIni.find_last_of(L'\\'),
                 releasesEnd = folderEnd == std::wstring::npos ? folderEnd
                                                               : moduleIni.find_last_of(L'\\', folderEnd - 1);
    if (releasesEnd != std::wstring::npos) {
        const std::wstring releases = moduleIni.substr(0, releasesEnd);
        ULONGLONG newest = 0;
        WIN32_FIND_DATAW f;
        HANDLE h = FindFirstFileW((releases + L"\\ExanimaFirstPerson-*").c_str(), &f);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                    (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    continue;
                const std::wstring folder = releases + L"\\" + f.cFileName;
                WIN32_FILE_ATTRIBUTE_DATA ini{}, dll{};
                if (!GetFileAttributesExW((folder + L"\\first-person.ini").c_str(), GetFileExInfoStandard,
                                          &ini) ||
                    !GetFileAttributesExW((folder + L"\\ExanimaFirstPerson.dll").c_str(),
                                          GetFileExInfoStandard, &dll))
                    continue;
                const ULONGLONG edited =
                    (static_cast<ULONGLONG>(ini.ftLastWriteTime.dwHighDateTime) << 32) | ini.ftLastWriteTime.dwLowDateTime;
                const ULONGLONG built =
                    (static_cast<ULONGLONG>(dll.ftLastWriteTime.dwHighDateTime) << 32) | dll.ftLastWriteTime.dwLowDateTime;
                constexpr ULONGLONG packingSlack =
                    10ull * 10000000ull; // 10 s in file-time units: the build writes both
                if (edited > built + packingSlack && edited > newest) {
                    newest = edited;
                    source = folder + L"\\first-person.ini";
                }
            } while (FindNextFileW(h, &f));
            FindClose(h);
        }
    }
    if (CopyFileW(source.c_str(), user.c_str(), TRUE) ||
        GetFileAttributesW(user.c_str()) != INVALID_FILE_ATTRIBUTES)
        return user;
    // No ini to copy (a release ships none). Start an empty per-user file so
    // compiled defaults and future edits still outlive that build folder.
    if (GetFileAttributesW(source.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const DWORD missing = GetLastError();
        if (missing == ERROR_FILE_NOT_FOUND || missing == ERROR_PATH_NOT_FOUND) {
            HANDLE file = CreateFileW(user.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                      CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                CloseHandle(file);
                return user;
            }
        }
    }
    return moduleIni;
}
// The per-user settings folder: Documents\ExCamera. Releases before the ExCamera name kept settings in
// Documents\ExaniMate; the file is copied over once (copied, not moved: the ExaniMate editor still uses that
// folder).
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
static std::wstring userDocumentsDir() {
    PWSTR folder = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &folder);
    const std::wstring path = SUCCEEDED(result) && folder ? folder : L"";
    if (folder) CoTaskMemFree(folder);
    return path;
}
static std::wstring userSettingsDir(const std::wstring& profile, const std::wstring& documents = {}) {
    const std::wstring parent = documents.empty() ? profile + L"\\Documents" : documents;
    const std::wstring dir = parent + L"\\ExCamera", file = dir + L"\\first-person.ini",
                       legacy = profile + L"\\Documents\\ExCamera\\first-person.ini";
    std::wstring old = parent + L"\\ExaniMate\\first-person.ini";
    if (GetFileAttributesW(old.c_str()) == INVALID_FILE_ATTRIBUTES)
        old = profile + L"\\Documents\\ExaniMate\\first-person.ini";
    // Previous builds used USERPROFILE\Documents even when Windows had moved
    // Documents. Preserve that existing ExCamera file before the older brand.
    if (file != legacy && GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW(legacy.c_str()) != INVALID_FILE_ATTRIBUTES) {
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        CopyFileW(legacy.c_str(), file.c_str(), TRUE);
    }
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES) {
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        CopyFileW(old.c_str(), file.c_str(), TRUE);
    }
    return dir;
}
static std::atomic<int> persistedFov{fp::fovDefault}; // status reads without taking the settings lock
static std::atomic<int> pendingModsByModSave{-1}; // -1 clean, 0/1 queued on GUI thread, written by worker
static bool settingsSavePending(); // mod/settings.inl; coherent status for every saved row
static void persistSettingsRows(unsigned budget); // mod/settings.inl; session worker only
static void flushSettings(); // same owner, one full pass after native Apply retires
static void flushPendingModsByMod() {
    const int wanted = pendingModsByModSave.exchange(-1, std::memory_order_acq_rel);
    if (wanted < 0 || !settingsPath[0]) return;
    if (!WritePrivateProfileStringW(L"Settings", L"ModSettingsByMod", wanted ? L"1" : L"0", settingsPath)) {
        int expected = -1;
        pendingModsByModSave.compare_exchange_strong(expected, wanted, std::memory_order_acq_rel);
    }
}
// A VR recenter is noticed on the render thread under cameraLock; the INI rewrite waits for the worker so the
// headset never drops a frame on disk I/O. The newest origin wins; a failed write stays queued. Inline: only
// OpenXR builds queue one.
static SRWLOCK recenterOriginSaveLock = SRWLOCK_INIT;
static wchar_t recenterOriginSaveText[160]{};
static bool recenterOriginSavePending = false;
inline void queueRecenterOriginSave(const wchar_t* text) {
    AcquireSRWLockExclusive(&recenterOriginSaveLock);
    wcscpy_s(recenterOriginSaveText, text);
    recenterOriginSavePending = true;
    ReleaseSRWLockExclusive(&recenterOriginSaveLock);
}
static void flushPendingRecenterOrigin() {
    wchar_t text[160];
    AcquireSRWLockExclusive(&recenterOriginSaveLock);
    const bool pending = recenterOriginSavePending;
    if (pending) wcscpy_s(text, recenterOriginSaveText);
    recenterOriginSavePending = false;
    ReleaseSRWLockExclusive(&recenterOriginSaveLock);
    if (!pending || !settingsPath[0] || WritePrivateProfileStringW(L"VR", L"RecenterOrigin", text, settingsPath)) return;
    AcquireSRWLockExclusive(&recenterOriginSaveLock);
    if (!recenterOriginSavePending) { // a newer origin queued meanwhile replaces this one
        wcscpy_s(recenterOriginSaveText, text);
        recenterOriginSavePending = true;
    }
    ReleaseSRWLockExclusive(&recenterOriginSaveLock);
}
// The VR wrist menu edits F8 rows on the render thread. It never writes the INI itself: a second writer
// could rewrite the file under the worker and lose a row. It flags the rows here; the worker turns the flags
// into ordinary row revisions (mod/settings.inl) and saves them like any other edit.
enum VrQuickSave : unsigned {
    vrQuickPosture = 1u << 0,
    vrQuickTurning = 1u << 1,
    vrQuickHands = 1u << 2,
    vrQuickBody = 1u << 3,
    vrQuickComfort = 1u << 4,
    vrQuickHaptics = 1u << 5,
};
static std::atomic<unsigned> vrQuickSaves{0};
static void acceptVrQuickSaves(); // mod/settings.inl; session worker only
static void saveFov() {
    acceptVrQuickSaves();
    persistSettingsRows(4);
    flushPendingModsByMod();
    flushPendingRecenterOrigin();
}
static unsigned inputClock = ~0u;
// first-person-status.json beside the DLL and the file it is written through (runSession sets both from
// moduleFolder, so a folder past MAX_PATH works too).
static wchar_t statusPath[fp::longPathChars]{}, statusTempPath[fp::longPathChars]{};
// Status writes in a row that did not reach the file (a read-only folder, a file something holds): the launcher
// then cannot see the mod start. The worker tells the player once (statusWriteNotice, session.inl).
static std::atomic<unsigned> statusWriteFailures{0};
static FILE* openStatus() {
    FILE* f = nullptr;
    if (statusTempPath[0] && (_wfopen_s(&f, statusTempPath, L"w") || !f)) {
        f = nullptr;
        statusWriteFailures.fetch_add(1, std::memory_order_relaxed);
    }
    return f;
}
static void publishStatus(FILE* f) {
    if (!f) return;
    const bool ok = ferror(f) == 0;
    const bool closed = fclose(f) == 0;
    if (ok && closed && MoveFileExW(statusTempPath, statusPath, MOVEFILE_REPLACE_EXISTING))
        statusWriteFailures.store(0, std::memory_order_relaxed);
    else
        statusWriteFailures.fetch_add(1, std::memory_order_relaxed);
}
// A file beside the status file (the DLL's folder), at any path length.
static std::wstring besideStatusFile(const wchar_t* name) {
    std::wstring path = statusPath;
    const size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos) return {};
    path.resize(slash + 1);
    return path + name;
}
// The same, opened (a function of its own: callers with __try cannot hold a string).
static FILE* openBesideStatus(const wchar_t* name, const wchar_t* mode) {
    const std::wstring path = besideStatusFile(name);
    FILE* f = nullptr;
    return !path.empty() && !_wfopen_s(&f, path.c_str(), mode) ? f : nullptr;
}
// Mod messages. Every message the mod shows the player goes through modMessage, the one place to change
// when the messages move elsewhere (an ExanimaLua console). They go to the game's own log: the engine log
// procedure (DAT_1002AB6B0, FUN_100025D80; optional group engineLog, byte-exact), whose level 4 adds the
// line to the engine's log and shows it on screen for 2 s + 50 ms a character (FUN_1000259A0, drawn every
// frame by FUN_100025A50). The engine logs from the game thread only, so any thread queues here and the
// frame hook delivers (deliverModMessages, frame.inl). Without that path (contract missing, the engine not
// up, the frame hook gone) a message goes to excamera-messages.log beside first-person.ini; there is no window.
enum class NoticeKind { info, warning, fault };
static std::atomic<unsigned> notices{0};
static std::atomic<bool> engineLogAdmitted{false};
static std::atomic<unsigned> modMessagesShown{0}, modMessagesLogged{0};
static HWND gameOwnWindow(); // input.inl
// The engine's AnsiStrings: an FPC constant (reference count -1, never freed or written by the RTL) in
// our memory; the engine copies the text before it returns.
struct EngineText {
    uint16_t codePage = 0, elementSize = 1;
    uint32_t pad = 0;
    int64_t references = -1, length = 0;
    char text[512]{};
};
constexpr unsigned modMessageQueue = 8;
struct ModMessage { NoticeKind kind; ULONGLONG at; char text[512]; };
static SRWLOCK modMessageLock = SRWLOCK_INIT;
static ModMessage modMessages[modMessageQueue];
static unsigned modMessageHead = 0;
static std::atomic<unsigned> modMessageCount{0};
// Beside first-person.ini (Documents\ExCamera, or a portable test copy's own folder).
static std::wstring settingsFolderFile(const wchar_t* name) {
    std::wstring folder;
    if (settingsPath[0]) {
        folder = settingsPath;
        folder.resize(folder.find_last_of(L"\\/") + 1);
    } else {
        const std::wstring documents = userDocumentsDir();
        if (documents.empty()) return {};
        folder = documents + L"\\ExCamera\\";
        SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
    }
    return folder + name;
}
static void modMessageToFile(NoticeKind kind, const char* text) {
    static wchar_t kept[MAX_PATH]{}; // once the settings file is known; until then Documents\ExCamera
    wchar_t early[MAX_PATH]{};
    const wchar_t* path = kept;
    if (!kept[0]) {
        const std::wstring found = settingsFolderFile(L"excamera-messages.log");
        if (found.empty() || found.size() >= MAX_PATH) return;
        wcscpy_s(settingsPath[0] ? kept : early, found.c_str());
        if (!settingsPath[0]) path = early;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[640];
    snprintf(line, sizeof line, "%04u-%02u-%02u %02u:%02u:%02u %s %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
             t.wSecond, kind == NoticeKind::fault ? "FAULT" : kind == NoticeKind::warning ? "warning" : "info", text);
    const HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, line, DWORD(strlen(line)), &written, nullptr);
    CloseHandle(file);
    modMessagesLogged.fetch_add(1, std::memory_order_relaxed);
}
// Any thread. Faults also go to the file: the hooks that would deliver them may be on their way out.
static bool modMessage(NoticeKind kind, const wchar_t* text) {
    char ascii[512];
    fp::engineAscii(text, ascii, sizeof ascii);
    ++notices;
    const bool native = engineLogAdmitted.load(std::memory_order_acquire);
    if (kind == NoticeKind::fault || !native) modMessageToFile(kind, ascii);
    if (!native) return false;
    AcquireSRWLockExclusive(&modMessageLock);
    if (modMessageCount.load(std::memory_order_relaxed) == modMessageQueue) { // the oldest goes to the file instead
        modMessageToFile(modMessages[modMessageHead].kind, modMessages[modMessageHead].text);
        modMessageHead = (modMessageHead + 1) % modMessageQueue;
        modMessageCount.fetch_sub(1, std::memory_order_relaxed);
    }
    ModMessage& m = modMessages[(modMessageHead + modMessageCount.load(std::memory_order_relaxed)) % modMessageQueue];
    m.kind = kind;
    m.at = GetTickCount64();
    strcpy_s(m.text, ascii);
    modMessageCount.fetch_add(1, std::memory_order_release);
    ReleaseSRWLockExclusive(&modMessageLock);
    return true;
}
// The engine's log procedure, when it is the reviewed one (it is installed once the engine is up).
using EngineLog = void (*)(int level, const char* source, const char* text);
static EngineLog engineLogProcedure() {
    if (!engineLogAdmitted.load(std::memory_order_acquire)) return nullptr;
    const uintptr_t slot = optionalGameAt(fp::sig::engineLogger), procedure = optionalGameAt(fp::sig::engineLog);
    if (!slot || !procedure || *(const uintptr_t*)slot != procedure) return nullptr;
    return reinterpret_cast<EngineLog>(procedure);
}
// The game thread (the frame hook), outside every mod lock: hands the queue to the engine.
static void deliverModMessages() {
    if (!modMessageCount.load(std::memory_order_acquire)) return;
    const EngineLog log = engineLogProcedure();
    if (!log) return;
    static EngineText source, line;
    if (!source.length) {
        strcpy_s(source.text, "ExCamera");
        source.length = int64_t(strlen(source.text));
    }
    for (;;) {
        ModMessage m;
        AcquireSRWLockExclusive(&modMessageLock);
        const bool any = modMessageCount.load(std::memory_order_relaxed) != 0;
        if (any) {
            m = modMessages[modMessageHead];
            modMessageHead = (modMessageHead + 1) % modMessageQueue;
            modMessageCount.fetch_sub(1, std::memory_order_relaxed);
        }
        ReleaseSRWLockExclusive(&modMessageLock);
        if (!any) return;
        strcpy_s(line.text, m.text);
        line.length = int64_t(strlen(line.text));
        __try {
            log(4, source.text, line.text);
            modMessagesShown.fetch_add(1, std::memory_order_relaxed);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            engineLogAdmitted.store(false, std::memory_order_release); // the file from now on
            modMessageToFile(m.kind, m.text);
            return;
        }
    }
}
// The worker: a message the game thread has not taken within five seconds (the frame hook is gone: the mod
// stopped, or the game is not drawing) goes to the file. False: nothing is waiting.
static bool pumpNotice() {
    AcquireSRWLockExclusive(&modMessageLock);
    while (modMessageCount.load(std::memory_order_relaxed) && GetTickCount64() - modMessages[modMessageHead].at > 5000) {
        modMessageToFile(modMessages[modMessageHead].kind, modMessages[modMessageHead].text);
        modMessageHead = (modMessageHead + 1) % modMessageQueue;
        modMessageCount.fetch_sub(1, std::memory_order_relaxed);
    }
    const bool waiting = modMessageCount.load(std::memory_order_relaxed) != 0;
    ReleaseSRWLockExclusive(&modMessageLock);
    return waiting;
}
// The fault's specifics (which target, which hook) for first-person-status.json; empty when there are none.
static char faultDetail[512]{};
#include "activation.inl"
// notice: shown instead of the generic fault text; must outlive the notice (a literal or a static buffer).
static void reportFault(const char* reason, const char* hooks = "unknown",
                        const char* restoration = "unknown", const wchar_t* notice = nullptr) {
    viewMode = 0;
    InterlockedExchange(&cameraReady, 0);
    InterlockedExchange(&stopping, 1);
    InterlockedExchange(&active, 0);
    releaseInput();
    setActivationPhase(fp::ActivationPhase::failed);
    const bool verified = strcmp(restoration, "restored") == 0;
    const bool removed = strcmp(hooks, "removed") == 0 || strcmp(hooks, "not_installed") == 0;
    if (FILE* f = openStatus()) {
        fp::JsonOut j(f);
        writeActivationStatus(j);
        if (removed)
            j.boolean("installed", false);
        else if (strcmp(hooks, "retained") == 0)
            j.boolean("installed", true);
        else
            j.null("installed");
        j.boolean("active", false)
            .str("state", reason)
            .str("hooks", hooks)
            .str("restoration", restoration)
            .boolean("restored", verified)
            .boolean("restart_required", true)
            .str("detail", faultDetail);
        j.finish();
        publishStatus(f);
    }
    // Immutable text remains valid even if the receiving window times out.
    const wchar_t* message = fp::faultMessage(verified, removed, strcmp(restoration, "not_required") == 0);
    if (const HWND window = hookedWindow.load(std::memory_order_acquire)) {
        DWORD_PTR ignored = 0;
        SendMessageTimeoutW(window, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(message), SMTO_ABORTIFHUNG | SMTO_BLOCK, 200,
                            &ignored);
    }
    modMessage(NoticeKind::fault, notice ? notice : message + fp::faultTitlePrefix);
}
static std::atomic<unsigned> controlCalls{0}, pointCalls{0}, relaxedSteps{0};
static volatile LONG navThread = 0, swapThread = 0;
static HANDLE instanceMutex;
static SRWLOCK cameraLock = SRWLOCK_INIT;
// Worker-only snapshot: release the owner lock before formatting or writing status.
static float readRenderedNearStatus() {
    AcquireSRWLockShared(&cameraLock);
    const float value = renderedNear;
    ReleaseSRWLockShared(&cameraLock);
    return value;
}
static fp::NearPlane nearPlane; // dynamic near plane (cameraLock)
static constexpr float cameraNearMaximum = 3.f;
static uintptr_t filterRoot = 0, filterHead = 0;
static LARGE_INTEGER filterTime{}, frequency{};
struct CameraFilterState {
    fp::ThirdPerson third;
    fp::NearPlane clipFilter;
    float combat = 0.f;
    float fight = 0.f; // the game's combat mode eased, not gated by Combat framing
};
// Native rendering can request the same presentation's camera at several time
// offsets, in either order. All requests start from this immutable prior-centre
// state; only a centre-time result becomes the next presentation's history.
// cameraLock owns this record and the persistent filters above.
struct CameraFrameHistory {
    bool valid = false, centreReady = false;
    LONG serial = 0;
    uintptr_t view = 0, camera = 0, controller = 0, root = 0, head = 0, scene = 0;
    int mode = 0;
    LARGE_INTEGER time{};
    ULONGLONG tick = 0;
    float seconds = 1.f;
    float effectiveFov = 75.f; // One projection for clearance and every sample in this epoch.
    CameraFilterState before;
    float trackingOffset[12]{};
    bool tracked = false;
    bool eyeLookValid = false;
    float eyeYaw = 0.f, eyePitch = 0.f;
};
static CameraFrameHistory cameraFrame;
// cameraLock: an arena spawn may reuse every native pointer. Keep a world-space
// body anchor as well as identities; temporal head samples are not spawn motion.
struct CameraEntryState {
    uintptr_t root=0, head=0, scene=0;
    float body[3]{}, yaw=0.f;
    bool valid=false, menuSeen=false, requested=false, pending=false;
};
static CameraEntryState cameraEntry;
static std::atomic<unsigned> walkTargets{0}, combatSteps{0}, unexpectedRelaxedSteps{0};
using TravelTarget = void (*)(float*, const float*, const float*, float);
static TravelTarget originalTravelTarget;
using WalkGait = void (*)(uintptr_t, const float*);
static WalkGait originalWalkGait;
static thread_local uintptr_t exploringRoot = 0;
static thread_local float exploringDirection[3]{};
struct CameraGuard {
    CameraGuard() { fp::profile::invoke<fp::profile::Hook::cameraLock>(AcquireSRWLockExclusive, &cameraLock); }
    ~CameraGuard() { ReleaseSRWLockExclusive(&cameraLock); }
};
// While look owns the mouse, the OS cursor is
// confined to the game's client area, so a fast flick in windowed mode or on two
// monitors cannot click another window. Released with input.
static volatile LONG cursorClipped = 0;
static void releaseInput() {
    releaseInteractionInput();
    if (InterlockedExchange(&cursorClipped, 0)) ClipCursor(nullptr);
    if (InterlockedExchange(&inputEnabled, 0)) {
        inputOwner.releaseGameplay();
        trackingAcceptAfter = GetTickCount64();
        ++trackingReset;
    } else
        inputOwner.clearTransient();
    AcquireSRWLockExclusive(&rawLock);
    rawLook.reset();
    ReleaseSRWLockExclusive(&rawLock);
    InterlockedExchange(&mouseCaptured, 0);
    InterlockedExchange(&captureResized, 0);
    recenterClicks.store(0);
}
static volatile LONG swapCalls = 0, nativeCursorUpdates = 0;
using Behavior = void (*)(uintptr_t);
using Point = void (*)(uintptr_t, float*);
using Swap = BOOL(WINAPI*)(HDC);
using Pose = void (*)(uintptr_t, float, unsigned char);
static Pose originalPose;
static Behavior originalStep;
static Behavior originalDefenseReactive, originalDefenseAttackUpdate, defenseCleanup;
static uint64_t (*originalDefenseMotionSelect)(uintptr_t, uintptr_t);
static void (*originalInput)();
static Behavior originalBehavior, originalCursor, originalExplore;
static Point originalPoint;
static Swap originalSwap;
using Projection = void (*)(uintptr_t);
// Legacy name: native 1CEB0 expands the 12-float affine pose into a 4x4 matrix; it does not invert it.
using Inverse = void (*)(uintptr_t, uintptr_t);
static Projection rebuildProjection;
static Inverse rebuildInverse;
// Retired records are only restorable while their gameplay is still current.
// Once the root or scene changes, mark them left so they cannot be mistaken
// for a restorable camera of the new gameplay.
static void invalidateStaleRetired() {
    if (!base) return;
    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
    const uintptr_t scene = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::currentScene));
    for (Retired& r : retired)
        if (r.camera && (r.root != root || r.scene != scene)) r.left = true;
}
// The camera is put back by the game's own frame callbacks (nav, swap), so the wait is counted against presented
// frames: `timeout` once the game has presented restoreFrames frames since the stop began (the callbacks had
// their turn and did not finish: a real failure, as before), and up to `idleTimeout` while its window is minimised
// or hidden (a stop asked for while alt-tabbed out of full screen), so that the stop completes on the first
// frame after the player comes back instead of failing and asking for a restart. A window that is there to be
// drawn and still presents nothing through our hook (another program's overlay took it: status swap_starved)
// gets `timeout` only (fp::restoreWaitOver). The worker only sleeps here: no lock is held between looks, the
// window is asked without one, and a process exit ends the thread as it does anywhere else.
constexpr LONG restoreFrames = 3;
static bool gameWindowAway() {
    const HWND w = gameOwnWindow();
    return w && (IsIconic(w) || !IsWindowVisible(w));
}
static bool awaitRestore(DWORD timeout = 2000, DWORD idleTimeout = 60000) {
    // Closing the publication gate lasts until a clean stop is re-armed (F6 after
    // F7, runSession). The same lock guards nav/swap publication and this
    // quiescence observation.
    InterlockedExchange(&stopping, 1);
    InterlockedExchange(&active, 0);
    releaseInput();
    const ULONGLONG started = GetTickCount64();
    const LONG framesAtStart = InterlockedCompareExchange(&swapCalls, 0, 0);
    ULONGLONG windowBack = started, windowLooked = started;
    bool away = gameWindowAway();
    for (;;) {
        if (TryAcquireSRWLockExclusive(&cameraLock)) {
            invalidateStaleRetired();
            // Stopping while a released camera of the current gameplay is unresolved
            // (never current again, so never reclaimed) cannot be called restored.
            for (const Retired& r : retired)
                if (r.camera && !r.left && *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::playerRoot)) == r.root &&
                    *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::currentScene)) == r.scene)
                    markRestorationUnknown();
            const bool unknown = InterlockedCompareExchange(&restorationUnknown, 0, 0) != 0;
            const bool ready = !unknown && !savedCamera && !InterlockedCompareExchange(&pendingRestore, 0, 0) &&
                               !InterlockedCompareExchange(&renderScopesInFlight, 0, 0) && stereoDrained();
            if (ready) InterlockedExchange(&cameraReady, 0);
            ReleaseSRWLockExclusive(&cameraLock);
            if (unknown) return false;
            if (ready) return true;
        }
        const ULONGLONG now = GetTickCount64();
        if (now - windowLooked >= 50) { // the window's state, twenty times a second
            windowLooked = now;
            away = gameWindowAway();
        }
        if (away) windowBack = now;
        const bool presenting = InterlockedCompareExchange(&swapCalls, 0, 0) - framesAtStart >= restoreFrames;
        if (fp::restoreWaitOver(now - started, now - windowBack, presenting, away, timeout, idleTimeout)) return false;
        Sleep(1); // Never hold a lock needed by the restoration callback while waiting.
    }
}
// The worker, no lock held, the hooks still installed: a message just queued gets a bounded chance to reach the
// game's log through the frame hook before the hooks come off (fp::messageHandoffOver). Whatever is left then
// goes to excamera-messages.log as before (pumpNotice).
static void awaitModMessages() {
    const ULONGLONG started = GetTickCount64();
    const LONG frames = InterlockedCompareExchange(&swapCalls, 0, 0);
    while (!fp::messageHandoffOver(GetTickCount64() - started,
                                   engineLogAdmitted.load(std::memory_order_acquire) &&
                                       modMessageCount.load(std::memory_order_acquire) != 0,
                                   InterlockedCompareExchange(&swapCalls, 0, 0) != frames))
        Sleep(1);
}
using CursorPosition = void (*)(LONG*, LONG*);
static CursorPosition originalCursorPosition;
// drags. The game's drag manager (0x4EFDD0) has flag 0x2000 at +8
// while something is dragged, the dragged object at +0x10; its mesh node at object +0x160.
// Doors and hinged things (0x4000/0x10000) are held in place; a locked door's rattle (0x80000) is the game's.
static std::atomic<float> doorDistance{
    0}; // a held door or lid: its point's distance along the pointer ray; 0 = none
static std::atomic<float> doorCameraOffset{
    0}; // how much farther the camera is than the eye along that ray (third person)
static uintptr_t heldDoorDrag();
static uintptr_t lastDoorObject = 0;
static float doorGrabPoint[3]{};
static bool doorGrabPointValid = false;
static void releaseHeldDoor();
static std::atomic<unsigned> doorHolds{0}, holdNotches{0}, holdPlacements{0}, warpsSkipped{0},
    grabsRefused{0};
static std::atomic<int> grabRange{300}; // fixed value: the maximum reach, cm from the eye
static std::atomic<float> holdTarget{0}, holdApplied{0};
// Holding an object (held_object.h). The eye the hold distance is measured from (global; the camera thread
// publishes it with the view), the grab's distance from it, the rotate key ([Input] RotateHeldKey, default
// right mouse), whether it is turning the object now, and the mouse movement it has not applied yet (the aim
// thread adds, the placing thread takes).
static std::atomic<float> eyeGlobal[3]{};
static std::atomic<float> grabStartDistance{0};
static std::atomic<bool> hoverOutOfRange{false};
static std::atomic<ULONGLONG> hoverRangeAt{0};
static std::atomic<int> rotateHeldKey{0x02};
static std::atomic<int> kickKey{0}, jumpKey{0}; // motions.inl; unbound until the player picks a key
static std::atomic<int> kickStyle{0}; // pose_drive.inl: 0 Classic, 1 Animated (the kicking leg follows the baked clip)
static std::atomic<int> swapShoulderKey{0}; // [Input] SwapShoulderKey: third person, the other shoulder
static std::atomic<int> diagnosticsKey{0};  // [Input] DiagnosticsKey: cycles the wound and blood diagnostics
static std::atomic<bool> motionKickRequested{false}, motionJumpRequested{false};
// The jump's push is being added this step (motions.inl): the balance shadow can leave those steps out.
static std::atomic<bool> jumpPushActive{false}; // a key press claimed by the window handler, taken on the game thread
// Controller buttons (fp::PadButton, [Controller] in the ini) for the same actions, all unbound until the player
// picks one; gamepad.inl reads the pad on the game thread. padGuardDown: the Guard button held this poll (combat.inl treats it as right mouse).
static std::atomic<int> padKickButton{0}, padJumpButton{0}, padGuardButton{0}, padShoulderButton{0};
static std::atomic<bool> padKickRequested{false}, padJumpRequested{false}, padGuardDown{false};
static void padTick(uintptr_t root, uintptr_t bh, bool owned); // mod/gamepad.inl
static void padPulse();                   // mod/gamepad.inl: worker, loads XInput and finds the pad once a button is bound
static void kickStanceStep(uintptr_t root); // mod/motions.inl: game thread, after the player's combat update
static void woundObserveCharacter(uintptr_t root); // mod/wounds.inl: game thread, records nearby characters for cast-off spatter
static void gameBloodStep(uintptr_t root); // mod/game_blood.inl: game thread, before a character's combat update
static std::atomic<bool> woundReportRequested{false}; // the Diagnostics key: mod/wound_debug.inl prints the blood report
static void kickStanceRestore();          // mod/motions.inl: any thread, at a stop
static void bladeSinksEndAll();           // mod/blade.inl: any thread, where the hooks are removed
static void jumpLogPulse();               // mod/motions.inl: worker, writes jump.csv
// Refused key presses by fp::MotionRefusal (status file), and the newest refusal for the worker's notice:
// 1 + reason, plus motionNoticeJump for the jump (0 none).
static std::atomic<unsigned> kickRefusals[size_t(fp::MotionRefusal::count)]{}, jumpRefusals[size_t(fp::MotionRefusal::count)]{};
static std::atomic<int> motionNoticePending{0};
static constexpr int motionNoticeJump = 0x100;
static void motionRefused(bool jump, fp::MotionRefusal reason) {
    (jump ? jumpRefusals : kickRefusals)[size_t(reason)].fetch_add(1, std::memory_order_relaxed);
    if (fp::motionRefusalNotice(jump, reason)) motionNoticePending = (jump ? motionNoticeJump : 0) + 1 + int(reason);
}
// The kick or jump started: a waiting notice about why that same action did nothing is out of date.
static void motionStarted(bool jump) {
    int pending = motionNoticePending.load();
    while (pending && ((pending & motionNoticeJump) != 0) == jump && !motionNoticePending.compare_exchange_weak(pending, 0)) {}
}
// Heading correction modifies the native head's achieved pose; no synthetic camera turn lead.
static std::atomic<bool> holdHeadingOn{true}; // fixed value
static std::atomic<float> headingTurn{0};
// Overhead controls kept from the game while the mod owns the camera: the wheel's zoom (status).
static std::atomic<unsigned> overheadInputsHeld{0};
static std::atomic<bool> heldRotating{false};
static std::atomic<bool> freeRotateAnchored{false};
static std::atomic<float> heldTurnX{0}, heldTurnY{0};
static std::atomic<unsigned> heldTurns{0};
static void clearHeldThrow(bool cancelQueued = true);
static void releaseInteractionInput() {
    clearHeldThrow();
    hoverOutOfRange = false;
    hoverRangeAt = 0;
    heldRotating = false;
    freeRotateAnchored = false;
    heldTurnX = heldTurnY = 0.f;
    // A kick or jump press not yet taken by the game thread belongs to the input being released: it must not
    // play when the mod next owns input.
    motionKickRequested = motionJumpRequested = false;
    padKickRequested = padJumpRequested = false;
}
// Pose cadence is a legacy diagnostic only, never release physics timing.
static std::atomic<unsigned> playerSteps{0}, flings{0};
static std::atomic<float> physicsStep{0};
static std::atomic<uintptr_t> holdObject{0};
// A scene-node address can be grabbed repeatedly. Placement caches belong to a grab, not an address;
// the grab-start hook invalidates them even if no idle placement ran between release and re-grab.
// Metadata-only epoch: view/focus/session boundaries cannot revive an inventory preview verdict.
static std::atomic<ULONGLONG> inventoryOwnerEpoch{0};
static std::atomic<ULONGLONG> holdGeneration{0};
static void resetHeldGrab() {
    // Cancel under the final throw-commit lock before changing the grab generation.
    clearHeldThrow();
    holdObject = 0;
    grabStartDistance = 0.f;
    freeRotateAnchored = false;
    heldTurnX = heldTurnY = 0.f;
    ++holdGeneration;
}
static ULONGLONG holdTick = 0;
static std::atomic<unsigned> dragFlagsStatus{0}; // diagnostic mirror; formatted only by the worker
static bool readable(uintptr_t address, size_t size);
static const char* nodeName(uintptr_t node);
static bool verifiedBuild = false; // the build this release was tested on, by its hash (session.inl sets it)
static bool closureVerifiedBuild = false; // call-graph closures verified without whole-EXE SHA-256 match
static int dragKind(uintptr_t* object = nullptr);
static int dragKind(uintptr_t* object) {
    // 0x11F610 (the player's input step) reads the manager's flags: 0x2000 an object drag (queried by
    // 0x117AA0 and placed by 0x118000), 0x4000 and 0x10000 a hinged drag released beyond reach (the object's
    // position at +0x128), 0x80000 a hand grab (cursor state 8). Live: a closed door
    // dragged by its face reads 0x4000, a hand grab beside an open door 0x80000.
    const uintptr_t drag = *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::dragManager));
    if (!readable(drag, 0x20)) return 0;
    const unsigned flags = *reinterpret_cast<unsigned*>(drag + 8);
    const uintptr_t o = *reinterpret_cast<uintptr_t*>(drag + field::drag::object);
    if (object) *object = o;
    dragFlagsStatus.store(flags, std::memory_order_relaxed);
    if (flags & 0x2000) return readable(o, 0x168) ? 1 : 0;
    if (flags & (0x4000 | 0x10000 | 0x20000 | 0x80000)) return 2;
    return 0;
}
static void normalize(float* v);
static bool playerContext(uintptr_t behavior);
static bool arenaResultMenuVisible() {
    const uintptr_t form = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::endMatchMenu));
    return readable(form, field::form::closing + sizeof(unsigned char)) &&
           *reinterpret_cast<const unsigned char*>(form + field::form::visible) &&
           !*reinterpret_cast<const unsigned char*>(form + field::form::closing);
}
// Preserve the old free-pointer exploration safety: close-view gameplay only,
// no Settings/native window, combat, special native RMB state or unsafe drag.
// The visible arena result form is the sole combat-state exception so Cursor Look
// can reach Next Fight after the duel.
// The binding comes from reviewed native slot 8 (Controls > Cursor Look).
static bool rmbEligible() {
    if (viewMode.load() >= 2 || cursorFreeBitSet(cursorFreeBit) ||
        cursorFreeBitSet(windowFreeBit)) return false;
    const bool arenaResults = arenaResultMenuVisible();
    const uintptr_t root = *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::playerRoot));
    if (!readable(root, 0x1300)) return false;
    const uintptr_t behavior = *reinterpret_cast<uintptr_t*>(root + field::character::behaviour);
    if (!readable(behavior, 0x8a0) || !playerContext(behavior)) return false;
    if ((*reinterpret_cast<unsigned char*>(root + field::character::combatStance) && !arenaResults) ||
        *reinterpret_cast<unsigned*>(root + field::character::stateFlags) == 0x20)
        return false;
    uintptr_t object = 0;
    int kind = 0;
    __try {
        kind = dragKind(&object);
    } __except (countFaultAndHandle(&cursorFaults)) {
        return false;
    }
    if (kind == 1)
        return rotateHeldKey.load() != static_cast<int>(nativeBinding(8)); // held-item rotation has priority
    if (kind == 2)
        return doorDistance.load() > 0 &&
               heldDoorDrag(); // a door or lid held in place, never a locked door's rattle
    return kind == 0;
}
// Serialize the window edge and native poll retirement; no camera/aim lock is held.
static SRWLOCK cursorHoldLock = SRWLOCK_INIT;
static fp::RightMouseFree rmbState;
static int cursorHoldKey = 0;
static fp::InputStamp cursorHoldOwner;
static fp::InputStamp cursorHoldStamp() {
    fp::InputStamp s;
    s.root = *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::playerRoot));
    s.head = s.root ? *reinterpret_cast<uintptr_t*>(s.root + field::character::headPart) : 0;
    s.scene = *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::currentScene));
    s.mode = viewMode.load();
    s.generation = inputOwner.generation();
    s.policyRevision = inputOwner.policyRevision();
    return s;
}
// Something grabbed with the cursor freed keeps its place on screen when Cursor Look is let go: the
// pointer stays as far from the crosshair as the cursor was, for as long as that same thing is held, and
// freeing the cursor again puts it back there.
static HWND gameWindow();
static std::atomic<uintptr_t> heldOffsetObject{0};
static std::atomic<LONG> heldOffsetX{0}, heldOffsetY{0};
static uintptr_t heldThing() {
    uintptr_t o = 0;
    __try {
        if (!dragKind(&o)) o = 0;
    } __except (countFaultAndHandle(&cursorFaults)) {
        o = 0;
    }
    return o;
}
static void keepHeldOffset(bool nowFree) {
    const uintptr_t held = heldThing();
    HWND w = gameWindow();
    if (!held || !w) {
        heldOffsetObject = 0;
        return;
    }
    AcquireSRWLockShared(&reticleLock);
    const LONG rx = reticleX, ry = reticleY;
    ReleaseSRWLockShared(&reticleLock);
    if (!nowFree) {
        POINT c{};
        if (GetCursorPos(&c) && ScreenToClient(w, &c)) {
            heldOffsetX = c.x - rx;
            heldOffsetY = c.y - ry;
            heldOffsetObject = held;
        }
        return;
    }
    if (heldOffsetObject.load() == held) {
        POINT c{rx + heldOffsetX.load(), ry + heldOffsetY.load()};
        if (ClientToScreen(w, &c)) SetCursorPos(c.x, c.y);
    }
    heldOffsetObject = 0;
}
// Caller owns cursorHoldLock. Native Cursor Look is a press-to-toggle binding.
// releaseInput resets raw deltas/capture, never the camera pose.
static bool cursorHoldEvent(fp::RmbEvent e, bool eligible, int key = 0) {
    bool changed = false;
    const bool eaten = fp::rmbStep(rmbState, e, eligible, changed);
    if (changed) {
        keepHeldOffset(rmbState.on);
        setCursorFreeBit(rmbFreeBit, rmbState.on);
        releaseInput();
        if (rmbState.on) {
            cursorHoldKey = key;
            cursorHoldOwner = cursorHoldStamp();
        }
    }
    return eaten;
}
static void rmbEvent(fp::RmbEvent e, bool eligible) {
    AcquireSRWLockExclusive(&cursorHoldLock);
    __try { cursorHoldEvent(e, eligible); }
    __finally { ReleaseSRWLockExclusive(&cursorHoldLock); }
}
static bool cursorLookMessage(int key, bool down, bool repeat) {
    AcquireSRWLockExclusive(&cursorHoldLock);
    bool eaten = false;
    __try {
        __try {
            if (!down && key == cursorHoldKey) {
                eaten = cursorHoldEvent(fp::RmbEvent::up, false);
            } else if (down && !repeat && key == static_cast<int>(nativeBinding(8))) {
                // Reserved shortcuts and other mod binding owners get first refusal.
                if (key != VK_F6 && key != VK_F7 && key != VK_F8 && key != VK_F9 &&
                    key != VK_F10 && key != VK_F11 && key != VK_ESCAPE)
                    eaten = cursorHoldEvent(fp::RmbEvent::down, rmbEligible(), key);
            }
        } __except (countFaultAndHandle(&cursorFaults)) {
            cursorHoldEvent(fp::RmbEvent::lost, false);
        }
    } __finally { ReleaseSRWLockExclusive(&cursorHoldLock); }
    return eaten;
}
static void cursorLookPoll() {
    // No held state to retire: retain the previous input hook's cheap idle gate.
    if (!cursorFreeBitSet(rmbFreeBit)) return;
    AcquireSRWLockExclusive(&cursorHoldLock);
    __try {
        __try {
            if (rmbState.on) {
                const fp::InputStamp now = cursorHoldStamp();
                if (cursorHoldKey != static_cast<int>(nativeBinding(8)) ||
                    now.root != cursorHoldOwner.root || now.head != cursorHoldOwner.head ||
                    now.scene != cursorHoldOwner.scene || now.mode != cursorHoldOwner.mode ||
                    now.policyRevision != cursorHoldOwner.policyRevision) // not the input generation: the mod has
                    // the input while the cursor shows, and a release of it (a click on a button) keeps Cursor Look
                    cursorHoldEvent(fp::RmbEvent::lost, false);
            }
        } __except (countFaultAndHandle(&cursorFaults)) {
            cursorHoldEvent(fp::RmbEvent::lost, false);
        }
    } __finally { ReleaseSRWLockExclusive(&cursorHoldLock); }
}

// Native settings are serviced only by their native GUI maintenance callback.
static void nativeSettingsMaintenance(uintptr_t);
static void (*originalGuiMaintenance)(uintptr_t)=nullptr;
static bool createNativeSettingsHooks();
static bool awaitNativeSettings(DWORD timeout=2000);
static void nativeSettingsBeforeStop();
static void writeNativeCheckboxStatus(fp::JsonOut&);
