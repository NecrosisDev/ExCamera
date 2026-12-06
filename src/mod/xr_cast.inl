#include "../xr/cast_input.h"

// Exact 0.9.5.2g witnesses from docs/VR-THAUMATURGY-AUDIT.md. The interaction
// poll runs the native edge consumer, including its menu gates and deferred cast.
static constexpr uintptr_t interactionPollRva = 0x121AF0;
static constexpr uintptr_t interactionOwnerRva = 0x4EFD70;
static constexpr uintptr_t powerActionsRva = 0x4EFD50;
static constexpr unsigned usePowerBit = 0x1000;
using TrackedInteractionPoll = char (*)(uintptr_t, uintptr_t);
static TrackedInteractionPoll originalTrackedInteractionPoll = nullptr;
static bool trackedCastAvailable = false;
static std::atomic<unsigned> trackedCastRequests{0};

static constexpr uintptr_t barricadeRva = 0x249420;
static constexpr uintptr_t spellViewportRva = 0x4EFC90;
static constexpr uintptr_t nativeFrameClockRva = 0x4997C0;
using TrackedBarricade = int (*)(uintptr_t, uintptr_t);
static TrackedBarricade originalTrackedBarricade = nullptr;
static bool trackedBarricadeAvailable = false;
static std::atomic<unsigned> trackedBarricadeRays{0}, trackedBarricadePlacements{0};
static std::atomic<unsigned> trackedBarricadeLastRay{0}, trackedBarricadeLastPlacement{0};
static constexpr uintptr_t sceneInsertRva = 0x5A420;
using SceneInsert = void (*)(uintptr_t, const uintptr_t*, int);
static SceneInsert originalBarricadeSceneInsert = nullptr;
static bool trackedBarricadePlacementAvailable = false;
struct TrackedCastAim {
    uintptr_t owner = 0, root = 0, scene = 0, viewport = 0;
    uint64_t stream = 0, epoch = 0;
    unsigned generation = 0, side = 0;
    xd::NativePose pose{};
    unsigned request = 0;
};
struct TrackedCastRetry {
    TrackedCastAim aim{};
    int slot = 0;
    unsigned deadline = 0;
};
static thread_local TrackedCastAim castAim;
static thread_local TrackedCastRetry castRetry;
static thread_local bool inTrackedBarricade = false, castSawBarricade = false;

static bool trackedCastScreenRay(uintptr_t caller, uintptr_t viewport, float* output) {
    if (!inTrackedBarricade || !castAim.viewport || viewport != castAim.viewport ||
        viewport != *reinterpret_cast<const uintptr_t*>(base + spellViewportRva) ||
        (caller != base + 0x8F7EB && caller != base + 0x8FC25) ||
        !readable(viewport, field::viewport::pickCamera + sizeof(uintptr_t))) return false;
    const auto camera = *reinterpret_cast<const uintptr_t*>(viewport + field::viewport::pickCamera);
    if (!readable(camera, field::camera::pose + 48)) return false;
    const auto* pose = reinterpret_cast<const float*>(camera + field::camera::pose);
    float delta[3], direction[3];
    for (unsigned i = 0; i < 3; ++i) {
        delta[i] = castAim.pose[9 + i] - pose[9 + i];
        direction[i] = -castAim.pose[6 + i];
    }
    fp::worldToLocalDirection(pose, delta, output);
    fp::worldToLocalDirection(pose, direction, output + 3);
    ++trackedBarricadeRays;
    trackedBarricadeLastRay = castAim.request;
    return true;
}

static void trackedBarricadeSceneInsert(uintptr_t scene, const uintptr_t* entities, int last) {
    // Only the placement routine's call, never another scene insertion.
    const bool observe = inTrackedBarricade && castAim.request && last == 0 &&
        reinterpret_cast<uintptr_t>(_ReturnAddress()) == base + 0x23FA9F &&
        readable(reinterpret_cast<uintptr_t>(entities), sizeof(uintptr_t));
    const auto entity = observe ? *entities : 0;
    const bool expected = readable(entity, field::sceneNode::sector + sizeof(uintptr_t)) &&
        *reinterpret_cast<const uintptr_t*>(entity) == base + 0x33D1B8;
    const auto before = expected ? *reinterpret_cast<const uintptr_t*>(entity + field::sceneNode::sector) : 0;
    originalBarricadeSceneInsert(scene, entities, last);
    if (expected && readable(entity, field::sceneNode::sector + sizeof(uintptr_t)) &&
        *reinterpret_cast<const uintptr_t*>(entity) == base + 0x33D1B8) {
        const auto sector = *reinterpret_cast<const uintptr_t*>(entity + field::sceneNode::sector);
        if (sector && sector != before) {
            ++trackedBarricadePlacements;
            trackedBarricadeLastPlacement = castAim.request;
        }
    }
}

static int trackedBarricade(uintptr_t power, uintptr_t caster) {
    const bool previous = inTrackedBarricade;
    inTrackedBarricade = castAim.root == caster && castAim.viewport &&
        castAim.root == *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot)) &&
        castAim.scene == *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::currentScene));
    if (inTrackedBarricade) castSawBarricade = true;
    __try {
        return originalTrackedBarricade(power, caster);
    } __finally {
        inTrackedBarricade = previous;
    }
}

static bool trackedCastPressed(uintptr_t owner, TrackedCastAim& sampledAim) noexcept {
    static thread_local xd::CastButton edge;
    __try {
        const uintptr_t root = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
        TrackedDriveFrame frame{};
        const unsigned hand = trackedHands().off();
        const bool eligible = inputEnabled && gameWindow() && !uiOpen() &&
            trackedWristHighlight.load(std::memory_order_relaxed) < 0 &&
            owner && owner == *reinterpret_cast<const uintptr_t*>(base + interactionOwnerRva) &&
            readable(root, field::character::behaviour + sizeof(uintptr_t)) &&
            controls(*reinterpret_cast<const uintptr_t*>(root + field::character::behaviour)) &&
            trackedDriveRead(root, frame) && frame.bodySample.focused && frame.bodySample.hands[hand].tracked;
        if (!eligible) return edge.sample(0, 0, 0, 0, 0, false);
        if (trackedBarricadeAvailable && frame.aimValid[hand])
            sampledAim = {owner, root, frame.scene, *reinterpret_cast<const uintptr_t*>(base + spellViewportRva),
                   frame.stream, frame.epoch, frame.inputGeneration, hand, frame.aim[hand]};
        return edge.sample(owner, frame.stream, frame.epoch, frame.inputGeneration,
                           hand, frame.bodySample.hands[hand].usePower);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return edge.sample(0, 0, 0, 0, 0, false);
    }
}

static char trackedInteractionPoll(uintptr_t owner, uintptr_t event) {
    auto& actions = *reinterpret_cast<unsigned*>(base + powerActionsRva);
    TrackedCastAim sampledAim{};
    const bool pressed = trackedCastPressed(owner, sampledAim);
    if (!readable(owner, 0xA8)) return originalTrackedInteractionPoll(owner, event);
    const auto* pending = reinterpret_cast<const int*>(owner + 0xA0);
    const auto* deadline = reinterpret_cast<const unsigned*>(owner + 0xA4);
    const unsigned now = trackedBarricadeAvailable ? *reinterpret_cast<const unsigned*>(base + nativeFrameClockRva) : 0;
    const auto& frozen = castRetry.aim;
    const bool retry = sampledAim.viewport && sampledAim.owner == frozen.owner && sampledAim.root == frozen.root &&
        sampledAim.scene == frozen.scene && sampledAim.viewport == frozen.viewport && sampledAim.stream == frozen.stream &&
        sampledAim.epoch == frozen.epoch && sampledAim.generation == frozen.generation && sampledAim.side == frozen.side &&
        *pending > 0 && *pending == castRetry.slot && *deadline == castRetry.deadline &&
        now <= *deadline && !(actions & usePowerBit);
    if (!retry) castRetry = {};
    const bool inject = pressed && *pending <= 0 && !(actions & usePowerBit);
    if (!inject && !retry) return originalTrackedInteractionPoll(owner, event);

    const TrackedCastAim previous = castAim;
    const bool previousBarricade = castSawBarricade;
    castSawBarricade = false;
    castAim = retry ? frozen : sampledAim;
    if (inject) {
        actions |= usePowerBit;
        castAim.request = ++trackedCastRequests;
    }
    __try {
        return originalTrackedInteractionPoll(owner, event);
    } __finally {
        if (inject) actions &= ~usePowerBit;
        if (castSawBarricade && castAim.viewport &&
            *reinterpret_cast<const uintptr_t*>(base + interactionOwnerRva) == owner &&
            readable(owner, 0xA8) && *pending > 0 && *deadline >= now)
            castRetry = {castAim, *pending, *deadline};
        else castRetry = {};
        castAim = previous;
        castSawBarricade = previousBarricade;
    }
}

static void createTrackedCastHook() {
    constexpr unsigned char poll[] = {0x55, 0x48, 0x89, 0xE5, 0x48, 0x8D, 0x64, 0x24, 0xA0,
                                       0x48, 0x89, 0x5D, 0xC8, 0x48, 0x89, 0x4D, 0xF0};
    constexpr unsigned char pollCall[] = {0xE8, 0xDF, 0xFC, 0xFF, 0xFF};
    constexpr unsigned char dispatchCall[] = {0xE8, 0xDD, 0x69, 0x0B, 0x00};
    constexpr unsigned char consumeActions[] = {0x81, 0x25, 0x72, 0xE2, 0x3C, 0x00,
                                                 0x00, 0x00, 0xF0, 0x00};
    constexpr unsigned char consumer[] = {0x8B, 0x05, 0x09, 0xE4, 0x3C, 0x00, 0x25, 0x00,
                                           0x10, 0x00, 0x00, 0x76, 0x16, 0x8B, 0x83, 0xA8};
    const auto matches = [](uintptr_t rva, const unsigned char* bytes, size_t count) {
        return readable(base + rva, count) && std::memcmp(reinterpret_cast<const void*>(base + rva), bytes, count) == 0;
    };
    if (!verifiedBuild || !matches(interactionPollRva, poll, sizeof poll) ||
        !matches(0x121B2C, pollCall, sizeof pollCall) ||
        !matches(0x121941, consumer, sizeof consumer) ||
        !matches(0x12195E, dispatchCall, sizeof dispatchCall) ||
        !matches(0x121AD4, consumeActions, sizeof consumeActions) ||
        !readable(base + powerActionsRva, sizeof(unsigned)) ||
        !readable(base + interactionOwnerRva, sizeof(uintptr_t))) return;
    trackedCastAvailable = MH_CreateHook(reinterpret_cast<void*>(base + interactionPollRva),
        reinterpret_cast<void*>(trackedInteractionPoll), reinterpret_cast<void**>(&originalTrackedInteractionPoll)) == MH_OK;
    constexpr unsigned char entry[] = {0x53,0x57,0x56,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0xA4,0x24,0x70,0xFF,0xFF,0xFF};
    constexpr unsigned char firstPick[] = {0xE8,0xAC,0x62,0xE4,0xFF};
    constexpr unsigned char secondPick[] = {0xE8,0xEE,0x52,0xE5,0xFF};
    constexpr unsigned char firstRay[] = {0xE8,0x75,0xFC,0xFF,0xFF};
    constexpr unsigned char secondRay[] = {0xE8,0x3B,0xF8,0xFF,0xFF};
    constexpr unsigned char place[] = {0xE8,0xC0,0x62,0xFF,0xFF};
    constexpr unsigned char placementPick[] = {0xE8,0x43,0xAF,0xFF,0xFF};
    if (trackedCastAvailable && matches(barricadeRva, entry, sizeof entry) &&
        matches(0x24946F, firstPick, sizeof firstPick) && matches(0x23A83D, secondPick, sizeof secondPick) &&
        matches(0x8F7E6, firstRay, sizeof firstRay) && matches(0x8FC20, secondRay, sizeof secondRay) &&
        matches(0x2495DB, place, sizeof place) && matches(0x23F8B8, placementPick, sizeof placementPick) &&
        readable(base + spellViewportRva, sizeof(uintptr_t)) && readable(base + nativeFrameClockRva, sizeof(unsigned)))
        trackedBarricadeAvailable = MH_CreateHook(reinterpret_cast<void*>(base + barricadeRva),
            reinterpret_cast<void*>(trackedBarricade), reinterpret_cast<void**>(&originalTrackedBarricade)) == MH_OK;
    constexpr unsigned char sceneInsert[] = {0x55,0x48,0x89,0xE5,0x48,0x8D,0x64,0x24,0xA0,0x48,0x89,0x5D,0xC8,0x48,0x89,0x75,0xD0};
    constexpr unsigned char barricadeInsert[] = {0xE8,0x81,0xA9,0xE1,0xFF};
    constexpr unsigned char sectorWrite[] = {0x48,0x89,0x90,0x30,0x01,0x00,0x00};
    if (trackedBarricadeAvailable && matches(sceneInsertRva, sceneInsert, sizeof sceneInsert) &&
        matches(0x23FA9A, barricadeInsert, sizeof barricadeInsert) && matches(0x55993, sectorWrite, sizeof sectorWrite))
        trackedBarricadePlacementAvailable = MH_CreateHook(reinterpret_cast<void*>(base + sceneInsertRva),
            reinterpret_cast<void*>(trackedBarricadeSceneInsert),
            reinterpret_cast<void**>(&originalBarricadeSceneInsert)) == MH_OK;
}

static MH_STATUS disableTrackedCastHook() {
    MH_STATUS result = MH_OK;
    if (trackedBarricadePlacementAvailable) {
        const auto status = nativeDisableHook(reinterpret_cast<void*>(base + sceneInsertRva));
        awaitNativeHookRecovery();
        if (status != MH_OK && status != MH_ERROR_DISABLED) result = status;
    }
    if (trackedBarricadeAvailable) {
        const auto status = nativeDisableHook(reinterpret_cast<void*>(base + barricadeRva));
        awaitNativeHookRecovery();
        if (status != MH_OK && status != MH_ERROR_DISABLED) result = status;
    }
    if (trackedCastAvailable) {
        const auto status = nativeDisableHook(reinterpret_cast<void*>(base + interactionPollRva));
        awaitNativeHookRecovery();
        if (status != MH_OK && status != MH_ERROR_DISABLED) result = status;
    }
    return result;
}
