// Input: the game window procedure (F6-F11, right mouse, raw mouse), mouse-look aim, the input and behaviour hooks, head steadying, movement, the attack cue's state.
// Part of first_person.cpp (one translation unit): included there, in order.
static void fingerPosesTick(uintptr_t root); // xr_bones.inl: the held-item finger poses, after the drive
static void motionKeysTick(uintptr_t root);  // motions.inl: the kick and jump keys
static void motionJumpTick(uintptr_t root, bool owned); // motions.inl: the jump's push over physics steps
static bool kickPoseBegin(uintptr_t root); // pose_drive.inl: the Animated kick's targets for this step
static void kickPoseEnd();

static std::atomic<unsigned> dropSpots{0}; // accepted close-view query outputs

static bool closeViewContext();
static void recordHeldThrow(int wheel, float distance);
static bool manualCombatNow();
static bool bindingContextNow();
static bool playOwnsKeys();
static bool nativeSettingsBindingInput(UINT message, WPARAM wp, LPARAM lp);
static bool readable(uintptr_t address, size_t size);
static bool readable(uintptr_t address, size_t size, MEMORY_BASIC_INFORMATION& region);
static inline bool readableRegionContains(const MEMORY_BASIC_INFORMATION& region, uintptr_t address, size_t size);

inline uintptr_t characterSector(uintptr_t characterRoot) {
    const uintptr_t mesh = readable(characterRoot, field::character::sceneNode + sizeof(uintptr_t))
                               ? *reinterpret_cast<const uintptr_t*>(characterRoot + field::character::sceneNode)
                               : 0;
    return readable(mesh, field::sceneNode::sector + sizeof(uintptr_t))
               ? *reinterpret_cast<const uintptr_t*>(mesh + field::sceneNode::sector)
               : 0;
}

inline bool readSectorOrigin(uintptr_t sector, float* out) {
    if (!readable(sector, field::sector::origin + 3 * sizeof(float))) return false;
    std::memcpy(out, reinterpret_cast<const void*>(sector + field::sector::origin), 3 * sizeof(float));
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

inline void addSectorOrigin(const float* localPos, uintptr_t sector, float* worldPos) {
    const auto* sectorOrig = reinterpret_cast<const float*>(sector + field::sector::origin);
    for (int i = 0; i < 3; ++i) worldPos[i] = localPos[i] + sectorOrig[i];
}

struct CachedWindowGeometry {
    LONGLONG fgQpc = 0;
    unsigned fgEpoch = 0;
    HWND foreground = nullptr;
    LONGLONG rectQpc = 0;
    unsigned rectEpoch = 0;
    HWND rectWindow = nullptr;
    RECT client{};
    RECT screenClip{};
    POINT screenCenter{};
    bool rectValid = false;
};

static SRWLOCK windowCacheLock = SRWLOCK_INIT;
static CachedWindowGeometry windowCache{};
static std::atomic<unsigned> windowCacheEpoch{1};

static SRWLOCK pointerCaptureLock = SRWLOCK_INIT;
static RECT lastClipRect{-1, -1, -1, -1};
static HWND lastClipWindow = nullptr;

inline void invalidateWindowGeometryCache() {
    windowCacheEpoch.fetch_add(1, std::memory_order_release);
}

static void clearPointerClipCache(bool unclip) {
    AcquireSRWLockExclusive(&pointerCaptureLock);
    lastClipRect = {-1, -1, -1, -1};
    lastClipWindow = nullptr;
    ReleaseSRWLockExclusive(&pointerCaptureLock);
    if (unclip && InterlockedExchange(&cursorClipped, 0)) ClipCursor(nullptr);
}

static bool pointerClipMatches(HWND w, const RECT& screenClip) {
    if (!w || !InterlockedCompareExchange(&cursorClipped, 0, 0)) return false;
    AcquireSRWLockShared(&pointerCaptureLock);
    const bool matches = lastClipWindow == w && EqualRect(&screenClip, &lastClipRect) != 0;
    ReleaseSRWLockShared(&pointerCaptureLock);
    return matches;
}

static void syncPointerCapture(HWND w, const RECT& screenClip, const POINT& center, bool wantCapture) {
    if (!wantCapture || !w) {
        InterlockedExchange(&mouseCaptured, 0);
        InterlockedExchange(&captureResized, 0);
        clearPointerClipCache(true);
        return;
    }
    const bool clipped = InterlockedCompareExchange(&cursorClipped, 0, 0) != 0;
    AcquireSRWLockExclusive(&pointerCaptureLock);
    const bool needClip = !clipped || lastClipWindow != w || !EqualRect(&screenClip, &lastClipRect);
    if (needClip) {
        if (ClipCursor(&screenClip)) {
            lastClipRect = screenClip;
            lastClipWindow = w;
            InterlockedExchange(&cursorClipped, 1);
        } else {
            lastClipRect = {-1, -1, -1, -1};
            lastClipWindow = nullptr;
            InterlockedExchange(&cursorClipped, 0);
        }
    }
    ReleaseSRWLockExclusive(&pointerCaptureLock);
    SetCursorPos(center.x, center.y);
    InterlockedExchange(&mouseCaptured, 1);
}

static inline bool alternateBindingKey(unsigned key) {
    return fp::sameKey(key, nativeBinding(6));
}
// Any of the game's own Controls bindings (fp::gameUsesKey): the mod's whole-key actions leave these to the game.
static bool gameBindingKey(unsigned key) {
    if (!base) return false;
    unsigned bindings[field::bindings::count];
    for (size_t i = 0; i < field::bindings::count; ++i) bindings[i] = nativeBinding(i);
    return fp::gameUsesKey(key, bindings);
}

static uintptr_t ownedWorldHeldObject(uintptr_t viewport);

static bool holdingItem() {
    if (!InterlockedCompareExchange(&active, 0, 0) || InterlockedCompareExchange(&stopping, 0, 0) ||
        viewMode.load() >= 2)
        return false;
    int kind = 0;
    __try {
        kind = dragKind();
    } __except (countFaultAndHandle(&cursorFaults)) {
        kind = 0;
    }
    return kind == 1;
}

static bool heldRotateContextNow() {
    if (!base || cursorFreeBitSet(cursorFreeBit)) return false;
    __try {
        const uintptr_t viewport = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport));
        return viewport && ownedWorldHeldObject(viewport) != 0;
    } __except (countFaultAndHandle(&cursorFaults)) {
        return false;
    }
}

static inline int bindingMessageKey(UINT message, WPARAM wp) {
    switch (message) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONUP:
        return VK_LBUTTON;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
    case WM_RBUTTONUP:
        return VK_RBUTTON;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK:
    case WM_MBUTTONUP:
        return VK_MBUTTON;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONDBLCLK:
    case WM_XBUTTONUP:
        return GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP:
        return wp > 0 && wp < 256 ? int(wp) : 0;
    }
    return 0;
}

static inline int cursorLookPhysicalKey(int key, LPARAM lp) {
    if (key != VK_SHIFT && key != VK_CONTROL && key != VK_MENU) return key;
    unsigned scan = unsigned((lp >> 16) & 0xff);
    if (lp & (1LL << 24)) scan |= 0xe000;
    const unsigned physical = MapVirtualKeyW(scan, 3);
    return physical > 0 && physical < 256 ? int(physical) : key;
}

static inline int rotateKeyMessage(UINT message, WPARAM wp, int key) {
    if (!key || bindingMessageKey(message, wp) != key) return -1;
    return message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP ||
                   message == WM_XBUTTONUP || message == WM_KEYUP || message == WM_SYSKEYUP
               ? 0
               : 1;
}

static void resetBindingWindowOwnership() {
    rmbEvent(fp::RmbEvent::focusLost, false);
    inputOwner.newWindowSession();
}

static void combatMouseMessage(UINT message, WPARAM wp) {
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
        const bool overlap = manualCombatNow() && (wp & MK_RBUTTON);
        inputOwner.attackDown(overlap);
    } else if ((message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK) && manualCombatNow() &&
               (wp & MK_LBUTTON)) {
        inputOwner.suppressAttack();
    }
}

static void consumeNativeBinding(int key) {
    *reinterpret_cast<unsigned*>(gameAt(fp::sig::keyWord)) &= ~actionMask(WPARAM(key));
    if (key == VK_LBUTTON) *reinterpret_cast<unsigned*>(gameAt(fp::sig::buttonWord)) &= ~1u;
    if (key == VK_RBUTTON) *reinterpret_cast<unsigned*>(gameAt(fp::sig::buttonWord)) &= ~2u;
}

static void addTo(std::atomic<float>& a, float v) {
    float o = a.load();
    while (!a.compare_exchange_weak(o, o + v)) {}
}

static SRWLOCK worldPointerLock = SRWLOCK_INIT;
static fp::PointerGesture worldPointer;

static fp::InputStamp worldPointerStamp() {
    fp::InputStamp stamp;
    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
    stamp.root = root;
    stamp.head = root ? *reinterpret_cast<const uintptr_t*>(root + field::character::headPart) : 0;
    stamp.scene = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::currentScene));
    stamp.mode = viewMode.load();
    stamp.generation = inputOwner.generation();
    stamp.policyRevision = inputOwner.policyRevision();
    return stamp;
}

static void worldPointerMotion(float dx, float dy) {
    const fp::InputStamp stamp = worldPointerStamp();
    AcquireSRWLockExclusive(&worldPointerLock);
    worldPointer.sync(stamp);
    worldPointer.move(dx, dy);
    ReleaseSRWLockExclusive(&worldPointerLock);
}

struct GuiPointerPresentation {
    bool active = false, read = false;
    LONG x = 0, y = 0;
    uintptr_t gui = 0, viewport = 0, camera = 0, controller = 0, view = 0;
    fp::InputStamp stamp;
    LONG priorX = 0, priorY = 0;
    bool compare = false, rejected = false, nativeOnly = false;
};
static thread_local GuiPointerPresentation guiPointerPresentation;
static std::atomic<unsigned> guiPointerNativeFallbacks{0};

static WindowInstallation windowInstallationSnapshot() {
    AcquireSRWLockShared(&windowInstallationLock);
    const WindowInstallation result = windowInstallation;
    ReleaseSRWLockShared(&windowInstallationLock);
    return result;
}

static void retireWindowInstallation(const WindowInstallation& owner) {
    AcquireSRWLockExclusive(&windowInstallationLock);
    if (windowInstallation.window == owner.window &&
        windowInstallation.generation == owner.generation)
        windowInstallation.retired = true;
    ReleaseSRWLockExclusive(&windowInstallationLock);
}

// F6's view changes (fp::f6PressStep): from the window procedure, and from the worker for a two-way hold.
static bool f6Running() {
    return InterlockedCompareExchange(&active, 0, 0) && !InterlockedCompareExchange(&stopping, 0, 0);
}
static void applyF6Step(fp::F6Step step) {
    if (step != fp::F6Step::none && step != fp::F6Step::holdPending) {
        ++f6Presses;
        knockdownOwnsView = false; // the player chose the view from here on
    }
    switch (step) {
    case fp::F6Step::toThird:
    case fp::F6Step::toFirst:
    case fp::F6Step::toOverhead:
        if (!f6Running()) return; // stopped while a two-way press was held
        // A two-way hold out to the game's camera: the toggle that brings the mod back returns to this view.
        f6HeldView = fp::f6RememberView(step, f6Cycle.load() == 1, viewMode.load(), f6HeldView.load());
        if (step == fp::F6Step::toOverhead) tpBlendStart = GetTickCount64();
        viewMode = step == fp::F6Step::toThird ? 1 : step == fp::F6Step::toFirst ? 0 : 2;
        releaseInput();
        return;
    case fp::F6Step::toggle: {
        // The blend's end (camera.inl, the worker) left first person; turning on comes back to the held view.
        const bool turningOn = !InterlockedCompareExchange(&active, 0, 0);
        viewMode = fp::f6ToggleView(turningOn, turningOn ? f6HeldView.exchange(-1) : f6HeldView.load());
        InterlockedExchange(&active, turningOn ? 1 : 0);
        releaseInput();
        AcquireSRWLockExclusive(&aimLock);
        aim.valid = false;
        ReleaseSRWLockExclusive(&aimLock);
        return;
    }
    default: return; // none, or a two-way press waiting for its release
    }
}
// A two-way F6 still held at f6HoldMs: the game's camera, without waiting for the key-up. Asked on the player's
// behaviour tick (every game step, so the hold ends within a step of the half second) and by the worker (every
// 100 ms, which still covers a paused game); whoever clears f6HoldStart first decides, as with the key-up.
static void f6HoldPoll() {
    ULONGLONG start = f6HoldStart.load();
    if (start && GetTickCount64() - start >= fp::f6HoldMs && f6HoldStart.compare_exchange_strong(start, 0))
        applyF6Step(fp::f6ReleaseStep(GetTickCount64() - start, viewMode.load()));
}

static LRESULT CALLBACK windowProc(HWND w, UINT message, WPARAM wp, LPARAM lp) {
    __try {
    const WindowInstallation owner = windowInstallationSnapshot();
    if (owner.window != w || !owner.previous || owner.retired)
        return DefWindowProcW(w, message, wp, lp);
    if (message == WM_NCDESTROY) {
        invalidateWindowGeometryCache();
        clearPointerClipCache(true);
        const LRESULT result = CallWindowProcW(owner.previous, w, message, wp, lp);
        retireWindowInstallation(owner);
        return result;
    }
    if (message == WM_MOVE || message == WM_MOVING || message == WM_SIZE || message == WM_SIZING ||
        message == WM_ENTERSIZEMOVE || message == WM_EXITSIZEMOVE || message == WM_WINDOWPOSCHANGED ||
        message == WM_DISPLAYCHANGE) {
        invalidateWindowGeometryCache();
        if (message == WM_MOVE || message == WM_SIZE || message == WM_ENTERSIZEMOVE ||
            message == WM_EXITSIZEMOVE || message == WM_DISPLAYCHANGE) {
            // Captured until now, and still the focused window (not a minimise): the next updateAim takes the
            // capture again and keeps the aim.
            const bool minimised = message == WM_SIZE && wp == SIZE_MINIMIZED;
            if (InterlockedExchange(&mouseCaptured, 0) && !minimised && GetFocus() == w)
                InterlockedExchange(&captureResized, 1);
            else if (minimised)
                InterlockedExchange(&captureResized, 0);
            clearPointerClipCache(true);
            AcquireSRWLockExclusive(&rawLock);
            rawLook.reset();
            ReleaseSRWLockExclusive(&rawLock);
        }
    } else if (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_ACTIVATE ||
               message == WM_ACTIVATEAPP || message == WM_CANCELMODE) {
        invalidateWindowGeometryCache();
        if (message == WM_KILLFOCUS || (message == WM_ACTIVATEAPP && !wp) ||
            (message == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE))
            InterlockedExchange(&captureResized, 0); // focus went: the aim starts from the centre as before
    }
    if (InterlockedCompareExchange(&stopping, 0, 0))
        return CallWindowProcW(owner.previous, w, message, wp, lp);

    if (nativeSettingsBindingInput(message, wp, lp)) {
        return (message == WM_XBUTTONDOWN || message == WM_XBUTTONUP ||
                message == WM_XBUTTONDBLCLK) ? TRUE : 0;
    }

    const bool fovKey = wp == VK_F9 || wp == VK_F10 || wp == VK_F11;
    const bool fovMessage = message == WM_KEYDOWN || message == WM_KEYUP ||
                            (wp == VK_F10 && (message == WM_SYSKEYDOWN || message == WM_SYSKEYUP));
    if (InterlockedCompareExchange(&active, 0, 0) && viewMode.load() < 2 && fovKey && fovMessage &&
        !(lp & (1LL << 29))) {
        if ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && !(lp & (1LL << 30)))
            adjustFov(wp == VK_F10 ? 5 : -5, wp == VK_F11);
        return 0;
    }

    const bool keyMessage = message == WM_KEYDOWN || message == WM_KEYUP || message == WM_SYSKEYUP;
    const unsigned bit = keyMessage ? keyMask(wp) : 0;
    if ((message == WM_KEYUP || message == WM_SYSKEYUP) && bit)
        inputOwner.movementUp(bit);

    const int bindingKey = bindingMessageKey(message, wp);
    if (bindingKey) {
        const int edge = rotateKeyMessage(message, wp, bindingKey);
        const int cursorKey = cursorLookPhysicalKey(bindingKey, lp);
        const bool xbutton =
            message == WM_XBUTTONDOWN || message == WM_XBUTTONDBLCLK || message == WM_XBUTTONUP;
        if (edge == 0) {
            const bool heldUp = bindingKey == rotateHeldKey.load() && inputOwner.windowRelease(bindingKey);
            bool cursorUp = !heldUp && cursorLookMessage(cursorKey, false, false);
            if (!heldUp && cursorKey != bindingKey) cursorUp |= cursorLookMessage(bindingKey, false, false);
            const bool physicalUp = !heldUp && inputOwner.windowRelease(cursorKey);
            if (heldUp || inputOwner.windowRelease(bindingKey) || physicalUp || cursorUp) return xbutton ? TRUE : 0;
        }
        if (edge == 1) {
            const bool repeat = (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && (lp & (1LL << 30));
            if (repeat && (inputOwner.windowOwns(bindingKey) || inputOwner.windowOwns(cursorKey))) return 0;
            if (!repeat) {
                inputOwner.windowBegin(bindingKey);
                if (cursorKey != bindingKey) inputOwner.windowBegin(cursorKey);
            }
            const bool cursorToggleActive = !repeat && bindingKey == static_cast<int>(nativeBinding(8)) &&
                                            cursorFreeBitSet(rmbFreeBit);
            const bool canTake = !repeat && (bindingContextNow() || cursorToggleActive);
            const bool canRotateHeld = !repeat && bindingKey == rotateHeldKey.load() &&
                                       fp::heldRotateEligible(cursorFreeBitSet(cursorFreeBit), canTake,
                                                              holdingItem(), heldRotateContextNow());
            if (canRotateHeld) {
                inputOwner.windowClaim(bindingKey);
                return xbutton ? TRUE : 0;
            }
            // The kick and jump keys: the game never sees them, so a key the game itself uses stays the game's
            // (counted, and said once a session: the press also does the game's own action).
            if (canTake && bindingKey && (bindingKey == kickKey.load() || bindingKey == jumpKey.load()) &&
                gameBindingKey(unsigned(bindingKey))) {
                static bool told[2] = {};
                for (const bool jump : {false, true}) {
                    if (bindingKey != (jump ? jumpKey : kickKey).load()) continue;
                    if (told[jump]) (jump ? jumpRefusals : kickRefusals)[size_t(fp::MotionRefusal::gameKey)].fetch_add(1);
                    else {
                        told[jump] = true;
                        motionRefused(jump, fp::MotionRefusal::gameKey);
                    }
                }
            } else if (canTake && bindingKey && (bindingKey == kickKey.load() || bindingKey == jumpKey.load())) {
                inputOwner.windowClaim(bindingKey);
                if (bindingKey == kickKey.load()) motionKickRequested = true;
                if (bindingKey == jumpKey.load()) motionJumpRequested = true;
                return xbutton ? TRUE : 0;
            }
            // Third person, a side chosen, Settings (F8) closed: the other shoulder. Anywhere else the game keeps it.
            if (canTake && bindingKey == swapShoulderKey.load() && viewMode.load() == 1 && tpShoulder.load() != 0 &&
                !cursorFreeBitSet(cursorFreeBit) && !gameBindingKey(unsigned(bindingKey))) {
                inputOwner.windowClaim(bindingKey);
                swapShoulder();
                return xbutton ? TRUE : 0;
            }
            if (canTake && bindingKey && bindingKey == slowMotionKey.load() && !gameBindingKey(unsigned(bindingKey))) {
                inputOwner.windowClaim(bindingKey);
                slowMotionPresses.fetch_add(1, std::memory_order_relaxed); // slow_motion.inl: the frame takes it
                return xbutton ? TRUE : 0;
            }
            // The diagnostics key (unbound by default): the wound and blood diagnostics, one step a press, with a
            // line of counts. A key the game's own Controls use stays the game's.
            if (canTake && bindingKey == diagnosticsKey.load() && !gameBindingKey(unsigned(bindingKey))) {
                inputOwner.windowClaim(bindingKey);
                const int step = cycleDiagnostics();
                const wchar_t* poseNames[] = { L"Open", L"Fist", L"Hilt", L"Hold", L"Flat", L"Limp" };
                const int pL = std::clamp(trackedPlayerPoseLeft.load(), 0, 5);
                const int pR = std::clamp(trackedPlayerPoseRight.load(), 0, 5);
                wchar_t msg[256];
                swprintf_s(msg, L"%s: %s | Wounds: %u | Drips: %u | Blade blood: %d%% | Hands: [L:%s R:%s]",
                           FP_SHOWN_NAME,
                           step == 1 ? L"Debug ON (neon)"
                           : step == 2 ? L"Debug DIAGNOSTICS (green ok, yellow out of window, magenta height, cyan not a floor, blue box)"
                                       : L"Debug OFF (natural)",
                           activeWoundsCount.load(), activeDripsCount.load(), int(activeWeaponBloodMax.load() * 100.f),
                           poseNames[pL], poseNames[pR]);
                modMessage(NoticeKind::info, msg);
                woundReportRequested.store(true, std::memory_order_relaxed); // the numbers, as text (wound_debug.inl)
                return xbutton ? TRUE : 0;
            }
            if (canTake && trackingEnabled.load() && bindingKey == trackingRecenterKey.load() && !gameBindingKey(unsigned(bindingKey))) {
                inputOwner.windowClaim(bindingKey);
                ++trackingReset;
                ++vrRecenterAsked;
                ++stereoRetryAsked;
                return xbutton ? TRUE : 0;
            }
            if (canTake && cursorLookMessage(cursorKey, true, repeat)) {
                inputOwner.windowClaim(cursorKey);
                return xbutton ? TRUE : 0;
            }
            if (canTake && cursorKey != bindingKey && cursorLookMessage(bindingKey, true, repeat)) {
                inputOwner.windowClaim(bindingKey);
                return xbutton ? TRUE : 0;
            }
        }
    }

    combatMouseMessage(message, wp);

    if ((message == WM_MBUTTONDOWN || message == WM_MBUTTONDBLCLK) &&
        bindingContextNow() && !holdingItem()) {
        inputOwner.windowClaim(VK_MBUTTON);
        recenterClicks.fetch_add(1);
        return 0;
    }

    if ((message == WM_MBUTTONDOWN || message == WM_MBUTTONDBLCLK) && closeViewContext()) return 0;

    if ((message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK || message == WM_RBUTTONDOWN) &&
        playOwnsKeys()) {
        if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) inputOwner.buttonDown(1);
        if (message == WM_RBUTTONDOWN) inputOwner.buttonDown(2);
    }

    if (message == WM_INPUT && InterlockedCompareExchange(&rawRegistered, 0, 0)) {
        RAWINPUT raw;
        UINT size = sizeof(raw);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
            raw.header.dwType == RIM_TYPEMOUSE) {
            AcquireSRWLockExclusive(&rawLock);
            const bool freeRotate = (heldRotating.load() || inputOwner.windowOwns(rotateHeldKey.load())) &&
                                    !cursorFreeBitSet(cursorFreeBit) && holdingItem();
            const bool owns = (InterlockedCompareExchange(&inputEnabled, 0, 0) &&
                               InterlockedCompareExchange(&mouseCaptured, 0, 0) && !cursorFreeNow()) || freeRotate;
            if (InterlockedCompareExchange(&rawRegistered, 0, 0))
                rawLook.event((raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) != 0, raw.data.mouse.lLastX,
                              raw.data.mouse.lLastY, owns);
            ReleaseSRWLockExclusive(&rawLock);
        }
        return CallWindowProcW(owner.previous, w, message, wp, lp);
    }

    if (message == WM_KEYDOWN && bit && InterlockedCompareExchange(&inputEnabled, 0, 0)) {
        inputOwner.movementDown(bit, !(lp & (1LL << 30)));
    }
    if ((message == WM_KEYUP || message == WM_SYSKEYUP) && bit)
        inputOwner.movementUp(bit);

    // The Settings window scrolls with the wheel; nothing of the camera's takes it while the window is up.
    const uintptr_t optionsSlot = message == WM_MOUSEWHEEL && base ? optionalGameAt(fp::sig::guiOptionsForm) : 0;
    const uintptr_t optionsForm = optionsSlot ? *reinterpret_cast<const uintptr_t*>(optionsSlot) : 0;
    const bool optionsShown = optionsForm && readable(optionsForm + field::form::visible, 1) &&
                              *reinterpret_cast<const unsigned char*>(optionsForm + field::form::visible);
    if (optionsShown && !InterlockedCompareExchange(&nativeSettingsInFlight, 0, 0)) {
        // The game's scroll panes take no wheel: scroll the Settings window's scrolling Controls pane by three
        // rows a notch, as its own scroll bar would.
        namespace F = field::nativeForm;
        bool scrolled = false;
        __try {
            const uintptr_t pane = readable(optionsForm + field::optionsForm::controlsPane, 8)
                                       ? *reinterpret_cast<const uintptr_t*>(optionsForm + field::optionsForm::controlsPane) : 0;
            if (pane && readable(pane, F::verticalScroll + sizeof(float)) &&
                *reinterpret_cast<const unsigned char*>(pane + field::form::visible) &&
                (*reinterpret_cast<const unsigned*>(pane + F::frameFlags) & 0x200)) {
                const int extent = *reinterpret_cast<const int*>(pane + F::scrollExtent);
                const int shown = *reinterpret_cast<const int*>(pane + F::contentBottom) - *reinterpret_cast<const int*>(pane + F::contentTop);
                float& fraction = *reinterpret_cast<float*>(pane + F::verticalScroll);
                if (extent > shown && shown > 0 && std::isfinite(fraction)) {
                    const float row = 24.f * float(*reinterpret_cast<const int*>(pane + F::height)) / 416.f; // a native row at this scale
                    const float step = 3.f * row * float(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA;
                    fraction = std::clamp(fraction - step / float(extent - shown), 0.f, 1.f);
                    scrolled = true;
                }
            }
        } __except (countFaultAndHandle(&windowFaults)) {}
        if (scrolled) return 0;
    }
    if (message == WM_MOUSEWHEEL && !optionsShown && closeViewContext()) {
        int kind = 0;
        __try {
            kind = dragKind();
        } __except (countFaultAndHandle(&cursorFaults)) {
            kind = 0;
        }
        if (kind == 1) {
            recordHeldThrow(GET_WHEEL_DELTA_WPARAM(wp), holdTarget.load());
            holdTarget = fp::holdTargetStep(holdTarget.load(), GET_WHEEL_DELTA_WPARAM(wp), fp::holdNear,
                                            float(grabRange.load()));
            ++holdNotches;
            return 0;
        }
        if (kind == 2 && doorDistance.load() > 0 && heldDoorDrag()) {
            const float offset = doorCameraOffset.load(), eye = doorDistance.load() - offset;
            doorDistance = fp::holdTargetStep(eye, GET_WHEEL_DELTA_WPARAM(wp), std::fmin(fp::holdNear, eye),
                                              float(grabRange.load())) +
                           offset;
            ++holdNotches;
            return 0;
        }
        if (*reinterpret_cast<const int*>(gameAt(fp::sig::uiOpenCount)) <= 0) {
            // Third person, the pointer the mod's, nothing held: the wheel is the camera's distance.
            if (kind == 0 && viewMode.load() == 1 && !cursorBlocksPlay()) wheelTpDistance(GET_WHEEL_DELTA_WPARAM(wp));
            ++overheadInputsHeld;
            return 0;
        }
    }

    if (wp == VK_F7 && (message == WM_KEYDOWN || message == WM_KEYUP)) {
        if (message == WM_KEYDOWN && !(lp & (1LL << 30))) {
            stopRelease = 0;
            stopPress = GetTickCount64();
        } else if (message == WM_KEYUP && stopPress.load())
            stopRelease = GetTickCount64();
        return 0;
    }

    if (message == WM_KEYDOWN && !(lp & (1LL << 30)) && (wp == VK_F6 || wp == VK_F8 || wp == VK_ESCAPE))
        rmbEvent(fp::RmbEvent::lost, false);
    if (message == WM_KEYUP && wp == VK_F6) { // a two-way press decides here unless the worker saw the hold first
        ULONGLONG start = f6HoldStart.load();
        if (start && f6HoldStart.compare_exchange_strong(start, 0)) {
            applyF6Step(fp::f6ReleaseStep(GetTickCount64() - start, viewMode.load()));
            return 0;
        }
    }

    if (message == WM_KEYDOWN && !(lp & (1LL << 30))) {
        if (wp == VK_F6 && !fp::rearmF6Accepted(GetTickCount64(), rearmedAt.load()))
            return 0;
        if (wp == VK_F6) { ++inventoryOwnerEpoch; releaseHeldDoor(); }
        if (wp == VK_F6) {
            const ULONGLONG now = GetTickCount64();
            const fp::F6Step step = fp::f6PressStep(f6Cycle.load() == 1, f6Running(), viewMode.load(),
                                                    now - tpBlendStart.load());
            f6HoldStart = step == fp::F6Step::holdPending ? (std::max)(now, 1ull) : 0;
            applyF6Step(step);
            return 0;
        }
        if (wp == VK_F8) {
            // The worker opens Settings only in play or at the title. Elsewhere a press would wait and pop up later.
            const ULONGLONG gone = noPlayerSince.load();
            if (!cursorFreeBitSet(cursorFreeBit) && !InterlockedCompareExchange(&active, 0, 0) &&
                !(gone && GetTickCount64() - gone >= 2000))
                return 0;
            if (!layout.optionalGroupAvailable("nativeSettings")) {
                modMessage(NoticeKind::warning, FP_SHOWN_NAME L": in-game Mod Settings is unavailable on this Exanima version; "
                                                L"first-person.ini remains active.");
                return 0;
            }
            setCursorFreeBit(cursorFreeBit, !cursorFreeBitSet(cursorFreeBit));
            releaseInput();
            return 0;
        }
        if (wp == VK_ESCAPE) releaseInput();
    }

    if (message == WM_KILLFOCUS || message == WM_CANCELMODE || (message == WM_ACTIVATEAPP && !wp)) {
        f6HoldStart = 0; // its key-up may never come: no overhead from a press made before focus left
        ++inventoryOwnerEpoch;
        rmbEvent(fp::RmbEvent::focusLost, false);
        clearPointerClipCache(false);
        releaseInput();
    }
    return CallWindowProcW(owner.previous, w, message, wp, lp);
    } __except (countFaultAndContinue(&windowFaults)) { return 0; }
}

static bool consoleWindow(HWND w) {
    wchar_t c[32]{};
    return GetClassNameW(w, c, 32) && !wcscmp(c, L"ConsoleWindowClass");
}

static inline LONGLONG windowCacheNowTicks(LONGLONG& maxAgeTicks) {
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    const LONGLONG freq = frequency.QuadPart;
    if (freq > 0) {
        maxAgeTicks = freq / 500; // 2 ms usermode QPC cache window
        if (maxAgeTicks < 1) maxAgeTicks = 1;
        return qpc.QuadPart;
    }
    maxAgeTicks = 2;
    return LONGLONG(GetTickCount64());
}

static HWND gameWindow() {
    LONGLONG maxAge = 0;
    const LONGLONG nowTicks = windowCacheNowTicks(maxAge);
    const unsigned epoch = windowCacheEpoch.load(std::memory_order_acquire);
    AcquireSRWLockShared(&windowCacheLock);
    if (windowCache.fgEpoch == epoch && nowTicks >= windowCache.fgQpc &&
        nowTicks - windowCache.fgQpc <= maxAge) {
        const HWND cached = windowCache.foreground;
        ReleaseSRWLockShared(&windowCacheLock);
        return cached;
    }
    ReleaseSRWLockShared(&windowCacheLock);

    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (w) GetWindowThreadProcessId(w, &pid);
    const HWND resolved = w && pid == GetCurrentProcessId() && !consoleWindow(w) ? w : nullptr;

    AcquireSRWLockExclusive(&windowCacheLock);
    windowCache.fgQpc = nowTicks;
    windowCache.fgEpoch = epoch;
    windowCache.foreground = resolved;
    ReleaseSRWLockExclusive(&windowCacheLock);
    return resolved;
}

static bool cachedWindowClient(HWND w, RECT& client, RECT* screenClip = nullptr, POINT* screenCenter = nullptr) {
    if (!w) return false;
    LONGLONG maxAge = 0;
    const LONGLONG nowTicks = windowCacheNowTicks(maxAge);
    const unsigned epoch = windowCacheEpoch.load(std::memory_order_acquire);
    AcquireSRWLockShared(&windowCacheLock);
    if (windowCache.rectEpoch == epoch && windowCache.rectWindow == w && nowTicks >= windowCache.rectQpc &&
        nowTicks - windowCache.rectQpc <= maxAge) {
        const bool valid = windowCache.rectValid;
        if (valid) {
            client = windowCache.client;
            if (screenClip) *screenClip = windowCache.screenClip;
            if (screenCenter) *screenCenter = windowCache.screenCenter;
        }
        ReleaseSRWLockShared(&windowCacheLock);
        return valid;
    }
    ReleaseSRWLockShared(&windowCacheLock);

    RECT localClient{}, localScreen{};
    POINT localCenter{};
    bool valid = GetClientRect(w, &localClient) && localClient.right > 0 && localClient.bottom > 0;
    if (valid) {
        localScreen = localClient;
        SetLastError(0);
        if (!MapWindowPoints(w, nullptr, reinterpret_cast<POINT*>(&localScreen), 2) && GetLastError() != 0)
            valid = false;
        else
            localCenter = {localScreen.left + localClient.right / 2, localScreen.top + localClient.bottom / 2};
    }

    AcquireSRWLockExclusive(&windowCacheLock);
    windowCache.rectQpc = nowTicks;
    windowCache.rectEpoch = epoch;
    windowCache.rectWindow = w;
    windowCache.rectValid = valid;
    if (valid) {
        windowCache.client = localClient;
        windowCache.screenClip = localScreen;
        windowCache.screenCenter = localCenter;
    }
    ReleaseSRWLockExclusive(&windowCacheLock);

    if (!valid) return false;
    client = localClient;
    if (screenClip) *screenClip = localScreen;
    if (screenCenter) *screenCenter = localCenter;
    return true;
}

// The game's own window: the one whose DC the game rendered into. The DC global (nativeSwapDC, 0x499610) has one
// writer, 0x2406C, which stores the DC only after wglMakeCurrent(DC, context 0x499600) succeeded at 0x2403E
// (0x4988F0 holds GetProcAddress("wglMakeCurrent"), filled at 0x1F344); the window is the one the game made and
// keeps at 0x499570 (0x2471C), whose stale DC it releases (0x24065) before storing the new one. So a splash or
// launcher window shown before the game's GL context is current is never taken. A stale global after teardown
// gives no window (WindowFromDC) or a destroyed one (IsWindow).
static HWND gameOwnWindow() {
    if (!base || !layout.rva[fp::sig::nativeSwapDC]) return nullptr;
    __try {
        const HDC dc = *reinterpret_cast<const HDC*>(gameAt(fp::sig::nativeSwapDC));
        const HWND w = dc ? WindowFromDC(dc) : nullptr;
        if (!w || !IsWindow(w)) return nullptr;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        return pid == GetCurrentProcessId() && !consoleWindow(w) ? w : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

static bool playerContext(uintptr_t behavior) {
    if (!InterlockedCompareExchange(&cameraReady, 0, 0) || !InterlockedCompareExchange(&active, 0, 0) ||
        InterlockedCompareExchange(&stopping, 0, 0) || !gameWindow() ||
        *reinterpret_cast<const int*>(gameAt(fp::sig::uiOpenCount)) > 0)
        return false;
    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(behavior + field::behaviour::character);
    if (!root || root != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot))) return false;
    if (fp::deadState(*reinterpret_cast<const unsigned*>(root + field::character::stateFlags)) ||
        *reinterpret_cast<const unsigned char*>(behavior + field::behaviour::inactive))
        return false;
    const uintptr_t view = *reinterpret_cast<const uintptr_t*>(behavior + field::behaviour::view),
                    ui = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::uiView)),
                    manager = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::guiManager));
    return (!ui || ui == view) && (!manager || !*reinterpret_cast<const uintptr_t*>(manager + field::gui::capture) ||
                                   *reinterpret_cast<const uintptr_t*>(manager + field::gui::capture) == view);
}

// The mod has the aim, the keys and its features. The shown cursor (Cursor Look) does not change that.
static bool controls(uintptr_t behavior) {
    return viewMode.load() < 2 && !cursorBlocksPlay() && playerContext(behavior);
}

static bool bindingContextNow() {
    __try {
        return playOwnsKeys() && closeViewContext();
    } __except (countFaultAndHandle(&windowFaults)) {
        return false;
    }
}

static bool manualCombatNow() {
    if (!base || !InterlockedCompareExchange(&inputEnabled, 0, 0)) return false;
    __try {
        const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)),
                        bh = root ? *reinterpret_cast<const uintptr_t*>(root + field::character::behaviour) : 0;
        return bh && controls(bh) && manualCombat(root, bh);
    } __except (countFaultAndHandle(&windowFaults)) {
        return false;
    }
}

static bool closeViewContext() {
    if (viewMode.load() >= 2 || !InterlockedCompareExchange(&active, 0, 0) ||
        InterlockedCompareExchange(&stopping, 0, 0) || !InterlockedCompareExchange(&cameraReady, 0, 0))
        return false;
    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
    const uintptr_t bh = root ? *reinterpret_cast<const uintptr_t*>(root + field::character::behaviour) : 0;
    return bh && playerContext(bh);
}

static char (*originalCameraMouse)();
static void (*copyCameraSnapshots)();
static void (*originalCameraOrbit)(uintptr_t, float, float, int);
static int (*originalCameraZoom)(uintptr_t, int);

static void cameraOrbit(uintptr_t self, float x, float y, int flags) {
    if (!closeViewContext()) originalCameraOrbit(self, x, y, flags);
}

static int cameraZoom(uintptr_t self, int amount) {
    return closeViewContext() ? amount : originalCameraZoom(self, amount);
}

static char cameraMouse() {
    healthHit(fp::HealthHook::cameraMouse);
    if (!closeViewContext()) return originalCameraMouse();
    *reinterpret_cast<unsigned char*>(gameAt(fp::sig::cameraMouseActive)) = 0;
    *reinterpret_cast<unsigned char*>(gameAt(fp::sig::cameraMouseTurn)) = 0;
    *reinterpret_cast<unsigned*>(gameAt(fp::sig::keyWord)) &= ~0x300u;
    copyCameraSnapshots();
    return 0;
}

static bool headFacing(uintptr_t root, float& yaw, float& pitch) {
    const uintptr_t head = readable(root, 0x11e8) ? *reinterpret_cast<const uintptr_t*>(root + field::character::headPart) : 0;
    if (!readable(head, 0x2c4)) return false;
    const float* f = reinterpret_cast<const float*>(head + field::bodyPart::poseForward);
    if (!std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2])) return false;
    const float n = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (!(n > 1e-4f)) return false;
    yaw = std::atan2(f[0], f[2]);
    pitch = std::asin(std::clamp(f[1] / n, -1.f, 1.f));
    return true;
}

static std::atomic<unsigned> aimHolds{0};

static uintptr_t tpAimSector(uintptr_t head) {
    __try {
        const uintptr_t mesh = *reinterpret_cast<const uintptr_t*>(head + field::bodyPart::meshNode);
        return mesh ? *reinterpret_cast<const uintptr_t*>(mesh + field::sceneNode::sector) : 0;
    } __except (countFaultAndHandle(&cameraFaults)) {
        return 0;
    }
}

static bool tpAimRequestCurrent(const TpAimRequest& request) {
    if (!sameTpAimRequest(request, tpAimRequest) || !aim.valid || aim.root != request.root ||
        aim.head != request.head || aim.yaw != request.yaw || aim.pitch != request.pitch ||
        viewMode.load() != 1 || !InterlockedCompareExchange(&inputEnabled, 0, 0) ||
        request.generation != inputOwner.generation() ||
        request.policy != inputOwner.policyRevision() || request.free != tpCombatAimFree.load())
        return false;
    if (request.fov != viewFovNow(1)) return false;
    __try {
        if (request.root != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)) ||
            request.worldScene != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::currentScene)) ||
            request.head != *reinterpret_cast<const uintptr_t*>(request.root + field::character::headPart) ||
            request.sector != tpAimSector(request.head))
            return false;
        const uintptr_t bh = *reinterpret_cast<const uintptr_t*>(request.root + field::character::behaviour);
        return bh && controls(bh);
    } __except (countFaultAndHandle(&cameraFaults)) {
        return false;
    }
}

static TpAimRequest captureTpAimRequest(uintptr_t root, uintptr_t head, uintptr_t sector, float& yaw,
                                        float& pitch) {
    TpAimRequest request;
    AcquireSRWLockShared(&aimLock);
    if (aim.valid && aim.root == root && aim.head == head) {
        yaw = aim.yaw;
        pitch = aim.pitch;
        if (tpAimRequest.sector == sector && tpAimRequestCurrent(tpAimRequest)) request = tpAimRequest;
    }
    ReleaseSRWLockShared(&aimLock);
    return request;
}

static float heldAimGain(uintptr_t root, float width, float height);

#include "aim_update.inl"

static bool heldAim(uintptr_t behavior, Aim& a) {
    if (viewMode.load() >= 2 || !InterlockedCompareExchange(&cameraReady, 0, 0) || !InterlockedCompareExchange(&active, 0, 0) ||
        InterlockedCompareExchange(&stopping, 0, 0))
        return false;
    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(behavior + field::behaviour::character);
    if (!root || root != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot))) return false;
    const uintptr_t view = *reinterpret_cast<const uintptr_t*>(behavior + field::behaviour::view),
                    ui = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::uiView)),
                    manager = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::guiManager));
    const bool otherView = (ui && ui != view) || (manager && *reinterpret_cast<const uintptr_t*>(manager + field::gui::capture) &&
                                                  *reinterpret_cast<const uintptr_t*>(manager + field::gui::capture) != view);
    if (!(*reinterpret_cast<const int*>(gameAt(fp::sig::uiOpenCount)) > 0 || otherView || cursorFreeNow() || !gameWindow()))
        return false;
    AcquireSRWLockShared(&aimLock);
    a = aim;
    ReleaseSRWLockShared(&aimLock);
    if (a.valid && a.root == root && a.head && a.head == *reinterpret_cast<const uintptr_t*>(root + field::character::headPart)) {
        ++aimHolds;
        return true;
    }
    return false;
}

static bool getAim(uintptr_t behavior, Aim& a) {
    if (!controls(behavior)) return false;
    AcquireSRWLockShared(&aimLock);
    a = aim;
    ReleaseSRWLockShared(&aimLock);
    return a.valid && a.root == *reinterpret_cast<const uintptr_t*>(behavior + field::behaviour::character) && a.head &&
           a.head == *reinterpret_cast<const uintptr_t*>(a.root + field::character::headPart);
}

using AnalogVectorOp = void (*)(float*, const float*, float);
static AnalogVectorOp originalAnalogScale, originalAnalogAdd;

struct HeldPlacement {
    uintptr_t object = 0, viewport = 0, query = 0, root = 0, scene = 0, sector = 0;
    ULONGLONG generation = 0;
    int mode = 0;
    float distance = 0.f, values[6]{}, sectorOrigin[3]{};
    bool blocked = false;
};
static thread_local HeldPlacement pendingPlacement{}, boundedPlacement{}, updatePlacement{};
static thread_local unsigned heldUpdateDepth = 0;
static thread_local HeldPlacement acceptedHeldPlacement{};
static bool heldRecoveryPlacement(uintptr_t object, uintptr_t viewport, uintptr_t query,
                                  HeldPlacement& proposal);
static constexpr unsigned heldCollisionQueryBit = 0x200000;
static constexpr float nativeHeldSweepSpan = 1000.f;

static float heldPlacementStart(uintptr_t caller, const float* origin, const float* direction, float scale) {
    if (boundedPlacement.object && caller &&
        (caller == gameAt(fp::sig::heldStartReturn) || caller == gameAt(fp::sig::heldChildStartReturn) ||
         caller == optionalGameAt(fp::sig::inventoryStartReturn) ||
         caller == optionalGameAt(fp::sig::inventoryChildStartReturn)) &&
        !std::memcmp(origin, boundedPlacement.values, 12) && !std::memcmp(direction, boundedPlacement.values + 3, 12))
        return -boundedPlacement.distance;
    return scale;
}

static void analogVectorFor(uintptr_t caller, bool forward, float* out, const float* axis, float amount) {
    const bool movement = forward ? caller == gameAt(fp::sig::controllerForwardReturn) ||
                                        caller == gameAt(fp::sig::xinputForwardReturn)
                                  : caller == gameAt(fp::sig::controllerRightReturn) ||
                                        caller == gameAt(fp::sig::xinputRightReturn);
    float planar[3];
    if (movement && out == reinterpret_cast<float*>(gameAt(fp::sig::analogStick))) {
        __try {
            const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
            const uintptr_t bh = root ? *reinterpret_cast<const uintptr_t*>(root + field::character::behaviour) : 0;
            Aim a;
            if (bh && getAim(bh, a) && std::isfinite(a.yaw)) {
                planar[0] = forward ? std::sin(a.yaw) : -std::cos(a.yaw);
                planar[1] = 0.f;
                planar[2] = forward ? std::cos(a.yaw) : std::sin(a.yaw);
                axis = planar;
            }
        } __except (countFaultAndHandle(&poseFaults)) {}
    }
    (forward ? originalAnalogAdd : originalAnalogScale)(out, axis, amount);
}

static void analogScale(float* out, const float* axis, float amount) {
    analogVectorFor(reinterpret_cast<uintptr_t>(_ReturnAddress()), false, out, axis, amount);
}

static void analogAdd(float* out, const float* axis, float amount) {
    analogVectorFor(reinterpret_cast<uintptr_t>(_ReturnAddress()), true, out, axis, amount);
}

static float combatSteeredYaw(const Aim& a, bool clamp) {
    return fp::steeredAimYaw(a.rayValid ? a.rayYaw : a.yaw, a.yaw, a.bodyYaw,
                             *reinterpret_cast<const float*>(a.root + field::character::bodyHeading), a.bodyYawValid, clamp);
}

static void headingToPoint(const Aim& a, float* d) {
    const float yaw = combatSteeredYaw(a, *reinterpret_cast<const unsigned char*>(a.root + field::character::combatStance) != 0);
    d[0] = std::sin(yaw); d[1] = 0; d[2] = std::cos(yaw);
}

static void gazeToPoint(const Aim& a, float* d) {
    const uintptr_t head = viewMode.load() == 0 ? 0 : *reinterpret_cast<const uintptr_t*>(a.root + field::character::headPart);
    if (!head) {
        d[0] = std::sin(a.yaw) * std::cos(a.pitch); d[1] = std::sin(a.pitch); d[2] = std::cos(a.yaw) * std::cos(a.pitch);
        return;
    }
    float eye[3];
    fp::eyePoint(reinterpret_cast<const float*>(head + field::bodyPart::pose), eye, float(eyeSetback.load()));
    for (int i = 0; i < 3; i++) d[i] = a.point[i] - eye[i];
    normalize(d);
}

static void clampGazeForRoot(const Aim& a, float* d) {
    const bool tpMove = viewMode.load() == 1 && !*reinterpret_cast<const unsigned char*>(a.root + field::character::combatStance) &&
                        *reinterpret_cast<const unsigned char*>(a.root + field::character::walking) != 0;
    fp::stabilizeCharacterGaze(d, reinterpret_cast<const float*>(a.root + field::character::bodyFrame + 24),
                               viewMode.load() == 0, tpMove, a.yaw - a.bodyYaw, a.bodyYawValid);
}

struct AttackHeadingPresentation {
    uintptr_t behavior = 0;
    float heading = 0, presented = 0;
    bool borrowed = false;
};
static thread_local AttackHeadingPresentation attackHeadingPresentation;
static float requestedAttackHeading(const Aim& a, float heading, float body, bool wideThreshold);

static void prepareAttackHeading(uintptr_t bh) {
    Aim a;
    if (!getAim(bh, a)) return;
    const float heading = combatSteeredYaw(a, true);
    if (!std::isfinite(heading)) return;
    float presented = heading;
    bool borrowed = false;
    if (attackHeadingPresentation.behavior == bh && ordinaryCombat(a.root, bh) &&
        (*reinterpret_cast<const unsigned*>(gameAt(fp::sig::buttonWord)) & 1u) &&
        !*reinterpret_cast<const unsigned char*>(bh + field::behaviour::pressBlocked) &&
        !(*reinterpret_cast<const unsigned*>(bh + field::behaviour::pressFlags) & 1u)) {
        const float body = *reinterpret_cast<const float*>(a.root + field::character::bodyHeading);
        if (std::isfinite(body)) {
            const bool wide = *reinterpret_cast<const int*>(a.root + field::character::gripFlags) != 0; // the game's own test (C24C3)
            presented = requestedAttackHeading(a, heading, body, wide);
            const int sideKey = attackSideKey.load(std::memory_order_relaxed);
            if (sideKey && (keyState(sideKey) & 0x8000)) {
                presented = fp::flippedSideHeading(presented, body, wide);
                ++sideFlips;
            }
            borrowed = presented != heading;
        }
    }
    *reinterpret_cast<float*>(bh + field::behaviour::aimHeading) = presented;
    if (attackHeadingPresentation.behavior == bh)
        attackHeadingPresentation = {bh, heading, presented, borrowed};
}

static fp::InputContext<field::bindings::count> inputContext(uintptr_t root, uintptr_t bh) {
    fp::InputContext<field::bindings::count> context;
    context.root = root;
    context.head = root ? *reinterpret_cast<const uintptr_t*>(root + field::character::headPart) : 0;
    context.scene = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::currentScene));
    context.mode = viewMode.load();
    context.combat = root && *reinterpret_cast<const unsigned char*>(root + field::character::combatStance);
    context.ordinary = bh && ordinaryCombat(root, bh);
    context.policy = inputOwner.policyRevision();
    for (size_t i = 0; i < context.bindings.size(); ++i)
        context.bindings[i] = nativeBinding(i);
    return context;
}

static bool heldBinding(fp::HeldBinding role, int key, bool eligible, const InputOwner::Sample& sample) {
    const bool down = key > 0 && key < 256 && (keyState(key) & 0x8000);
    return inputOwner.held(role, key, down, eligible, sample);
}

static void sampleHeldBindings(bool owned, const InputOwner::Sample& sample) {
    const int rotate = rotateHeldKey.load();
    const bool eligible = fp::heldRotateEligible(cursorFreeBitSet(cursorFreeBit), owned, holdingItem(), heldRotateContextNow());
    const bool turning = heldBinding(fp::HeldBinding::rotate, rotate, eligible, sample);
    heldRotating = turning;
    if (turning) inputOwner.consumeBinding(rotate);
    if (trackingEnabled.load() && inputOwner.windowOwns(trackingRecenterKey.load()))
        inputOwner.consumeBinding(trackingRecenterKey.load());
    for (int bound = 1; bound < 256; ++bound)
        if (inputOwner.bindingOwned(bound) && inputOwner.maskBinding(bound, (keyState(bound) & 0x8000) != 0)) {
            consumeNativeBinding(bound);
            if (alternateBindingKey(unsigned(bound))) *reinterpret_cast<unsigned*>(gameAt(fp::sig::keyWord)) &= ~0x80u;
        }
}

static void inputProfileBody() {
    healthHit(fp::HealthHook::pollInput);
    fp::profile::invoke<fp::profile::Hook::inputNative>(originalInput);
    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
    const uintptr_t bh = root ? *reinterpret_cast<const uintptr_t*>(root + field::character::behaviour) : 0;
    cursorLookPoll();
    const bool owned = bh && controls(bh);
    auto buttons = reinterpret_cast<unsigned*>(gameAt(fp::sig::buttonWord));
    const InputOwner::Sample sample = inputOwner.beginSample(inputContext(root, bh), owned, *buttons);
    if (owned) {
        const unsigned physical = physicalMovement();
        unsigned& keyWord = *reinterpret_cast<unsigned*>(gameAt(fp::sig::keyWord));
        keyWord = inputOwner.movementSample(keyWord, physical, movementBits);
        *buttons = inputOwner.bufferedButtons(sample);
    } else
        inputOwner.discardButtons();
    sampleHeldBindings(owned, sample);
    padTick(root, bh, owned);
    trackedControllerInput(root, bh, owned);
    fingerPosesTick(root);
    motionJumpTick(root, owned);
    if (owned) motionKeysTick(root);
    combatInput(root, bh, owned, sample);
    if (owned) prepareAttackHeading(bh);
    const unsigned polled = *reinterpret_cast<const unsigned*>(gameAt(fp::sig::keyWord));
    duckKey = (polled & duckKeyBit) != 0;
    runKey.store(owned && (polled & runKeyBit) != 0, std::memory_order_relaxed);
}

static void input() {
    return fp::profile::invoke<fp::profile::Hook::input>(inputProfileBody);
}

static void cursorAim(uintptr_t behavior) {
    Aim a;
    if (!getAim(behavior, a) && !heldAim(behavior, a)) {
        originalCursor(behavior);
        return;
    }
    const uintptr_t root = a.root;
    float d[3];
    headingToPoint(a, d);
    std::memcpy(reinterpret_cast<void*>(root + field::character::aimDirection), d, 12);
    *reinterpret_cast<float*>(behavior + field::behaviour::aimHeading) =
        reinterpret_cast<float (*)(float*)>(gameAt(fp::sig::headingFromDirection))(d);
    reinterpret_cast<void (*)(uintptr_t, float*)>(gameAt(fp::sig::aimFilterPush))(behavior + field::behaviour::aimFilter, d);
    reinterpret_cast<void (*)(uintptr_t)>(gameAt(fp::sig::aimFilterUpdate))(behavior + field::behaviour::aimFilter);
    *reinterpret_cast<float*>(root + field::character::gazeDistance) = 1000.f;
    gazeToPoint(a, d);
    clampGazeForRoot(a, d);
    std::memcpy(reinterpret_cast<void*>(root + field::character::gaze), d, 12);
}

static bool nativeAimPoint(uintptr_t behavior, float* out, const Aim& a);
static void nativePointUnscoped(uintptr_t behavior, float* out);

static void point(uintptr_t behavior, float* out) {
    Aim a;
    if (!getAim(behavior, a) && !heldAim(behavior, a)) {
        nativePointUnscoped(behavior, out);
        return;
    }
    if (nativeAimPoint(behavior, out, a)) {
        ++pointCalls;
        return;
    }
    std::memcpy(out, a.point, 12);
    std::memcpy(reinterpret_cast<void*>(behavior + field::behaviour::aimPoint), out, 12);
    ++pointCalls;
}

static void steadyHeadAround(uintptr_t root, void (*build)(uintptr_t, float, unsigned char), float time,
                             unsigned char mode) {
    const int strength = headSteady.load();
    const uintptr_t head = readable(root, 0x11e8) ? *reinterpret_cast<const uintptr_t*>(root + field::character::headPart) : 0;
    float* cap = strength > 0 && readable(head, 0x780) ? reinterpret_cast<float*>(head + field::bodyPart::slackCap) : nullptr;
    const float kept = cap ? *cap : 0.f;
    if (cap && !(std::isfinite(kept) && kept > 0.f && kept <= 4.f))
        cap = nullptr;
    // cap implies readable(head, 0x780), which covers the mesh pointer.
    const uintptr_t mesh = cap ? *reinterpret_cast<const uintptr_t*>(head + field::bodyPart::meshNode) : 0;
    const bool meshReadable = cap && readable(mesh, 0x70);
    float roll = 0.f;
    {
        if (meshReadable) {
            float m[9];
            std::memcpy(m, reinterpret_cast<const void*>(mesh + field::sceneNode::transform), 36);
            bool ok = true;
            for (float v : m)
                if (!std::isfinite(v)) ok = false;
            if (ok) roll = fp::headRollDegrees(m);
        }
    }
    float wobble = 1.f;
    {
        static fp::HeadWobble seen;
        static uintptr_t seenRoot = 0, seenHead = 0;
        if (root != seenRoot || head != seenHead) {
            seen = fp::HeadWobble();
            seenRoot = root;
            seenHead = head;
        }
        if (meshReadable) {
            float m[9];
            std::memcpy(m, reinterpret_cast<const void*>(mesh + field::sceneNode::transform), 36);
            const auto g = reinterpret_cast<const float*>(root + field::character::gaze);
            wobble = fp::wobbleSlackScale(seen, fp::headAngles(m), fp::gazeAngles(g), headSteadyRoll.load(),
                                          headSteadyPitch.load(), headSteadyYaw.load());
        }
    }
    const float lowered = cap ? fp::steadySlackCap(kept, strength) * fp::rollSlackScale(roll) * wobble : 0.f;
    if (cap) *cap = lowered;
    __try {
        fp::profile::invoke<fp::profile::Hook::poseNative>(build, root, time, mode);
    } __finally {
        if (cap && *cap == lowered) *cap = kept;
    }
}

static constexpr float crouchHeadroom = 70.f;
static std::atomic<int> spineFollow{60}; // fixed value: how far the spine bends with the look, percent
static std::atomic<unsigned> spineBendTicks{0};
static constexpr unsigned partExtraRotation = 0x4000;
static bool bodyCalm(uintptr_t root, uintptr_t head);

struct SpinePoseBorrow {
    uintptr_t part = 0, root = 0;
    unsigned flag = 0;
    float kept[4]{}, written[4]{};
};

static void borrowSpinePart(uintptr_t root, uintptr_t part, const float* quat, SpinePoseBorrow& b) {
    if (!readable(part, 0x600) || *reinterpret_cast<const uintptr_t*>(part + field::bodyPart::character) != root) return;
    b.root = root;
    b.flag = *reinterpret_cast<const unsigned*>(part + field::bodyPart::flags) & partExtraRotation;
    std::memcpy(b.kept, reinterpret_cast<const void*>(part + field::bodyPart::extraRotation), 16);
    if (b.flag) {
        if (!fp::composeSpineRotation(quat, b.kept, b.written)) return;
    } else
        std::memcpy(b.written, quat, 16);
    b.part = part;
    std::memcpy(reinterpret_cast<void*>(part + field::bodyPart::extraRotation), b.written, 16);
    *reinterpret_cast<unsigned*>(part + field::bodyPart::flags) |= partExtraRotation;
}

static void restoreSpinePart(const SpinePoseBorrow& b) {
    if (!b.part || !readable(b.part, 0x600) ||
        *reinterpret_cast<const uintptr_t*>(b.part + field::bodyPart::character) != b.root) return;
    auto q = reinterpret_cast<float*>(b.part + field::bodyPart::extraRotation);
    auto flags = reinterpret_cast<unsigned*>(b.part + field::bodyPart::flags);
    if (std::memcmp(q, b.written, 16) != 0) return;
    std::memcpy(q, b.kept, 16);
    if (*flags & partExtraRotation) *flags = (*flags & ~partExtraRotation) | b.flag;
}

static void spineBendStep(uintptr_t root, SpinePoseBorrow (&borrowed)[2]) {
    const uintptr_t head = readable(root, 0x11e8) ? *reinterpret_cast<const uintptr_t*>(root + field::character::headPart) : 0;
    const uintptr_t chest = readable(root, 0xd50) ? *reinterpret_cast<const uintptr_t*>(root + field::character::chestPart) : 0;
    const bool chestReadable = readable(chest, 0x430);
    const uintptr_t rootPart = chestReadable ? *reinterpret_cast<const uintptr_t*>(chest + field::bodyPart::rootPart) : 0,
                    lower = chestReadable ? *reinterpret_cast<const uintptr_t*>(chest + field::bodyPart::parentPart) : 0;
    const uintptr_t parts[2] = {chest && chest != rootPart ? chest : 0,
                                lower && lower != rootPart ? lower : 0};
    const bool eligible = InterlockedCompareExchange(&active, 0, 0) &&
                          !InterlockedCompareExchange(&stopping, 0, 0) &&
                          InterlockedCompareExchange(&cameraReady, 0, 0) && viewMode.load() < 2 && head &&
                          bodyCalm(root, head);
    const int follow =
        eligible && !*reinterpret_cast<const unsigned char*>(root + field::character::combatStance) ? spineFollow.load() : 0;
    const bool on = eligible && follow > 0;
    const float bend =
        follow > 0 ? fp::spineBend(reinterpret_cast<const float*>(root + field::character::gaze), follow) : 0.f;
    for (int i = 0; i < 2; ++i) {
        float q[4];
        const float share = i == 0 ? 1.f - fp::spineLowerShare : fp::spineLowerShare;
        const uintptr_t parent =
            on && parts[i] && readable(parts[i], 0x430) ? *reinterpret_cast<const uintptr_t*>(parts[i] + field::bodyPart::parentPart) : 0;
        const bool apply =
            on && parts[i] && readable(parts[i], 0x2d0) && readable(parent, 0x2d0) &&
            fp::spineBendQuat(reinterpret_cast<const float*>(parent + field::bodyPart::pose),
                             reinterpret_cast<const float*>(root + field::character::gaze), bend * share, q);
        if (apply) borrowSpinePart(root, parts[i], q, borrowed[i]);
    }
    if (on) ++spineBendTicks;
}

static volatile LONG poseBuildsInFlight = 0;
static bool awaitPoseBuilders(DWORD timeout = 2000) {
    const ULONGLONG started = GetTickCount64();
    while (InterlockedCompareExchange(&poseBuildsInFlight, 0, 0)) {
        if (GetTickCount64() - started >= timeout) return false;
        Sleep(1);
    }
    return true;
}

static void poseBuilderOwned(uintptr_t root, float time, unsigned char mode) {
    if (root != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot))) {
        fp::profile::invoke<fp::profile::Hook::poseNative>(originalPose, root, time, mode);
        return;
    }
    SpinePoseBorrow borrowed[2]{};
    uintptr_t* contextual = nullptr;
    uintptr_t savedContext = 0;
    const bool trackedMotor = trackedMotorBegin(root);
    const bool kickMotor = !trackedMotor && kickPoseBegin(root); // the VR drive's scope comes first
    __try {
        const uintptr_t bh = *reinterpret_cast<const uintptr_t*>(root + field::character::behaviour);
        Aim a;
        const bool haveAim = bh && getAim(bh, a);
        if (haveAim) {
            contextual = reinterpret_cast<uintptr_t*>(root + field::character::contextualTarget);
            savedContext = *contextual;
            *contextual = 0;
            float d[3];
            gazeToPoint(a, d);
            if (!trackedMotorGaze(root, d)) clampGazeForRoot(a, d);
            std::memcpy(reinterpret_cast<void*>(root + field::character::gaze), d, 12);
        }
        if (root == *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot))) {
            ++playerSteps;
            if (InterlockedCompareExchange(&active, 0, 0) && !InterlockedCompareExchange(&stopping, 0, 0) &&
                InterlockedCompareExchange(&cameraReady, 0, 0) && viewMode.load() < 2 && crouchAppliesTo(root)) {
                *reinterpret_cast<float*>(root + field::character::duckAmount) = 1.f;
                ++crouchTicks;
            }
            __try {
                if (!trackedMotor && !kickMotor) spineBendStep(root, borrowed);
            } __except (countFaultAndHandle(&poseFaults)) {}
        }
        if (!haveAim) fp::profile::invoke<fp::profile::Hook::poseNative>(originalPose, root, time, mode);
        else steadyHeadAround(root, originalPose, time, mode);
    } __finally {
        if (AbnormalTermination()) trackedMotorFault();
        __try {
            if (contextual && !*contextual) *contextual = savedContext;
        } __finally {
            __try {
                restoreSpinePart(borrowed[1]);
            } __finally {
                __try { restoreSpinePart(borrowed[0]); }
                __finally { kickPoseEnd(); trackedMotorEnd(); }
            }
        }
    }
}

static void poseBuilderProfileBody(uintptr_t root, float time, unsigned char mode) {
    InterlockedIncrement(&poseBuildsInFlight);
    __try {
        __try {
            healthHit(fp::HealthHook::poseBuilder);
            poseBuilderOwned(root, time, mode);
        } __finally {
            InterlockedDecrement(&poseBuildsInFlight);
        }
    } __except (countFaultAndContinue(&poseFaults)) {
    }
}

static void poseBuilder(uintptr_t root, float time, unsigned char mode) {
    return fp::profile::invoke<fp::profile::Hook::pose>(poseBuilderProfileBody, root, time, mode);
}

using PartSettle = void (*)(uintptr_t);
static PartSettle originalPartSettle;
static std::atomic<int> headBob{fp::fixedHeadStabilization}; // fixed value: bob steadiness, percent
static std::atomic<unsigned> steadyTicks{0};
static fp::HeadSteadyState headSteadyState;
static fp::BodySteadyState bodySteadyState[2];
static uintptr_t steadiedHead = 0, steadiedRoot = 0, steadyNeck = 0, steadyChest = 0;
static bool bodyCalm(uintptr_t root, uintptr_t head);

static bool steadyAllowed(uintptr_t root, uintptr_t head) {
    if (!InterlockedCompareExchange(&active, 0, 0) || InterlockedCompareExchange(&stopping, 0, 0) ||
        !InterlockedCompareExchange(&cameraReady, 0, 0) || viewMode.load() != 0 || headSteady.load() <= 0)
        return false;
    return bodyCalm(root, head);
}

static bool bodyCalm(uintptr_t root, uintptr_t head) {
    if (!readable(root, 0x1300) || *reinterpret_cast<const uintptr_t*>(root + field::character::headPart) != head ||
        !*reinterpret_cast<const unsigned char*>(root + field::character::physicsLive))
        return false;
    const unsigned state = *reinterpret_cast<const unsigned*>(root + field::character::stateFlags);
    if (fp::reactionState(state)) // down, dead or staggered: the game's own don't-interrupt test (169BE6)
        return false;
    const float balance = *reinterpret_cast<const float*>(root + field::character::balance),
                most = *reinterpret_cast<const float*>(root + field::character::balanceMax);
    if (!(balance >= most - 0.05f)) return false;
    const uintptr_t drag = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::dragManager));
    if (readable(drag, 0x20) && (*reinterpret_cast<const unsigned*>(drag + 8) & (0x4000 | 0x10000 | 0x80000)))
        return false;
    return true;
}

static void steadyHeadPart(uintptr_t root, uintptr_t head) {
    if (!readable(head, 0x5c0) || !readable(root, 0x1300)) {
        steadyNeck = steadyChest = 0;
        return;
    }
    const uintptr_t rootPart = *reinterpret_cast<const uintptr_t*>(head + field::bodyPart::rootPart);
    auto below = [&](uintptr_t p) {
        const uintptr_t q = p ? *reinterpret_cast<const uintptr_t*>(p + field::bodyPart::parentPart) : 0;
        return q && q != rootPart && readable(q, 0x5c0) ? q : uintptr_t(0);
    };
    steadyNeck = below(head);
    steadyChest = below(steadyNeck);
    if (head != steadiedHead || root != steadiedRoot || !steadyAllowed(root, head)) {
        headSteadyState = fp::HeadSteadyState();
        bodySteadyState[0] = bodySteadyState[1] = fp::BodySteadyState();
        steadiedHead = head;
        steadiedRoot = root;
        return;
    }
    const fp::HeadSteadyStrength s{headSteadyRoll.load(), headSteadyPitch.load(), headSteadyYaw.load(),
                                   headBob.load()};
    if (fp::steadyHead(headSteadyState, reinterpret_cast<float(*)[3]>(head + field::bodyPart::points),
                       reinterpret_cast<const float*>(head + field::bodyPart::poseCoefficients),
                       reinterpret_cast<const float*>(root + field::character::gaze), s,
                       reinterpret_cast<float(*)[3]>(head + field::bodyPart::history)))
        ++steadyTicks;
    headingTurn = holdHeadingOn.load()
                      ? fp::steadyHeading(reinterpret_cast<float(*)[3]>(head + field::bodyPart::points),
                                          reinterpret_cast<const float*>(head + field::bodyPart::poseCoefficients),
                                          reinterpret_cast<const float*>(root + field::character::gaze), headSteadyYaw.load(),
                                          reinterpret_cast<float(*)[3]>(head + field::bodyPart::history))
                      : 0.f;
}

static void steadyUnderHead(uintptr_t root, int which, uintptr_t part) {
    if (*reinterpret_cast<const unsigned char*>(root + field::character::combatStance)) {
        bodySteadyState[which].primed = false;
        return;
    }
    fp::steadyBodyPart(bodySteadyState[which], reinterpret_cast<float(*)[3]>(part + field::bodyPart::points),
                       reinterpret_cast<const float*>(part + field::bodyPart::poseCoefficients), headSteady.load(),
                       reinterpret_cast<float(*)[3]>(part + field::bodyPart::history));
}

static void partSettleProfileBody(uintptr_t part) {
    __try {
        healthHit(fp::HealthHook::partSettle);
        __try {
            const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
            const uintptr_t head = root ? *reinterpret_cast<const uintptr_t*>(root + field::character::headPart) : 0;
            if (part && (part == head || part == steadyNeck || part == steadyChest) && trackedMotorOwns(root)) {
                // Native XR motors own head and chest; the stabiliser's history must not resume stale.
                headSteadyState = {};
                bodySteadyState[0] = {};
                bodySteadyState[1] = {};
                steadiedHead = steadiedRoot = steadyNeck = steadyChest = 0;
                headingTurn = 0;
            } else if (part && part == head)
                steadyHeadPart(root, head);
            else if (part && head == steadiedHead && (part == steadyNeck || part == steadyChest)) {
                if (steadyAllowed(root, head)) steadyUnderHead(root, part == steadyNeck ? 0 : 1, part);
            }
        } __except (countFaultAndHandle(&poseFaults)) {
            headSteadyState = fp::HeadSteadyState();
            steadyNeck = steadyChest = 0;
        }
        fp::profile::invoke<fp::profile::Hook::partNative>(originalPartSettle, part);
    } __except (countFaultAndContinue(&poseFaults)) {
    }
}

static void partSettle(uintptr_t part) {
    return fp::profile::invoke<fp::profile::Hook::part>(partSettleProfileBody, part);
}

static void step(uintptr_t bh) {
    Aim a;
    const bool owned = getAim(bh, a);
    if (!owned) {
        originalStep(bh);
        return;
    }
    unsigned digital = *reinterpret_cast<unsigned*>(gameAt(fp::sig::keyWord)) & movementBits;
    if ((digital & 5u) == 5u) digital &= ~5u;
    if ((digital & 10u) == 10u) digital &= ~10u;
    const auto stick = reinterpret_cast<const float*>(gameAt(fp::sig::analogStick));
    const float magnitude = stick[0] * stick[0] + stick[1] * stick[1] + stick[2] * stick[2];
    const bool analog = !std::isfinite(magnitude) || double(magnitude) > 0.01;
    auto pending = reinterpret_cast<unsigned*>(bh + field::behaviour::pendingMove);
    const bool pendingDigital = *pending && !(*pending & ~movementBits);
    if (!digital && !analog && pendingDigital) *pending = 0;
    if (*reinterpret_cast<const unsigned char*>(a.root + field::character::combatStance))
        ++combatSteps;
    else
        ++unexpectedRelaxedSteps;
    auto state = reinterpret_cast<unsigned*>(bh + field::behaviour::hoverState);
    const unsigned hovered = *state;
    auto facing = reinterpret_cast<float*>(a.root + field::character::facing);
    float savedFacing[3]{}, presentedFacing[3]{};
    const bool present = digital && !analog && std::isfinite(a.yaw) &&
                         *reinterpret_cast<const unsigned char*>(a.root + field::character::combatStance);
    if (present) {
        std::memcpy(savedFacing, facing, sizeof savedFacing);
        presentedFacing[0] = std::sin(a.yaw);
        presentedFacing[2] = std::cos(a.yaw);
    }
    __try {
        if (hovered == 4) *state = 0;
        if (present) std::memcpy(facing, presentedFacing, sizeof presentedFacing);
        originalStep(bh);
    } __finally {
        if (present && !std::memcmp(facing, presentedFacing, sizeof presentedFacing))
            std::memcpy(facing, savedFacing, sizeof savedFacing);
        if (hovered == 4 && *state == 0) *state = hovered;
    }
}

static thread_local float exploringTrackedDistance = 0; // a tracked walk stops at its room goal
static void travelTargetFor(uintptr_t caller, float* out, const float* origin, const float* direction, float scale) {
    scale = heldPlacementStart(caller, origin, direction, scale);
    if (exploringRoot && out == reinterpret_cast<float*>(exploringRoot + field::character::travelTarget) &&
        origin == reinterpret_cast<float*>(exploringRoot + field::character::position) &&
        (caller == gameAt(fp::sig::exploreTravelReturnA) ||
         caller == gameAt(fp::sig::exploreTravelReturnB))) {
        // The native backing branch passes -70 cm along the character's forward axis.
        // Our camera-relative vector already points backward when S is pressed.
        const float distance = std::abs(scale);
        originalTravelTarget(out, origin, exploringDirection,
                             exploringTrackedDistance > 0 ? (std::min)(distance, exploringTrackedDistance) : distance);
        ++walkTargets;
        return;
    }
    originalTravelTarget(out, origin, direction, scale);
}
static void travelTarget(float* out, const float* origin, const float* direction, float scale) {
    travelTargetFor(reinterpret_cast<uintptr_t>(_ReturnAddress()), out, origin, direction, scale);
}

static void walkGait(uintptr_t root, const float* direction) {
    const uintptr_t bh = *reinterpret_cast<const uintptr_t*>(root + field::character::behaviour);
    Aim a;
    if (!*reinterpret_cast<const unsigned char*>(root + field::character::combatStance) && bh && getAim(bh, a) && a.root == root &&
        a.travelValid && *reinterpret_cast<const unsigned char*>(root + field::character::walking)) {

        const bool backing = (*reinterpret_cast<const unsigned*>(root + field::character::gaitFlags) & 2) != 0;
        if (viewMode.load() == 0 && a.backstep) {
            auto flags = reinterpret_cast<unsigned*>(root + field::character::gaitFlags);
            // The gait builder runs separately from exploration. Give it the same
            // backing state and body axis while it builds this footstep.
            const float axis[3] = {-a.travel[0], 0.f, -a.travel[2]};
            __try {
                *flags |= 2u;
                originalWalkGait(root, axis);
            } __finally {
                if (!backing) *flags &= ~2u;
            }
            return;
        }
        if (viewMode.load() == 1) {
            // Third-person travel turns the body. Use the game's forward footstep
            // for that body heading, even if the original key was S.
            auto flags = reinterpret_cast<unsigned*>(root + field::character::gaitFlags);
            const unsigned keptFlags = *flags & fp::nativeBackingGaitMask;
            __try {
                *flags &= ~fp::nativeBackingGaitMask;
                originalWalkGait(root, direction);
            } __finally {
                if (keptFlags) *flags |= keptFlags;
            }
            return;
        }
        float axis[3];
        const float sign = backing ? -1.f : 1.f;
        for (int i = 0; i < 3; ++i) axis[i] = a.travel[i] * sign;
        originalWalkGait(root, axis);
        return;
    }
    originalWalkGait(root, direction);
}

static fp::StandingTurnState exploreStandingTurn;
static fp::WasdTravelState exploreWasdTravel;
static void explore(uintptr_t behavior) {
    Aim a;
    if (!getAim(behavior, a)) {
        exploreStandingTurn = {}; exploreWasdTravel = {};
        originalExplore(behavior);
        return;
    }
    auto mask = reinterpret_cast<unsigned*>(gameAt(fp::sig::keyWord));
    auto nativeAnalog = reinterpret_cast<float*>(gameAt(fp::sig::analogStick));
    const unsigned saved = *mask;
    const float rawBodyHeading = *reinterpret_cast<const float*>(a.root + field::character::bodyHeading);
    const bool firstPerson = viewMode.load() == 0;
    float rawTravel[3]{}, travel[3]{}, analog[3];
    const bool rawDigital = fp::travel(saved, a.yaw, rawTravel);
    std::memcpy(analog, nativeAnalog, sizeof analog);
    if (crouchAppliesTo(a.root)) *reinterpret_cast<float*>(a.root + field::character::duckAmount) = 1.f;
    const bool crouched = *reinterpret_cast<const float*>(a.root + field::character::duckAmount) > 0.25f;
    const bool procStep = fp::exploreProceduralStep(firstPerson, crouched, rawDigital, !rawDigital && fp::analogActive(analog), saved);
    const bool digital = procStep ? (exploreWasdTravel.active = false, std::memcpy(travel, rawTravel, sizeof travel), rawDigital)
                                  : fp::smoothWasdTravel(exploreWasdTravel, a.root, rawDigital, rawTravel, firstPerson, rawBodyHeading, 0.012f, travel);
    float trackedDistance = 0;
    const bool tracked = !digital && !fp::analogActive(analog) && trackedWalkInput(a.root, travel, trackedDistance);
    const bool moving = digital || (tracked && fp::analogActive(travel));
    const bool stick = !moving && !tracked && fp::analogActive(analog);
    const bool steer = !procStep && (digital || stick);
    if (stick) std::memcpy(travel, analog, sizeof travel);
    float walkInput[3]{};
    const bool backstep = !procStep && fp::steerExploreWalkInput(exploreWasdTravel, steer, firstPerson, a.yaw, rawBodyHeading, travel, walkInput);
    const bool walking = *reinterpret_cast<const unsigned char*>(a.root + field::character::walking) != 0;
    const bool standing = !steer && !walking && !(crouched && !firstPerson && (digital || stick)) && !trackedMotorOwns(a.root) &&
                          !fp::reactionState(*reinterpret_cast<const unsigned*>(a.root + field::character::stateFlags));
    fp::standingBodyTurn(exploreStandingTurn, a.root, standing, firstPerson, a.cameraTurned, a.yaw, a.bodyYaw, rawBodyHeading,
                         reinterpret_cast<float*>(a.root + field::character::movementFacing), reinterpret_cast<float*>(a.root + field::character::facing));
    fp::exploreCrouchTurn(crouched, firstPerson, digital || stick, travel, reinterpret_cast<float*>(a.root + field::character::movementFacing));
    auto pending = reinterpret_cast<unsigned*>(behavior + field::behaviour::pendingMove);
    if (!procStep && *pending && !(*pending & ~movementBits)) *pending = 0;
    AcquireSRWLockExclusive(&aimLock);
    if (aim.root == a.root && aim.head == a.head) {
        aim.backstep = backstep;
        if ((moving && !procStep) || (!procStep && stick)) { std::memcpy(aim.travel, travel, sizeof travel); aim.travelValid = true; }
        else if (!walking) aim.travelValid = false;
    }
    ReleaseSRWLockExclusive(&aimLock);
    auto intent = reinterpret_cast<unsigned char*>(behavior + field::behaviour::moveIntent);
    const unsigned char savedIntent = *intent;
    const uintptr_t previousRoot = exploringRoot;
    const float previousTrackedDistance = exploringTrackedDistance;
    float previousDirection[3];
    std::memcpy(previousDirection, exploringDirection, sizeof previousDirection);
    auto gait = reinterpret_cast<unsigned*>(a.root + field::character::gaitFlags);
    const bool borrowBacking = backstep && !(*gait & 2u), forwardGait = steer && !firstPerson;
    const unsigned suppressedGait = forwardGait ? (*gait & fp::nativeBackingGaitMask) : 0u;
    const bool sprintWanted = fp::exploreAnalogSprintBit(steer, backstep, crouched, saved, runKeyBit);
    const bool borrowSprint = sprintWanted && !(saved & 0x40u);
    __try {
        if (borrowBacking) *gait |= 2u;
        if (suppressedGait) *gait &= ~fp::nativeBackingGaitMask;
        *mask = (*mask & ~movementBits) | (borrowSprint ? 0x40u : 0u);
        std::memcpy(nativeAnalog, walkInput, sizeof walkInput);
        *intent = 0;
        exploringRoot = !procStep && !forwardGait && (moving || stick) ? a.root : 0;
        exploringTrackedDistance = tracked && moving ? trackedDistance : 0;
        std::memcpy(exploringDirection, travel, sizeof travel);
        originalExplore(behavior);
        if (forwardGait) *gait &= ~fp::nativeBackingGaitMask;
        fp::keepContinuousObstacleWalk(steer && !tracked && *reinterpret_cast<const unsigned char*>(a.root + field::character::walking) != 0,
                                       forwardGait, sprintWanted, reinterpret_cast<const float*>(a.root + field::character::position),
                                       reinterpret_cast<const float*>(a.root + field::character::bodyFrame + 24), travel,
                                       reinterpret_cast<float*>(a.root + field::character::travelTarget),
                                       reinterpret_cast<unsigned char*>(a.root + field::character::walking + 1), gait);
        if (procStep && !*reinterpret_cast<const unsigned char*>(a.root + field::character::walking) && std::isfinite(a.yaw)) {
            auto state = reinterpret_cast<unsigned*>(behavior + field::behaviour::hoverState);
            const unsigned hovered = *state;
            auto facing = reinterpret_cast<float*>(a.root + field::character::facing);
            float savedFacing[3]{}, presentedFacing[3]{std::sin(a.yaw), 0.f, std::cos(a.yaw)};
            std::memcpy(savedFacing, facing, sizeof savedFacing);
            *mask = (*mask & ~(movementBits | (borrowSprint ? 0x40u : 0u))) | (digital ? (saved & (crouched ? movementBits : (2u | 8u))) : 0u);
            if (!digital && stick) std::memcpy(nativeAnalog, analog, sizeof analog);
            __try {
                if (hovered == 4) *state = 0;
                std::memcpy(facing, presentedFacing, sizeof presentedFacing);
                originalStep(behavior);
            } __finally {
                if (!std::memcmp(facing, presentedFacing, sizeof presentedFacing)) std::memcpy(facing, savedFacing, sizeof savedFacing);
                if (hovered == 4 && *state == 0) *state = hovered;
            }
        }
        if (moving) ++relaxedSteps;
    } __finally {
        if (tracked && AbnormalTermination()) trackedLocomotionFault();
        exploringRoot = previousRoot;
        exploringTrackedDistance = previousTrackedDistance;
        std::memcpy(exploringDirection, previousDirection, sizeof previousDirection);
        if (borrowBacking) *gait &= ~2u;
        if (suppressedGait && !*reinterpret_cast<const unsigned char*>(a.root + field::character::walking)) *gait |= suppressedGait;
        if (borrowSprint) *mask &= ~0x40u;
        if (!std::memcmp(nativeAnalog, walkInput, sizeof walkInput))
            std::memcpy(nativeAnalog, analog, sizeof analog);
        if (!(*mask & movementBits)) *mask = (*mask & ~movementBits) | (saved & movementBits);
        if (readable(behavior, field::behaviour::moveIntent + sizeof *intent) &&
            *reinterpret_cast<const uintptr_t*>(behavior + field::behaviour::character) == a.root && !*intent)
            *intent = savedIntent;
    }
}

static bool readable(uintptr_t address, size_t size);
static bool readable(uintptr_t address, size_t size, MEMORY_BASIC_INFORMATION& region);
static inline bool readableRegionContains(const MEMORY_BASIC_INFORMATION& region, uintptr_t address, size_t size);

static fp::SwingHands swingHands(uintptr_t root, fp::OriginCue cue, int motion) {
    fp::SwingHands s;
    if (cue != fp::OriginCue::defaultSide && cue != fp::OriginCue::oppositeSide) return s;
    const int count = *reinterpret_cast<const int*>(root + field::character::weaponCount);
    const unsigned grip = *reinterpret_cast<const unsigned*>(root + field::character::gripFlags);
    handCount = count;
    handGrip = int(grip);
    if (count < 1 || count > 2) return s;
    s.alternate = (grip & 0x80) != 0; // the game's own test for the opposite family's slot (157AB3)
    const uintptr_t weapons[2] = {*reinterpret_cast<const uintptr_t*>(root + field::character::weapons),
                                  count > 1 ? *reinterpret_cast<const uintptr_t*>(root + field::character::weapons + 8) : 0};
    const uintptr_t held[2] = {*reinterpret_cast<const uintptr_t*>(root + field::character::heldItems),
                               *reinterpret_cast<const uintptr_t*>(root + field::character::heldItems + 8)};
    const uintptr_t parts[2] = {*reinterpret_cast<const uintptr_t*>(root + field::character::handParts),
                                *reinterpret_cast<const uintptr_t*>(root + field::character::handParts + 8)};
    uintptr_t w = 0;
    if (motion >= 5 && motion <= 10) {
        w = *reinterpret_cast<const uintptr_t*>(root + field::character::swingWeapon);
        s.slot = w && w == weapons[0] ? 0 : (w && w == weapons[1] ? 1 : -1);
    } else {
        s.slot = fp::swingSlot(cue == fp::OriginCue::oppositeSide, s.alternate);
        w = weapons[s.slot];
        if (!w) s.slot = -1;
    }
    const uintptr_t table = gameAt(fp::sig::gripTable);
    const uintptr_t stride = field::grip::stride;
    uintptr_t entry = s.slot == 1 ? table + 5 * stride
                                  : (s.slot == 0 ? *reinterpret_cast<const uintptr_t*>(root + field::character::gripEntry) : 0);
    if (entry < table || entry >= table + 6 * stride || (entry - table) % stride) entry = 0;
    if (entry) {
        const int h = *reinterpret_cast<const int*>(entry + 8);
        s.expectedHand = h == 0 || h == 1 ? h : -1;
    }
    if (s.slot >= 0) s.hand = fp::weaponHand(w, held, parts, s.expectedHand);
    int sides[2]{};
    HandNamesStatus names;
    for (int h = 0; h < 2; h++) {
        const uintptr_t part = parts[h];
        const uintptr_t mesh = readable(part, 0x20) ? *reinterpret_cast<const uintptr_t*>(part + field::bodyPart::meshNode) : 0;
        if (!mesh || !readable(mesh, 0x168) || *reinterpret_cast<const uintptr_t*>(mesh + field::sceneNode::bodyPart) != part) {
            names.names[h][0] = 0;
            continue;
        }
        char name[17]{};
        std::memcpy(name, reinterpret_cast<void*>(mesh + field::sceneNode::name), 16);
        sides[h] = fp::handSideFromName(name);
        for (int i = 0; i < 16; i++) {
            const char c = i < 15 ? name[i] : 0;
            names.names[h][i] =
                !c || ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_')
                    ? c
                    : '_';
        }
    }
    publishHandNames(names);
    if (s.hand >= 0) s.handSide = sides[s.hand];
    handSlot = s.slot;
    handIndex = s.hand;
    handExpected = s.expectedHand;
    handSideSeen = s.handSide;
    return s;
}

static float requestedAttackHeading(const Aim& a, float heading, float body, bool wideThreshold) {
    const bool directional = viewMode.load() == 0 ? fpSwingSelection.load() != 0
                                                : tpSwingSelection.load() != 0;
    if (!directional || !a.swing.side || a.swingGeneration != inputOwner.generation() ||
        a.swingPolicy != inputOwner.policyRevision() || a.swingView != viewMode.load())
        return heading;
    const fp::CueSide wanted = a.swing.side < 0 ? fp::CueSide::left : fp::CueSide::right;
    const fp::CueSide natural = fp::originSide(fp::OriginCue::defaultSide,
                                             swingHands(a.root, fp::OriginCue::defaultSide, 0));
    const fp::CueSide opposite = fp::originSide(fp::OriginCue::oppositeSide,
                                              swingHands(a.root, fp::OriginCue::oppositeSide, 0));
    if (wanted == natural && wanted != opposite) return body;
    if (wanted == opposite && wanted != natural) {
        const float threshold = (wideThreshold ? 20.f : 15.f) * 0.0174532925f;
        return fp::wrapHeading(body + threshold + 0.174532925f);
    }
    return heading;
}

static void publishCue(uintptr_t self) {
    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(self + field::behaviour::character);
    if (!root || root != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)))
        return;
    fp::CueInputs in;
    Aim a;
    if (attackCue && getAim(self, a)) {
        in.owned = true;
        in.combat = *reinterpret_cast<const unsigned char*>(root + field::character::combatStance) != 0;
        in.upright = !fp::downState(*reinterpret_cast<const unsigned*>(root + field::character::stateFlags)); // not down or dead (& 0xA00)
        in.attackHeld = (*reinterpret_cast<const unsigned*>(gameAt(fp::sig::buttonWord)) & 1) != 0;
        in.alternateHeld = (*reinterpret_cast<const unsigned*>(gameAt(fp::sig::keyWord)) & 0x80) != 0;
        in.pressBlocked = *reinterpret_cast<const unsigned char*>(self + field::behaviour::pressBlocked) != 0;
        const int sideKey = attackSideKey.load(std::memory_order_relaxed);
        in.modifierHeld = sideKey && (GetAsyncKeyState(sideKey) & 0x8000);
        in.wideThreshold = *reinterpret_cast<const int*>(root + field::character::gripFlags) != 0; // the game's own test (C24C3)
        in.motion = *reinterpret_cast<const int*>(root + field::character::motion);
        in.clock = *reinterpret_cast<const unsigned*>(gameAt(fp::sig::gameClock));
        in.lastPress = *reinterpret_cast<const unsigned*>(self + field::behaviour::lastPressTime);
        in.aimHeading = *reinterpret_cast<const float*>(self + field::behaviour::aimHeading);
        in.bodyHeading = *reinterpret_cast<const float*>(root + field::character::bodyHeading);
        in.aimHeading = requestedAttackHeading(a, in.aimHeading, in.bodyHeading, in.wideThreshold);
    }
    const fp::OriginCue cue = fp::originCue(in);
    cueState.store(int(cue));
    {
        const int motion = *reinterpret_cast<const int*>(root + field::character::motion);
        swinging.store(*reinterpret_cast<const unsigned char*>(root + field::character::combatStance) != 0 && motion >= 5 &&
                       motion <= 12);
    }
    cueOrigin.store(int(fp::originSide(cue, swingHands(root, cue, in.motion))));
    {
        static fp::Windup w;
        static uintptr_t windupRoot = 0;
        if (root != windupRoot) {
            w = fp::Windup{};
            windupRoot = root;
        }
        const int motion = *reinterpret_cast<const int*>(root + field::character::motion);
        const bool on = attackCue && in.owned && in.combat && motion >= 5 && motion <= 12 &&
                        (motion != 11 || cueThrust.load());
        fp::windupStep(w, on, motion, *reinterpret_cast<const float*>(root + field::character::motionProgress),
                       *reinterpret_cast<const unsigned*>(root + field::character::swingBits), GetTickCount64());
        if (on)
            cueArcSide.store(motion == 11 ? int(fp::CueSide::bottom)
                                          : cueOrigin.load());
        cueArcFill.store(w.fill);
        cueArcFade.store(w.fadeFrom);
        cueArcPublished.store(GetTickCount64());
        cueArcPhase.store(w.phase);
    }
}

static void behavior(uintptr_t self) {
    healthHit(fp::HealthHook::playerBehavior);
    __try {
        f6HoldPoll();
        __try {
            updateAim(self);
        } __finally {
            if (updateAimLocked) {
                updateAimLocked = false;
                ReleaseSRWLockExclusive(&aimLock);
            }
        }
    } __except (countFaultAndContinue(&behaviorFaults)) {
    }
    const AttackHeadingPresentation previous = attackHeadingPresentation;
    attackHeadingPresentation = {self};
    __try {
        __try {
            originalBehavior(self);
        } __finally {
            const AttackHeadingPresentation shown = attackHeadingPresentation;
            if (shown.behavior == self && shown.borrowed &&
                *reinterpret_cast<float*>(self + field::behaviour::aimHeading) == shown.presented)
                *reinterpret_cast<float*>(self + field::behaviour::aimHeading) = shown.heading;
            attackHeadingPresentation = previous;
        }
    } __except (countFaultAndContinue(&behaviorFaults)) {
    }
    __try {
        publishCue(self);
    } __except (countFaultAndContinue(&behaviorFaults)) {
    }
}

static constexpr ULONGLONG reticleFreshMs = 250;
// The mod has the keys and the mouse buttons: also with the cursor shown (Cursor Look).
static bool playOwnsKeys() {
    return base && viewMode.load() < 2 && InterlockedCompareExchange(&active, 0, 0) &&
           !InterlockedCompareExchange(&stopping, 0, 0) && InterlockedCompareExchange(&inputEnabled, 0, 0) &&
           !cursorBlocksPlay() && *reinterpret_cast<const int*>(gameAt(fp::sig::uiOpenCount)) <= 0;
}
// The mod also has the pointer (hidden, shown to the game at the reticle). Not with the cursor shown.
static bool gameplayOwnsPointer() { return playOwnsKeys() && !cursorFreeNow(); }

static bool reticleForUi(LONG* x, LONG* y) {
    if (!gameplayOwnsPointer() || *reinterpret_cast<const int*>(gameAt(fp::sig::pointerOverride)) >= 1) return false;
    AcquireSRWLockShared(&reticleLock);
    const bool fresh = reticleFrame >= 0 && GetTickCount64() - reticleTick <= reticleFreshMs;
    LONG rx = reticleX, ry = reticleY;
    const int clear = reticleClear;
    ReleaseSRWLockShared(&reticleLock);
    if (!fresh) return false;
    if (const uintptr_t kept = heldOffsetObject.load()) {
        if (heldThing() == kept) {
            rx += heldOffsetX.load();
            ry += heldOffsetY.load();
        } else
            heldOffsetObject = 0;
    }
    if (clear == 0) {
        *x = -1;
        *y = -1;
        ++pickBlocked;
        return true;
    }
    *x = rx;
    *y = ry;
    ++uiReticleReads;
    return true;
}

static bool guiPointerOwned() {
    auto& point = guiPointerPresentation;
    if (!point.active || point.rejected) return false;
    __try {
        const fp::InputStamp now = worldPointerStamp();
        if (gameplayOwnsPointer() && closeViewContext() &&
            *reinterpret_cast<const int*>(gameAt(fp::sig::pointerOverride)) < 1 &&
            point.gui == *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::guiManager)) &&
            point.viewport == *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport)) && point.camera == savedCamera &&
            point.controller == savedController && point.view == savedView && savedCamera && savedView &&
            savedRoot == now.root && savedScene == now.scene &&
            *reinterpret_cast<const uintptr_t*>(point.viewport + field::viewport::pickCamera) == savedCamera &&
            *reinterpret_cast<const uintptr_t*>(point.viewport + field::viewport::view) == savedView &&
            *reinterpret_cast<const uintptr_t*>(savedView + field::view::camera) == savedCamera &&
            *reinterpret_cast<const uintptr_t*>(savedCamera + field::camera::controller) == point.controller &&
            point.stamp.root == now.root && point.stamp.head == now.head && point.stamp.scene == now.scene &&
            point.stamp.mode == now.mode && point.stamp.generation == now.generation &&
            point.stamp.policyRevision == now.policyRevision)
            return true;
    } __except (countFaultAndHandle(&windowFaults)) {}
    point.rejected = true;
    return false;
}

using GuiMousePress = void (*)(uintptr_t, unsigned short);
using GuiMousePoll = char (*)(uintptr_t, char);
static GuiMousePress originalGuiMousePress;
static GuiMousePoll originalGuiMousePoll;

struct WorldPointerSample {
    fp::InputStamp stamp;
    fp::PointerGesture::Point current, polled;
    LONG x = 0, y = 0, centerX = 0, centerY = 0, limitX = 0, limitY = 0;
    bool havePress = false;
};

static bool sampleWorldPointer(uintptr_t gui, WorldPointerSample& sample) {
    if (guiPointerPresentation.active || guiPointerPresentation.nativeOnly ||
        !gameplayOwnsPointer() || !closeViewContext()) return false;
    __try {
        if (gui != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::guiManager)) ||
            !readable(gui, field::gui::capture + sizeof(uintptr_t)) ||
            *reinterpret_cast<const uintptr_t*>(gui + field::gui::capture) ||
            *reinterpret_cast<const uintptr_t*>(gui + field::gui::hoverView) != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport)))
            return false;
        sample.stamp = worldPointerStamp();
        if (*reinterpret_cast<const unsigned char*>(sample.stamp.root + field::character::combatStance)) {
            const uintptr_t bh = *reinterpret_cast<const uintptr_t*>(sample.stamp.root + field::character::behaviour);
            const unsigned interact = nativeBinding(field::bindings::interact / field::bindings::stride);
            if (!*reinterpret_cast<const unsigned char*>(bh + field::behaviour::interactionLatch) &&
                !(interact > 0 && interact < 256 && (keyState(int(interact)) & 0x8000)))
                return false;
        }
        RECT rect{};
        if (!reticleForUi(&sample.x, &sample.y) || !cachedWindowClient(gameWindow(), rect) ||
            rect.right <= 40 || rect.bottom <= 40 || sample.x < 0 || sample.y < 0 ||
            sample.x >= rect.right || sample.y >= rect.bottom)
            return false;
        sample.centerX = rect.right / 2;
        sample.centerY = rect.bottom / 2;
        sample.limitX = rect.right / 4;
        sample.limitY = rect.bottom / 4;
    } __except (countFaultAndHandle(&windowFaults)) {
        return false;
    }
    AcquireSRWLockExclusive(&worldPointerLock);
    worldPointer.sync(sample.stamp);
    sample.current = worldPointer.current;
    sample.polled = worldPointer.polled;
    sample.havePress = worldPointer.havePress;
    ReleaseSRWLockExclusive(&worldPointerLock);
    return true;
}

static LONG gestureCoordinate(LONG center, LONG limit, double movement) {
    return center + LONG(std::lround(std::fmax(-double(limit), std::fmin(double(limit), movement))));
}

static void restoreGuiPointer(uintptr_t gui, size_t offset, LONG fromX, LONG fromY, LONG toX, LONG toY) {
    auto point = reinterpret_cast<LONG*>(gui + offset);
    if (point[0] == fromX && point[1] == fromY) {
        point[0] = toX;
        point[1] = toY;
    }
}

static void guiMousePress(uintptr_t gui, unsigned short buttons) {
    if (guiPointerPresentation.active &&
        (gui != guiPointerPresentation.gui || guiPointerPresentation.nativeOnly)) {
        const GuiPointerPresentation previous = guiPointerPresentation;
        guiPointerPresentation.nativeOnly = gui != guiPointerPresentation.gui;
        __try {
            originalGuiMousePress(gui, buttons);
        } __finally {
            const bool read = guiPointerPresentation.read, rejected = guiPointerPresentation.rejected;
            guiPointerPresentation = previous;
            guiPointerPresentation.read |= read;
            guiPointerPresentation.rejected |= rejected;
        }
        return;
    }
    WorldPointerSample sample;
    if ((buttons & 7) != 1 || !sampleWorldPointer(gui, sample)) {
        originalGuiMousePress(gui, buttons);
        return;
    }
    const LONG x = sample.x, y = sample.y;
    LONG priorX = x - (gestureCoordinate(sample.centerX, sample.limitX, sample.current.x) - sample.centerX),
         priorY = y - (gestureCoordinate(sample.centerY, sample.limitY, sample.current.y) - sample.centerY);
    if (!sample.havePress && std::abs(priorX - x) < 2 && std::abs(priorY - y) < 2) priorX = x - 2;
    auto current = reinterpret_cast<LONG*>(gui + field::gui::pointerX);
    auto pressed = reinterpret_cast<LONG*>(gui + field::gui::pressX);
    const LONG oldPressX = pressed[0], oldPressY = pressed[1];
    const GuiPointerPresentation previous = guiPointerPresentation;
    guiPointerPresentation = {true, false, x, y};
    guiPointerPresentation.gui = gui;
    guiPointerPresentation.viewport = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport));
    guiPointerPresentation.camera = savedCamera;
    guiPointerPresentation.controller = savedController;
    guiPointerPresentation.view = savedView;
    guiPointerPresentation.stamp = sample.stamp;
    bool accepted = false;
    __try {
        current[0] = x;
        current[1] = y;
        pressed[0] = priorX;
        pressed[1] = priorY;
        originalGuiMousePress(gui, buttons);
        accepted = (*reinterpret_cast<const unsigned*>(gui + field::gui::buttons) & 7) == 1;
    } __finally {
        restoreGuiPointer(gui, field::gui::pointerX, x, y, sample.x, sample.y);
        const LONG restoreX = accepted ? sample.x : oldPressX,
                   restoreY = accepted ? sample.y : oldPressY;
        restoreGuiPointer(gui, field::gui::pressX, x, y, restoreX, restoreY);
        restoreGuiPointer(gui, field::gui::pressX, priorX, priorY, restoreX, restoreY);
        guiPointerPresentation = previous;
    }
    if (accepted) {
        AcquireSRWLockExclusive(&worldPointerLock);
        if (worldPointer.ownedBy(sample.stamp)) worldPointer.press(sample.current);
        ReleaseSRWLockExclusive(&worldPointerLock);
    }
}

static char guiMousePoll(uintptr_t gui, char force) {
    if (guiPointerPresentation.active &&
        (gui != guiPointerPresentation.gui || guiPointerPresentation.nativeOnly)) {
        const GuiPointerPresentation previous = guiPointerPresentation;
        guiPointerPresentation.nativeOnly = gui != guiPointerPresentation.gui;
        __try {
            return originalGuiMousePoll(gui, force);
        } __finally {
            const bool read = guiPointerPresentation.read, rejected = guiPointerPresentation.rejected;
            guiPointerPresentation = previous;
            guiPointerPresentation.read |= read;
            guiPointerPresentation.rejected |= rejected;
        }
    }
    WorldPointerSample sample;
    const unsigned buttons = readable(gui, field::gui::buttons + sizeof(unsigned))
                                 ? *reinterpret_cast<const unsigned*>(gui + field::gui::buttons) : 0;
    if ((buttons & 7) != 1 || (buttons & 0x6100) || !sampleWorldPointer(gui, sample) || !sample.havePress)
        return originalGuiMousePoll(gui, force);
    const LONG x = sample.x, y = sample.y,
               totalX = gestureCoordinate(sample.centerX, sample.limitX, sample.current.x) - sample.centerX,
               totalY = gestureCoordinate(sample.centerY, sample.limitY, sample.current.y) - sample.centerY,
               deltaX = totalX - (gestureCoordinate(sample.centerX, sample.limitX, sample.polled.x) - sample.centerX),
               deltaY = totalY - (gestureCoordinate(sample.centerY, sample.limitY, sample.polled.y) - sample.centerY),
               priorX = x - deltaX, priorY = y - deltaY, pressX = x - totalX, pressY = y - totalY;
    auto current = reinterpret_cast<LONG*>(gui + field::gui::pointerX);
    auto pressed = reinterpret_cast<LONG*>(gui + field::gui::pressX);
    const LONG oldPressX = pressed[0], oldPressY = pressed[1];
    const GuiPointerPresentation previous = guiPointerPresentation;
    guiPointerPresentation = {true, false, x, y};
    guiPointerPresentation.gui = gui;
    guiPointerPresentation.viewport = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport));
    guiPointerPresentation.camera = savedCamera;
    guiPointerPresentation.controller = savedController;
    guiPointerPresentation.view = savedView;
    guiPointerPresentation.stamp = sample.stamp;
    guiPointerPresentation.priorX = priorX;
    guiPointerPresentation.priorY = priorY;
    guiPointerPresentation.compare = true;
    char result = 0;
    bool sampled = false;
    __try {
        current[0] = x;
        current[1] = y;
        pressed[0] = pressX;
        pressed[1] = pressY;
        result = originalGuiMousePoll(gui, force);
        sampled = guiPointerPresentation.read;
    } __finally {
        restoreGuiPointer(gui, field::gui::pointerX, x, y, sample.x, sample.y);
        restoreGuiPointer(gui, field::gui::pointerX, priorX, priorY, sample.x, sample.y);
        restoreGuiPointer(gui, field::gui::pressX, pressX, pressY, oldPressX, oldPressY);
        guiPointerPresentation = previous;
    }
    if (sampled) {
        AcquireSRWLockExclusive(&worldPointerLock);
        if (worldPointer.ownedBy(sample.stamp)) worldPointer.poll(sample.current);
        ReleaseSRWLockExclusive(&worldPointerLock);
    }
    return result;
}

static uintptr_t levelGrid() {
    const uintptr_t viewport = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport));
    const uintptr_t manager = viewport && readable(viewport + field::viewport::sceneManager, 8)
                                  ? *reinterpret_cast<const uintptr_t*>(viewport + field::viewport::sceneManager)
                                  : 0;
    if (!manager || !readable(manager, 0x328) ||
        !(*reinterpret_cast<const unsigned*>(manager + field::sceneManager::flags) & 0x2000000))
        return 0;
    const uintptr_t level = *reinterpret_cast<const uintptr_t*>(manager + field::sceneManager::levelGrid);
    return level && readable(level, 0x28) ? level : 0;
}

static int levelBlockedProfileBody(uintptr_t level, const float* origin, const float* dir, float length) {
    __try {
        return fp::profile::invoke<fp::profile::Hook::levelNative>(levelRay, level, origin, dir, length) || fp::profile::invoke<fp::profile::Hook::levelNative>(levelRay2, level, origin, dir, length) ? 1 : 0;
    } __except (countFaultAndHandle(&cameraFaults)) {
        return -1;
    }
}

static int levelBlocked(uintptr_t level, const float* origin, const float* dir, float length) {
    return fp::profile::invoke<fp::profile::Hook::level>(levelBlockedProfileBody, level, origin, dir, length);
}

static int pickClearance(float px, float py, float width, float height) {
    const uintptr_t viewport = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport));
    if (!levelRay || !levelRay2 || !viewport || !savedCamera ||
        *reinterpret_cast<const uintptr_t*>(viewport + field::viewport::pickCamera) != savedCamera)
        return -1;
    const uintptr_t level = levelGrid();
    if (!level) return -1;
    float origin[3];
    if (!fp::pickOrigin(lastCamera, px, py, width, height, fp::projectionScale(height, renderedFov),
                        renderedNear, origin))
        return -1;
    int fault = 0;
    const int clear = fp::pickClear(lastHeadGlobal, origin, [&](const float* o, const float* d, float len) {
        ++clearanceQueries;
        const int r = levelBlocked(level, o, d, len);
        if (r < 0) fault = 1;
        return r == 1;
    });
    return fault ? -1 : clear;
}

using DragPlace = int (*)(uintptr_t, uintptr_t, float);
static DragPlace originalDragPlace;
using PickRay = char (*)(uintptr_t, float, float, uintptr_t);
static PickRay originalPickRay;

static char ownedPickRay(uintptr_t viewport, float x, float y, uintptr_t out) {
    const std::uint32_t bank = fp::game::viewQueryScratchBank;
    std::memcpy(reinterpret_cast<void*>(out + field::pick::scratchBank), &bank, sizeof bank);
    return fp::profile::invoke<fp::profile::Hook::pickNative>(originalPickRay, viewport, x, y, out);
}

static thread_local DWORD placingThread = 0;
static thread_local bool placingReady = false;
static thread_local uintptr_t placingViewport = 0;
static thread_local unsigned char placingRay[0x34]{};
static bool prepareHeldPlacement(uintptr_t object, uintptr_t camera, float height, unsigned char* ray);

static uintptr_t closeWorldHeldObject(uintptr_t viewport) {
    if (!base || !viewport || viewMode.load() >= 2 || !InterlockedCompareExchange(&active, 0, 0) ||
        InterlockedCompareExchange(&stopping, 0, 0) || !InterlockedCompareExchange(&cameraReady, 0, 0))
        return 0;
    __try {
        if (viewport != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport)) ||
            !*reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)))
            return 0;
        const uintptr_t drag = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::dragManager));
        if (!readable(drag, 0x20) || *reinterpret_cast<const unsigned*>(drag + field::drag::flags) != 0x2000) return 0;
        const uintptr_t object = *reinterpret_cast<const uintptr_t*>(drag + field::drag::object);
        return readable(object, field::sceneNode::bodyPart + sizeof(uintptr_t)) ? object : 0;
    } __except (countFaultAndHandle(&cursorFaults)) {
        return 0;
    }
}

static uintptr_t pickViewportForCamera(uintptr_t camera);

static bool inventoryDragCursorActive() {
    if (!base || cursorFreeBitSet(cursorFreeBit)) return false;
    __try {
        if (*reinterpret_cast<const int*>(gameAt(fp::sig::uiOpenCount)) > 0) return false;
        const uintptr_t gui = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::guiManager));
        if (!readable(gui, field::gui::dragPayload + sizeof(uintptr_t))) return false;
        const unsigned fmt = *reinterpret_cast<const unsigned*>(gui + field::gui::dragFormat);
        return (fmt == 0xFB01 || fmt == 0xFB02) && *reinterpret_cast<const uintptr_t*>(gui + field::gui::dragPayload) != 0;
    } __except (countFaultAndHandle(&cursorFaults)) { return false; }
}

static uintptr_t inventoryWorldHeldObject(uintptr_t viewport) {
    const uintptr_t object = closeWorldHeldObject(viewport);
    if (!object || !inventoryDragCursorActive()) return 0;
    __try {
        const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
        const uintptr_t scene = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::currentScene));
        const uintptr_t camera = savedCamera, controller = savedController;
        return root && scene && root == savedRoot && scene == savedScene && camera && controller &&
                       pickViewportForCamera(camera) == viewport &&
                       readable(camera, field::camera::controller + sizeof(uintptr_t)) &&
                       *reinterpret_cast<const uintptr_t*>(camera + field::camera::controller) == controller
                   ? object
                   : 0;
    } __except (countFaultAndHandle(&cursorFaults)) { return 0; }
}

static uintptr_t gameplayHeldObject(uintptr_t viewport) {
    const uintptr_t object = closeWorldHeldObject(viewport);
    if (!object || cursorFreeBitSet(cursorFreeBit) ||
        (!InterlockedCompareExchange(&inputEnabled, 0, 0) && !cursorFreeBitSet(rmbFreeBit) && !cursorFreeBitSet(windowFreeBit)))
        return 0;
    __try {
        if (*reinterpret_cast<const int*>(gameAt(fp::sig::uiOpenCount)) > 0 || *reinterpret_cast<const int*>(gameAt(fp::sig::pointerOverride)) >= 1)
            return 0;
        if (!cursorFreeBitSet(windowFreeBit)) return closeViewContext() ? object : 0;
        const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
        const uintptr_t bh = root ? *reinterpret_cast<const uintptr_t*>(root + field::character::behaviour) : 0;
        return bh && !fp::deadState(*reinterpret_cast<const unsigned*>(root + field::character::stateFlags)) &&
               !*reinterpret_cast<const unsigned char*>(bh + field::behaviour::inactive) && pickViewportForCamera(savedCamera) == viewport ? object : 0;
    } __except (countFaultAndHandle(&cursorFaults)) { return 0; }
}

static uintptr_t ownedWorldHeldObject(uintptr_t viewport) {
    const uintptr_t held = gameplayHeldObject(viewport);
    return held ? held : inventoryWorldHeldObject(viewport);
}

using HeldQuery = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, float);
static HeldQuery originalHeldQuery;
using HeldPlace = bool (*)(uintptr_t, uintptr_t, uintptr_t);
static HeldPlace originalHeldPlace;
using HeldSweep = float (*)(uintptr_t, const float*, uintptr_t, uintptr_t);
static HeldSweep originalHeldSweep;
static unsigned walkScene(uintptr_t scene, uintptr_t* nodes, unsigned* parents, unsigned capacity);
static unsigned walkSceneVisit(uintptr_t scene, uintptr_t* nodes, unsigned* parents, unsigned capacity,
                               void (*visit)(uintptr_t, bool));

static float heldSweepFor(uintptr_t caller, uintptr_t body, const float* direction, uintptr_t viewport,
                          uintptr_t pose) {
    if (!boundedPlacement.object || viewport != boundedPlacement.viewport ||
        (!caller || (caller != gameAt(fp::sig::heldSweepReturn) && caller != optionalGameAt(fp::sig::inventorySweepReturn))) ||
        std::memcmp(direction, boundedPlacement.values + 3, 12))
        return originalHeldSweep(body, direction, viewport, pose);
    uintptr_t nodes[1024]{};
    unsigned parents[1024]{}, changed = 0;
    float distance = 0.f;
    __try {
        const uintptr_t root = boundedPlacement.root;
        const uintptr_t mesh = readable(root, 0x20) ? *reinterpret_cast<const uintptr_t*>(root + field::character::sceneNode) : 0;
        const unsigned count = mesh ? walkScene(mesh, nodes, parents, 1024) : 0;
        for (unsigned i = 0; i < count; ++i) {
            const uintptr_t node = nodes[i];
            if (!readable(node, field::sceneNode::queryFlags + sizeof(unsigned))) continue;
            auto flags = reinterpret_cast<unsigned*>(node + field::sceneNode::queryFlags);
            if (*flags & heldCollisionQueryBit) {
                *flags &= ~heldCollisionQueryBit;
                nodes[changed++] = node;
            }
        }
        float walked = 0.f;
        do {
            const float segment = std::fmin(nativeHeldSweepSpan, boundedPlacement.distance - walked);
            float shifted[12];
            uintptr_t transform = pose;
            if (walked > 0.f) {
                std::memcpy(shifted, reinterpret_cast<void*>(pose), sizeof shifted);
                for (int i = 0; i < 3; ++i) shifted[9 + i] += direction[i] * walked;
                transform = reinterpret_cast<uintptr_t>(shifted);
            }
            const float hit = originalHeldSweep(body, direction, viewport, transform);
            if (!std::isfinite(hit) || hit < 0.f) {
                boundedPlacement.blocked = true;
                distance = 0.f;
                break;
            }
            distance = walked + std::fmin(hit, segment);
            if (hit < segment) break;
            walked += segment;
        } while (distance < boundedPlacement.distance);
    } __finally {
        for (unsigned i = 0; i < changed; ++i)
            if (readable(nodes[i], field::sceneNode::queryFlags + sizeof(unsigned)))
                *reinterpret_cast<unsigned*>(nodes[i] + field::sceneNode::queryFlags) |= heldCollisionQueryBit;
    }
    if (!std::isfinite(distance) || distance < 0.f) {
        boundedPlacement.blocked = true;
        return 0.f;
    }
    return std::fmin(distance, boundedPlacement.distance);
}

static float heldSweep(uintptr_t body, const float* direction, uintptr_t viewport, uintptr_t pose) {
    return heldSweepFor(reinterpret_cast<uintptr_t>(_ReturnAddress()), body, direction, viewport, pose);
}

static bool heldPlace(uintptr_t object, uintptr_t viewport, uintptr_t query) {
    HeldPlacement proposal = pendingPlacement;
    pendingPlacement = {};
    if (!object || closeWorldHeldObject(viewport) != object) {
        if (proposal.object) return false;
        return originalHeldPlace(object, viewport, query);
    }
    const bool recovery = reinterpret_cast<uintptr_t>(_ReturnAddress()) == gameAt(fp::sig::heldRecoveryPlaceReturn) &&
                          heldRecoveryPlacement(object, viewport, query, proposal);
    if ((!recovery && ownedWorldHeldObject(viewport) != object) || proposal.object != object ||
        proposal.viewport != viewport || proposal.query != query ||
        proposal.generation != holdGeneration.load() || proposal.mode != viewMode.load() ||
        proposal.root != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)) ||
        proposal.scene != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::currentScene)) || !std::isfinite(proposal.distance) ||
        proposal.distance < 1.f || !query || std::memcmp(reinterpret_cast<void*>(query), proposal.values, sizeof proposal.values))
        return false;
    const HeldPlacement previous = boundedPlacement;
    bool result = false;
    boundedPlacement = proposal;
    __try {
        result = originalHeldPlace(object, viewport, query);
        result = result && !boundedPlacement.blocked && proposal.generation == holdGeneration.load() &&
                 proposal.mode == viewMode.load() &&
                 proposal.root == *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)) &&
                 proposal.scene == *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::currentScene)) &&
                 (recovery ? closeWorldHeldObject(viewport) : ownedWorldHeldObject(viewport)) == object;
        if (result && !recovery && heldUpdateDepth == 1) updatePlacement = proposal;
    } __finally {
        boundedPlacement = previous;
    }
    return result;
}

static uintptr_t heldQuery(uintptr_t object, uintptr_t viewport, uintptr_t out, float height);
using DragRotate = bool (*)(uintptr_t, uintptr_t);
static DragRotate originalDragRotate;
using NodePose = void (*)(uintptr_t);

static void callPropagateHeldPose(uintptr_t object) {
    reinterpret_cast<NodePose>(gameAt(fp::sig::propagateNodePose))(object);
}
static NodePose propagateHeldPose = callPropagateHeldPose;

static bool heldUnit(float* axis) {
    const float length = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2];
    if (!std::isfinite(length) || length < 1.e-8f) return false;
    const float scale = 1.f / std::sqrt(length);
    for (int i = 0; i < 3; ++i) axis[i] *= scale;
    return true;
}

static bool turnHeld(uintptr_t object) {
    const float tx = heldTurnX.exchange(0.f), ty = heldTurnY.exchange(0.f);
    if (!readable(object, field::sceneNode::bodyPart + sizeof(uintptr_t))) return false;
    const uintptr_t body = *reinterpret_cast<const uintptr_t*>(object + field::sceneNode::bodyPart);
    if (!readable(body, field::bodyPart::pose + 48) ||
        *reinterpret_cast<const uintptr_t*>(body + field::bodyPart::meshNode) != object)
        return false;
    float pose[12];
    std::memcpy(pose, reinterpret_cast<const void*>(object + field::sceneNode::localTransform), sizeof pose);
    for (float value : pose)
        if (!std::isfinite(value)) return false;
    float trackedPoint[3], trackedAxes[9];
    const int tracked = trackedHeldTarget(object, *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport)), trackedPoint, trackedAxes);
    if (tracked == 1) return false;
    if (tracked == 2) {
        if (*reinterpret_cast<const uintptr_t*>(object + field::sceneNode::parent)) return false; // parent-space controller rotation is not admitted
        std::memcpy(pose, trackedAxes, 36);
        std::memcpy(reinterpret_cast<void*>(object + field::sceneNode::localTransform), pose, 36);
        if (*reinterpret_cast<const unsigned*>(body + field::bodyPart::flags) & 0x10000000) std::memcpy(reinterpret_cast<void*>(body + field::bodyPart::pose), pose, sizeof pose);
        propagateHeldPose(object);
        return true;
    }
    const bool turning = std::isfinite(tx) && std::isfinite(ty) && (tx != 0.f || ty != 0.f);
    if (turning) {
        float view[12], right[3], up[3];
        fp::basis(viewYaw.load(), viewPitch.load(), view);
        const uintptr_t parent = *reinterpret_cast<const uintptr_t*>(object + field::sceneNode::parent);
        if (parent) {
            if (!readable(parent, field::sceneNode::transform + 48)) return false;
            const auto parentPose = reinterpret_cast<const float*>(parent + field::sceneNode::transform);
            fp::worldToLocalDirection(parentPose, view, right);
            fp::worldToLocalDirection(parentPose, view + 3, up);
        } else {
            std::memcpy(right, view, sizeof right);
            std::memcpy(up, view + 3, sizeof up);
        }
        if (!heldUnit(right) || !heldUnit(up)) return false;
        fp::rotateAxes(pose, up, -tx * fp::heldRotateRadiansPerPixel);
        fp::rotateAxes(pose, right, -ty * fp::heldRotateRadiansPerPixel);
        if (!heldUnit(pose + 3)) return false;
        const float dot = pose[0] * pose[3] + pose[1] * pose[4] + pose[2] * pose[5];
        for (int i = 0; i < 3; ++i) pose[i] -= dot * pose[3 + i];
        if (!heldUnit(pose)) return false;
        pose[6] = pose[1] * pose[5] - pose[2] * pose[4];
        pose[7] = pose[2] * pose[3] - pose[0] * pose[5];
        pose[8] = pose[0] * pose[4] - pose[1] * pose[3];
        if (!heldUnit(pose + 6)) return false;
        std::memcpy(reinterpret_cast<void*>(object + field::sceneNode::localTransform), pose, 36);
        ++heldTurns;
    }
    if (*reinterpret_cast<const unsigned*>(body + field::bodyPart::flags) & 0x10000000)
        std::memcpy(reinterpret_cast<void*>(body + field::bodyPart::pose), pose, sizeof pose);
    propagateHeldPose(object);
    return turning;
}

static bool dragRotate(uintptr_t object, uintptr_t viewport) {
    if (!object || closeWorldHeldObject(viewport) != object) return originalDragRotate(object, viewport);
    if (ownedWorldHeldObject(viewport) != object) return false;
    return turnHeld(object);
}

static ULONGLONG inventoryPlacementBegin(uintptr_t object, uintptr_t viewport);
static void inventoryPlacementEnd(ULONGLONG generation, uintptr_t object, int result);
static void inventoryPlacementHandoff();
static ULONGLONG inventoryDragTransaction(); // mod/inventory.inl: the newest native inventory admission
// The inventory drag (flags 0x1000) whose hold was last reset: its object, admission and the hold generation
// that reset left. One reset a drag, not one a placement.
static thread_local uintptr_t inventoryDragObject = 0;
static thread_local ULONGLONG inventoryDragAdmission = 0, inventoryDragHold = 0;

static int dragPlace(uintptr_t object, uintptr_t camera, float h) {
    const uintptr_t manager = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::dragManager));
    const unsigned flags = readable(manager, 0x20) ? *reinterpret_cast<const unsigned*>(manager + field::drag::flags) : 0;
    const bool closePlacement =
        camera && camera == *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport)) && viewMode.load() < 2 &&
        InterlockedCompareExchange(&active, 0, 0) && !InterlockedCompareExchange(&stopping, 0, 0) &&
        InterlockedCompareExchange(&cameraReady, 0, 0) && *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)) &&
        (flags == 0x1000 || flags == 0x2000) && *reinterpret_cast<const uintptr_t*>(manager + field::drag::object) == object;
    if (closePlacement) {
        inventoryPlacementAttempts.fetch_add(1, std::memory_order_relaxed);
        const ULONGLONG inventory = inventoryPlacementBegin(object, camera);
        if (flags != 0x1000) inventoryDragObject = 0;
        else if (const ULONGLONG admission = inventoryDragTransaction();
                 fp::inventoryDragBegins(layout.optionalGroupAvailable("inventoryReach"), object, admission,
                                         holdGeneration.load(), inventoryDragObject, inventoryDragAdmission,
                                         inventoryDragHold)) {
            resetHeldGrab();
            inventoryDragObject = object;
            inventoryDragAdmission = admission;
            inventoryDragHold = holdGeneration.load();
        }
        alignas(8) unsigned char ray[0x40]{};
        if (!prepareHeldPlacement(object, camera, h, ray)) {
            inventoryPlacementEnd(inventory, object, 0);
            inventoryPlacementFailures.fetch_add(1, std::memory_order_relaxed);
            return 0;
        }
        const DWORD previousThread = placingThread;
        const bool previousReady = placingReady;
        const uintptr_t previousViewport = placingViewport;
        unsigned char previousRay[0x34];
        std::memcpy(previousRay, placingRay, sizeof previousRay);
        placingThread = GetCurrentThreadId();
        placingReady = true;
        placingViewport = camera;
        std::memcpy(placingRay, ray, sizeof placingRay);
        const HeldPlacement previousBound = boundedPlacement;
        boundedPlacement = {};
        boundedPlacement.object = object;
        boundedPlacement.viewport = camera;
        boundedPlacement.root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
        boundedPlacement.distance = *reinterpret_cast<const float*>(ray + field::pick::distance);
        std::memcpy(boundedPlacement.values, ray + 8, 12);
        std::memcpy(boundedPlacement.values + 3, ray + field::pick::direction, 12);
        int result = 0;
        __try {
            result = originalDragPlace(object, camera, h);
            if (boundedPlacement.blocked) result = 0;
        } __finally {
            boundedPlacement = previousBound;
            placingThread = previousThread;
            placingReady = previousReady;
            placingViewport = previousViewport;
            std::memcpy(placingRay, previousRay, sizeof placingRay);
        }
        inventoryPlacementEnd(inventory, object, result);
        inventoryPlacementLastResult.store(result, std::memory_order_relaxed);
        if (result) inventoryPlacementSuccesses.fetch_add(1, std::memory_order_relaxed);
        else inventoryPlacementFailures.fetch_add(1, std::memory_order_relaxed);
        return result;
    }
    inventoryPlacementHandoff();
    inventoryDragObject = 0;
    if (holdObject.load() || grabStartDistance.load() != 0.f) resetHeldGrab();
    return originalDragPlace(object, camera, h);
}

static float holdReachClamp(const float* origin, const float* dir, float t, bool freeCursor = false) {
    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
    const uintptr_t sector = root ? characterSector(root) : 0;
    if (sector && readable(sector, field::sector::origin + 3 * sizeof(float))) {
        float body[3];
        addSectorOrigin(reinterpret_cast<const float*>(root + field::character::position), sector, body);
        const float sphere = freeCursor ? std::fmin(float(grabRange.load()), 250.f) : fp::holdSphere(float(grabRange.load()));
        const float reach = fp::rayInSphere(origin, dir, body, sphere);
        if (reach >= 0) t = std::fmin(t, reach);
    }
    return t;
}

static float levelClearAfterProbe(uintptr_t level, const float* origin, const float* dir, float length,
                                 int initial) {
    if (initial < 0) return 0.f;
    if (initial == 0) return length;
    float lo = 0, hi = length;
    for (int i = 0; i < 7; i++) {
        const float mid = (lo + hi) * .5f;
        const int blocked = levelBlocked(level, origin, dir, mid);
        if (blocked < 0) return 0.f;
        if (blocked == 1)
            hi = mid;
        else
            lo = mid;
    }
    return std::fmax(lo - 8.f, 0.f);
}

static float levelClear(uintptr_t level, const float* origin, const float* dir, float length) {
    return levelClearAfterProbe(level, origin, dir, length, levelBlocked(level, origin, dir, length));
}

static float viewClearanceProfileBody(const float* pose, float fov, float maxClearance = 0.f) {
    for (int i = 0; i < 12; i++)
        if (!std::isfinite(pose[i])) return -1;
    const uintptr_t level = levelGrid();
    if (!level || !levelRay || !levelRay2) return -1;
    float aspect = 16.f / 9.f;
    RECT r{};
    if (hookedWindow && cachedWindowClient(hookedWindow, r) && r.bottom > 0 && r.right > 0)
        aspect = float(r.right) / float(r.bottom);
    const float tv = std::tan(fov * 3.14159265f / 360.f), th = tv * aspect;
    float best = 1e9f;
    for (int k = 0; k < 5; ++k) {
        const float sx = k == 0 ? 0 : ((k & 1) ? th : -th), sy = k == 0 ? 0 : ((k & 2) ? tv : -tv);
        float d[3];
        double n = 0;
        for (int i = 0; i < 3; i++) {
            d[i] = -pose[6 + i] + pose[i] * sx + pose[3 + i] * sy;
            n += double(d[i]) * d[i];
        }
        n = std::sqrt(n);
        if (!(n > 1e-6)) continue;
        for (float& v : d) v = float(v / n);
        const float length = std::fmax(16.f, 9.f * float(n));
        const float depthScale = float(1.0 / n);
        const float clearanceLimit =
            std::isfinite(maxClearance) && maxClearance > 0.f ? maxClearance * float(n) : length;
        const float probe = std::fmin(length, clearanceLimit);
        const int hit = levelBlocked(level, pose + 9, d, probe);
        if (hit < 0) return -1;
        if (hit == 0) {
            if (probe < length) best = std::fmin(best, maxClearance);
            continue;
        }
        float lo = 0.f, hi = probe;
        for (int i = 0; i < 6; i++) {
            const float mid = (lo + hi) * .5f;
            const int m = levelBlocked(level, pose + 9, d, mid);
            if (m < 0) return -1;
            if (m == 1)
                hi = mid;
            else
                lo = mid;
        }
        best = std::fmin(best, lo * depthScale);
    }
    return best;
}

static float viewClearance(const float* pose, float fov, float maxClearance = 0.f) {
    return fp::profile::invoke<fp::profile::Hook::viewClearance>(viewClearanceProfileBody, pose, fov, maxClearance);
}

static char heldPointAlongViewDistance(char hit, uintptr_t out, float distance) {
    const auto dir = reinterpret_cast<const float*>(out + field::pick::direction);
    const auto origin = reinterpret_cast<const float*>(out + field::pick::origin);
    const float length = dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2];
    if (!std::isfinite(length) || length < 0.5f || !std::isfinite(origin[0] + origin[1] + origin[2]))
        return 0;
    const float eye[3] = {eyeGlobal[0].load(), eyeGlobal[1].load(), eyeGlobal[2].load()};
    const bool freeCursor = !gameplayOwnsPointer();
    float t = -1.f;
    if (hit && freeCursor) {
        const float reached = *reinterpret_cast<const float*>(out + field::pick::distance);
        if (std::isfinite(reached) && reached >= 1.f) t = holdReachClamp(origin, dir, reached, true);
    }
    if (t < 0.f) {
        t = fp::holdAlongRay(origin, dir, eye, freeCursor ? std::fmin(distance, 220.f) : distance);
        if (t < 0.f) return 0;
        t = holdReachClamp(origin, dir, t, freeCursor);
        const float reached = *reinterpret_cast<const float*>(out + field::pick::distance);
        if (hit && (!std::isfinite(reached) || reached < 0.f)) return 0;
        if (hit) t = std::fmin(t, reached);
    }
    const uintptr_t level = levelGrid();
    if (level) {
        if (!levelRay || !levelRay2) return 0;
        const int initial = levelBlocked(level, origin, dir, t);
        if (initial < 0) return 0;
        t = levelClearAfterProbe(level, origin, dir, t, initial);
        if (levelBlocked(level, origin, dir, t) != 0) return 0;
    }
    if (!(t >= 1.f)) return 0;
    for (int i = 0; i < 3; i++) *reinterpret_cast<float*>(out + 8 + i * sizeof(float)) = origin[i] + dir[i] * t;
    *reinterpret_cast<float*>(out + field::pick::distance) = t;
    return 1;
}

static char heldPointAlongView(char hit, uintptr_t out) {
    return heldPointAlongViewDistance(hit, out, holdApplied.load());
}

static constexpr unsigned pickSkipBit = 0x4000000;
static unsigned walkScene(uintptr_t scene, uintptr_t* nodes, unsigned* parents, unsigned capacity);
// selfPickNodes: the nodes the mask set the skip bit on, which selfPickRestore clears again (selfPickSet of
// them). The player's walk has its own queue: the list a restore reads is never a walk's working space.
static uintptr_t selfPickNodes[1024], selfPickQueue[1024];
static unsigned selfPickParents[1024], selfPickSet = 0;
static bool onGameThread();

static bool selfPickWanted() {
    return InterlockedCompareExchange(&active, 0, 0) && !InterlockedCompareExchange(&stopping, 0, 0) &&
           viewMode.load() < 2 && onGameThread();
}

static uintptr_t heldPickNodes[256];
static unsigned heldPickParents[256];

static void maskSelfPickNode(uintptr_t node, bool treeReadable) {
    if (selfPickSet >= 1024 || (!treeReadable && !readable(node, 0x10))) return;
    auto flags = reinterpret_cast<unsigned*>(node + 8);
    if (!(*flags & pickSkipBit)) {
        *flags |= pickSkipBit;
        selfPickNodes[selfPickSet++] = node;
    }
}

static void selfPickMaskProfileBody(uintptr_t held = 0) {
    selfPickSet = 0;
    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
    const uintptr_t mesh = readable(root, 0x20) ? *reinterpret_cast<const uintptr_t*>(root + field::character::sceneNode) : 0;
    if (mesh) walkSceneVisit(mesh, selfPickQueue, selfPickParents, 1024, maskSelfPickNode);
    if (held) walkSceneVisit(held, heldPickNodes, heldPickParents, 256, maskSelfPickNode);
}

static void selfPickMask(uintptr_t held = 0) {
    return fp::profile::invoke<fp::profile::Hook::selfMask>(selfPickMaskProfileBody, held);
}

static void selfPickRestoreProfileBody() {
    MEMORY_BASIC_INFORMATION region{};
    for (unsigned i = 0; i < selfPickSet; ++i)
        if (readableRegionContains(region, selfPickNodes[i], 0x10) || readable(selfPickNodes[i], 0x10, region))
            *reinterpret_cast<unsigned*>(selfPickNodes[i] + 8) &= ~pickSkipBit;
    selfPickSet = 0;
}

static void selfPickRestore() {
    return fp::profile::invoke<fp::profile::Hook::selfRestore>(selfPickRestoreProfileBody);
}

static char pickPastSelf(PickRay pick, uintptr_t viewport, float x, float y, uintptr_t out,
                         uintptr_t held = 0) {
    if (!viewport || viewport != *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport)) ||
        !selfPickWanted() || selfPickSet)
        return pick == originalPickRay ? fp::profile::invoke<fp::profile::Hook::pickNative>(pick, viewport, x, y, out) : pick(viewport, x, y, out);
    char hit = 0;
    __try {
        selfPickMask(held);
        hit = pick == originalPickRay ? fp::profile::invoke<fp::profile::Hook::pickNative>(pick, viewport, x, y, out) : pick(viewport, x, y, out);
    } __finally {
        selfPickRestore();
    }
    return hit;
}
