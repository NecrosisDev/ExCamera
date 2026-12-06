// The session: installing the hooks, the game build and other mods' hooks, F7/F6, the status file, the worker loop, the DLL's exports.
// Part of first_person.cpp (one translation unit): included there, in order.
#include "held_throw_admission.inl"
static void loadSettings(const wchar_t* path); // mod/settings.inl: every F8 setting from first-person.ini
static void applySafeReset(const wchar_t* path); // mod/settings.inl: the launcher's safe start, worker only
#include "../raw_registration.h"
static void rawReconcile();
// Stage a predecessor before the switch: a callback may arrive immediately.
// The query/switch is not atomic against unrelated concurrent subclass installers.
// Set by restoreWindow when a stop had to leave our procedure in the window's chain (another program's subclass
// sits above it); status only.
static std::atomic<bool> windowProcedureKept{false};
static std::atomic<unsigned> windowProcedureReuses{0};
static bool installWindow(HWND w) {
    const auto current = (WNDPROC)GetWindowLongPtrW(w, GWLP_WNDPROC);
    if (!current) return false;
    {
        // A stop that could not take our procedure out (restoreWindow: a later subclass above it) left it
        // installed and passing everything on. It is still in this window's chain, with the game's own procedure
        // as its predecessor: use it again. Installing a second one would make its predecessor the subclass
        // above, which calls back into ours: a loop. Also when that subclass has since left (current is ours).
        const WindowInstallation owner = windowInstallationSnapshot();
        const bool live = owner.window == w && owner.previous && !owner.retired;
        if (live && current != owner.previous) {
            resetBindingWindowOwnership();
            hookedWindow.store(w, std::memory_order_release);
            windowProcedureReuses.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
    }
    if (current == windowProc) return false;
    AcquireSRWLockExclusive(&windowInstallationLock);
    const uint64_t generation = windowInstallation.generation + 1;
    windowInstallation = WindowInstallation{w, current, generation, false};
    ReleaseSRWLockExclusive(&windowInstallationLock);
    resetBindingWindowOwnership();
    SetLastError(0);
    const auto previous = (WNDPROC)SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)windowProc);
    const bool installed = previous || GetLastError() == 0;
    AcquireSRWLockExclusive(&windowInstallationLock);
    const bool same = windowInstallation.window == w && windowInstallation.generation == generation;
    if (same) {
        if (installed) windowInstallation.previous = previous ? previous : current;
        else windowInstallation.retired = true;
    }
    const bool live = same && installed && !windowInstallation.retired;
    ReleaseSRWLockExclusive(&windowInstallationLock);
    if (live) hookedWindow.store(w, std::memory_order_release);
    else {
        HWND expected = w;
        hookedWindow.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    }
    return live;
}
// False only when the window's procedure is in an unknown state. When another program subclassed the window
// after us, ours cannot be taken out without cutting that program's chain, and it does not need to be: while
// `stopping` is set windowProc hands every message straight to its predecessor (and only drops its own cached
// window geometry), and it stays that way until F6. So the installation is kept live, the stop is clean, and
// installWindow uses the same procedure again on re-arm.
static bool restoreWindow() {
    windowProcedureKept = false;
    const WindowInstallation owner = windowInstallationSnapshot();
    if (!owner.previous || owner.retired || !IsWindow(owner.window)) return true;
    const auto current = (WNDPROC)GetWindowLongPtrW(owner.window, GWLP_WNDPROC);
    // Native destruction can run during the query. Do not restore its predecessor
    // onto a newly recycled HWND. Query/switch still cannot serialize other installers.
    const WindowInstallation checked = windowInstallationSnapshot();
    if (checked.window != owner.window || checked.generation != owner.generation) return false;
    if (checked.retired) return true;
    if (current == windowProc) {
        SetLastError(0);
        const auto previous = SetWindowLongPtrW(owner.window, GWLP_WNDPROC, (LONG_PTR)owner.previous);
        if (!previous && GetLastError()) return false;
    } else if (current != owner.previous) {
        windowProcedureKept = true; // a later subclass holds our callback in its chain: left in place, passing on
        return true;
    }
    retireWindowInstallation(owner);
    return true;
}
static bool arm(const char*& reason, const char*& hooks) {
    headwearRenderReady=false;
    suspendHeldThrow(); // No pending body may outlive a partial enable or rollback.
    if (!beginCueSession()) {
        reason = "cue_retirement_pending";
        hooks = "retained";
        return false;
    }
    healthRecording.store(true, std::memory_order_relaxed);
    headDiagnosticRequested.store(true, std::memory_order_relaxed);
    // A stop shut the VR drive's switches (disableTrackedDriveHooks) and nothing else sets them: opened again here,
    // before any detour runs, when this session made the headset hooks. A failed enable shuts them again below
    // (disableNativeHooks). Nothing in a build without VR or on a session that plays on the screen.
    trackedDriveRearm();
    slowMotionReset(); // no old time debt across a stop
    const MH_STATUS enabled = MH_EnableHook(MH_ALL_HOOKS);
    if (enabled != MH_OK) {
        const bool rollback = awaitCueRetirement() && disableNativeHooks() == MH_OK;
        reason = enabled == MH_ERROR_CONFLICT ? "hook_entry_changed"
                                             : rollback ? "hook_enable_failed" : "hook_rollback_failed";
        if (enabled == MH_ERROR_CONFLICT)
            snprintf(faultDetail, sizeof faultDetail,
                     "native code changed after hook creation; retained trampolines cannot be re-used; restart required");
        hooks = rollback ? "removed" : "unknown";
        return false;
    }
    const uintptr_t slot = gameAt(fp::sig::navSlot);
    bool installedBehavior = replace(gameAt(fp::sig::behaviorSlot), (void*)originalBehavior, (void*)behavior);
    bool installedPoint =
        installedBehavior && replace(gameAt(fp::sig::pointSlot), (void*)originalPoint, (void*)point);
    bool installedNav = installedPoint && replace(slot, (void*)originalNav, (void*)nav);
    if (!installedNav || InterlockedCompareExchange(&protectionFailure, 0, 0)) {
        const bool rollback = rollbackDispatch(installedNav, installedPoint, installedBehavior);
        reason = rollback ? "dispatch_install_failed" : "dispatch_rollback_failed";
        hooks = rollback ? "removed" : "unknown";
        return false;
    }
    // The game window may have been rebuilt while stopped (re-arm): find it again.
    HWND window = hookedWindow.load(std::memory_order_acquire);
    if (!window || !IsWindow(window)) {
        window = gameOwnWindow();
        hookedWindow.store(window, std::memory_order_release);
    }
    if (!window || !installWindow(window)) {
        const bool rollback = rollbackDispatch(true, true, true);
        reason = rollback ? "window_install_failed" : "window_rollback_failed";
        hooks = rollback ? "removed" : "unknown";
        return false;
    }
    {
        SettingsGuard guard;
        rawWanted = rawMouse;
    }
    rawReconcile();
    armHeldThrow(); // Both lifetime hooks and the complete session now own their callbacks.
    headwearRenderReady=headwearHooksCreated&&headwearAdmitted;
    return true;
}
static fp::RawRegistration rawRegistration() {
    UINT count = 0;
    SetLastError(ERROR_SUCCESS);
    const UINT sized = GetRegisteredRawInputDevices(nullptr, &count, sizeof(RAWINPUTDEVICE));
    if ((sized == static_cast<UINT>(-1) && GetLastError() != ERROR_INSUFFICIENT_BUFFER) || count > 256) return {};
    fp::RawRegistration result;
    result.known = true;
    if (!count) return result;
    std::vector<RAWINPUTDEVICE> devices(count);
    const UINT found = GetRegisteredRawInputDevices(devices.data(), &count, sizeof(RAWINPUTDEVICE));
    if (found == static_cast<UINT>(-1) || found > devices.size()) return {};
    for (UINT i = 0; i < found; ++i) {
        const RAWINPUTDEVICE& device = devices[i];
        if (device.usUsagePage != 1 || device.usUsage != 2) continue;
        if (result.present) return {}; // An inconsistent snapshot cannot establish ownership.
        result.present = true;
        result.target = uintptr_t(device.hwndTarget);
        result.flags = device.dwFlags;
    }
    return result;
}
static bool rawReconcileTarget(HWND desired) {
    uintptr_t target = uintptr_t(rawTarget);
    const bool ok = fp::reconcileRawRegistration(
        uintptr_t(desired), target, rawRegistration,
        [](uintptr_t window) {
            RAWINPUTDEVICE device{1, 2, 0, HWND(window)};
            return RegisterRawInputDevices(&device, 1, sizeof device) != FALSE;
        },
        [] {
            RAWINPUTDEVICE device{1, 2, RIDEV_REMOVE, nullptr};
            return RegisterRawInputDevices(&device, 1, sizeof device) != FALSE;
        },
        [](bool registered) {
            AcquireSRWLockExclusive(&rawLock);
            const bool previous = InterlockedExchange(&rawRegistered, registered ? 1 : 0) != 0;
            if (!registered || previous != registered) rawLook = fp::RawLook{};
            ReleaseSRWLockExclusive(&rawLock);
        });
    rawTarget = HWND(target);
    return ok;
}
// Each raw registration belongs to a managed window generation, not just an HWND.
// Retire before reusing the same numeric target; failed cleanup retries next tick.
static uint64_t rawWindowGeneration = 0;
static void rawReconcile() {
    const WindowInstallation owner = windowInstallationSnapshot();
    const bool live = owner.previous && !owner.retired &&
                      owner.window == hookedWindow.load(std::memory_order_acquire) &&
                      IsWindow(owner.window);
    const uint64_t generation = live ? owner.generation : 0;
    if (rawWindowGeneration != generation) {
        if (!rawReconcileTarget(nullptr)) return;
        rawWindowGeneration = generation;
    }
    const bool want = rawWanted.load() && live;
    const bool reconciled = rawReconcileTarget(want ? owner.window : nullptr);
    const WindowInstallation checked = windowInstallationSnapshot();
    if (checked.generation != owner.generation || checked.window != owner.window ||
        checked.retired != owner.retired) {
        // A query/registration may overlap native destruction. This is cleanup
        // uncertainty, not evidence that the user's raw preference is unavailable.
        if (rawReconcileTarget(nullptr)) rawWindowGeneration = 0;
        return;
    }
    if (!reconciled && want) {
        SettingsGuard guard;
        rawWanted = false; // The settings page reports the effective fallback immediately.
    }
}
// Worker only: fresh ownership observations, no gameplay locks held while waiting.
static bool awaitRawRetirement() {
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        if (rawReconcileTarget(nullptr)) {
            rawWindowGeneration = 0;
            return true;
        }
        if (GetTickCount64() - start >= 1000) return false;
        Sleep(50);
    }
}
// Destruction is recorded by the callback, so a recycled HWND cannot hide it.
// A live installation is left alone even when a later subclass chains through it.
static std::atomic<unsigned> windowRehooks{0};
static fp::SwapWatch swapWatch;
static void rehookWindow() {
    const WindowInstallation owner = windowInstallationSnapshot();
    if (!owner.generation) return;
    if (!owner.retired && owner.previous && IsWindow(owner.window)) return;
    {
        HWND expected = owner.window;
        hookedWindow.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    }
    const HWND w = gameOwnWindow();
    if (w && installWindow(w)) ++windowRehooks;
}
// Worker thread: F7 stops only when held (fp::stopKeyStep); a short press shows
// a hint instead. Clearing compares against the press it decided on.
static const wchar_t* const stopHoldHint = L"Keep holding F7 to stop " FP_SHOWN_NAME L"...";
// EMTK switched the mod off and on again: disable stops as F7 does, a later enable re-arms as F6 does.
// emtkOff is EMTK's switch as last set; a re-arm is asked only by an off -> on change and only while it is on.
static volatile LONG rearmRequested = 0, emtkOff = 0;
// A re-arm done: running again, unless EMTK switched it off meanwhile (disable sets emtkOff before stopping,
// so one of the two writes of stopping here or there comes last and says stop).
static void rearmRunning() {
    InterlockedExchange(&rearmRequested, 0);
    InterlockedExchange(&stopping, 0);
    if (InterlockedCompareExchange(&emtkOff, 0, 0)) InterlockedExchange(&stopping, 1);
}
static void stopKeyTick() {
    ULONGLONG press = stopPress.load();
    const ULONGLONG release = stopRelease.load();
    const fp::StopKey step = fp::stopKeyStep(press, release, GetTickCount64(), gameWindow() != nullptr);
    if (step == fp::StopKey::idle) return;
    if (step == fp::StopKey::holding) {
        static ULONGLONG hintedPress = 0; // once per hold
        if (hintedPress != press) {
            hintedPress = press;
            modMessage(NoticeKind::info, stopHoldHint);
        }
        return;
    }
    if (!stopPress.compare_exchange_strong(press, 0)) return; // A new press arrived: decide it next tick.
    if (step == fp::StopKey::stop) {
        InterlockedExchange(&rearmRequested, 0);
        InterlockedExchange(&stopping, 1);
        releaseInput();
        return;
    }
    if (step == fp::StopKey::tap) {
        ++stopTaps;
        modMessage(NoticeKind::info, L"F7 ignored. Hold F7 for one second to stop " FP_SHOWN_NAME L".");
        return;
    }
}
// Stopped cleanly: the window procedure is gone, so F6 is read from the key
// state, only while a window of the game is frontmost. A key already held at
// the stop must be released first.
static void waitForRearmKey() {
    bool wasDown = true;
    for (;;) {
        Sleep(20);
        // Keep failed saves retryable while disabled, on the same writer thread.
        static unsigned saveTick = 0;
        if (++saveTick % 5 == 0) { saveFov(); profilePulse(false); }
        pumpNotice();
        if (InterlockedExchange(&rearmRequested, 0) && !InterlockedCompareExchange(&emtkOff, 0, 0))
            return; // EMTK switched the mod back on (enable)
        const bool down = (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
        if (down && !wasDown && gameWindow()) return;
        wasDown = down;
    }
}
// F6 after a clean F7: the same checks as activation, then a fresh session.
// Any failure is reported as an activation fault (restart required).
// ---- The game build: verified (the build this release was tested on, by its hash) or compatible (every
// signature in game_signatures.h resolves in it, and the hooks then prove they run: fp::HookHealth) ----
// The game's executable as the loader would map it, read from disk: the loaded image may already carry
// another mod's detours, and must not be what decides where the targets are.
static bool readGameFile(const wchar_t* path, std::vector<uint8_t>& mapped, fp::ImageView& view) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    std::vector<uint8_t> file;
    DWORD got = 0;
    bool ok = GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart < 64ll * 1024 * 1024;
    if (ok) {
        file.resize(static_cast<size_t>(size.QuadPart));
        ok = ReadFile(f, file.data(), static_cast<DWORD>(file.size()), &got, nullptr) && got == file.size();
    }
    CloseHandle(f);
    return ok && fp::mapPeFile(file.data(), file.size(), mapped, view);
}
static wchar_t unsupportedNotice[160]{};
// Targets found although some of their signatures no longer match (status: worth regenerating before an update).
static char degradedTargets[400]{};
// Resolves the layout from the game's file. On failure the unresolved targets go to the status file.
static bool resolveGameView(const fp::ImageView& file) {
    fp::ResolveReport report;
    fp::Layout candidate;
    if (fp::resolveLayout(file, candidate, report)) {
        if (!fp::validateNativeContracts(file, candidate, nativeContracts)) {
            snprintf(faultDetail, sizeof faultDetail, "native field contract failed: %s (%s)",
                     nativeContracts.firstRequired ? nativeContracts.firstRequired : "unknown",
                     fp::contractFailureText(nativeContracts.firstRequiredReason));
            swprintf_s(unsupportedNotice,
                       FP_SHOWN_NAME L": this Exanima native layout is not supported (%hs).",
                       nativeContracts.firstRequired ? nativeContracts.firstRequired : "field contract");
            return false;
        }
        layout = candidate;
        manualDefenseFieldMismatch = optionalContractFailed("manualDefense");
        int at = 0;
        degradedTargets[0] = 0;
        for (unsigned t = 0; t < fp::sig::targetCount && at >= 0 && at < static_cast<int>(sizeof degradedTargets); ++t)
            if (report.degraded[t])
                at += snprintf(degradedTargets + at, sizeof degradedTargets - at, "%s%s", at ? "," : "",
                               fp::sig::targetNames[t]);
        return true;
    }
    int at = snprintf(faultDetail, sizeof faultDetail, "%u of %u game targets unresolved:", report.failures,
                      static_cast<unsigned>(fp::sig::targetCount));
    for (unsigned t = 0; t < fp::sig::targetCount && at > 0 && at < static_cast<int>(sizeof faultDetail); ++t)
        if (report.why[t] != fp::Unresolved::none)
            at += snprintf(faultDetail + at, sizeof faultDetail - at, " %s (%s)", fp::sig::targetNames[t],
                           fp::unresolvedText(report.why[t]));
    swprintf_s(unsupportedNotice,
               FP_SHOWN_NAME L": this Exanima version is not supported (%u game functions not found). "
                             L"Nothing was changed.",
               report.failures);
    return false;
}
// ---- Other programs' hooks on the functions this mod hooks or calls, or in its dispatch slots
// ([Compat] OtherHooks, fp::chainAllowed). Chained: this mod's hooks go on top of theirs, and its slots
// call through to what they put there (and give it back on stop). ----
static fp::OtherHooks otherHooks = fp::OtherHooks::ask;
static bool chained =
    false; // this game session runs on top of another program's hooks (sticky: F6 re-arms too)
static wchar_t otherHooksNotice[240]{};
static char otherHooksNames[160]{}; // status: which targets were already hooked
// The launcher's prompt: the player said yes for this game process (allowOtherHooks, called before enable).
static volatile LONG playerApproved = 0;
static bool slotTaken(fp::sig::Target slot, fp::sig::Target original) {
    return *reinterpret_cast<uintptr_t*>(gameAt(slot)) != gameAt(original);
} // no longer the game's own function
// True to go on: nothing else hooked, or chaining is allowed. The function entries are compared with the
// game's file; the slots with the game's own functions.
// The engine log path for mod messages (modMessage): data and a call only, no hook. Withheld (the
// messages go to the file) when its code differs from the reviewed bytes, in the file or loaded.
static bool admitEngineLogEntries(const fp::ImageView& file) {
    bool admitted = false;
    __try {
        admitted = layout.optionalGroupAvailable("engineLog") && loadedOptionalContractsImpl(file, "engineLog");
    } __except (EXCEPTION_EXECUTE_HANDLER) { admitted = false; }
    if (!admitted)
        for (unsigned t = 0; t < fp::sig::targetCount; ++t) {
            const char* group = fp::sig::targetOptionalGroups[t];
            if (group && !strcmp(group, "engineLog")) layout.rva[t] = 0;
        }
    engineLogAdmitted.store(admitted, std::memory_order_release);
    return true;
}
static bool otherHooksCheckView(const fp::ImageView& file) {
    admitEngineLogEntries(file);
    if (!admitManualDefenseEntries(file) ||
        !admitAttackVariantsEntries(file) ||
        !admitHeldThrowEntries(file) ||
        !admitHeadwearRenderEntries(file) ||
        !admitViewEffectsEntries(file) ||
        !admitSilhouetteEntries(file) ||
        !admitMaterialIdsEntries(file) ||
        !admitTextureReplaceEntries(file) ||
        !admitSavedBloodEntries(file)) {
        otherHooksNotice[0] = 0; // Do not reuse a previous successful chaining notice for this restart.
        return false;
    }
    fp::sig::Target found[8];
    unsigned n = fp::patchedEntries(
        file, layout,
        [](uint32_t rva, uint8_t* out) {
            // The linker hook went in before this scan (installLinkHookEarly): its patch is the mod's own.
            if (matid::linkHooked.load() && rva == layout.rva[fp::sig::programLink])
                return memcpy(out, programLinkEntry, 16), true;
            return memcpy(out, reinterpret_cast<const void*>(base + rva), 16), true;
        }, found,
        8);
    const fp::sig::Target slots[3][2] = {{fp::sig::navSlot, fp::sig::navSampler},
                                         {fp::sig::behaviorSlot, fp::sig::playerBehavior},
                                         {fp::sig::pointSlot, fp::sig::aimPoint}};
    for (const auto& sl : slots)
        if (slotTaken(sl[0], sl[1])) {
            if (n < 8) found[n] = sl[0];
            ++n;
        }
    if (!n) return true;
    int at = 0;
    otherHooksNames[0] = 0;
    for (unsigned i = 0; i < n && i < 8 && at >= 0 && at < static_cast<int>(sizeof otherHooksNames); ++i)
        at += snprintf(otherHooksNames + at, sizeof otherHooksNames - at, "%s%s", i ? "," : "",
                       fp::sig::targetNames[found[i]]);
    const bool emtkLoaded = GetModuleHandleW(L"emtk_framework.dll") != nullptr;
    if (fp::chainAllowed(otherHooks, chained || emtkLoaded || InterlockedCompareExchange(&playerApproved, 0, 0) != 0)) {
        chained = true;
        swprintf_s(
            otherHooksNotice,
            FP_SHOWN_NAME L": running on top of another mod's hooks (%hs). Hold F7 if anything goes wrong.",
            otherHooksNames);
        return true;
    }
    snprintf(faultDetail, sizeof faultDetail, "already hooked by another program: %s", otherHooksNames);
    swprintf_s(otherHooksNotice,
               otherHooks == fp::OtherHooks::refuse
                   ? FP_SHOWN_NAME L": another mod already hooks %hs. Not started (OtherHooks=refuse)."
                   : FP_SHOWN_NAME L": another mod already hooks %hs. Not started: run ExCamera.exe to "
                                   L"choose, or set OtherHooks=allow.",
               otherHooksNames);
    return false;
}
static bool otherHooksCheck(const wchar_t* executable) {
    std::vector<uint8_t> mapped;
    fp::ImageView file;
    if (!readGameFile(executable, mapped, file)) {
        snprintf(faultDetail, sizeof faultDetail, "Exanima.exe could not be read");
        return false;
    }
    return otherHooksCheckView(file);
}
// The dispatch slots' current owners become what this mod's replacements call: the game's own functions,
// or (chained) another program's. Never this mod's own replacements (a stop that did not roll back).
static uintptr_t nav(void*, float);
static void behavior(uintptr_t);
static void point(uintptr_t, float*);
static bool adoptDispatch() {
    const uintptr_t n = *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::navSlot)),
                    b = *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::behaviorSlot)),
                    p = *reinterpret_cast<uintptr_t*>(gameAt(fp::sig::pointSlot));
    const bool own = n == gameAt(fp::sig::navSampler) && b == gameAt(fp::sig::playerBehavior) &&
                     p == gameAt(fp::sig::aimPoint);
    if (!own && !chained) return false;
    if (!n || !b || !p || n == (uintptr_t)&nav || b == (uintptr_t)&behavior || p == (uintptr_t)&point)
        return false;
    originalNav = (Nav)n;
    originalBehavior = (Behavior)b;
    originalPoint = (Point)p;
    return true;
}
static fp::HookHealth hookHealth;
static volatile LONG hookFault = 0;
static const wchar_t* const hookSilentNotice =
    FP_SHOWN_NAME L" stopped: this Exanima version does not run one of its hooks. Overhead restored.";
static const char* hookHealthText() {
    static char text[48];
    if (hookHealth.verdict == fp::HealthVerdict::passed) return "passed";
    if (hookHealth.verdict != fp::HealthVerdict::failed) return "watching";
    snprintf(text, sizeof text, "failed:%s", fp::healthHookNames[hookHealth.silent]);
    return text;
}
// Worker thread. On a build that is only compatible, a per-tick hook that never runs during play means the
// game no longer goes through it: the mod stops and restores the game rather than run half-hooked. On the
// verified build the result is only reported (its hooks were checked in play).
static void hookHealthTick() {
    if (hookHealth.decided) return;
    uint32_t hits[fp::healthHooks];
    for (unsigned k = 0; k < fp::healthHooks; ++k) hits[k] = healthHits[k].load(std::memory_order_relaxed);
    AcquireSRWLockShared(&cameraLock);
    const bool parked = park.active;
    ReleaseSRWLockShared(&cameraLock);
    const bool inPlay = InterlockedCompareExchange(&active, 0, 0) != 0 && !parked &&
                        !InterlockedCompareExchange(&parkedNow, 0, 0) &&
                        *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)) != 0 &&
                        gameWindow() != nullptr;
    const auto verdict = fp::healthStep(hookHealth, inPlay, *reinterpret_cast<uint32_t*>(gameAt(fp::sig::gameClock)), hits);
    // A late admitted increment is harmless: totals are never reset, and the
    // next installation takes its own start snapshot before testing progress.
    if (hookHealth.decided) healthRecording.store(false, std::memory_order_relaxed);
    if (verdict == fp::HealthVerdict::failed && (!verifiedBuild || chained)) {
        snprintf(faultDetail, sizeof faultDetail, "hook not firing during play: %s",
                 fp::healthHookNames[hookHealth.silent]);
        InterlockedExchange(&hookFault, 1);
        InterlockedExchange(&stopping, 1);
    }
}
static bool rearm(const wchar_t* executable) {
    setActivationPhase(fp::ActivationPhase::starting);
    viewMode = 0;                 // a fresh session starts in first person
    f6HeldView = -1;              // whatever view an F6 hold left
    knockdownOwnsView = false;
    rearmedAt = GetTickCount64(); // before the window procedure returns (a queued F6 must not toggle)
    if (!otherHooksCheck(executable)) {
        reportFault("rearm_native_conflict", "removed", "not_required",
                    otherHooksNotice[0] ? otherHooksNotice : nullptr);
        return false;
    }
    if (!adoptDispatch()) {
        reportFault("rearm_dispatch_conflict", "removed", "not_required");
        return false;
    }
    {
        CameraGuard guard; // stopping is still set: callbacks publish nothing meanwhile.
        park = Park{};
        for (Retired& r : retired) r = Retired{};
        InterlockedExchange(&parkedNow, 0);
        savedCamera = savedView = savedController = savedRoot = savedScene = 0;
        InterlockedExchange(&pendingRestore, 0);
        fp::holdEnd(headHold);
        publishHold();
        resetViewHistory();
        inputClock = ~0u;
    }
    stopPress = 0;
    stopRelease = 0;
    // A re-arm is a fresh installation, including newly adopted dispatch-slot
    // owners. A previous session's passed verdict cannot verify these hooks.
    hookHealth = fp::HookHealth{};
    InterlockedExchange(&hookFault, 0);
    const char* reason = "";
    const char* hooks = "";
    if (!arm(reason, hooks)) {
        reportFault(reason, hooks, "not_required");
        return false;
    }
    InterlockedExchange(&restored, 0);
    ++stopRearms;
    rearmedAt = GetTickCount64();
    rearmRunning();
    return true;
}
// Loaded by EMTK at the game's entry point (or by our launcher as soon as kernel32 is mapped), the DLL starts
// before the game has made its window or its GL context. Our DLL imports OpenGL32 itself, so a loaded opengl32 says
// nothing; and the first visible window may be a splash. Readiness is the game's own signal instead: its DC global
// set, which happens only once its context is current on its window (gameOwnWindow). Bounded; every check after
// runs unchanged.
static constexpr ULONGLONG gameReadyWaitMs = 300000; // 5 minutes: a slow disk can take long to the title
static bool waitForGame() {
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        if (const HWND window = gameOwnWindow()) {
            hookedWindow.store(window, std::memory_order_release);
            return true;
        }
        if (InterlockedCompareExchange(&stopping, 0, 0) || GetTickCount64() - start >= gameReadyWaitMs) return false;
        Sleep(100);
    }
}
// Task faults. The game's task loop (0x263C0) catches a throw from any task's update (vtable +0x1C0),
// clears that task's events and shows "Task fatal error. Task execution halted." without saying where it
// came from. A first-chance handler notes each distinct exception (code, where it was raised, the first
// ExCamera and game frames on its stack); the worker appends new ones to fault-log.txt beside the DLL and
// the status file carries the latest, so the next halt names its source. It only observes: every
// exception continues to its own handler.
struct FaultRecord {
    DWORD code;
    unsigned count;
    uintptr_t at, ours, game, caller[2]; // at: raw address; ours/game: module offsets of the first frame in each,
                                         // or 0; caller: the next two game frames above game
    FILETIME last;
    bool logged;
};
static FaultRecord faultRecords[16];
static volatile LONG faultRecordCount = 0, faultRecordBusy = 0, faultsSeen = 0, faultNewest = -1;
static thread_local bool inFaultRecord = false;
static uintptr_t imageEnd(uintptr_t image) {
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + dos->e_lfanew);
    return image + nt->OptionalHeader.SizeOfImage;
}
static thread_local bool inNativeSettingsMaintenance = false;
static LONG CALLBACK recordFault(EXCEPTION_POINTERS* info) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if (!inFaultRecord) faultCountedOurs = false; // a new exception on this thread (state.inl countModFault)
    // Informational codes (thread names, debug strings), debugger traps, and C++ throws caught inside our
    // own native Settings maintenance guard are not faults.
    if ((code & 0xC0000000u) == 0x40000000u || code == EXCEPTION_BREAKPOINT || code == EXCEPTION_SINGLE_STEP ||
        (code == 0xE06D7363u && inNativeSettingsMaintenance) || inFaultRecord)
        return EXCEPTION_CONTINUE_SEARCH;
    InterlockedIncrement(&faultsSeen);
    const uintptr_t raised = reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress);
    // faults_seen is every exception in the process, whoever handles it. One raised inside this DLL is the
    // mod's; so is one a hook boundary counts (countFaultAndHandle / countFaultAndContinue).
    if (const uintptr_t image = reinterpret_cast<uintptr_t>(module); image && raised >= image && raised < imageEnd(image))
        countModFault();
    // A storm (the same fault every frame) is only counted once its record is well established, without the
    // stack walk; the walk, and a record of its own, stay for every new exception, so a later one is named.
    if (!InterlockedCompareExchange(&faultRecordBusy, 1, 0)) {
        bool counted = false;
        for (LONG i = 0; i < faultRecordCount && !counted; ++i)
            if (faultRecords[i].code == code && faultRecords[i].at == raised && faultRecords[i].count >= 64) {
                ++faultRecords[i].count;
                GetSystemTimeAsFileTime(&faultRecords[i].last);
                counted = true;
            }
        InterlockedExchange(&faultRecordBusy, 0);
        if (counted) return EXCEPTION_CONTINUE_SEARCH;
    }
    inFaultRecord = true;
    const uintptr_t ours0 = reinterpret_cast<uintptr_t>(module), game0 = base;
    uintptr_t ours = 0, game = 0, caller[2]{};
    int callers = 0;
    __try {
        const uintptr_t oursEnd = ours0 ? imageEnd(ours0) : 0, gameEnd = game0 ? imageEnd(game0) : 0;
        CONTEXT c = *info->ContextRecord;
        if (code != EXCEPTION_STACK_OVERFLOW)
            for (int i = 0; i < 48 && c.Rip && (!ours || callers < 2); ++i) {
                const uintptr_t ip = c.Rip;
                if (!ours && ip >= ours0 && ip < oursEnd) ours = ip - ours0;
                if (ip >= game0 && ip < gameEnd) {
                    if (!game) game = ip - game0;
                    else if (callers < 2) caller[callers++] = ip - game0;
                }
                const DWORD64 lookupIp = i > 0 ? c.Rip - 1 : c.Rip;
                DWORD64 image = 0;
                PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(lookupIp, &image, nullptr);
                if (!entry) {
                    if (i > 0) break;
                    c.Rip = *reinterpret_cast<const DWORD64*>(c.Rsp);
                    c.Rsp += 8;
                } else {
                    void* data = nullptr;
                    DWORD64 frame = 0;
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, lookupIp, entry, &c, &data, &frame, nullptr);
                }
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    const uintptr_t at = raised;
    if (!InterlockedCompareExchange(&faultRecordBusy, 1, 0)) {
        const LONG n = faultRecordCount;
        LONG i = 0;
        while (i < n && !(faultRecords[i].code == code && faultRecords[i].at == at && faultRecords[i].ours == ours &&
                          faultRecords[i].game == game && faultRecords[i].caller[0] == caller[0]))
            ++i;
        if (i == n) {
            if (n < LONG(std::size(faultRecords))) {
                faultRecordCount = n + 1;
            } else { // full: reuse the longest-quiet record, one already in the log if there is one. With none
                     // (the log cannot be written) the oldest goes all the same: the newest fault is the one to keep.
                i = 0;
                for (LONG k = 1; k < n; ++k)
                    if (faultRecords[k].logged != faultRecords[i].logged
                            ? faultRecords[k].logged
                            : CompareFileTime(&faultRecords[k].last, &faultRecords[i].last) < 0)
                        i = k;
            }
            faultRecords[i] = {code, 0, at, ours, game, {caller[0], caller[1]}, {}, false};
        }
        ++faultRecords[i].count;
        GetSystemTimeAsFileTime(&faultRecords[i].last);
        faultNewest = i;
        InterlockedExchange(&faultRecordBusy, 0);
    }
    inFaultRecord = false;
    return EXCEPTION_CONTINUE_SEARCH;
}
static void formatFault(const FaultRecord& r, char* out, size_t size) {
    const uintptr_t ours0 = reinterpret_cast<uintptr_t>(module);
    char where[40];
    if (r.at >= ours0 && r.at < imageEnd(ours0))
        std::snprintf(where, sizeof where, "excamera+0x%llx", static_cast<unsigned long long>(r.at - ours0));
    else if (base && r.at >= base && r.at < imageEnd(base))
        std::snprintf(where, sizeof where, "exanima+0x%llx", static_cast<unsigned long long>(r.at - base));
    else
        std::snprintf(where, sizeof where, "0x%llx", static_cast<unsigned long long>(r.at));
    std::snprintf(out, size, "0x%08lx at %s excamera_frame=0x%llx game_frames=0x%llx,0x%llx,0x%llx x%u", r.code, where,
                  static_cast<unsigned long long>(r.ours), static_cast<unsigned long long>(r.game),
                  static_cast<unsigned long long>(r.caller[0]), static_cast<unsigned long long>(r.caller[1]), r.count);
}
// Worker thread: append each new record to fault-log.txt with the local time it was last seen. A log over
// faultLogLimit is first renamed fault-log.old.txt (replacing the one before) and a new one started. A record
// counts as logged only once its line is in the file: a file that cannot be opened or written is tried again,
// faultLogRetryMs after the failure (a read-only folder is not asked twice a second for the whole session).
static constexpr ULONGLONG faultLogLimit = 256 * 1024, faultLogRetryMs = 5000;
static void logFaults() {
    static ULONGLONG failedAt = 0; // worker only; 0: the last attempt worked
    if (failedAt && GetTickCount64() - failedAt < faultLogRetryMs) return;
    if (!statusPath[0] || InterlockedCompareExchange(&faultRecordBusy, 1, 0)) return;
    FaultRecord fresh[std::size(faultRecords)];
    LONG slot[std::size(faultRecords)];
    LONG n = 0;
    for (LONG i = 0; i < faultRecordCount; ++i)
        if (!faultRecords[i].logged) {
            slot[n] = i;
            fresh[n++] = faultRecords[i];
        }
    InterlockedExchange(&faultRecordBusy, 0);
    if (!n) return;
    const std::wstring path = besideStatusFile(L"fault-log.txt"), old = besideStatusFile(L"fault-log.old.txt");
    if (path.empty()) return;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) &&
        ((ULONGLONG(info.nFileSizeHigh) << 32) | info.nFileSizeLow) > faultLogLimit)
        MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING); // if it cannot move, the log just keeps growing
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"a") || !f) {
        failedAt = GetTickCount64() | 1;
        return;
    }
    bool written[std::size(faultRecords)]{}, allWritten = true;
    for (LONG i = 0; i < n; ++i) {
        FILETIME local;
        SYSTEMTIME t;
        FileTimeToLocalFileTime(&fresh[i].last, &local);
        FileTimeToSystemTime(&local, &t);
        char line[200];
        formatFault(fresh[i], line, sizeof line);
        written[i] = std::fprintf(f, "%04u-%02u-%02u %02u:%02u:%02u build %s: %s\n", t.wYear, t.wMonth, t.wDay, t.wHour,
                                  t.wMinute, t.wSecond, FP_BUILD, line) > 0;
        allWritten = allWritten && written[i];
    }
    if (fclose(f) != 0) { // the buffered lines did not reach the file
        failedAt = GetTickCount64() | 1;
        return;
    }
    failedAt = allWritten ? 0 : GetTickCount64() | 1;
    // Mark what was written. The handler may have reused a slot meanwhile (a full table gives up its oldest
    // record, logged or not), so the identity is compared before a slot is marked.
    for (int tries = 0; InterlockedCompareExchange(&faultRecordBusy, 1, 0); ++tries) {
        if (tries >= 200) return; // the handler is busy: these lines may be written once more next time
        Sleep(1);
    }
    for (LONG i = 0; i < n; ++i) {
        FaultRecord& r = faultRecords[slot[i]];
        if (written[i] && r.code == fresh[i].code && r.at == fresh[i].at && r.ours == fresh[i].ours &&
            r.game == fresh[i].game && r.caller[0] == fresh[i].caller[0])
            r.logged = true;
    }
    InterlockedExchange(&faultRecordBusy, 0);
}
// The worker's running snapshot includes the shared activation acknowledgement.
// The first ten seconds after each spawn (a new player root), two lines a second to spawn-log.txt beside
// the DLL: what the first-person hide waits on. The file is rewritten at each spawn, so it stays small.
static bool spawnLogWanted() {
#if FP_DEV_TOOLS
    return true;
#else
    static const int enabled = [] {
        wchar_t v[8]{};
        return (GetEnvironmentVariableW(L"EXCAMERA_SPAWN_LOG", v, 8) > 0 && v[0] != L'0') ||
               (GetEnvironmentVariableW(L"EXCAMERA_PROFILE", v, 8) > 0 && v[0] != L'0')
            ? 1
            : 0;
    }();
    return enabled != 0;
#endif
}
static void logSpawn() {
    if (!spawnLogWanted()) return;
    static uintptr_t lastRoot = 0;
    static ULONGLONG since = 0;
    const uintptr_t root = base ? *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)) : 0;
    const ULONGLONG now = GetTickCount64();
    const bool fresh = root && root != lastRoot;
    lastRoot = root;
    if (fresh) since = now;
    if (!since || now - since > 10000 || !statusPath[0]) return;
    bool owned = false, sameRoot = false, parked = false;
    AcquireSRWLockShared(&cameraLock);
    __try {
        __try {
            parked = park.active;
            sameRoot = root == savedRoot;
            owned = InterlockedCompareExchange(&pendingRestore, 0, 0) && !parked &&
                    !InterlockedCompareExchange(&restorationUnknown, 0, 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    } __finally {
        ReleaseSRWLockShared(&cameraLock);
    }
    FILE* const f = openBesideStatus(L"spawn-log.txt", fresh ? L"w" : L"a");
    if (!f) return;
    std::fprintf(f, "t=%5llu active=%ld ready=%ld owned=%d same_root=%d park=%d view=%d head_scan=%u head_nodes=%u "
                    "hidden_faces=%u wear_draws=%u scopes=%u head_skips=%u masked=%u parks=%u rearms=%u\n",
                 static_cast<unsigned long long>(now - since), InterlockedCompareExchange(&active, 0, 0),
                 InterlockedCompareExchange(&cameraReady, 0, 0), owned ? 1 : 0, sameRoot ? 1 : 0, parked ? 1 : 0,
                 viewMode.load(), headWearScanState.load(), hiddenHeadNodes.load(), headwearRenderHidden.load(),
                 headwearRenderDraws.load(), supersampleScopes.load(), firstPersonHeadDrawsSkipped.load(),
                 maskedDraws.load(), parks.load(), rearms.load());
    fclose(f);
}
static void writeRunningStatus(FILE* f, const Aim& a) {
    const auto names = readHandNamesStatus();
    const float nearStatus = readRenderedNearStatus();
    char dragName[17]{};
    const unsigned dragFlags = dragFlagsStatus.load(std::memory_order_relaxed);
    if (dragFlags) snprintf(dragName, sizeof dragName, "0x%x", dragFlags);
    fp::JsonOut j(f);
    writeActivationStatus(j);
    j.boolean("installed", true);
    j.num("nav_thread", InterlockedCompareExchange(&navThread, 0, 0));
    j.num("swap_thread", InterlockedCompareExchange(&swapThread, 0, 0));
    // Dev builds: the damage routine's thread (the hit handler's), the blood job's (the queue drain's), and ours.
    j.unum("hit_thread", hitThread.load());
    j.unum("drain_thread", bloodJobThread.load());
    j.num("our_thread", InterlockedCompareExchange(&swapThread, 0, 0));
    j.num("active", InterlockedCompareExchange(&active, 0, 0));
    j.unum("samples", samples.load());
    j.unum("controls", controlCalls.load());
    j.unum("point_calls", pointCalls.load());
    j.unum("relaxed_steps", relaxedSteps.load());
    j.num("swap_calls", InterlockedCompareExchange(&swapCalls, 0, 0));
    j.num("native_cursor_updates", InterlockedCompareExchange(&nativeCursorUpdates, 0, 0));
    j.hex("root", a.root);
    j.real("yaw", a.yaw);
    j.real("pitch", a.pitch);
    j.reals("target", a.point, 3);
    j.unum("walk_targets", walkTargets.load());
    j.unum("combat_steps", combatSteps.load());
    j.str("manual_defense_capability", manualDefenseReasonText());
    j.str("fp_defense_requested", fpManualGuard.load() ? "manual" : "automatic");
    j.str("tp_defense_requested", tpManualGuard.load() ? "manual" : "automatic");
    j.str("fp_defense_effective", manualDefenseReady.load() && fpManualGuard.load() ? "manual" : "automatic");
    j.str("tp_defense_effective", manualDefenseReady.load() && tpManualGuard.load() ? "manual" : "automatic");
    j.str("attack_variant_capability", attackVariantsReasonText());
    j.unum("attack_variant_admissions", attackVariantAdmissions.load());
    j.unum("attack_variant_withdrawals", attackVariantWithdrawals.load());
    j.unum("attack_variant_owner_faults", attackVariantOwnerFaults.load());
    j.unum("attack_variant_handoffs", attackVariantHandoffs.load());
    j.str("held_throw_capability", heldThrowReasonText());
    j.boolean("held_throw_ready", heldThrowReady.load());
    j.unum("guard_denied", guardDenied.load());
    j.unum("guard_withdrawals", guardWithdrawals.load());
    {
        const int parry = parryDirectionMode.load();
        j.str("parry_direction", parry == fp::parryStrict ? "strict" : parry == fp::parryAssisted ? "assisted" : "automatic");
    }
    j.unum("parry_assisted", parryAssisted.load());
    j.unum("parry_strict_matches", parryStrictMatches.load());
    j.unum("parry_strict_refusals", parryStrictRefusals.load());
    // Controller: which XInput loaded ("none" while every controller button is unbound), the connected slots (bit i
    // is XInput slot i; pad_index the lowest, -1 none; all of them are read as one pad) and what it did. If a
    // button is bound, a pad is plugged in and pad_index stays -1 or pad_buttons_seen stays 0, XInput is not seeing
    // it (Steam Input may be holding it).
    j.str("pad_xinput", padLibrary.load());
    {
        const unsigned slots = padSlots.load();
        int lowest = -1;
        for (int i = 3; i >= 0; --i)
            if (slots & (1u << i)) lowest = i;
        j.num("pad_index", lowest);
        j.unum("pad_slots", slots);
    }
    j.unum("pad_buttons_seen", padButtonsSeen.load());
    j.unum("pad_kicks", padKicks.load());
    j.unum("pad_jumps", padJumps.load());
    j.unum("pad_guard_polls", padGuardPolls.load());
    j.unum("pad_parry_picks", padParryPicks.load());
    j.unum("pad_shoulder_swaps", padShoulders.load());
    j.unum("unexpected_relaxed_steps", unexpectedRelaxedSteps.load());
    j.num("fov", selectedFov.load());
    j.boolean("settings_saved", !settingsSavePending() && pendingModsByModSave.load(std::memory_order_acquire) < 0);
    j.boolean("settings_widened", nativeSettingsWidened.load());
    {
        char at[24];
        std::snprintf(at, sizeof at, "0x%llx", static_cast<unsigned long long>(nativeSettingsFaultAt.load()));
        j.str("settings_fault_at", at); // module offset of the first Settings refusal, 0x0 while healthy
    }
    {
        char last[200] = "";
        if (!InterlockedCompareExchange(&faultRecordBusy, 1, 0)) {
            if (faultNewest >= 0) formatFault(faultRecords[faultNewest], last, sizeof last);
            InterlockedExchange(&faultRecordBusy, 0);
        }
        j.num("faults_seen", InterlockedCompareExchange(&faultsSeen, 0, 0));
        j.num("mod_faults", InterlockedCompareExchange(&modFaults, 0, 0)); // the launcher's safe-start question
        j.str("fault_last", last); // the newest distinct exception; fault-log.txt has them all
    }
    j.unum("settings_dispatches", nativeSettingsDispatches.load());
    j.unum("settings_steps", nativeSettingsSteps.load());
    j.unum("settings_refused", nativeSettingsRefused.load()); // kind<<24 | flags of the last control refused
    {
        char frames[160];
        std::snprintf(frames, sizeof frames, "%d,%d,%d,%d,%d,%d,%d,%d,%d", nativeSettingsFrames[0].load(), nativeSettingsFrames[1].load(),
                      nativeSettingsFrames[2].load(), nativeSettingsFrames[3].load(), nativeSettingsFrames[4].load(), nativeSettingsFrames[5].load(),
                      nativeSettingsFrames[6].load(), nativeSettingsFrames[7].load(), nativeSettingsFrames[8].load());
        j.str("settings_frames", frames); // root x,y,w,h; Graphics, Controls, Controller widths; frame scale x100; UI scale
    }
    j.boolean("tracking_requested", trackingEnabled.load());
    j.num("tracking_transport", static_cast<int>(trackingReceiver.status()));
    const auto tracker = trackingReceiver.snapshot();
    const auto trackingNow = GetTickCount64();
    j.boolean("tracking_fresh", tracker.valid && trackingNow >= tracker.received &&
                               trackingNow - tracker.received <= fp::trackingStaleMs);
    j.num("cursor_free", cursorFreeNow() ? 1 : 0);
    j.num("raw_mouse", InterlockedCompareExchange(&rawRegistered, 0, 0));
    j.unum("side_flips", sideFlips.load());
    j.str("helmet", helmetMode.load() == fp::HelmetMode::hide ? "hide" : "show");
    j.unum("head_wear_nodes", headWearNodes.load());
    j.unum("head_wear_scan_state", headWearScanState.load());
    j.unum("head_wear_walked", headWearWalked.load());
    j.unum("head_wear_rejected", headWearRejected.load());
    j.unum("head_wear_scan_limit", headWearScanLimit.load());
    j.unum("hidden_head_nodes", hiddenHeadNodes.load());
    j.unum("first_person_head_draws_skipped", firstPersonHeadDrawsSkipped.load());
    j.boolean("headwear_render_ready",headwearRenderReady.load());
    j.unum("headwear_render_draws",headwearRenderDraws.load());
    j.unum("headwear_render_hidden_faces",headwearRenderHidden.load());
    j.unum("headwear_render_stable_faces",headwearRenderStable.load());
    j.unum("headwear_render_fallbacks",headwearRenderFallbacks.load());
    j.unum("headwear_render_faults",headwearRenderFaults.load());
    j.unum("helmet_blocking", helmetBlocking.load());
    j.unum("helmet_unknown", helmetUnknown.load());
    j.unum("helmet_tests", helmetTests.load());
    j.unum("hidden_meshes", hiddenMeshes.load());
    j.unum("masked_draws", maskedDraws.load());
    j.unum("hide_overflow", hideOverflow.load());
    j.num("sector_thread", InterlockedCompareExchange(&sectorThread, 0, 0));
    j.unum("cover_passes_skipped", coverPassesSkipped.load());
    j.unum("aim_holds", aimHolds.load());
    j.unum("head_steady_ticks", steadyTicks.load());
    j.unum("window_freezes", windowFreezes.load());
    j.unum("spine_bend_ticks", spineBendTicks.load());
    j.unum("crouch_ticks", crouchTicks.load());
    j.unum("door_holds", doorHolds.load());
    j.str("drag", dragName, 16);
    j.unum("hold_notches", holdNotches.load());
    j.fixed("hold_target", static_cast<double>(holdTarget.load()), 3);
    j.fixed("hold_applied", static_cast<double>(holdApplied.load()), 3);
    j.unum("hold_placements", holdPlacements.load());
    j.unum("warps_skipped", warpsSkipped.load());
    j.unum("grabs_refused", grabsRefused.load());
    j.unum("drop_spots", dropSpots.load());
    j.num("grab_range", grabRange.load());
    j.unum("window_rehooks", windowRehooks.load());
    j.unum("window_procedure_reuses", windowProcedureReuses.load()); // re-arms onto a procedure a stop left in place
    j.num("swap_starved", swapWatch.starved ? 1 : 0);
    j.num("cursor_clipped", InterlockedCompareExchange(&cursorClipped, 0, 0));
    j.num("view_fault", viewFault.load());
    j.num("attack_cue", attackCue.load(std::memory_order_relaxed) ? 1 : 0);
    j.num("cue_state", cueState.load());
    j.unum("cue_draws", cueDraws.load());
    j.num("cue_gl", cueGl.load());
    j.boolean("cue_binding_failed", cueBindingFailed.load());
    j.boolean("view_effects_hooked", viewEffectsHooked);
    j.boolean("silhouette_hooked", silhouetteHooked);
    j.unum("silhouette_replays", silhouetteReplays.load());
    j.unum("silhouette_faults", silhouetteFaults.load());
    j.unum("held_detail_frames", heldDetailFrames.load());
    j.unum("held_detail_unanchored", heldDetailUnanchored.load());
    wd::status(j);
    j.num("game_blood_found", gameBloodFound.load()); // 1: the game's own blood routine was found once and is used
    j.unum("wounds_taken", woundsTaken.load());
    j.unum("wounds_retired", woundsRetired.load());
    j.unum("wound_faults", woundFaults.load());
    j.unum("wound_skin_mapped", woundSkinMapped.load());
    j.unum("wound_skin_unmapped", woundSkinUnmapped.load());
    {   // Why wounds did not map onto skin (wounds_bake.inl WoundUnmapped), "reason: count; ..."
        std::string reasons;
        for (unsigned k = 0; k < unmappedReasonCount; ++k)
            if (const unsigned n = woundUnmappedReasons[k].load())
                reasons += std::string(reasons.empty() ? "" : "; ") + woundUnmappedNames[k] + ": " + std::to_string(n);
        j.str("wound_skin_unmapped_reasons", reasons.c_str());
    }
    j.unum("wound_skin_bakes", woundSkinBakes.load());
    j.unum("wound_skin_draws", woundSkinDraws.load());
    j.unum("wound_skin_own_handed", woundSkinOwnHanded.load()); // own first-person mesh: headwear path
    j.unum("wound_skin_faults", woundSkinFaults.load());
    // Skin programs seen reading the spec map as the wet-skin copy writes it (R, G gloss, B metal), and not.
    j.unum("wound_skin_spec_reads", woundSkinSpecReads.load());
    // The game's own skin blood (vertex colour alpha) read for pool placement: reads, and bloodied points found.
    j.unum("game_skin_blood_reads", gameSkinBloodReads.load());
    j.unum("game_skin_blood_points", gameSkinBloodPoints.load());
    j.unum("wound_skin_spec_other", woundSkinSpecOther.load());
    // Blood lighting (wounds.inl MeshLights): lights copied at material draws, copies refused because the state
    // was packed for another node (state +A0 != node +130), and lights in use the last frame.
    j.unum("mesh_lights_captured", meshLightsCaptured.load());
    j.unum("mesh_lights_mismatched", meshLightsMismatched.load());
    j.unum("blood_game_lights", gameLightsUsed.load());
    j.unum("blood_light_set_changes", gameLightsSetChanges.load());
    j.unum("blood_light_fixed_frames", gameLightsFallbackFrames.load());
    // The game's own weapon blood stains kept as drawn (254 in the held mask): stain draws marked, skipped, frames kept.
    j.unum("game_blood_stain_draws", gameBloodStainDraws.load());
    j.unum("game_blood_stain_skips", gameBloodStainSkips.load());
    j.unum("game_blood_kept_frames", gameBloodKeptFrames.load());
    // The game stain program's Fade (weapon node +0x238): draws read, draws above 0.25, and the largest seen.
    j.unum("game_blood_fade_draws", gameBloodFadeDraws.load());
    j.unum("game_blood_faded_draws", gameBloodFaded.load());
    j.real("game_blood_fade_max", double(gameBloodFadeMax.load()), 3);
    j.unum("game_blood_other_samples", gameBloodOtherSamples.load());
    j.unum("game_blood_size_mismatches", gameBloodSizeMismatches.load());
    j.unum("blood_footprints", bloodFootprintsEmitted.load());
    j.unum("blood_smears", bloodSmearsEmitted.load());
    j.unum("blood_pools", bloodPoolsEmitted.load());
    j.unum("blood_contact_last_us", bloodContactLastUs.load());
    j.unum("blood_contact_max_us", bloodContactMaxUs.load());
    j.boolean("wound_hits_linked", characterHits.load() != nullptr);
    // ScriptRuntime.dll (ExanimaLua) is loaded: fire, stone skin and the mend/burn/severed-limb marks can run.
    j.boolean("script_runtime", scriptRuntime() != nullptr);
    // The game's material ids (material_ids.inl): textures composed and replayed, parts drawn with ids.
    j.boolean("material_ids_hooked", matid::hooked.load());
    j.unum("material_id_builds", matid::builds.load());
    j.unum("material_id_layers", matid::layersReplayed.load());
    j.unum("material_id_idle", matid::idle.load()); // compositions not replayed: every detail setting was off
    j.unum("material_id_forgets_deferred", matid::forgetsDeferred.load()); // composed while our lock was held: ids marked stale later
    j.unum("material_id_skips", matid::skipped.load());
    j.str("material_id_last_skip", matid::lastSkip.load());
    j.unum("material_id_faults", matid::faults.load());
    j.unum("material_id_dropped", matid::dropped.load());
    j.unum("material_id_other_context", matid::otherContext.load());
    j.boolean("material_id_link_hooked", matid::linkHooked.load());
    j.unum("material_id_sources_kept", matid::sourcesKept.load());
    j.unum("material_id_first_linked", matid::firstLinkedSeen.load());
    j.unum("material_id_sources_recovered", matid::sourcesRecovered.load());
    j.unum("material_id_sources_ambiguous", matid::sourcesAmbiguous.load());
    j.unum("material_id_programs", matid::idProgramsBuilt.load());
    j.unum("material_id_program_failures", matid::idProgramsFailed.load());
    j.str("material_id_last_failure", matid::lastIdFailure.load()); // dev builds: the driver's words in material-id-shader.log
    j.unum("material_id_parts", materialIdParts.load());
    j.unum("material_id_misses", materialIdMisses.load());
    j.unum("material_id_misses_no_ids", matid::missesNoIds.load());     // the texture has no ids
    j.unum("material_id_misses_program", matid::missesProgram.load()); // ids, but no mirrored program
    // material_id_misses counts the parts whose mask code was written by the blended fallback (no ids or no mirror).
    j.unum("material_id_programs_relinked", matid::idProgramsRelinked.load()); // mirrors rebuilt: the game relinked the name
    j.unum("material_id_recoveries_skipped", matid::recoveriesSkipped.load()); // source recovery already ran for that program
    j.unum("material_id_kb", unsigned(matid::bytesKept.load() >> 10));          // id textures kept
    j.unum("material_id_target_kb", unsigned(matid::targetBytes.load() >> 10)); // working targets, own 64 MB cap (not the 96 MB)
    j.unum("material_id_targets_released", matid::targetsReleased.load());     // given back after a large job
    j.unum("material_id_targets_capped", matid::targetsCapped.load());         // jobs skipped: targets over their cap
    j.unum("material_id_contexts_retired", matid::contextsRetired.load());
    // Texture replacements (texture_replace.inl): files found, uploaded in place, refused (reason of the last).
    j.boolean("texture_replace_hooked", texrep::hooked.load());
    j.unum("texture_replace_files", texrep::files.load());
    j.unum("texture_replaced", texrep::replaced.load());
    j.unum("texture_replace_refused", texrep::refused.load());
    j.str("texture_replace_last_failure", texrep::lastFailure);
    j.unum("held_lights_seen", heldLightsSeen.load());
    j.unum("held_others", heldOthers.load());
    j.unum("weapon_blood_taken", weaponBloodTaken.load());
    j.unum("held_condition_reads", heldConditionReads.load());
    j.unum("held_objects", heldObjects.load());
    j.unum("replay_budget_cut", replayBudgetCut.load());
    j.unum("held_mask_reused", heldMaskReused.load());
    j.boolean("light_smoothing_hooked", originalShaderSource != nullptr);
    j.unum("light_smoothing_rewrites", lightSmoothingRewrites.load());
    j.unum("light_smoothing_faults", lightSmoothingFaults.load());
    j.fixed("fire_volumes", float(fireShown.load(std::memory_order_relaxed)), 0);
    j.fixed("fire_quality", fireQuality.load(std::memory_order_relaxed), 2);
    j.fixed("fire_faults", float(fireFaults.load(std::memory_order_relaxed)), 0);
    j.unum("view_effects_draws", viewEffectsDraws.load());
    j.unum("view_effects_missed_swaps", viewEffectsMissedSwaps.load());
    {   // Skip reasons, every time one was given, and the reasons standing at presented frames that had no pass.
        auto list = [](const ViewSkipCount* table) {
            std::string text;
            for (unsigned k = 0; k < 16; ++k)
                if (const char* why = table[k].why.load())
                    text += std::string(text.empty() ? "" : "; ") + why + ": " + std::to_string(table[k].count.load());
            return text;
        };
        j.str("view_effects_skip_counts", list(viewSkipCounts).c_str());
        j.str("view_effects_missed_reasons", list(viewMissedReasons).c_str());
    }
    // Render audit (--dev, [Dev] RenderAudit=1): all zero when off or clean; see render-audit.log.
    j.boolean("render_audit", renderAuditActive.load(std::memory_order_relaxed));
    j.unum("render_audit_passes", renderAuditPasses.load());
    j.unum("render_audit_anomalies", renderAuditAnomalies.load());
    j.unum("render_audit_cache_desyncs", renderAuditCacheDesyncs.load());
    j.unum("render_audit_input_mismatches", renderAuditInputMismatches.load());
    j.unum("render_audit_state_leaks", renderAuditStateLeaks.load());
    j.unum("view_effects_unavailable", viewEffectsUnavailable.load());
    j.str("view_effects_reason", viewEffectsReasonSet.load(std::memory_order_acquire) ? viewEffectsReason : "");
    j.num("view_effects_input_width", viewEffectsInputWidth.load(std::memory_order_relaxed));
    j.num("view_effects_input_height", viewEffectsInputHeight.load(std::memory_order_relaxed));
    j.num("view_effects_ao_width", viewEffectsAoWidth.load(std::memory_order_relaxed));
    j.num("view_effects_ao_height", viewEffectsAoHeight.load(std::memory_order_relaxed));
    j.num("view_effects_dof_width", viewEffectsDofWidth.load(std::memory_order_relaxed));
    j.num("view_effects_dof_height", viewEffectsDofHeight.load(std::memory_order_relaxed));
    j.fixed("dof_focus_cm", double(viewEffectsFocus.load()), 1);
    j.str("view_effects_skip", viewEffectsSkip.load(std::memory_order_relaxed)); // "" while they draw
    {
        // GPU milliseconds per view-effect stage, eased; their sum is the whole stack's cost. These timings and the
        // oval check are measured only while someone is looking (viewDiagnosticsWatched: a profile capture, the
        // Diagnostics key's views, a dev build); otherwise view_diagnostics_live is false and every one reads 0.
        const bool live = viewDiagnosticsWatched();
        j.boolean("view_diagnostics_live", live);
        static const char* const timerNames[viewTimerCount] = {"gpu_ms_copies", "gpu_ms_occlusion",
                                                          "gpu_ms_composite", "gpu_ms_depth_of_field", "gpu_ms_finish"};
        double total = 0.0;
        for (unsigned k = 0; k < viewTimerCount; ++k) {
            // While the effects skip, nothing is drawn: report 0, not the last frame that drew.
            const double ms = !live || *viewEffectsSkip.load(std::memory_order_relaxed) ? 0.0
                                                                                         : viewEffectsGpuMs[k].load(std::memory_order_relaxed);
            j.fixed(timerNames[k], ms, 3);
            total += ms;
        }
        j.fixed("gpu_ms_view_effects", total, 3);
        // The same stages' CPU time, and the whole frame; viewGpuLagMs says how to read them.
        static const char* const cpuNames[viewTimerCount] = {"cpu_ms_copies", "cpu_ms_occlusion",
                                                             "cpu_ms_composite", "cpu_ms_depth_of_field", "cpu_ms_finish"};
        for (unsigned k = 0; k < viewTimerCount; ++k)
            j.fixed(cpuNames[k], live ? viewEffectsCpuMs[k].load(std::memory_order_relaxed) : 0.f, 3);
        j.fixed("gpu_lag_ms", live ? viewGpuLagMs.load(std::memory_order_relaxed) : 0.f, 2);
        j.fixed("gpu_frame_ms", live ? viewGpuFrameMs.load(std::memory_order_relaxed) : 0.f, 2);
        // The oval check (view_effects.inl): middle less rim, stops; negative is a darker middle.
        const double ovalNative = live ? double(ovalNativeStops.load(std::memory_order_relaxed)) : 0.0,
                     ovalFinished = live ? double(ovalFinishedStops.load(std::memory_order_relaxed)) : 0.0;
        j.fixed("oval_native_stops", ovalNative, 2);
        j.fixed("oval_finished_stops", ovalFinished, 2);
        j.fixed("oval_effects_stops", ovalFinished - ovalNative, 2);
        j.fixed("cpu_frame_ms", viewCpuFrameMs.load(std::memory_order_relaxed), 2);
    }
    j.unum("ui_reticle_reads", uiReticleReads.load());
    j.unum("gui_pointer_native_fallbacks", guiPointerNativeFallbacks.load(std::memory_order_relaxed));
    j.num("pick_camera", pickCamera.load());
    j.unum("notices", notices.load());
    j.boolean("messages_in_game_log", engineLogAdmitted.load(std::memory_order_relaxed));
    j.unum("messages_shown", modMessagesShown.load());
    j.unum("messages_to_file", modMessagesLogged.load());
    j.str("state", InterlockedCompareExchange(&parkedNow, 0, 0)
                       ? "parked"
                       : (holdingNow.load() ? "holding" : (rearms.load() ? "rearmed" : "running")));
    j.unum("distance_culled", distanceCulled.load());
    j.unum("lights_trimmed", lightsTrimmed.load());
    j.unum("shadow_renders", shadowRenders.load()); // point-light shadow maps the game redrew
    j.fixed("shadow_ms", double(shadowScheduleMs.load(std::memory_order_relaxed)), 3);
    j.unum("parks", parks.load());
    j.unum("rearms", rearms.load());
    j.unum("reclaims", reclaims.load());
    j.num("park_kind", parkKind.load());
    j.num("cue_origin", cueOrigin.load());
    j.object("hand")
        .num("count", handCount.load())
        .num("grip", handGrip.load())
        .num("slot", handSlot.load())
        .num("index", handIndex.load())
        .num("expected", handExpected.load())
        .num("side", handSideSeen.load())
        .array("names")
        .str(nullptr, names.names[0], 15)
        .str(nullptr, names.names[1], 15)
        .end()
        .end();
    j.unum("pick_checks", pickChecks.load());
    j.num("pick_clear", lastClearance.load());
    j.unum("pick_blocked", pickBlocked.load());
    j.unum("clearance_queries", clearanceQueries.load());
    j.unum("held_frames", heldFrames.load());
    j.unum("holds", holds.load());
    j.unum("max_hold", maxHold.load());
    j.unum("hold_parks", holdParks.load());
    j.unum("park_backoffs", parkBackoffs.load());
    j.unum("f7_taps", stopTaps.load());
    j.unum("f7_rearms", stopRearms.load());
    j.array("head_rejects");
    for (const auto& r : headRejects) j.unum(nullptr, r.load());
    j.end();
    j.unum("swing_hides", swingHides.load());
    j.str("look", "head");
    j.real("near", static_cast<double>(nearStatus), 3);
    j.object("supersampling")
        .unum("scopes", supersampleScopes.load())
        .num("in_flight", InterlockedCompareExchange(&renderScopesInFlight, 0, 0))
        .unum("matrices", supersampleCorrections.load())
        .unum("terrain_matrices", supersampleTerrainCorrections.load())
        .unum("faults", supersampleFaults.load())
        .unum("admitted_by_pose", supersampleAdmittedByPose.load())
        .end();
    {   // Main-viewport frames not admitted, by reason (supersampling.inl SupersampleReject).
        std::string text;
        for (unsigned k = 0; k < rejectCount; ++k)
            if (const unsigned n = supersampleRejects[k].load())
                text += std::string(text.empty() ? "" : "; ") + supersampleRejectNames[k] + ": " + std::to_string(n);
        j.str("frame_scope_rejects", text.c_str());
    }
    j.unum("body_wear", bodyWearNodes.load());
    j.unum("hidden_body", hiddenBodyNodes.load());
    j.str("view", viewMode.load() == 1 ? "third" : viewMode.load() == 2 ? "to-overhead" : "first");
    j.unum("tp_prop_pulls", tpPropPulls.load());
    j.str("game_build", verifiedBuild ? "verified" : (closureVerifiedBuild ? "closure_verified" : "compatible"));
    j.str("far_rooms", roomViewHooked.load() ? "hooked" : layout.optionalGroupAvailable("farRooms") ? "off" : "withheld");
    j.str("hook_health", hookHealthText());
    {
        char hooks[200];
        snprintf(hooks, sizeof hooks, "%s%s", chained ? "chained:" : "none", chained ? otherHooksNames : "");
        j.str("other_hooks", hooks);
    }
    j.str("signatures_degraded", degradedTargets);
    writeNativeCheckboxStatus(j);
    j.unum("native_fields_checked", nativeContracts.checked);
    j.unum("native_fields_adapted", nativeContracts.adaptedFields);
    j.unum("native_fields_withheld", nativeContracts.optionalFailures);
    j.str("native_field_issue", nativeContracts.firstOptional ? nativeContracts.firstOptional : "none");
    j.object("held")
        .real("distance", holdApplied.load(), 4)
        .real("target", holdTarget.load(), 4)
        .boolean("rotating", heldRotating.load())
        .unum("turns", heldTurns.load())
        .unum("flings", flings.load())
        .real("physics_step", physicsStep.load(), 4)
        .unum("inventory_placement_attempts", inventoryPlacementAttempts.load())
        .unum("inventory_placement_successes", inventoryPlacementSuccesses.load())
        .unum("inventory_placement_failures", inventoryPlacementFailures.load())
        .num("inventory_placement_last_result", inventoryPlacementLastResult.load())
        .unum("inventory_placement_cancels", inventoryPlacementCancels.load())
        .unum("held_pick_failures", heldPickFailures.load())
        .end();
    j.unum("helmet_turn_retests", helmetTurnRetests.load());
    j.unum("prop_near_hits", propNearHits.load());
    j.real("heading_turn", static_cast<double>(headingTurn.load()) * 57.29578, 2);
    j.unum("overhead_inputs_held", overheadInputsHeld.load());
    j.object("head")
        .num("eye_setback", eyeSetback.load())
        .real("mid_up", headMid2.load(), 4)
        .real("mid_forward", headMid3.load(), 4)
        .real("reach", headReach.load(), 4)
        .real("eye_up", fp::eyeAlongAxis2, 4)
        .real("eye_forward", fp::eyeAlongAxis3, 4)
        // The head sector's origin the camera pose adds (camera.inl noteCameraSectorOrigin): frames checked, frames
        // where it was nonzero, and the last nonzero one (cm). Nonzero anywhere: the open question in
        // render-assumptions.md "Coordinate space of render positions" has an answer.
        .unum("sector_origin_frames", cameraSectorOriginFrames.load())
        .unum("sector_origin_nonzero_frames", cameraSectorOriginNonzero.load())
        .array("sector_origin_last_nonzero")
        .real(nullptr, cameraSectorOriginLastX.load(), 2)
        .real(nullptr, cameraSectorOriginLastY.load(), 2)
        .real(nullptr, cameraSectorOriginLastZ.load(), 2)
        .end()
        .end();
    headDiagnosticRequested.store(true, std::memory_order_relaxed);
    j.object("third_person")
        .real("drop", tpDrop.load(), 4)
        .boolean("down", tpDownNow.load())
        .real("ceiling_room", tpCeilingRoom.load(), 4)
        .real("lost_height", tpLostHeight.load(), 4)
        .real("pivot_pulled", tpPivotPulled.load(), 4)
        .real("allowed", tpAllowed.load(), 4)
        .str("blockers", "smart")
        .boolean("combat_aim_free", tpAimFree.load())
        .array("aim_box")
        .real(nullptr, tpAimX.load(), 4)
        .real(nullptr, tpAimY.load(), 4)
        .end()
        .end();
#ifdef FP_OPENXR_EMULATION
    const unsigned lowerRoles = trackedLowerRoles.load();
    j.object("openxr")
        .str("state", stereoReason.load())
        .str("fault", stereoFaultText)
        .str("start_failure", stereoStartText)
        .str("target_refusal", stereoRefusalText.load())
        .str("reconstruction", fp::xr::reconstructionStatus())
        .unum("frames", stereoFrames.load())
        .unum("eyes", stereoEyes.load())
        .unum("rejected", stereoRejected.load())
        .unum("faults", stereoFaults.load())
        .boolean("drive_enabled", trackedDriveRequested.load())
        .boolean("drive_fault", trackedDriveFault.load())
        .boolean("cast_input_available", trackedCastAvailable)
        .unum("cast_requests", trackedCastRequests.load())
        .boolean("barricade_aim_available", trackedBarricadeAvailable)
        .unum("barricade_aim_rays", trackedBarricadeRays.load())
        .boolean("barricade_placement_available", trackedBarricadePlacementAvailable)
        .unum("barricade_placements", trackedBarricadePlacements.load())
        .unum("barricade_last_ray_request", trackedBarricadeLastRay.load())
        .unum("barricade_last_placement_request", trackedBarricadeLastPlacement.load())
        .boolean("body_driver_enabled", trackedBodyRequested.load())
        .boolean("body_driver_active", trackedBodyActive.load())
        .boolean("waist_tracker", (lowerRoles & 1u) != 0)
        .boolean("left_foot_tracker", (lowerRoles & 2u) != 0)
        .boolean("right_foot_tracker", (lowerRoles & 4u) != 0)
        .boolean("weapons_enabled", trackedWeaponsWanted())
        .boolean("physical_contacts_ready", physicalContactsReady.load())
        .unum("physical_impact_calls", physicalImpactCalls.load())
        .unum("free_hand_motor_writes", freeHandMotorWrites.load())
        .unum("free_hand_contacts", freeHandContacts.load())
        .unum("free_hand_queued", freeHandQueued.load())
        .unum("free_hand_impacts", freeHandImpacts.load())
        .unum("motor_targets", trackedMotorTargets.load())
        .unum("controller_pickups", trackedPickups.load())
        .unum("hand_draws", trackedHandDraws.load())
        .unum("body_hides", trackedBodyHides.load())
        .boolean("title", stereoTitle)
        .unum("pointer_moves", trackedPointerMoves.load())
        .unum("pointer_clicks", trackedPointerClicks.load())
        .unum("runtime_losses", stereoRuntimeLosses.load())
        .boolean("recenter_remembered", vrRecenterOriginValid.load())
        .unum("wrist_actions", trackedWristActions.load())
        .unum("reports_saved", trackedReportsSaved.load())
        .unum("grab_turns", trackedGrabTurns.load())
        .unum("hand_bends", trackedHandBends.load())
        .unum("teleports", trackedTeleports.load())
        .unum("item_carries", trackedItemCarries.load())
        .boolean("pouch_ready", trackedPouchExports.list != nullptr)
        .unum("pouch_stores", trackedPouchStores.load())
        .unum("pouch_takes", trackedPouchTakes.load())
        .unum("pouch_faults", trackedPouchFaults.load())
        .boolean("teleport_fault", trackedTeleportFault.load())
        .unum("haptic_pulses", trackedHapticPulses.load())
        .unum("effect_passes", trackedEffectPasses.load())
        .unum("comfort_draws", trackedComfortDraws.load())
        .unum("hand_faults", trackedHandFaults.load())
        .unum("hand_hold_faults", trackedHandHoldFaults.load())
        .unum("body_hand_draws", trackedBodyHandDraws.load())
        .unum("hand_skinned_drops", trackedHandSkinnedDrops.load())
        .unum("glove_bends", trackedGloveBends.load())
        .end();
#endif
    j.object("threat_markers") // every build: threats.inl, read-only
        .str("mode", threatMode.load() == fp::threat::off ? "off" : threatMode.load() == fp::threat::always ? "always" : "combat")
        .unum("reads", threatReads.load())
        .unum("read_faults", threatReadFaults.load())
        .unum("shown", threatsShown.load())
        .unum("draws", threatDraws.load())
        .end();
    { // every build: the balance shadow (balance_shadow.inl), read-only
        AcquireSRWLockShared(&shadowLock);
        j.object("balance_shadow")
            .str("state", balanceShadowReasonText())
            .boolean("fault", balanceShadowFault.load())
            .unum("steps", unsigned(shadowSteps))
            .unum("player_steps", unsigned(shadowPlayerSteps))
            .unum("game_physics_reports", shadowPhysicsReports)
            .unum("flags_shown", shadowFlagsShown)
            .unum("read_faults", shadowReadFaults.load())
            .unum("untracked_steps", shadowUntracked); // fighters beyond the table's 32 (shadowSlotFor)
        for (unsigned e = 0; e < unsigned(bs::Event::count); ++e) j.unum(bs::eventNames[e], shadowTotals[e]);
        j.end();
        ReleaseSRWLockShared(&shadowLock);
    }
    slowMotionStatus(j);
    savedBloodStatus(j);
    j.object("motions") // every build: the kick and the jump through the game's motion player
        .unum("kicks", motionKicks.load())
        .boolean("kick_fault", motionKickFault.load())
        .unum("jumps", motionJumps.load())
        .boolean("jump_fault", motionJumpFault.load())
        .unum("jump_push_steps", jumpPushApplied.load())
        .fixed("jump_last_rise_cm", double(jumpPushRiseMm.load()) / 10.0, 1) // the root's peak rise of the last jump
        .fixed("jump_takeoff_cm_s", double(fp::jumpTakeoffSpeed(float(jumpLastPeakMm.load()) / 10.f)), 1)
        .fixed("jump_peak_target_cm", double(jumpLastPeakMm.load()) / 10.0, 1)
        .boolean("jump_travelling", jumpLastTravelling.load() != 0)    // +12EA at the last takeoff
        .fixed("jump_support_scale", double(jumpLastScaleMilli.load()) / 1000.0, 3) // +410 at the last takeoff
        .unum("jump_travel_lost", jumpTravelLost.load())               // +12EA cleared while still in the air
        .boolean("jump_push_active", jumpPushActive.load())
        .fixed("kick_stance_factor", double((std::max)(0.f, kickStanceFactor.load())), 2) // KickStanceStiffness
        .unum("kick_stance_applied", kickStanceApplied.load())   // kicks whose standing leg was stiffened
        .unum("kick_stance_kept_game", kickStanceKeptGame.load()) // parts the game rewrote meanwhile (left as the game set)
        .num("kick_upright_assist", kickUprightAssist.load())               // [Balance] KickUprightAssist: 1 on, 0 off, -1 not read
        .unum("kick_upright_assist_steps", kickUprightAssistSteps.load())
        .unum("kick_upright_assist_fallbacks", kickUprightAssistFallbacks.load())
        .unum("refused_state_last", motionRefusedState.load()); // character+DF4 at the last "state" refusal
    for (const bool jump : {false, true}) { // refused key presses by reason (fp::MotionRefusal)
        j.object(jump ? "jump_refused" : "kick_refused");
        for (size_t r = 0; r < size_t(fp::MotionRefusal::count); ++r)
            j.unum(fp::motionRefusalNames[r], (jump ? jumpRefusals : kickRefusals)[r].load());
        j.end();
    }
    j.end();
    { // every build: the Animated kick (pose_drive.inl)
        const int clip = kickLastClip.load(), cls = kickLastClass.load(), peak = kickNativePeakMilli.load();
        j.object("kick_animated")
            .str("style", kickStyle.load() ? "animated" : "classic")
            .boolean("ready", kickDriveReady.load())
            .boolean("fault", kickDriveFault.load())
            .unum("kicks", kickAnimated.load())
            .unum("blended_in", kickBlendedIn.load())
            .unum("blended_out", kickBlendedOut.load())
            .unum("cut_short", kickCutShort.load())
            .unum("staggered", kickStaggered.load())
            .unum("steps", kickSteps.load())
            .unum("rows", kickRows.load())
            .unum("held_arm_steps", kickHeldArms.load())
            .unum("refused_body", kickRefusedGraph.load())
            .unum("refused_heading", kickRefusedHeading.load())
            .unum("native_leg_agree", kickNativeLegAgree.load())
            .unum("native_leg_disagree", kickNativeLegDisagree.load())
            .str("last_clip", clip >= 0 && clip < fp::kick::clipCount ? fp::kick::clips[clip].name : "none")
            .str("last_class", cls >= 0 && cls < int(fp::kick::WeaponClass::count) ? fp::kick::classNames[cls] : "none")
            .str("last_mode", kickLastMode.load() == 1 ? "lower_body" : kickLastMode.load() == 0 ? "full_body" : "none")
            .boolean("last_mirrored", kickLastMirror.load() == 1)
            .fixed("native_peak_progress", peak >= 0 ? peak / 1000.0 : -1.0, 3);
        { // which kickReadBody check refused the body, "check: count; ..." (pose_drive.inl numbers them)
            std::string reasons;
            for (unsigned k = 0; k < kickBodyChecks; ++k)
                if (const unsigned n = kickBodyRefusals[k].load())
                    reasons += (reasons.empty() ? "" : "; ") + std::to_string(k) + ": " + std::to_string(n);
            j.str("refused_body_reasons", reasons.c_str());
            j.unum("node_ownership_fails", kickNodeOwnershipFails.load());
            j.unum("sector_fails", kickSectorFails.load());
            j.unum("position_non_finite", kickPositionNonFinite.load());
            // parts[0] as the pelvis check saw it: role, flags, and bits 1 the player's, 2 own root, 4 own parent
            j.num("first_part_role", kickFirstPartRole.load());
            j.unum("first_part_flags", kickFirstPartFlags.load());
            j.unum("first_part_bits", kickFirstPartBits.load());
        }
        j.object("stance_by_class"); // the game's stance at each class's last kick start: hands (cm), lead foot, twist
        for (size_t c = 0; c < size_t(fp::kick::WeaponClass::count); ++c) {
            const auto& s = kickStances[c];
            if (!s.seen.load()) continue;
            j.object(fp::kick::classNames[c]);
            for (unsigned side = 0; side < 2; ++side) {
                const std::string text = std::to_string(s.v[side * 3].load()) + "," + std::to_string(s.v[side * 3 + 1].load()) + "," +
                                         std::to_string(s.v[side * 3 + 2].load());
                j.str(side ? "right_hand_cm" : "left_hand_cm", text.c_str());
            }
            j.str("lead_foot", s.v[6].load() ? "right" : "left").num("shoulder_twist_deg", s.v[7].load()).end();
        }
        j.end().end();
    }
    j.object("blade") // every build: the drawn edge and the sinking thrust on the game's impact path
        .boolean("ready", bladeReady.load())
        .unum("drags", bladeDrags.load())
        .unum("sinks", bladeSinks.load())
        .unum("faults", bladeFaults.load())
        .boolean("fault", bladeFault.load())
        .end();
    j.object("skin_merge") // every build: rigid hand pieces marked skinnable before the skin build
        .unum("pieces", skinMergedPieces.load())
        .boolean("fault", skinMergeFault.load())
        .end();
    j.object("finger_bones") // every build: the bones on the game's skeleton and their drivers
        .unum("bones", trackedBoneCount.load())
        .unum("characters", trackedBoneRootsDriven.load())
        .unum("rewrites", trackedBoneRewrites.load())
        .unum("faults", trackedBoneFaults.load())
        .boolean("fault", trackedBoneFault.load())
        .unum("pose_ticks", fingerPoseTicks.load())
        .boolean("off_unreviewed_build", !verifiedBuild && layout.optionalGroupAvailable("fingerBones"))
        .unum("player_vertices_left", trackedPlayerVerticesLeft.load())
        .unum("player_vertices_right", trackedPlayerVerticesRight.load())
        .num("player_pose_left", trackedPlayerPoseLeft.load())
        .num("player_pose_right", trackedPlayerPoseRight.load())
        .boolean("player_gloved_left", trackedPlayerGlovedLeft.load())
        .boolean("player_gloved_right", trackedPlayerGlovedRight.load())
        .boolean("player_gripped_left", trackedPlayerGrippedLeft.load())
        .boolean("player_gripped_right", trackedPlayerGrippedRight.load())
        .boolean("player_fitted_left", trackedPlayerFittedLeft.load())
        .boolean("player_fitted_right", trackedPlayerFittedRight.load())
        .unum("active_wounds", activeWoundsCount.load())
        .unum("active_drips", activeDripsCount.load())
        .real("active_weapon_blood", activeWeaponBloodMax.load())
        .unum("active_guard_steps", activeGuardSteps.load())
        .end();
    j.finish();
}
// Worker: the status file has not been writable for several writes in a row (a read-only folder). The camera
// runs all the same, but the launcher waits for that file, so the player is told once, in the game's own log
// line; while that line is not available yet this waits for it (the message file would not be seen in time).
static void statusWriteNotice() {
    static bool told = false;
    if (told || statusWriteFailures.load(std::memory_order_relaxed) < 5 ||
        !engineLogAdmitted.load(std::memory_order_acquire))
        return;
    told = true;
    modMessage(NoticeKind::warning,
               FP_SHOWN_NAME L" can't write first-person-status.json: its folder is read-only. The camera works, "
                             L"but the launcher can't tell that it started.");
}
static void signalEarlyLinkReady();
static DWORD runSession() {
    QueryPerformanceFrequency(&frequency);
    wchar_t mutexName[80];
    swprintf_s(mutexName, L"Local\\ExanimaFirstPerson-%lu", GetCurrentProcessId());
    // The status file first: every way out of here, from the first check on, leaves the launcher an answer.
    const std::wstring ownFolder = moduleFolder();
    const bool slash = !ownFolder.empty() && ownFolder.size() + 32 < std::size(statusPath); // the status file has a path
    if (slash) {
        swprintf_s(statusPath, L"%sfirst-person-status.json", ownFolder.c_str());
        swprintf_s(statusTempPath, L"%s.tmp", statusPath);
    }
    instanceMutex = CreateMutexW(nullptr, FALSE, mutexName);
    if (!instanceMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        // Another copy of the module (from another folder: this one starts once) owns this game process. Its
        // status file is beside it, not here, so this refusal is written beside this copy for its launcher.
        const bool taken = instanceMutex != nullptr;
        if (instanceMutex) CloseHandle(instanceMutex);
        instanceMutex = nullptr;
        snprintf(faultDetail, sizeof faultDetail,
                 taken ? "another copy of the camera module is already running in this game"
                       : "the per-process instance guard could not be created");
        reportFault(taken ? "already_running" : "instance_guard_failed", "not_installed", "not_required");
        return 1;
    }
    // The game's exe, whatever its length; the \\?\ form only past MAX_PATH, where CreateFileW needs it.
    const std::wstring executablePath = loadedModulePath(nullptr);
    if (executablePath.empty()) {
        reportFault("unsupported_executable", "not_installed", "not_required");
        return 2;
    }
    const std::wstring executableFile = fp::longPathForm(executablePath, 0);
    const wchar_t* const executable = executableFile.c_str();
    verifiedBuild = fp::supportedExecutable(executable);
    std::vector<uint8_t> startupMapped;
    fp::ImageView startupFile;
    if (!readGameFile(executable, startupMapped, startupFile)) {
        snprintf(faultDetail, sizeof faultDetail, "Exanima.exe could not be read");
        reportFault("unsupported_game_build", "not_installed", "not_required");
        return 2;
    }
    if (!resolveGameView(startupFile)) {
        reportFault("unsupported_game_build", "not_installed", "not_required",
                    unsupportedNotice[0] ? unsupportedNotice : nullptr);
        return 2;
    }
    settingsPath[0] = 0;
    if (!ownFolder.empty() && ownFolder.size() + 32 < std::size(settingsPath)) {
        const std::wstring moduleIni = ownFolder + L"first-person.ini";
        wcscpy_s(settingsPath, moduleIni.c_str());
        {
            wchar_t profile[MAX_PATH]{};
            const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
            // A test copy with portable.txt beside its DLL keeps its settings beside it, so it never
            // touches the player's own Documents\ExCamera settings.
            const bool portable = GetFileAttributesW((ownFolder + L"portable.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
            const std::wstring user =
                userSettingsFile(moduleIni, !portable && n && n < MAX_PATH ? userSettingsDir(profile, userDocumentsDir())
                                                                           : std::wstring());
            if (user.size() < std::size(settingsPath)) wcscpy_s(settingsPath, user.c_str());
        }
        loadSettings(settingsPath);
        if (GetPrivateProfileIntW(L"Safe", L"Reset", 0, settingsPath)) applySafeReset(settingsPath);
        persistedFov = selectedFov.load();
        // [Input] AttackSideKey and ParryDragDeadZone are Settings rows: loadSettings read them. An old
        // ParryDragMirror line is ignored: the drag's sides are proven (fp::ParryDrag).
        {
            wchar_t oh[16];
            GetPrivateProfileStringW(L"Compat", L"OtherHooks", L"ask", oh, 16, settingsPath);
            otherHooks = fp::otherHooksFromText(oh);
        }
    }
    kickSettingsRead(); // ini only: [Input] KickStanceStiffness, [Balance] KickUprightAssist (motions.inl)
    emtkBridgeStartup(ownFolder);
    // Before the game's first program link: the material-id linker hook (material_ids.inl).
    base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    installLinkHookEarly(startupFile);
    signalEarlyLinkReady(); // unblock synchronous EMTK enable() before shader #1 links
    auto dropEarlyLinkHook = [] {
        if (matid::linkHooked.load()) {
            uninitializeNativeHooks();
            matid::linkHooked = false;
        }
    };
    if (!waitForGame()) {
        dropEarlyLinkHook();
        if (InterlockedCompareExchange(&stopping, 0, 0)) { setActivationPhase(fp::ActivationPhase::stopped); return 0; }
        reportFault("game_not_ready", "not_installed", "not_required");
        return 2;
    }
    base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    originalNav = (Nav)(gameAt(fp::sig::navSampler));
    if (!otherHooksCheckView(startupFile)) {
        dropEarlyLinkHook();
        reportFault("native_code_conflict", "not_installed", "not_required",
                    otherHooksNotice[0] ? otherHooksNotice : nullptr);
        return 2;
    }
    startupFile = {};
    std::vector<uint8_t>().swap(startupMapped);
    rebuildProjection = (Projection)(gameAt(fp::sig::rebuildProjection));
    rebuildInverse = (Inverse)(gameAt(fp::sig::rebuildInverse));
    levelRay = (LevelRay)(gameAt(fp::sig::levelRay));
    levelRay2 = (LevelRay)(gameAt(fp::sig::levelRay2));
    if (!adoptDispatch()) {
        dropEarlyLinkHook();
        reportFault("dispatch_conflict", "not_installed", "not_required");
        return 2;
    }
    if (const MH_STATUS init = MH_Initialize(); init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED) {
        dropEarlyLinkHook();
        reportFault("hook_initialization_failed", "not_installed", "not_required");
        return 2;
    }
    copyCameraSnapshots = (void (*)())gameAt(fp::sig::copyCameraSnapshots);
    // Which hook could not be made, and MinHook's reason, go to the status file and the fault text.
    // Any failure here is fatal, as before; the hooks made before it are dropped with the rest.
    struct CoreHook {
        fp::sig::Target target; // targetCount for an opengl32 export
        const char* openglExport;
        void* replacement;
        void** original;
    };
    const HMODULE opengl = GetModuleHandleW(L"opengl32.dll");
    const CoreHook coreHooks[] = {
        {fp::sig::analogScale, nullptr, (void*)analogScale, (void**)&originalAnalogScale},
        {fp::sig::analogAdd, nullptr, (void*)analogAdd, (void**)&originalAnalogAdd},
        {fp::sig::cameraOrbit, nullptr, (void*)cameraOrbit, (void**)&originalCameraOrbit},
        {fp::sig::cameraZoom, nullptr, (void*)cameraZoom, (void**)&originalCameraZoom},
        {fp::sig::cameraMouse, nullptr, (void*)cameraMouse, (void**)&originalCameraMouse},
        {fp::sig::aimWorldToLocal, nullptr, (void*)aimWorldToLocal, (void**)&originalAimWorldToLocal},
        {fp::sig::cursorAim, nullptr, (void*)cursorAim, (void**)&originalCursor},
        {fp::sig::combatAttention, nullptr, (void*)combatAttention, (void**)&originalCombatAttention},
        {fp::sig::explore, nullptr, (void*)explore, (void**)&originalExplore},
        {fp::sig::combatStep, nullptr, (void*)step, (void**)&originalStep},
        {fp::sig::poseBuilder, nullptr, (void*)poseBuilder, (void**)&originalPose},
        {fp::sig::partSettle, nullptr, (void*)partSettle, (void**)&originalPartSettle},
        {fp::sig::cursorPosition, nullptr, (void*)cursorPosition, (void**)&originalCursorPosition},
        {fp::sig::pollInput, nullptr, (void*)input, (void**)&originalInput},
        {fp::sig::guiMousePress, nullptr, (void*)guiMousePress, (void**)&originalGuiMousePress},
        {fp::sig::guiMousePoll, nullptr, (void*)guiMousePoll, (void**)&originalGuiMousePoll},
        {fp::sig::travelTarget, nullptr, (void*)travelTarget, (void**)&originalTravelTarget},
        {fp::sig::walkGait, nullptr, (void*)walkGait, (void**)&originalWalkGait},
        {fp::sig::sectorUpdate, nullptr, (void*)sectorUpdate, (void**)&originalSectorUpdate},
        {fp::sig::shadowSchedule, nullptr, (void*)shadowSchedule, (void**)&originalShadowSchedule},
        {fp::sig::cameraFade, nullptr, (void*)cameraFade, (void**)&originalCameraFade},
        {fp::sig::fadeBounds, nullptr, (void*)fadeBounds, (void**)&originalFadeBounds},
        {fp::sig::meshQueue, nullptr, (void*)meshQueue, (void**)&originalMeshQueue},
        {fp::sig::renderViewport, nullptr, (void*)renderViewport, (void**)&originalRenderViewport},
        {fp::sig::terrainPass, nullptr, (void*)terrainPass, (void**)&originalTerrainPass},
        {fp::sig::multiplyMatrix, nullptr, (void*)excameraMultiplyMatrixHook, (void**)&excameraOriginalMultiplyMatrix},
        {fp::sig::coverPass, nullptr, (void*)coverPass, (void**)&originalCoverPass},
        {fp::sig::coverDepth, nullptr, (void*)coverDepth, (void**)&originalCoverDepth},
        {fp::sig::dragPlace, nullptr, (void*)dragPlace, (void**)&originalDragPlace},
        {fp::sig::heldUpdate, nullptr, (void*)heldUpdate, (void**)&originalHeldUpdate},
        {fp::sig::heldQuery, nullptr, (void*)heldQuery, (void**)&originalHeldQuery},
        {fp::sig::heldPlace, nullptr, (void*)heldPlace, (void**)&originalHeldPlace},
        {fp::sig::heldSweep, nullptr, (void*)heldSweep, (void**)&originalHeldSweep},
        {fp::sig::dragRotate, nullptr, (void*)dragRotate, (void**)&originalDragRotate},
        {fp::sig::pickRay, nullptr, (void*)pickRay, (void**)&originalPickRay},
        {fp::sig::cursorWarp, nullptr, (void*)cursorWarp, (void**)&originalCursorWarp},
        {fp::sig::grabPick, nullptr, (void*)grabPick, (void**)&originalGrabPick},
        {fp::sig::doorHandler, nullptr, (void*)doorHandler, (void**)&originalDoorHandler},
        {fp::sig::planeHit, nullptr, (void*)planeHit, (void**)&originalPlaneHit},
        {fp::sig::dragDrop, nullptr, (void*)dragDrop, (void**)&originalDragDrop},
        {fp::sig::queueWork, nullptr, (void*)queueWork, (void**)&originalQueueWork},
        {fp::sig::applyHeldRelease, nullptr, (void*)applyHeldRelease, (void**)&originalApplyHeldRelease},
        {fp::sig::constraintHandler, nullptr, (void*)constraintHandler, (void**)&originalConstraintHandler},
        {fp::sig::hingeHandler, nullptr, (void*)hingeHandler, (void**)&originalHingeHandler},
        {fp::sig::targetCount, "wglMakeCurrent", (void*)cueMakeCurrent, (void**)&originalCueMakeCurrent},
        {fp::sig::targetCount, "wglDeleteContext", (void*)cueDeleteContext, (void**)&originalCueDeleteContext},
        {fp::sig::targetCount, "wglSwapBuffers", (void*)swap, (void**)&originalSwap},
    };
    for (const CoreHook& hook : coreHooks) {
        void* const at = hook.openglExport ? (void*)GetProcAddress(opengl, hook.openglExport)
                                           : (void*)gameAt(hook.target);
        const MH_STATUS created = MH_CreateHook(at, hook.replacement, hook.original);
        if (created == MH_OK) continue;
        uninitializeNativeHooks();
        const char* const name = hook.openglExport ? hook.openglExport : fp::sig::targetNames[hook.target];
        snprintf(faultDetail, sizeof faultDetail, "hook creation failed: %s (%s)", name, MH_StatusToString(created));
        static wchar_t notice[256];
        swprintf_s(notice, FP_SHOWN_NAME L" could not activate: the %hs hook failed (%hs). Overhead unchanged; "
                           L"restart before retrying.", name, MH_StatusToString(created));
        reportFault("hook_creation_failed", "not_installed", "not_required", notice);
        return 3;
    }
    if (!createNativeSettingsHooks()) {
        uninitializeNativeHooks();
        reportFault("settings_hook_rollback_failed", "not_installed", "not_required");
        return 3;
    }
    if (!createInventoryReachHooks()) {
        uninitializeNativeHooks();
        reportFault("inventory_hook_rollback_failed", "not_installed", "not_required");
        return 3;
    }
    if (!createManualDefenseHooks()) {
        uninitializeNativeHooks();
        reportFault("manual_hook_rollback_failed", "not_installed", "not_required");
        return 3;
    }
    if (!createAttackVariantsHooks()) {
        uninitializeNativeHooks();
        reportFault("attack_variant_hook_rollback_failed", "not_installed", "not_required");
        return 3;
    }
    if (!createHeldThrowHooks()) {
        uninitializeNativeHooks();
        reportFault("held_throw_hook_rollback_failed", "not_installed", "not_required");
        return 3;
    }
    if(!createHeadwearRenderHooks()) {
        uninitializeNativeHooks();
        reportFault("headwear_hook_rollback_failed","not_installed","not_required");return 3;
    }
    if (!createSkinMergeHook()) { // rigid hand pieces into the body skin (xr_bones.inl)
        uninitializeNativeHooks();
        reportFault("skin_merge_hook_creation_failed", "not_installed", "not_required");
        return 3;
    }
    if (!createBladeHooks()) { // the plain build's own contact and commit hooks; the headset build's drive owns them
        uninitializeNativeHooks();
        reportFault("blade_hook_creation_failed", "not_installed", "not_required");
        return 3;
    }
    if (!createStereoHooks()) {
        uninitializeNativeHooks();
        reportFault("stereo_hook_creation_failed", "not_installed", "not_required");
        return 3;
    }
    if (!createKickDriveHook()) { // after the stereo hooks: the VR drive may own the composition detour already
        uninitializeNativeHooks();
        reportFault("kick_hook_creation_failed", "not_installed", "not_required");
        return 3;
    }
    createViewEffectsHook();
    createSlowMotionHooks(); // optional: a game build without its targets keeps slow motion off
    createMaterialIdsHook(); // after it: needs the silhouette hook
    createTextureReplaceHook();
    createSavedBloodHooks(); // optional: log lines only (blood_save.inl)
    createNodeMoveHook();
    createRoomViewHook();
    createManualPageHook();
    createWoundHooks();
    // ScriptRuntime.dll (ExanimaLua), if it is here already; the loop below asks again once a second until it
    // is. Stone skin's maps are made only once it is found.
    bool scriptRuntimeSeen = scriptRuntimeDetect() != nullptr;
    if (scriptRuntimeSeen) stoneSkinWarmup();
    {
        if (InterlockedCompareExchange(&stopping, 0, 0)) {
            uninitializeNativeHooks();
            matid::linkHooked = false;
            setActivationPhase(fp::ActivationPhase::stopped);
            return 0;
        }
        const char* reason = "";
        const char* hooks = "";
        if (!arm(reason, hooks)) {
            reportFault(reason, hooks, "not_required");
            return 4;
        }
    }
    closureVerifiedBuild = !verifiedBuild &&
                           nativeContracts.optionalFailures == 0 &&
                           degradedTargets[0] == 0 &&
                           attackVariantsHooksCreated &&
                           heldThrowHooksCreated &&
                           headwearHooksCreated;
    if (chained)
        modMessage(NoticeKind::warning, otherHooksNotice);
    else if (!verifiedBuild && !closureVerifiedBuild)
        modMessage(NoticeKind::warning, FP_SHOWN_NAME L": untested Exanima version. Compatible game functions resolved; hold F7 if "
                                 L"anything looks wrong.");
    else // nothing to warn about: one line in the game's log says the mod is on and names its keys
        modMessage(NoticeKind::info, FP_SHOWN_NAME L" ready. F6 changes the view, F8 opens Settings, hold F7 to stop.");
    profileInitialize(); // Publish only after this instance owns successfully armed hooks.
    balanceShadowStart(manualDefenseAvailability.load() == 1);
    bool viewFaultNoticed = false;
    for (;;) {
        InterlockedExchange(&active, 1);
        setActivationPhase(fp::ActivationPhase::running);
        for (int i = 0; !InterlockedCompareExchange(&stopping, 0, 0); i++) {
            Sleep(100);
            profilePulse();
            balanceShadowPulse();
            wd::pulse();
            jumpLogPulse();
            padPulse();
            devPulse();
            trackingReceiver.service(trackingEnabled.load());
            if (trackingReceiver.takeBindNotice()) {
                wchar_t text[128];
                swprintf_s(text, L"Head tracking: can't listen on UDP port %u; another program is using it.",
                           trackingReceiver.listenPort());
                modMessage(NoticeKind::warning, text);
            }
            saveFov();
            if (i % 10 == 0) emtkBridgePulse(ownFolder);
            statusWriteNotice();
            if (!viewFaultNoticed && viewFault.load()) {
                viewFaultNoticed = true;
                modMessage(NoticeKind::warning,
                    FP_SHOWN_NAME L": view feature error. Helmet handling stopped; first person continues.");
            }
            stopKeyTick();
            { // a refused kick or jump key press: say why, at most once every 3 s
                static ULONGLONG lastMotionNotice = 0;
                int pending = motionNoticePending.load();
                if (pending && GetTickCount64() - lastMotionNotice >= 3000 && motionNoticePending.compare_exchange_strong(pending, 0)) {
                    const bool jump = (pending & motionNoticeJump) != 0;
                    const auto reason = fp::MotionRefusal((pending & 0xFF) - 1);
                    if (const wchar_t* text = fp::motionRefusalNotice(jump, reason)) {
                        modMessage(NoticeKind::info, text); // the game's own log line, as every mod message
                        lastMotionNotice = GetTickCount64();
                    }
                }
            }
            f6HoldPoll(); // the behaviour tick asks too, and sooner; this one also runs while the game is paused
            // The camera's knockdown switch, applied here like F6 (input released) but not counted as one.
            if (const int want = knockdownViewRequest.exchange(0)) {
                if (f6Running() && viewMode.load() == (want == 1 ? 0 : 1)) {
                    viewMode = want == 1 ? 1 : 0;
                    releaseInput();
                    knockdownOwnsView = want == 1;
                } else if (want == 2)
                    knockdownOwnsView = false; // already left third person some other way
            }
            hookHealthTick();
            if (!scriptRuntimeSeen && i % 10 == 0 && scriptRuntimeDetect()) { // loaded after this mod
                scriptRuntimeSeen = true;
                stoneSkinWarmup();
            }
            if (i % 10 == 0) {
                static unsigned stepsBefore = 0;
                const unsigned steps = playerSteps.load(); // the player's pose builds a second
                physicsStep = steps - stepsBefore >= 10 ? 1.f / static_cast<float>(steps - stepsBefore) : 0.f;
                stepsBefore = steps;
            }
            pumpNotice();
            { // F8's window: in play, and at the title (no player character for 2 s).
                const bool title = atTitle();
                if (viewMode.load() == 2 && GetTickCount64() - tpBlendStart.load() > 600) {
                    viewMode = 0;
                    InterlockedExchange(&active, 0);
                    AcquireSRWLockExclusive(&aimLock);
                    aim.valid = false;
                    ReleaseSRWLockExclusive(&aimLock);
                } // no nav frame ended the blend (parked, loading): end it as F6 did
                f8WindowTick(fp::settingsWindowWanted(cursorFreeMask.load(std::memory_order_relaxed), cursorFreeBit,
                                                      InterlockedCompareExchange(&active, 0, 0) != 0, title),
                             gameWindow() != nullptr);
            }
            rehookWindow();
            rawReconcile();
            if (i % 10 == 0) {
                const bool starvedNow = fp::swapWatchStep(
                    swapWatch, samples.load(), static_cast<unsigned>(InterlockedCompareExchange(&swapCalls, 0, 0)),
                    InterlockedCompareExchange(&active, 0, 0) != 0);
                if (starvedNow)
                    modMessage(NoticeKind::warning,
                        FP_SHOWN_NAME L": another program took over the game's frame hook (an overlay?). "
                                      L"Park, re-arm and F7 may not work; restart Exanima without it.");
            }
            const bool inLevel = InterlockedCompareExchange(&cameraReady, 0, 0) &&
                                 *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
            if (i % 5 == 0 && slash) {
                if (inLevel) logSpawn();
                logFaults();
            }
            if ((inLevel ? (i % 10 == 0) : (i % 50 == 0)) && slash) {
                Aim a;
                AcquireSRWLockShared(&aimLock);
                a = aim;
                ReleaseSRWLockShared(&aimLock);
                if (FILE* f = openStatus()) {
                    writeRunningStatus(f, a);
                    publishStatus(f);
                }
            }
#ifdef FP_OPENXR_EMULATION
            if (trackedReportState.load() == reportQueued && slash) { // the wrist's Save report: fresh status and fault log first
                logFaults();
                Aim a;
                AcquireSRWLockShared(&aimLock);
                a = aim;
                ReleaseSRWLockShared(&aimLock);
                if (FILE* f = openStatus()) {
                    writeRunningStatus(f, a);
                    publishStatus(f);
                }
                trackedReportSave();
            }
#endif
        }
        InterlockedExchange(&stopping, 1);
        balanceShadowFlush(); // the summary as of the stop; it resumes if the mod is turned back on
        kickStanceRestore();  // the kick's standing leg back to the game's own motor strength
        profileStop("mod_stopped");
        profilePulse(false);
        trackingReceiver.stop();
        setActivationPhase(fp::ActivationPhase::stopping);
        suspendHeldThrow(); // Cancel before either lifetime hook can be disabled.
        saveFov();
        rmbEvent(fp::RmbEvent::lost, false); // Retire the hold before input hooks/window ownership leave.
        releaseInput();
        rawReconcileTarget(nullptr); // Begin cleanup while native owners retire.
        nativeSettingsBeforeStop();
        if (!awaitNativeSettings()) {
            reportFault("native_settings_retirement_pending", "retained", "pending");
            return 7;
        }
        // Native Apply has retired: include its final accepted edits in the stop flush.
        // Failed rows stay pending and retry while waiting for re-arm.
        flushSettings();
        flushPendingModsByMod();
        // Missing/minimized/teardown callbacks cannot make shutdown wait forever: awaitRestore gives a game whose
        // window is minimised or hidden a minute to come back, and any other two seconds.
        // A timed-out module stays mapped with pass-through adapters and restoration
        // callbacks intact. Never free a trampoline another thread can still reach.
        if (!awaitRestore()) {
            const bool unknown = InterlockedCompareExchange(&restorationUnknown, 0, 0) != 0;
            reportFault(unknown ? "camera_owner_changed" : "restore_timeout", "retained",
                        unknown ? "unknown" : "pending");
            return 7;
        }
        if (!awaitRawRetirement()) {
            reportFault("raw_retirement_pending", "retained", "restored");
            return 7;
        }
        if (!awaitCueRetirement()) {
            reportFault("cue_retirement_pending", "retained", "restored");
            return 7;
        }
        // The camera is back and the hooks are still in: the stop line is queued now and the frame hook given a
        // moment to hand it to the game's log (awaitModMessages), since nothing delivers it once they are off.
        // A stop that then fails to roll back reports its fault after this line.
        const bool hookSilent = InterlockedCompareExchange(&hookFault, 0, 0) != 0;
        if (hookSilent)
            modMessage(NoticeKind::warning, hookSilentNotice);
        else if (!InterlockedCompareExchange(&restorationUnknown, 0, 0))
            modMessage(NoticeKind::info, FP_SHOWN_NAME L" stopped (F7). Overhead restored. Press F6 to turn it back on.");
        awaitModMessages();
        floorFieldStops.fetch_add(1, std::memory_order_relaxed); // the floor blood does not come back after a stop
        bool ok = rollbackDispatch(true, true, true);
        ok = restoreWindow() && ok;
        InterlockedExchange(&restored, ok);
        if (!ok) {
            reportFault("stop_rollback_failed", "unknown", "restored");
            return 8;
        }
        if (InterlockedCompareExchange(&hookFault, 0, 0)) {
            reportFault("hook_not_firing", "removed", "restored", hookSilentNotice);
            return 11;
        }
        const bool rearmable =
            fp::rearmAllowed(ok, ok, InterlockedCompareExchange(&restorationUnknown, 0, 0) != 0);
        setActivationPhase(fp::ActivationPhase::stopped);
        if (slash) {
            FILE* f = openStatus();
            if (f) {
                fp::JsonOut j(f);
                writeActivationStatus(j);
                j.boolean("installed", false)
                    .str("state", "stopped")
                    .boolean("restored", ok)
                    // true: another program's window subclass sits above ours, so ours stays, passing on
                    .boolean("window_procedure_kept", windowProcedureKept.load());
                if (rearmable)
                    j.str("rearm_key", "F6");
                else
                    j.null("rearm_key");
                j.unum("f7_rearms", stopRearms.load());
                j.finish();
                publishStatus(f);
            }
        }
        // Keep the instance guard and all callback code mapped until process exit.
        if (!rearmable) return 0;
        waitForRearmKey(); // the stop line was queued above, before the hooks came off
        if (!rearm(executable)) return 10;
    }
}
// Pending native cleanup outlives a fault notice. Keep its worker even when
// the notice is absent/dismissed; never re-arm hooks from this completion path.
static void finishSessionWorker(bool (*noticePump)() = pumpNotice) {
    for (;;) {
        awaitNativeHookRecovery();
        // Suspension debt must clear first: a suspended callback may own settingsLock.
        // Fault notices/native retirement can remain pending indefinitely. Keep their
        // accepted edits retrying here, on the same persistence owner as runSession.
        saveFov();
        profilePulse(false);
        const bool notice = noticePump();
        if (!notice && !nativeHookRecoveryPending() && !fp::profile::engine.draining()) return;
        hookRecoveryWait(50);
    }
}
static HANDLE earlyLinkEvent = nullptr;
static void signalEarlyLinkReady() { if (earlyLinkEvent) SetEvent(earlyLinkEvent); }
static DWORD WINAPI run(void*) {
    AddVectoredExceptionHandler(1, recordFault); // never removed: the DLL stays mapped
    const DWORD result = runSession();
    signalEarlyLinkReady();
    profileStop("session_ended");
    profilePulse(false);
    suspendHeldThrow(); // Includes every early/fault exit with retained hooks.
    trackingReceiver.stop(); // includes early/fault exits and retained-hook sessions
    finishSessionWorker();
    flushSettings(); // final best-effort pass, still on the sole persistence owner
    emtkBridgePulse(moduleFolder());
    flushPendingModsByMod();
    flushPendingRecenterOrigin();
    return result;
}
// Started only by `enable` (launcher or EMTK native plugin loader), never by DllMain.
static volatile LONG sessionStarted = 0;
static LPTHREAD_START_ROUTINE sessionEntry = run;
extern "C" __declspec(dllexport) bool enable() {
    if (InterlockedCompareExchange(&sessionStarted, 1, 0)) {
        AcquireSRWLockShared(&activationLock);
        const bool failed = activationPhase == fp::ActivationPhase::failed;
        ReleaseSRWLockShared(&activationLock);
        if (failed) return false;
        if (InterlockedExchange(&emtkOff, 0)) InterlockedExchange(&rearmRequested, 1);
        return true;
    }
    setActivationPhase(fp::ActivationPhase::starting);
    AcquireSRWLockShared(&activationLock);
    const bool waitEarlyLink = activationRequest == 0 && sessionEntry == run;
    ReleaseSRWLockShared(&activationLock);
    if (waitEarlyLink && !earlyLinkEvent) earlyLinkEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE t = CreateThread(nullptr, 0, sessionEntry, nullptr, 0, nullptr);
    if (!t) {
        InterlockedExchange(&sessionStarted, 0);
        setActivationPhase(fp::ActivationPhase::idle);
        return false;
    }
    CloseHandle(t);
    if (waitEarlyLink && earlyLinkEvent) WaitForSingleObject(earlyLinkEvent, 1500);
    return true;
}
// A launcher request has its own identity even when the DLL is already running.
// Clean F7 stops can re-arm; faults retain the worker's refusal and require restart.
extern "C" __declspec(dllexport) DWORD WINAPI enableWithStatus(void* request) {
    const uint64_t id = uint64_t(uintptr_t(request));
    if (!id) return 0;
    AcquireSRWLockExclusive(&activationLock);
    const fp::ActivationPhase phase = fp::effectiveActivationPhase(
        activationPhase, InterlockedCompareExchange(&stopping, 0, 0) != 0);
    const bool allowed = phase != fp::ActivationPhase::failed;
    if (allowed) activationRequest = id;
    ReleaseSRWLockExclusive(&activationLock);
    if (!allowed || !enable()) return 0;
    if (fp::activationNeedsRearm(phase)) InterlockedExchange(&rearmRequested, 1);
    return 1;
}
// The launcher calls this before enable when the player chose to run on top of another mod's hooks
// ([Compat] OtherHooks=ask). It allows chaining for this game session only.
extern "C" __declspec(dllexport) bool allowOtherHooks() {
    InterlockedExchange(&playerApproved, 1);
    return true;
}
// EMTK's switch-off: the same stop as holding F7 (hooks back, cursor and keys released; the session
// thread then waits for enable or F6). The code stays mapped until the process ends: a game thread can be
// inside a trampoline, so the DLL is never unloaded.
extern "C" __declspec(dllexport) bool disable() {
    if (!InterlockedCompareExchange(&sessionStarted, 0, 0)) return true;
    InterlockedExchange(&rearmRequested, 0);
    InterlockedExchange(&emtkOff, 1);
    InterlockedExchange(&stopping, 1);
    return true; // emtkOff first: a re-arm in flight sees it
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        module = h;
        DisableThreadLibraryCalls(h);
    }
    return TRUE;
}
