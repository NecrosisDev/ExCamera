// The frame hook (wglSwapBuffers), the dispatch slots' install and rollback, third-person hiding and aim.
// Part of first_person.cpp (one translation unit): included there, in order.

using MeshQueue = void (*)(uintptr_t, int, unsigned short);
static MeshQueue originalMeshQueue = nullptr;
static std::atomic<unsigned> firstPersonHeadDrawsSkipped{0};

static inline bool shouldSkipPlayerHeadDraw(bool mainColorCall, bool ownFirstPerson,
                                     bool identityVerified, uintptr_t submission,
                                     uintptr_t headNode) {
    return mainColorCall && ownFirstPerson && identityVerified &&
           submission && submission == headNode;
}

static void meshQueueProfileBody(uintptr_t caller, uintptr_t node, int material, unsigned short flags) {
    const bool mainColorCall = caller == gameAt(fp::sig::mainMeshQueueReturn);
    if (mainColorCall && viewMode.load() == 0 && supersampleRenderScope.owned) {
        bool skip = false;
        __try {
            if (supersampleViewMatches()) {
                const uintptr_t root = supersampleRenderScope.root;
                MEMORY_BASIC_INFORMATION region{};
                if (readable(root, field::character::headPart + sizeof(uintptr_t), region)) {
                    const uintptr_t head = *reinterpret_cast<const uintptr_t*>(root + field::character::headPart);
                    if (readableRegionContains(region, head, field::bodyPart::meshNode + sizeof(uintptr_t)) ||
                        readable(head, field::bodyPart::meshNode + sizeof(uintptr_t))) {
                        const uintptr_t headNode = *reinterpret_cast<const uintptr_t*>(head + field::bodyPart::meshNode);
                        const bool headValid =
                            node == headNode &&
                            readable(headNode, field::sceneNode::bodyPart + sizeof(uintptr_t)) &&
                            *reinterpret_cast<const uintptr_t*>(headNode + field::sceneNode::bodyPart) == head &&
                            fp::bodyPartNumber(nodeName(headNode)) == 10;
                        skip = shouldSkipPlayerHeadDraw(true, true, headValid, node, headNode);
                    }
                }
            }
        } __except (countFaultAndHandle(&poseFaults)) {
            skip = false;
        }
        if (skip) {
            firstPersonHeadDrawsSkipped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
    fp::profile::invoke<fp::profile::Hook::meshNative>(originalMeshQueue, node, material, flags);
}

__declspec(noinline) static void meshQueue(uintptr_t node, int material, unsigned short flags) {
    const uintptr_t caller = (uintptr_t)_ReturnAddress();
    return fp::profile::invoke<fp::profile::Hook::meshQueue>(meshQueueProfileBody, caller, node, material, flags);
}

static bool ownedNativeSwap(HDC dc) {
    if (!dc || !base || !layout.rva[fp::sig::nativeSwapDC] ||
        !layout.rva[fp::sig::nativeRenderContext]) return false;
    __try {
        const uintptr_t dcSlot = gameAt(fp::sig::nativeSwapDC);
        const uintptr_t contextSlot = gameAt(fp::sig::nativeRenderContext);
        if (!readable(dcSlot, sizeof(HDC)) || !readable(contextSlot, sizeof(HGLRC))) return false;
        const HDC nativeDC = *reinterpret_cast<const HDC*>(dcSlot);
        const HGLRC nativeContext = *reinterpret_cast<const HGLRC*>(contextSlot);
        return nativeDC && nativeContext && dc == nativeDC &&
               cueCurrentDC() == nativeDC && cueCurrentContext() == nativeContext;
    } __except (countFaultAndHandle(&swapFaults)) {
        return false;
    }
}

// cameraLock is held by swapProfileBody, which releases it even when a fault unwinds past.
static void swapLocked(fp::CueSide& cueSideNow, LONG& cueX, LONG& cueY, float& cueFillNow, float& cueAlphaNow) {
    InterlockedExchange(&swapThread, LONG(GetCurrentThreadId()));
    if (attackCue.load(std::memory_order_relaxed) && InterlockedCompareExchange(&active, 0, 0) &&
        !InterlockedCompareExchange(&stopping, 0, 0) && InterlockedCompareExchange(&inputEnabled, 0, 0) &&
        !cursorBlocksPlay()) {
        AcquireSRWLockShared(&reticleLock);
        const bool drawn = reticleFrame == *reinterpret_cast<const volatile LONG*>(&swapCalls);
        cueX = reticleX;
        cueY = reticleY;
        ReleaseSRWLockShared(&reticleLock);
        if (drawn) {
            const int phase = cueArcPhase.load();
            cueAlphaNow = fp::windupShown(phase, cueArcFade.load(), cueArcPublished.load(), GetTickCount64());
            if (cueAlphaNow > 0) {
                cueSideNow = fp::cueSide(fp::CueSide(cueArcSide.load()), lastCamera[1]);
                cueFillNow = cueArcFill.load();
            }
        }
    }
    viewFeatures(savedCamera && InterlockedCompareExchange(&cameraReady, 0, 0) &&
                 InterlockedCompareExchange(&active, 0, 0) &&
                 !InterlockedCompareExchange(&stopping, 0, 0));
    if (!gameWindow() || *reinterpret_cast<const int*>(gameAt(fp::sig::uiOpenCount)) > 0) releaseInput();
    windowFreeStep();
    crouchFrame();
    InterlockedIncrement(&swapCalls);
    {   // A presented frame with no view-effects pass since the last one: the frame the player saw lacked the wound
        // pass, floor blood, finishing, occlusion and depth of field. Counted with the last reason given.
        static unsigned drawsAtLastSwap = 0;
        const unsigned draws = viewEffectsDraws.load(std::memory_order_relaxed);
        if (draws == drawsAtLastSwap && cameraReady && active) {
            viewEffectsMissedSwaps.fetch_add(1, std::memory_order_relaxed);
            const char* why = viewEffectsSkip.load(std::memory_order_relaxed);
            countViewSkip(viewMissedReasons, why && *why ? why : "no world pass reached the effects (no reason given)");
        }
        drawsAtLastSwap = draws;
    }
    if (savedCamera) {
        uintptr_t view = 0, camera = 0;
        currentCamera(view, camera);
        const uintptr_t viewport = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::mainViewport));
        if (viewport)
            pickCamera = *reinterpret_cast<const uintptr_t*>(viewport + field::viewport::pickCamera) == savedCamera ? 1 : 0;
        if (checkSavedOwner(view, camera) &&
            (!InterlockedCompareExchange(&active, 0, 0) || InterlockedCompareExchange(&stopping, 0, 0))) {
            restoreOwnedCamera(view, camera);
            resetViewHistory();
        }
    }
    {
        uintptr_t view = 0, camera = 0;
        currentCamera(view, camera);
        updatePark(view, camera);
    }
}

static void devFrame();

static BOOL WINAPI swapProfileBody(HDC dc) {
    if (lightTrimPending.load(std::memory_order_relaxed)) {
        __try { restoreLightTrims(); } __except (countFaultAndHandle(&swapFaults)) {}
    }
    if (!ownedNativeSwap(dc)) return fp::profile::invoke<fp::profile::Hook::swapNative>(originalSwap, dc);
    devFrame();
    // Mod messages into the engine's log (state.inl modMessage), from the thread the game logs from.
    const LONG gameThread = InterlockedCompareExchange(&navThread, 0, 0);
    if (!gameThread || DWORD(gameThread) == GetCurrentThreadId()) deliverModMessages();
    fp::profile::engine.present(InterlockedCompareExchange(&cameraReady, 0, 0) && InterlockedCompareExchange(&active, 0, 0) ? unsigned(viewMode.load()) : 3u);
    fp::CueSide cueSideNow = fp::CueSide::none;
    LONG cueX = 0, cueY = 0;
    float cueFillNow = 0, cueAlphaNow = 0;
    fp::profile::invoke<fp::profile::Hook::cameraLock>(AcquireSRWLockExclusive, &cameraLock);
    __try {
        __try {
            swapLocked(cueSideNow, cueX, cueY, cueFillNow, cueAlphaNow);
        } __finally {
            ReleaseSRWLockExclusive(&cameraLock);
        }
    } __except (countFaultAndContinue(&swapFaults)) {
    }
    heldDoorStep();
    presentCue(cueSideNow, cueX, cueY, cueFillNow, cueAlphaNow);
    presentThreats();
    stereoBeforePresent();
    return fp::profile::invoke<fp::profile::Hook::swapNative>(originalSwap, dc);
}

static BOOL WINAPI swap(HDC dc) {
    return fp::profile::invoke<fp::profile::Hook::swap>(swapProfileBody, dc);
}

static SRWLOCK replaceLock = SRWLOCK_INIT;

static bool replace(uintptr_t address, void* expected, void* value) {
    AcquireSRWLockExclusive(&replaceLock);
    MEMORY_BASIC_INFORMATION mbi{};
    constexpr DWORD execMask = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    const DWORD writable =
        VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof mbi) == sizeof mbi &&
                (mbi.Protect & execMask)
            ? PAGE_EXECUTE_READWRITE
            : PAGE_READWRITE;
    DWORD old = 0, tmp = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(address), 8, writable, &old)) {
        ReleaseSRWLockExclusive(&replaceLock);
        return false;
    }
    if ((old & execMask) && writable != PAGE_EXECUTE_READWRITE)
        VirtualProtect(reinterpret_cast<void*>(address), 8, PAGE_EXECUTE_READWRITE, &tmp);
    const bool ok =
        InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(address), value, expected) == expected;
    if (!VirtualProtect(reinterpret_cast<void*>(address), 8, old, &tmp)) InterlockedExchange(&protectionFailure, 1);
    ReleaseSRWLockExclusive(&replaceLock);
    return ok;
}

static MH_STATUS(WINAPI* nativeDisableHook)(LPVOID) = MH_DisableHook;
static BOOL(WINAPI* nativeHookRecoveryPending)() = MH_HasPendingRecovery;
static MH_STATUS(WINAPI* recoverNativeHookState)() = MH_Recover;
static void(WINAPI* hookRecoveryWait)(DWORD) = Sleep;

static void awaitNativeHookRecovery() {
    while (nativeHookRecoveryPending()) {
        recoverNativeHookState();
        if (nativeHookRecoveryPending()) hookRecoveryWait(100);
    }
}

static MH_STATUS disableNativeHooks() {
    awaitNativeHookRecovery();
    disableStereoHooks(); // XR publication stops before the all-hooks transaction
    MH_STATUS status = nativeDisableHook(MH_ALL_HOOKS);
    if (nativeHookRecoveryPending()) {
        awaitNativeHookRecovery();
        status = nativeDisableHook(MH_ALL_HOOKS);
        awaitNativeHookRecovery();
    }
    bladeSinksEndAll(); // no commit hook runs from here on to end an open stab sink (blade.inl)
    if (status != MH_ERROR_CONFLICT) return status;
    bool seen[fp::sig::targetCount]{};
    const char* changed = "unknown";
    for (const auto& s : fp::sig::signatures) {
        if (!s.hook || seen[s.target] || !layout.rva[s.target]) continue;
        seen[s.target] = true;
        if (nativeDisableHook(reinterpret_cast<void*>(gameAt(s.target))) == MH_ERROR_CONFLICT)
            changed = fp::sig::targetNames[s.target];
        awaitNativeHookRecovery();
    }
    for (const char* name : {"wglSwapBuffers", "wglMakeCurrent", "wglDeleteContext"}) {
        const auto entry = GetProcAddress(GetModuleHandleW(L"opengl32.dll"), name);
        if (entry && nativeDisableHook(reinterpret_cast<void*>(entry)) == MH_ERROR_CONFLICT) changed = name;
        awaitNativeHookRecovery();
    }
    snprintf(faultDetail, sizeof faultDetail,
             "native hook entry changed (%s); replacement code and retained trampolines kept; restart required",
             changed);
    return status;
}

static bool hooksDrained() {
    return InterlockedCompareExchange(&renderScopesInFlight, 0, 0) == 0 && stereoDrained();
}

static bool awaitHooksDrained(DWORD timeout = 500) {
    const ULONGLONG start = GetTickCount64();
    while (!hooksDrained()) {
        if (GetTickCount64() - start >= timeout) return false;
        hookRecoveryWait(5);
    }
    return true;
}

static void uninitializeNativeHooks() {
    nativeSettingsBeforeStop();
    disableNativeHooks();
    awaitNativeHookRecovery();
    const bool drained =
        awaitNativeSettings(500) && awaitPoseBuilders() && awaitHooksDrained() && awaitCueRetirement();
    if (drained && !nativeHookRecoveryPending()) {
        MH_Uninitialize();
        awaitNativeHookRecovery();
    }
}

static bool rollbackDispatch(bool installedNav, bool installedPoint, bool installedBehavior) {
    bool ok = true;
    if (installedNav) ok = replace(gameAt(fp::sig::navSlot), reinterpret_cast<void*>(nav), reinterpret_cast<void*>(originalNav)) && ok;
    if (installedPoint) ok = replace(gameAt(fp::sig::pointSlot), reinterpret_cast<void*>(point), reinterpret_cast<void*>(originalPoint)) && ok;
    if (installedBehavior)
        ok = replace(gameAt(fp::sig::behaviorSlot), reinterpret_cast<void*>(behavior), reinterpret_cast<void*>(originalBehavior)) && ok;
    nativeSettingsBeforeStop();
    if (!awaitCueRetirement()) return false;
    const bool unhooked = disableNativeHooks() == MH_OK;
    awaitNativeHookRecovery();
    const bool settingsReturned = awaitNativeSettings(500);
    const bool posesReturned = awaitPoseBuilders();
    const bool scopesReturned = awaitHooksDrained();
    const bool cuesReturned = awaitCueRetirement();
    return unhooked && settingsReturned && posesReturned && scopesReturned && cuesReturned && ok &&
           !InterlockedCompareExchange(&protectionFailure, 0, 0);
}

static void normalize(float* v) {
    float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (!std::isfinite(n) || n < 1.e-6f) {
        v[0] = v[1] = 0;
        v[2] = 1;
        return;
    }
    for (int i = 0; i < 3; i++) v[i] /= n;
}

static bool tpAncestry(uintptr_t node, uintptr_t world, uintptr_t* ancestors, unsigned& count) {
    count = 0;
    for (uintptr_t at = node; at && at != world; at = *reinterpret_cast<const uintptr_t*>(at + field::sceneNode::parent)) {
        if (count == 64 || !readable(at, field::sceneNode::parent + sizeof(uintptr_t))) return false;
        for (unsigned i = 0; i < count; ++i)
            if (ancestors[i] == at) return false;
        ancestors[count++] = at;
    }
    return count != 0;
}

struct TpCharacterCache {
    LONG frame = 0;
    uintptr_t world = 0, roster = 0, entries = 0, root = 0, playerMesh = 0;
    int characters = -1;
    bool valid = false, playerListed = false;
    uintptr_t snapshot[256]{};
    uintptr_t meshes[256]{};
};

// What a hit between the third-person camera and the player is: 0 pulls the camera in; 2 is ignored (the player's
// own tree, or a loose item).
static int tpHideCandidateProfileBody(uintptr_t hitNode, uintptr_t root) {
    const uintptr_t world = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::world));
    if (!readable(root, field::character::sceneNode + sizeof(uintptr_t))) return 0;
    const uintptr_t playerMesh = *reinterpret_cast<const uintptr_t*>(root + field::character::sceneNode);
    uintptr_t ancestors[64];
    unsigned count = 0;
    if (!playerMesh || !tpAncestry(hitNode, world, ancestors, count)) return 0;
    for (unsigned i = 0; i < count; ++i)
        if (ancestors[i] == playerMesh) return 2;
    if (!readable(world, field::worldObject::characters + sizeof(uintptr_t))) return 0;
    const uintptr_t roster = *reinterpret_cast<const uintptr_t*>(world + field::worldObject::characters);
    if (!readable(roster, field::list::items + sizeof(uintptr_t))) return 0;
    const int characters = *reinterpret_cast<const int*>(roster + field::list::count);
    const uintptr_t entries = *reinterpret_cast<const uintptr_t*>(roster + field::list::items);
    if (characters < 0 || characters > 4096 ||
        (characters && !readable(entries, size_t(characters) * sizeof(uintptr_t)))) return 0;

    bool loose = false;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned flags = *reinterpret_cast<const unsigned*>(ancestors[i] + 8);
        if ((flags & 0x7000) == 0x4000) loose = true;
    }
    if (!loose) return 0;

    const LONG frame = *reinterpret_cast<const volatile LONG*>(&swapCalls);
    thread_local TpCharacterCache cache;
    if (frame > 0 && characters <= 256) {
        const size_t listBytes = size_t(characters) * sizeof(uintptr_t);
        const bool sameList =
            cache.frame == frame && cache.world == world && cache.roster == roster && cache.entries == entries &&
            cache.characters == characters && cache.root == root && cache.playerMesh == playerMesh &&
            (!listBytes || std::memcmp(cache.snapshot, reinterpret_cast<const void*>(entries), listBytes) == 0);
        if (!sameList) {
            cache.frame = frame;
            cache.world = world;
            cache.roster = roster;
            cache.entries = entries;
            cache.root = root;
            cache.playerMesh = playerMesh;
            cache.characters = characters;
            cache.valid = true;
            cache.playerListed = false;
            if (listBytes) std::memcpy(cache.snapshot, reinterpret_cast<const void*>(entries), listBytes);
            for (int i = 0; i < characters; ++i) {
                const uintptr_t character = cache.snapshot[i];
                if (!readable(character, field::character::sceneNode + sizeof(uintptr_t))) {
                    cache.valid = false;
                    break;
                }
                const uintptr_t mesh = *reinterpret_cast<const uintptr_t*>(character + field::character::sceneNode);
                if (!mesh || mesh == world || !readable(mesh, field::sceneNode::parent + sizeof(uintptr_t))) {
                    cache.valid = false;
                    break;
                }
                cache.meshes[i] = mesh;
                if (character == root && mesh == playerMesh) cache.playerListed = true;
            }
        }
        if (cache.frame == frame) {
            if (!cache.valid || !cache.playerListed) return 0;
            for (int i = 0; i < characters; ++i) {
                const uintptr_t mesh = cache.meshes[i];
                for (unsigned j = 0; j < count; ++j)
                    if (ancestors[j] == mesh) return 0;
            }
            return 2;
        }
    }

    bool playerListed = false;
    for (int i = 0; i < characters; ++i) {
        const uintptr_t character = *reinterpret_cast<const uintptr_t*>(entries + size_t(i) * sizeof(uintptr_t));
        if (!readable(character, field::character::sceneNode + sizeof(uintptr_t))) return 0;
        const uintptr_t mesh = *reinterpret_cast<const uintptr_t*>(character + field::character::sceneNode);
        if (!mesh || mesh == world || !readable(mesh, field::sceneNode::parent + sizeof(uintptr_t))) return 0;
        if (character == root && mesh == playerMesh) playerListed = true;
        for (unsigned j = 0; j < count; ++j)
            if (ancestors[j] == mesh) return 0;
    }
    if (!playerListed) return 0;
    return 2;
}

static int tpHideCandidate(uintptr_t hitNode, uintptr_t root) {
    return fp::profile::invoke<fp::profile::Hook::tpHide>(tpHideCandidateProfileBody, hitNode, root);
}

static bool sceneNodeWorldOrigin(uintptr_t node, float* point) {
    if (!readable(node, field::sceneNode::sector + sizeof(uintptr_t))) return false;
    const uintptr_t sector = *reinterpret_cast<const uintptr_t*>(node + field::sceneNode::sector);
    if (!readable(sector, field::sector::origin + 3 * sizeof(float))) return false;
    for (unsigned k = 0; k < 3; ++k) {
        point[k] = *reinterpret_cast<const float*>(node + field::sceneNode::transformOrigin + k * sizeof(float)) +
                   *reinterpret_cast<const float*>(sector + field::sector::origin + k * sizeof(float));
        if (!std::isfinite(point[k])) return false;
    }
    return true;
}

static void thirdPersonAimProfileBody(uintptr_t camera, const float* pose, const float* eye, uintptr_t scene,
                               const TpAimRequest& request) {
    if (trackingEnabled.load() || trackingPresented) {
        AcquireSRWLockExclusive(&aimLock);
        tpAimSet = false;
        ReleaseSRWLockExclusive(&aimLock);
        return;
    }
    auto discard = [&]() {
        AcquireSRWLockExclusive(&aimLock);
        if (sameTpAimRequest(tpAimSample, request)) tpAimSet = false;
        ReleaseSRWLockExclusive(&aimLock);
    };
    const uintptr_t viewport = pickViewportForCamera(camera);
    const HWND window = hookedWindow.load(std::memory_order_acquire);
    RECT client{};
    if (!viewport || !originalPickRay || !request.valid || request.sector != scene || !window ||
        !GetClientRect(window, &client) || client.right != request.width ||
        client.bottom != request.height || *reinterpret_cast<const int*>(viewport + field::viewport::width) != request.width ||
        *reinterpret_cast<const int*>(viewport + field::viewport::height) != request.height ||
        *reinterpret_cast<const float*>(camera + field::camera::fov) != request.fov)
        return discard();
    AcquireSRWLockShared(&aimLock);
    const bool current = tpAimRequestCurrent(request);
    ReleaseSRWLockShared(&aimLock);
    if (!current) return discard();
    const float x = float(request.width) * .5f + request.x, y = float(request.height) * .5f + request.y;
    alignas(8) unsigned char hit[0x40]{};
    bool got = false;
    __try {
        got = ownedPickRay(viewport, x, y, reinterpret_cast<uintptr_t>(hit)) != 0;
    } __except (countFaultAndHandle(&cameraFaults)) {
        return discard();
    }
    const float* fwd = reinterpret_cast<const float*>(hit + field::pick::direction);
    const float* from = reinterpret_cast<const float*>(hit + field::pick::origin);
    const float length2 = fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2];
    if (!std::isfinite(length2) || std::fabs(length2 - 1.f) >= .01f || !finiteAimVector(from))
        return discard();
    float t = 1000.f;
    const float h = *reinterpret_cast<const float*>(hit + field::pick::distance);
    if (got && std::isfinite(h) && h > 0.f && h < t) {
        float s = 0;
        for (int i = 0; i < 3; ++i) {
            const float p = from[i] + fwd[i] * h - eye[i];
            s += p * p;
        }
        if (s > 70.f * 70.f) t = h;
    }
    if (const uintptr_t level = levelGrid(); level && levelRay && levelRay2)
        t = std::fmin(t, levelClear(level, from, fwd, t) + 8.f);
    const float cameraForward[3] = {-pose[6], -pose[7], -pose[8]};
    float along = 0.f, rayForward = 0.f;
    for (int i = 0; i < 3; ++i) {
        along += (eye[i] - from[i]) * cameraForward[i];
        rayForward += fwd[i] * cameraForward[i];
    }
    if (rayForward > 0.01f) t = std::fmax(t, (along + 20.f) / rayForward);
    float local[3];
    for (int i = 0; i < 3; ++i)
        local[i] = from[i] + fwd[i] * t - *reinterpret_cast<const float*>(scene + field::sector::origin + i * 4);
    bool ok = true;
    for (float v : local)
        if (!std::isfinite(v)) ok = false;
    RECT after{};
    ok = ok && pickViewportForCamera(camera) == viewport &&
         *reinterpret_cast<const int*>(viewport + field::viewport::width) == request.width &&
         *reinterpret_cast<const int*>(viewport + field::viewport::height) == request.height &&
         GetClientRect(window, &after) && after.right == request.width &&
         after.bottom == request.height && *reinterpret_cast<const float*>(camera + field::camera::fov) == request.fov;
    AcquireSRWLockExclusive(&aimLock);
    if (ok && tpAimRequestCurrent(request)) {
        std::memcpy(tpAimLocal, local, 12);
        tpAimSample = request;
        tpAimSet = true;
    } else if (sameTpAimRequest(tpAimSample, request))
        tpAimSet = false;
    ReleaseSRWLockExclusive(&aimLock);
}

static void thirdPersonAim(uintptr_t camera, const float* pose, const float* eye, uintptr_t scene,
                           const TpAimRequest& request) {
    return fp::profile::invoke<fp::profile::Hook::tpAim>(thirdPersonAimProfileBody, camera, pose, eye, scene, request);
}