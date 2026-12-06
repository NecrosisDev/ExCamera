// The aim update: one call a game tick turns the mouse into the view angles and the aim point in the oval.
// With the cursor shown the pointer is free on the whole screen and a push into the screen's edge band turns the view.
// Included by input.inl. The rule for a shown cursor (Cursor Look) is in src/shown_cursor.h.
static thread_local bool updateAimLocked = false; // behavior() releases aimLock if a fault unwinds updateAim
static fp::ShownCursor shownCursor;                // aim thread: the pointer's place while the cursor shows

static void updateAim(uintptr_t behavior) {
    if (!controls(behavior)) {
        clearPointerClipCache(false);
        releaseInput();
        inputClock = ~0u;
        shownCursor = {};
        return;
    }
    // Past the gate the only reason that can free the cursor is the shown cursor (Cursor Look). The mod keeps the
    // aim, the keys and its features there, as with the cursor hidden; only the pointer's place is the system's.
    const bool freeCursor = cursorFreeNow() != 0;
    InterlockedExchange(&inputEnabled, 1);
    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(behavior + field::behaviour::character);
    const unsigned clock = *reinterpret_cast<const unsigned*>(gameAt(fp::sig::gameClock));
    if (clock == inputClock) return;
    float dt = inputClock == ~0u ? 0.016f : float(clock - inputClock) * .001f;
    if (dt > 0.1f) dt = 0.1f;
    inputClock = clock;
    const uintptr_t head = *reinterpret_cast<const uintptr_t*>(root + field::character::headPart);
    if (!head) {
        clearPointerClipCache(false);
        releaseInput();
        return;
    }
    HWND w = gameWindow();
    RECT rect{}, screenClip{};
    POINT cursor{}, center{};
    if (!w || !cachedWindowClient(w, rect, &screenClip, &center) || !GetCursorPos(&cursor)) {
        clearPointerClipCache(false);
        releaseInput();
        return;
    }
    if (!MonitorFromPoint(center, MONITOR_DEFAULTTONULL)) {
        clearPointerClipCache(false);
        releaseInput();
        return;
    }
    const float manipulationGain = heldAimGain(root, float(rect.right), float(rect.bottom));
    AcquireSRWLockExclusive(&aimLock);
    updateAimLocked = true;
    auto physical = reinterpret_cast<float*>(head + field::bodyPart::pose);
    auto anchor = reinterpret_cast<float*>(root + field::character::position);
    if (!aim.valid || aim.root != root || aim.head != head) {
        const bool entry = aim.entryPending && aim.root == root && aim.head == head;
        const float entryYaw = aim.entryYaw;
        InterlockedExchange(&mouseCaptured, 0);
        InterlockedExchange(&captureResized, 0);
        tpAimRequest.valid = false;
        tpAimSet = false;
        aim = {};
        aim.root = root;
        aim.head = head;
        const auto direction = reinterpret_cast<const float*>(root + field::character::facing);
        const fp::AimSeed seed = fp::aimSeed(
            entry, entryYaw, viewRoot.load() == root && InterlockedCompareExchange(&cameraReady, 0, 0) != 0,
            viewYaw.load(), viewPitch.load(), std::atan2(direction[0], direction[2]), 1.15f);
        aim.yaw = aim.targetYaw = seed.yaw;
        aim.pitch = aim.targetPitch = seed.pitch;
        fp::eyePoint(physical, aim.origin, float(eyeSetback.load()));
        for (int a = 0; a < 3; a++) aim.anchor[a] = anchor[a];
    }

    static uintptr_t boxRoot = 0, boxHead = 0;
    static int boxMode = -1, previousBoxX = -1, previousBoxY = -1;
    static LONG previousBoxWidth = -1, previousBoxHeight = -1;
    if (boxRoot != root || boxHead != head) {
        boxRoot = root;
        boxHead = head;
        boxMode = -1;
        previousBoxX = -1;
        previousBoxY = -1;
        previousBoxWidth = -1;
        previousBoxHeight = -1;
        tpAimBox = fp::AimBox{};
    }
    const int mode = viewMode.load();
    const bool combat = *reinterpret_cast<const unsigned char*>(root + field::character::combatStance) != 0;
    const unsigned generation = inputOwner.generation(), policy = inputOwner.policyRevision();
    if (aim.swingView != mode || aim.swingCombat != combat || aim.swingGeneration != generation ||
        aim.swingPolicy != policy) {
        aim.swing = {};
        aim.swingView = mode;
        aim.swingCombat = combat;
        aim.swingGeneration = generation;
        aim.swingPolicy = policy;
    }
    const bool freeAim = mode == 0 || (mode == 1 && tpCombatAimFree.load());
    const int boxX = mode == 0 ? fpDeadzoneX.load() : tpDeadzoneX.load(),
              boxY = mode == 0 ? fpDeadzoneY.load() : tpDeadzoneY.load();
    const float boxHalfWidth = float(rect.right) * float(boxX) * 0.01f,
                boxHalfHeight = float(rect.bottom) * float(boxY) * 0.01f;
    // A window move or resize dropped the capture only to take it again below: the aim stays, held to the new
    // oval. Any other frame without the capture (focus, free cursor, a window open) starts from the centre.
    const bool resized = InterlockedExchange(&captureResized, 0) != 0 && !freeCursor;
    // With the cursor shown, fp::shownCursorStep sets the aim point from the pointer on each frame (below).
    switch (fp::aimBoxFrame(freeAim || freeCursor, boxMode == mode,
                            freeCursor || InterlockedCompareExchange(&mouseCaptured, 0, 0) != 0, resized,
                            boxX != previousBoxX || boxY != previousBoxY || rect.right != previousBoxWidth ||
                                rect.bottom != previousBoxHeight)) {
    case fp::AimBoxFrame::reset: tpAimBox = fp::AimBox{}; break;
    case fp::AimBoxFrame::clamp: fp::aimBoxClamp(tpAimBox, boxHalfWidth, boxHalfHeight); break;
    case fp::AimBoxFrame::keep: break;
    }
    previousBoxWidth = rect.right;
    previousBoxHeight = rect.bottom;
    if (boxMode != mode) tpAimSet = false;
    boxMode = mode;
    previousBoxX = boxX;
    previousBoxY = boxY;
    const bool clipConsistent = pointerClipMatches(w, screenClip);
    float totalYawStep = trackedTurnTake(); // a VR turn is a mouse turn
    static long freeRotateX = 0, freeRotateY = 0;
    bool restoreFreeRotateAnchor = false;
    // An item turned with the cursor shown keeps the pointer in its place (the branch at the end).
    const bool freeRotateNow = freeCursor && heldRotating.load() && holdingItem();
    const bool shownPointer = freeCursor && !freeRotateNow;
    fp::ShownCursorStep shownStep;
    if (!shownPointer) shownCursor = {};
    if (shownPointer || (!freeCursor && InterlockedCompareExchange(&mouseCaptured, 0, 0))) {
        freeRotateAnchored = false;
        float dx = clipConsistent ? float(cursor.x - center.x) : 0.f,
              dy = clipConsistent ? float(cursor.y - center.y) : 0.f;
        // The cursor shows: the pointer is free on the screen. The whole mouse move goes to a swing and a held
        // object, as with the cursor hidden; only the part that went into the screen's edge band turns the view.
        if (shownPointer) {
            const long band = fp::shownEdgeBand(rect.bottom);
            shownStep = fp::shownCursorStep(shownCursor, tpAimBox, cursor.x, cursor.y, center.x, center.y,
                                            fp::shownCursorLimit(rect.right, band),
                                            fp::shownCursorLimit(rect.bottom, band), boxHalfWidth, boxHalfHeight);
            dx = shownStep.moveX;
            dy = shownStep.moveY;
        } else if (InterlockedCompareExchange(&rawRegistered, 0, 0)) {
            long rx = 0, ry = 0;
            AcquireSRWLockExclusive(&rawLock);
            const bool relative = InterlockedCompareExchange(&rawRegistered, 0, 0) && rawLook.take(rx, ry);
            ReleaseSRWLockExclusive(&rawLock);
            if (relative) {
                dx = float(rx);
                dy = float(ry);
            }
        }
        const bool turningItem = heldRotating.load();
        if (turningItem) {
            addTo(heldTurnX, float(dx));
            addTo(heldTurnY, float(dy));
            dx = dy = 0;
        }
        worldPointerMotion(dx, dy);
        if (combat) aim.swing.move(dx, dy, float(rect.right));
        if (shownPointer) {
            dx = turningItem ? 0.f : shownStep.turnX;
            dy = turningItem ? 0.f : shownStep.turnY;
        }
        dx *= manipulationGain;
        dy *= manipulationGain;
        if (freeAim && !shownPointer) {
            fp::aimBoxMove(tpAimBox, dx, dy, boxHalfWidth, boxHalfHeight, aimEdgeSoftness.load());
        }
        float yawStep = -float(dx) * sensitivity,
              pitchStep = -float(dy) * sensitivity * (invertY ? -1.f : 1.f);
        if (mode == 0) {
            float headYaw = 0, headPitch = 0;
            if (headFacing(root, headYaw, headPitch)) {
                const int s = flickCatchup.load();
                yawStep *= fp::flickGain(fp::wrapAnglePi(aim.targetYaw - headYaw), yawStep, s);
                pitchStep *= fp::flickGain(aim.targetPitch - headPitch, pitchStep, s);
            }
        }
        totalYawStep += yawStep;
        aim.targetPitch += pitchStep;
    } else {
        bool anchored = freeRotateAnchored.load();
        long rx = 0, ry = 0;
        bool relative = false;
        if (freeRotateNow && InterlockedCompareExchange(&rawRegistered, 0, 0)) {
            AcquireSRWLockExclusive(&rawLock);
            if (!anchored) rawLook.reset();
            else relative = InterlockedCompareExchange(&rawRegistered, 0, 0) && rawLook.take(rx, ry);
            ReleaseSRWLockExclusive(&rawLock);
        }
        float fdx = 0.f, fdy = 0.f;
        restoreFreeRotateAnchor = fp::stepFreeCursorRotateDelta(
            freeRotateNow, cursor.x, cursor.y, relative, rx, ry, anchored, freeRotateX, freeRotateY, fdx, fdy);
        freeRotateAnchored = anchored;
        if (fdx != 0.f || fdy != 0.f) {
            addTo(heldTurnX, fdx);
            addTo(heldTurnY, fdy);
        }
    }
    const bool tpMoving = mode == 1 && !combat &&
                          (*reinterpret_cast<const unsigned char*>(root + field::character::walking) != 0 ||
                           (*reinterpret_cast<const unsigned*>(gameAt(fp::sig::keyWord)) & movementBits) != 0);
    if (combat || tpMoving) aim.cameraTurned = false;
    else if (std::fabs(totalYawStep) > 1e-4f) aim.cameraTurned = true;
    fp::stepCoupledYaw(aim.bodyYaw, aim.bodyYawValid, aim.coupledMode, mode,
                       *reinterpret_cast<const float*>(root + field::character::bodyHeading), aim.targetYaw, aim.yaw,
                       totalYawStep, combat, tpMoving, dt);
    if (aim.targetPitch > 1.15f) aim.targetPitch = 1.15f;
    if (aim.targetPitch < -1.15f) aim.targetPitch = -1.15f;
    aim.pitch = combat ? aim.targetPitch : fp::approachAngle(aim.pitch, aim.targetPitch, dt);

    const bool recenterNow = recenterClicks.exchange(0) != 0;
    const float aimFov = viewFovNow(mode); // one value for the recentre, the cursor ray and the third-person pick
    if (freeAim && InterlockedCompareExchange(&mouseCaptured, 0, 0) && !heldRotating.load() &&
        fp::aimRecenterAllowed(recenterNow, freeCursor)) {
        float centeredYaw = aim.yaw, centeredPitch = aim.pitch;
        if (fp::recenterAimOnCursor(tpAimBox, centeredYaw, centeredPitch,
                                    float(rect.right), float(rect.bottom), aimFov, dt, recenterNow)) {
            const float dyaw = fp::wrapAnglePi(centeredYaw - aim.yaw);
            aim.yaw += dyaw;
            aim.targetYaw = aim.yaw;
            if (!combat && !tpMoving && std::fabs(dyaw) > 1e-4f) aim.cameraTurned = true;
            aim.pitch = aim.targetPitch = centeredPitch;
        }
    }
    tpAimX = tpAimBox.x;
    tpAimY = tpAimBox.y;
    tpAimFree = freeAim;
    float orientation[12]{}, direction[3];
    fp::basis(aim.yaw, aim.pitch, orientation);
    fp::cursorRay(orientation, freeAim ? tpAimBox.x : 0.f, freeAim ? tpAimBox.y : 0.f, float(rect.bottom),
                  aimFov, direction);
    aim.rayYaw = fp::cursorHeading(orientation, direction);
    aim.rayValid = true;
    fp::eyePoint(physical, aim.origin, float(eyeSetback.load()));
    for (int a = 0; a < 3; a++) {
        aim.anchor[a] = anchor[a];
        aim.point[a] = aim.origin[a] + direction[a] * 1000.f;
    }
    TpAimRequest request;
    request.root = root;
    request.head = head;
    request.sector = mode == 1 ? tpAimSector(head) : 0;
    request.worldScene = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::currentScene));
    request.generation = inputOwner.generation();
    request.policy = inputOwner.policyRevision();
    request.yaw = aim.yaw;
    request.pitch = aim.pitch;
    request.x = freeAim ? tpAimBox.x : 0.f;
    request.y = freeAim ? tpAimBox.y : 0.f;
    request.fov = aimFov;
    request.width = rect.right;
    request.height = rect.bottom;
    request.free = freeAim;
    request.valid = mode == 1 && request.sector && request.worldScene && request.width > 40 &&
                    request.height > 40 && std::isfinite(request.yaw) && std::isfinite(request.pitch) &&
                    std::isfinite(request.x) && std::isfinite(request.y) && std::isfinite(request.fov) &&
                    request.fov > 1.f && request.fov < 170.f;
    request.sequence = tpAimRequest.sequence + (sameTpAimGeometry(request, tpAimRequest) ? 0 : 1);
    tpAimRequest = request;
    if (tpAimSet && sameTpAimRequest(tpAimSample, request))
        std::memcpy(aim.point, tpAimLocal, 12);
    else
        tpAimSet = false;
    aim.attentionStamp = {root, head, request.worldScene, mode, generation, policy};
    aim.valid = true;
    ++aim.revision;
    updateAimLocked = false;
    ReleaseSRWLockExclusive(&aimLock);
    syncPointerCapture(w, screenClip, center, !freeCursor);
    if (restoreFreeRotateAnchor) SetCursorPos(int(freeRotateX), int(freeRotateY));
    // The one write of the shown pointer's place: only when the pointer went into the screen's edge band.
    if (shownPointer && shownStep.write) SetCursorPos(int(shownStep.x), int(shownStep.y));
    ++controlCalls;
}
