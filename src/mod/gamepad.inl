// Controller buttons for the mod's own actions: kick, jump, Manual defense's guard (with the right stick picking
// the parry) and the third-person shoulder swap. gamepad.h says how the game itself reads a controller (Steam
// Input only) and why the mod reads the pad through XInput instead. Part of first_person.cpp (one translation
// unit): included there, in order.
// Every button is unbound until the player picks one, and while all are unbound nothing here loads or asks
// XInput. With one bound, the session worker (padPulse) loads XInput once and every two seconds asks the slots not
// known connected; the game's input thread (padTick, from input()) only ever reads the slots the worker found
// connected, all of them as one pad (an idle device in a lower slot does not hide the player's), and hands a slot
// back to the worker when its read fails (the pad was unplugged).
#include <xinput.h>

using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
static std::atomic<XInputGetStateFn> padGetState{nullptr}; // set once by the worker
static std::atomic<const char*> padLibrary{"none"};        // which XInput answered (status file)
static std::atomic<unsigned> padSlots{0};         // bit i: XInput slot i is connected (worker sets, input thread clears)
static std::atomic<unsigned> padButtonsSeen{0};   // every XInput button bit seen down this session
static std::atomic<unsigned> padKicks{0}, padJumps{0}, padGuardPolls{0}, padShoulders{0}, padParryPicks{0};

static bool padAnyBound() {
    return padKickButton.load(std::memory_order_relaxed) || padJumpButton.load(std::memory_order_relaxed) ||
           padGuardButton.load(std::memory_order_relaxed) || padShoulderButton.load(std::memory_order_relaxed);
}

// Session worker, every loop pass: loading the library and asking XInput about empty slots are both slow, so
// neither happens on the game's input thread. Nothing at all while every button is unbound.
static void padPulse() {
    static bool loaded = false;
    static ULONGLONG nextScan = 0;
    if (!padAnyBound()) return;
    if (!loaded) {
        loaded = true;
        for (const char* name : {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"}) {
            const HMODULE library = LoadLibraryA(name);
            if (!library) continue;
            const auto get = reinterpret_cast<XInputGetStateFn>(GetProcAddress(library, "XInputGetState"));
            if (get) {
                padLibrary = name;
                padGetState = get;
                break;
            }
            FreeLibrary(library);
        }
    }
    const XInputGetStateFn get = padGetState.load();
    if (!get) return;
    const ULONGLONG now = GetTickCount64();
    if (now < nextScan) return;
    nextScan = now + 2000;
    // A connected slot is the input thread's until its read fails; the others are asked here, so a pad plugged in
    // (or back in) later is found while another is already in use.
    const unsigned known = padSlots.load();
    XINPUT_STATE state{};
    for (unsigned i = 0; i < XUSER_MAX_COUNT; ++i)
        if (!(known & (1u << i)) && get(DWORD(i), &state) == ERROR_SUCCESS) padSlots.fetch_or(1u << i);
}

// Input thread: every connected pad's state as one (fp::padMerge). One XInputGetState call for each slot the
// worker found connected (at most four), and none when no button is bound or no pad is connected. joined: the
// same, of the slots that were not read on the previous call (just connected, or back after a failed read).
static bool padRead(fp::PadState& out, fp::PadState& joined) {
    static unsigned readBefore = 0; // input thread only: the slots the previous call read
    const unsigned before = readBefore;
    readBefore = 0;
    if (!padAnyBound()) return false;
    const XInputGetStateFn get = padGetState.load(std::memory_order_acquire);
    const unsigned slots = padSlots.load(std::memory_order_acquire);
    if (!get || !slots) return false;
    for (unsigned i = 0; i < XUSER_MAX_COUNT; ++i) {
        if (!(slots & (1u << i))) continue;
        XINPUT_STATE state{};
        if (get(DWORD(i), &state) != ERROR_SUCCESS) {
            padSlots.fetch_and(~(1u << i)); // unplugged: the worker looks again
            continue;
        }
        fp::PadState one;
        one.buttons = state.Gamepad.wButtons;
        one.leftTrigger = state.Gamepad.bLeftTrigger;
        one.rightTrigger = state.Gamepad.bRightTrigger;
        one.rightX = state.Gamepad.sThumbRX;
        one.rightY = state.Gamepad.sThumbRY;
        fp::padMerge(out, one);
        if (!(before & (1u << i))) fp::padMerge(joined, one);
        readBefore |= 1u << i;
    }
    return readBefore != 0;
}

static void padTick(uintptr_t root, uintptr_t bh, bool owned) {
    (void)bh;
    static fp::PadState last{};
    static bool parryWriting = false;
    fp::PadState pad{}, joined{};
    if (!padRead(pad, joined)) pad = {}, joined = {};
    if (pad.buttons) padButtonsSeen.fetch_or(pad.buttons);
    // The triggers as buttons, with their own press and release levels (fp::padTriggerDown).
    pad.leftDown = fp::padTriggerDown(last.leftDown, pad.leftTrigger);
    pad.rightDown = fp::padTriggerDown(last.rightDown, pad.rightTrigger);
    // A pad that has just connected, or come back after a failed read, brings no press with it: what it holds
    // down counts as held before, so each button waits for a release and its next press.
    joined.leftDown = pad.leftDown && fp::padTriggerDown(false, joined.leftTrigger);
    joined.rightDown = pad.rightDown && fp::padTriggerDown(false, joined.rightTrigger);
    fp::padMerge(last, joined);
    // A press is taken where the matching key's would be (gameplay owns the pointer, no close view); a button
    // already down when that starts waits for its next press.
    auto pressed = [&](int button) { return fp::padHeld(button, pad) && !fp::padHeld(button, last); };
    if (owned && bindingContextNow()) {
        // Out of combat, Y is Steam's inventory button; any other bound Kick button works out of combat too.
        const bool combat = root && *reinterpret_cast<const unsigned char*>(root + field::character::combatStance);
        if ((combat || padKickButton.load() != fp::padY) && pressed(padKickButton.load())) {
            padKickRequested = true;
            padKicks.fetch_add(1);
        }
        if (pressed(padJumpButton.load())) {
            padJumpRequested = true;
            padJumps.fetch_add(1);
        }
        if (pressed(padShoulderButton.load()) && viewMode.load() == 1 && tpShoulder.load() != 0 &&
            !cursorFreeBitSet(cursorFreeBit)) {
            swapShoulder();
            padShoulders.fetch_add(1);
        }
    }
    const bool guard = owned && fp::padHeld(padGuardButton.load(), pad);
    padGuardDown = guard;
    if (guard) padGuardPolls.fetch_add(1);
    if (parryWriting) {
        parryDragPose = 0;
        parryWriting = false;
    }
    last = pad;
}
