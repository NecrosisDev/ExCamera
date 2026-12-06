// Slow motion: the glue between the rule (slow_motion.h) and the game. docs/SLOW-MOTION-STUDY.md.
//
// The game's time is real time minus a pause offset. Two hooks make it slow:
//  - slowMotionFrameClockHook (main thread, one call for each frame, after the game sampled its clock and
//    waited for its frame limit): runs the rule and adds the new time debt to the game's pause offset.
//    It is the only writer of that offset in the mod.
//  - slowMotionClockHook (any thread): the game's clock helper. Only the two physics call sites get a
//    changed value: the debt since the last frame, which the offset does not hold yet. The physics loop
//    also gets the lead (slow_motion.h, "The lead"): one step before the frame while time is slow, so the
//    game blends drawn poses between two known states and does not extrapolate.
// The frame limiter, the mouse and the menus read real time, and this file does not change real time.

static std::atomic<int> slowMotionKey{0};         // [Input] SlowMotionKey: a virtual-key code; 0 unbound, the default
static std::atomic<bool> slowMotionOnKill{false}; // [Input] SlowMotionOnKill: off by default
static std::atomic<bool> slowMotionReady{false};  // both hooks were made on this game build
static std::atomic<unsigned> slowMotionPresses{0}; // key presses the frame has not taken yet (input.inl adds)
static std::atomic<bool> slowMotionResetRequest{false};
static std::atomic<uint64_t> slowMotionPacked{0}; // fp::slowmo::packDebt for the physics thread; 0: none
// packLead. The frame changes the two copies inside an odd value of the sequence; the loop reads them again
// if the sequence was odd or changed.
static std::atomic<uint64_t> slowMotionPackedLead{0};
static std::atomic<unsigned> slowMotionSequence{0}, slowMotionLeadNow{0};
// The world clock (slow_motion.h): game time in milliseconds, for the mod's timers of things in the world.
// The frame records it (inside the sequence, with the game time it belongs to); a reader adds the game
// time since then.
static std::atomic<uint64_t> slowMotionWorldMs{fp::slowmo::WorldClock{}.ms};
static std::atomic<uint32_t> slowMotionWorldGame{0};
static std::atomic<bool> slowMotionWorldPrimed{false};
static std::atomic<double> slowMotionWorldSeconds{0.0}; // worldSecondsOf, added up; one value for each frame
// first-person-status.json, "slow_motion"
static std::atomic<unsigned> slowMotionScaleNow{fp::slowmo::one}, slowMotionToggles{0}, slowMotionKills{0};
static std::atomic<unsigned> slowMotionDebtMs{0}, slowMotionPhysicsReads{0}, slowMotionBackward{0};

static uint64_t (*slowMotionOriginalClock)() = nullptr;
static void (*slowMotionOriginalFrameClock)() = nullptr;
static uintptr_t slowMotionPhysicsReturns[2] = {};

// The game's clock helper returns milliseconds in rax. The physics thread subtracts the pause offset from
// the low 32 bits at once, so only those matter there.
static __declspec(noinline) uint64_t slowMotionClockHook() {
    const uint64_t real = slowMotionOriginalClock();
    const uintptr_t from = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (from != slowMotionPhysicsReturns[0] && from != slowMotionPhysicsReturns[1]) return real;
    slowMotionPhysicsReads.fetch_add(1, std::memory_order_relaxed);
    if (from == slowMotionPhysicsReturns[1]) { // the start time of a new physics context: no lead
        const uint64_t packed = slowMotionPacked.load(std::memory_order_acquire);
        return packed ? fp::slowmo::physicsClock(packed, uint32_t(real)) : real;
    }
    uint64_t packed, lead;
    unsigned sequence;
    do {
        sequence = slowMotionSequence.load(std::memory_order_acquire);
        packed = slowMotionPacked.load(std::memory_order_acquire);
        lead = slowMotionPackedLead.load(std::memory_order_acquire);
    } while ((sequence & 1u) || sequence != slowMotionSequence.load(std::memory_order_acquire));
    return packed ? fp::slowmo::physicsClock(packed, lead, uint32_t(real)) : real;
}

// Milliseconds for a timer that tells a thing in the game world: a wound, a kick, a throw. It is slow in
// slow motion and stops in a pause. Any thread; it never goes back. On a game build without the slow
// motion hooks it is the system's up-time, as before. Use the real clock (GetTickCount64) for input,
// the UI, notices and diagnostics. Do not compare a value of one clock with a value of the other.
static ULONGLONG worldClockMs() {
    if (!slowMotionReady.load(std::memory_order_relaxed)) return GetTickCount64();
    uint64_t packed, recorded;
    uint32_t recordedGame;
    unsigned sequence;
    do {
        sequence = slowMotionSequence.load(std::memory_order_acquire);
        packed = slowMotionPacked.load(std::memory_order_acquire);
        recorded = slowMotionWorldMs.load(std::memory_order_acquire);
        recordedGame = slowMotionWorldGame.load(std::memory_order_acquire);
    } while ((sequence & 1u) || sequence != slowMotionSequence.load(std::memory_order_acquire));
    uint64_t value = recorded;
    if (packed && slowMotionWorldPrimed.load(std::memory_order_acquire)) { // a frame recorded the clock: add the game time since that frame
        const bool held = *reinterpret_cast<const int*>(gameAt(fp::sig::uiOpenCount)) > 0;
        const uint32_t live = fp::slowmo::physicsClock(packed, uint32_t(slowMotionOriginalClock())) -
                              *reinterpret_cast<const uint32_t*>(gameAt(fp::sig::pauseOffset));
        value = fp::slowmo::worldNow(recorded, recordedGame, live, held);
    }
    static std::atomic<uint64_t> newest{0};
    uint64_t seen = newest.load(std::memory_order_relaxed);
    while (seen < value && !newest.compare_exchange_weak(seen, value, std::memory_order_relaxed)) {}
    return seen > value ? seen : value;
}

// World time in seconds with parts of a millisecond, for a speed sampled one time for each frame (the
// held object's speed for a throw). It has one value for each frame. Negative: not available (a game
// build without the slow motion hooks); the caller then uses its real clock.
static double worldClockSeconds() {
    return slowMotionReady.load(std::memory_order_relaxed) ? slowMotionWorldSeconds.load(std::memory_order_relaxed) : -1.0;
}

// The physics step of the current scene in whole milliseconds; 0 when it cannot be read (then no lead).
static uint32_t slowMotionStepMs() {
    const uintptr_t scene = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::currentScene));
    if (!readable(scene, field::scene::physicsContext + 8)) return 0;
    const uintptr_t context = *reinterpret_cast<const uintptr_t*>(scene + field::scene::physicsContext);
    if (!readable(context, field::physicsContext::frequencyHz + 4)) return 0;
    return fp::slowmo::stepMsOf(*reinterpret_cast<const int*>(context + field::physicsContext::frequencyHz));
}

// True when a fighter other than the player died since the last look. Main thread. The list is read at
// most 20 times each second. A look after a menu or a loading screen only records.
static bool slowMotionKillSeen(fp::slowmo::KillWatch& watch, uint32_t now, bool held) {
    static uint32_t lastLook = 0;
    if (held) {
        watch.primed = false;
        return false;
    }
    if (watch.primed && fp::slowmo::elapsedMs(lastLook, now) < 50) return false;
    lastLook = now;
    const uintptr_t world = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::world));
    const uintptr_t player = *reinterpret_cast<const uintptr_t*>(gameAt(fp::sig::playerRoot));
    static fp::slowmo::Fighter fighters[fp::slowmo::KillWatch::capacity];
    int count = 0;
    if (readable(world, field::worldObject::characters + sizeof(uintptr_t))) {
        const uintptr_t roster = *reinterpret_cast<const uintptr_t*>(world + field::worldObject::characters);
        if (readable(roster, field::list::items + sizeof(uintptr_t))) {
            const int characters = *reinterpret_cast<const int*>(roster + field::list::count);
            const uintptr_t entries = *reinterpret_cast<const uintptr_t*>(roster + field::list::items);
            if (characters > 0 && characters <= 4096 && readable(entries, size_t(characters) * sizeof(uintptr_t)))
                for (int i = 0; i < characters && count < fp::slowmo::KillWatch::capacity; ++i) {
                    const uintptr_t character = *reinterpret_cast<const uintptr_t*>(entries + size_t(i) * sizeof(uintptr_t));
                    if (!character || !readable(character + field::character::stateFlags, sizeof(unsigned))) continue;
                    fighters[count].id = character;
                    fighters[count].dead = fp::deadState(*reinterpret_cast<const unsigned*>(character + field::character::stateFlags));
                    ++count;
                }
        }
    }
    return fp::slowmo::killsSince(watch, world, fighters, count, player) > 0;
}

// One frame. Main thread, after the game's own clock sample.
static void slowMotionFrame() {
    static fp::slowmo::State rule;
    static fp::slowmo::Debt debt;
    static fp::slowmo::Lead lead;
    static fp::slowmo::KillWatch watch;
    static fp::slowmo::WorldClock world;
    static uint32_t lastGameTime = 0, lastNow = 0;
    static bool haveGameTime = false, haveLastNow = false;
    if (slowMotionResetRequest.exchange(false)) { // the hooks were off for a time: the old debt is not valid
        rule = {};
        debt = {};
        lead = {};
        watch = {};
        world.primed = false; // the world clock keeps its value
        haveGameTime = haveLastNow = false;
    }
    const uint32_t now = *reinterpret_cast<const uint32_t*>(gameAt(fp::sig::frameNow));
    uint32_t& offset = *reinterpret_cast<uint32_t*>(gameAt(fp::sig::pauseOffset));
    // The game time of the last frame, as the game computed it: that frame's clock value minus the offset
    // as the frame left it (with the game's own pause time in it). One frame late and exact.
    if (haveLastNow) fp::slowmo::advanceWorld(world, lastNow - offset);
    lastNow = now;
    haveLastNow = true;
    // The game holds or pauses game time itself while a full-screen state is open (it may add the whole
    // frame to the offset): no debt for that time.
    const bool held = *reinterpret_cast<const int*>(gameAt(fp::sig::uiOpenCount)) > 0;
    fp::slowmo::Input in;
    in.now = now;
    in.allowed = !InterlockedCompareExchange(&stopping, 0, 0);
    in.press = slowMotionPresses.exchange(0, std::memory_order_relaxed) != 0;
    in.killOption = slowMotionOnKill.load(std::memory_order_relaxed);
    if (in.killOption && in.allowed) {
        in.killed = slowMotionKillSeen(watch, now, held);
        if (in.killed) slowMotionKills.fetch_add(1, std::memory_order_relaxed);
    } else {
        watch.primed = false;
    }
    { // world seconds: the real time since the last frame at the speed that time had
        static LARGE_INTEGER lastTicks{}, perSecond{};
        LARGE_INTEGER ticks{};
        QueryPerformanceCounter(&ticks);
        if (!perSecond.QuadPart) QueryPerformanceFrequency(&perSecond);
        if (lastTicks.QuadPart && perSecond.QuadPart > 0)
            slowMotionWorldSeconds.store(slowMotionWorldSeconds.load(std::memory_order_relaxed) +
                                             fp::slowmo::worldSecondsOf(double(ticks.QuadPart - lastTicks.QuadPart) / double(perSecond.QuadPart), debt.rate, held),
                                         std::memory_order_relaxed);
        lastTicks = ticks;
    }
    const fp::slowmo::Event event = fp::slowmo::step(rule, fp::slowmo::tune, in);
    const uint32_t pay = fp::slowmo::advanceDebt(debt, now, !held, rule.scale);
    if (pay) offset += pay;
    fp::slowmo::advanceLead(lead, fp::slowmo::tune, now, rule.scale, slowMotionStepMs());
    slowMotionSequence.fetch_add(1, std::memory_order_acq_rel);
    slowMotionPacked.store(fp::slowmo::packDebt(debt), std::memory_order_release);
    slowMotionPackedLead.store(fp::slowmo::packLead(lead), std::memory_order_release);
    slowMotionWorldMs.store(world.ms, std::memory_order_release);
    slowMotionWorldGame.store(world.lastGameTime, std::memory_order_release);
    slowMotionWorldPrimed.store(world.primed, std::memory_order_release);
    slowMotionSequence.fetch_add(1, std::memory_order_acq_rel);
    slowMotionLeadNow.store(lead.from, std::memory_order_relaxed);
    // Self-check: the game time of this frame (as the game computes it next) against the last frame's.
    const uint32_t gameTime = now - offset;
    if (haveGameTime && !held && int32_t(gameTime - lastGameTime) < 0) slowMotionBackward.fetch_add(1, std::memory_order_relaxed);
    lastGameTime = gameTime;
    haveGameTime = !held;
    slowMotionScaleNow.store(rule.scale, std::memory_order_relaxed);
    if (pay) slowMotionDebtMs.fetch_add(pay, std::memory_order_relaxed);
    if (event != fp::slowmo::Event::none && in.press) {
        slowMotionToggles.fetch_add(1, std::memory_order_relaxed);
        modMessage(NoticeKind::info, event == fp::slowmo::Event::on ? L"Slow motion on." : L"Slow motion off.");
    }
}

static void slowMotionFrameClockHook() {
    slowMotionOriginalFrameClock();
    slowMotionFrame();
}

// Session worker, before the hooks are enabled (first start and each re-arm).
static void slowMotionReset() {
    slowMotionSequence.fetch_add(1, std::memory_order_acq_rel);
    slowMotionPacked.store(0, std::memory_order_release);
    slowMotionPackedLead.store(0, std::memory_order_release);
    slowMotionSequence.fetch_add(1, std::memory_order_acq_rel);
    slowMotionPresses.store(0, std::memory_order_relaxed);
    slowMotionResetRequest.store(true);
}

// Session start. A game build without these targets keeps the feature off (Settings shows it); nothing else changes.
static void createSlowMotionHooks() {
    if (!layout.optionalGroupAvailable("slowMotion")) return;
    void* const frame = reinterpret_cast<void*>(gameAt(fp::sig::frameClock));
    void* const clock = reinterpret_cast<void*>(gameAt(fp::sig::clockMs));
    slowMotionPhysicsReturns[0] = gameAt(fp::sig::physicsClockReturn);
    slowMotionPhysicsReturns[1] = gameAt(fp::sig::physicsBaseClockReturn);
    if (MH_CreateHook(frame, reinterpret_cast<void*>(slowMotionFrameClockHook),
                      reinterpret_cast<void**>(&slowMotionOriginalFrameClock)) != MH_OK)
        return;
    if (MH_CreateHook(clock, reinterpret_cast<void*>(slowMotionClockHook),
                      reinterpret_cast<void**>(&slowMotionOriginalClock)) != MH_OK) {
        MH_RemoveHook(frame);
        return;
    }
    slowMotionReady = true;
}

static void slowMotionStatus(fp::JsonOut& j) {
    j.object("slow_motion")
        .boolean("ready", slowMotionReady.load())
        .num("key", slowMotionKey.load())
        .boolean("on_kill", slowMotionOnKill.load())
        .fixed("scale", double(slowMotionScaleNow.load()) / double(fp::slowmo::one), 3)
        .unum("toggles", slowMotionToggles.load())
        .unum("kills", slowMotionKills.load())
        .unum("debt_ms", slowMotionDebtMs.load())       // real milliseconds taken out of game time
        .unum("world_s", unsigned(slowMotionWorldMs.load() / 1000)) // the world clock (starts at 86400)
        .fixed("lead_ms", double(slowMotionLeadNow.load()) / double(fp::slowmo::one), 2) // 12 while slow, 0 at real speed
        .unum("physics_reads", slowMotionPhysicsReads.load())
        .unum("backward_frames", slowMotionBackward.load()) // must stay 0: game time went back
        .end();
}
