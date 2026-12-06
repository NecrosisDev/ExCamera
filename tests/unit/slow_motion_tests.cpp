// The slow motion rule (slow_motion.h): the debt, the speed rule, and the kill detector.
#include "slow_motion.h"
#include <cstdio>

namespace {
int failures = 0;

void check(bool ok, const char* msg, int line) {
    if (!ok) {
        std::fprintf(stderr, "FAIL (%d): %s\n", line, msg);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

using namespace fp::slowmo;

// The game as the mod sees it: a frame adds the paid debt to the offset; the physics thread reads the
// clock through the packed copy and subtracts the offset.
struct Game {
    Debt debt;
    uint32_t offset = 0;
    uint64_t packed = 0;
    uint32_t frameTime(uint32_t now) const { return now - offset; }
    uint32_t physicsTime(uint32_t clock) const { return physicsClock(packed, clock) - offset; }
    uint32_t frame(uint32_t now, uint32_t nextScale, bool accrue = true) {
        const uint32_t pay = advanceDebt(debt, now, accrue, nextScale);
        offset += pay;
        packed = packDebt(debt);
        return pay;
    }
};

uint32_t rng(uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return state >> 8;
}

void test_quarter_speed_gives_a_quarter_of_the_time() {
    Game g;
    uint32_t now = 5000;
    g.frame(now, one / 4);
    const uint32_t start = g.frameTime(now);
    for (int i = 0; i < 240; ++i) { // 240 frames of 16 or 17 ms: 4000 ms
        now += (i % 3 == 2) ? 18 : 16;
        g.frame(now, one / 4);
    }
    const uint32_t real = now - 5000, game = g.frameTime(now) - start;
    CHECK(real == 4000);
    CHECK(game == 1000); // 0.25, with no loss from the parts of a millisecond
}

void test_real_speed_adds_no_debt() {
    Game g;
    uint32_t now = 100;
    for (int i = 0; i < 100; ++i) {
        CHECK(g.frame(now, one) == 0);
        CHECK(g.physicsTime(now + 7) == now + 7);
        now += 16;
    }
    CHECK(g.offset == 0);
}

void test_time_is_continuous_and_monotonic_across_scale_changes() {
    // Random frame times and a new scale on each frame. Three facts must hold:
    //  - a frame pays no more than the real time it took (the game's time delta is never negative);
    //  - the physics thread's time at the instant of a frame equals the frame's time (no jump);
    //  - the physics thread's time never goes back between and across frames.
    Game g;
    uint32_t state = 777u, now = 0xFFFFF000u; // the 32-bit clock also wraps in this run
    g.frame(now, one);
    uint32_t lastPhysics = g.physicsTime(now), lastFrame = g.frameTime(now);
    unsigned backward = 0, overpaid = 0, jumps = 0, slowFrames = 0;
    for (int i = 0; i < 20000; ++i) {
        const uint32_t delta = rng(state) % 40; // 0..39 ms, a frame of 0 ms included
        for (uint32_t t = 1; t < delta; t += 1 + rng(state) % 5) { // physics reads inside the frame
            const uint32_t p = g.physicsTime(now + t);
            if (int32_t(p - lastPhysics) < 0) ++backward;
            lastPhysics = p;
        }
        now += delta;
        const uint32_t atFrameBefore = g.physicsTime(now); // read with the old copy and the old offset
        const uint32_t scale = (i / 50) % 3 == 0 ? one : one / 4 + rng(state) % (one - one / 4);
        const uint32_t pay = g.frame(now, scale);
        if (pay > delta) ++overpaid;
        if (pay) ++slowFrames;
        const uint32_t f = g.frameTime(now);
        if (f != atFrameBefore || g.physicsTime(now) != f) ++jumps;
        if (int32_t(f - lastFrame) < 0 || int32_t(f - lastPhysics) < 0) ++backward;
        lastFrame = lastPhysics = f;
    }
    CHECK(backward == 0);
    CHECK(overpaid == 0);
    CHECK(jumps == 0);
    CHECK(slowFrames > 5000); // the run did use slow motion
}

void test_no_debt_while_the_game_holds_time() {
    Game g;
    uint32_t now = 1000;
    g.frame(now, one / 4);
    now += 100;
    CHECK(g.frame(now, one / 4) == 75);
    now += 100;
    CHECK(g.frame(now, one / 4, false) == 0); // a menu is open: the game adds the whole delta itself
    CHECK(g.physicsTime(now) == g.frameTime(now));
    now += 100;
    CHECK(g.frame(now, one / 4) == 75); // only the time since the held frame counts
}

void test_packed_copy_is_the_same_debt() {
    Debt d;
    d.lastNow = 0xDEADBEEFu;
    d.carry = 0xFFFFu;
    d.rate = one - one / 4;
    d.primed = true;
    const Debt back = unpackDebt(packDebt(d));
    CHECK(back.lastNow == d.lastNow && back.carry == d.carry && back.rate == d.rate && back.primed);
    for (uint32_t t = 0; t < 500; t += 7) CHECK(pendingDebt(back, d.lastNow + t) == pendingDebt(d, d.lastNow + t));
    CHECK(physicsClock(0, 1234) == 1234);                     // before the first frame: the game's value
    CHECK(pendingDebt(d, d.lastNow - 5) == 0);                // a clock read older than the frame
    CHECK(physicsClock(packDebt(d), d.lastNow + 400) == d.lastNow + 400 - 300); // 400 ms at 0.25: 300 of debt
}

// Runs the rule for `ms` of real time in 10 ms frames. Returns the last event that was not none.
Event run(State& s, uint32_t& now, uint32_t ms, bool killOption = false) {
    Event last = Event::none;
    for (uint32_t t = 0; t < ms; t += 10) {
        now += 10;
        Input in;
        in.now = now;
        in.killOption = killOption;
        const Event e = step(s, tune, in);
        if (e != Event::none) last = e;
    }
    return last;
}
Event press(State& s, uint32_t& now, bool killOption = false) {
    now += 10;
    Input in;
    in.now = now;
    in.press = true;
    in.killOption = killOption;
    return step(s, tune, in);
}
void kill(State& s, uint32_t& now, bool killOption) {
    now += 10;
    Input in;
    in.now = now;
    in.killed = true;
    in.killOption = killOption;
    step(s, tune, in);
}

void test_toggle_goes_to_a_quarter_and_back() {
    State s;
    uint32_t now = 50000;
    run(s, now, 100);
    CHECK(s.scale == one);
    CHECK(press(s, now) == Event::on);
    CHECK(s.scale < one && s.scale > one / 4); // it eases, it does not jump
    run(s, now, tune.toggleEaseMs);
    CHECK(s.scale == one / 4);
    run(s, now, 60000);
    CHECK(s.scale == one / 4); // a toggle has no time limit
    CHECK(press(s, now) == Event::off);
    run(s, now, tune.toggleEaseMs);
    CHECK(s.scale == one);
}

void test_kill_is_timed_and_eases_back() {
    State s;
    uint32_t now = 9000;
    run(s, now, 50, true);
    kill(s, now, true);
    CHECK(slowNow(s));
    run(s, now, tune.toggleEaseMs, true);
    CHECK(s.scale == tune.slowScale);
    run(s, now, tune.killHoldMs - tune.toggleEaseMs - 20, true);
    CHECK(s.scale == tune.slowScale); // still in the hold
    run(s, now, 10 + tune.killEaseMs / 2, true);
    CHECK(s.scale > tune.slowScale && s.scale < one); // half of the ease back
    const uint32_t half = s.scale;
    run(s, now, 50, true);
    CHECK(s.scale > half); // it rises
    run(s, now, tune.killEaseMs, true);
    CHECK(s.scale == one && !slowNow(s));
}

void test_kill_needs_the_option() {
    State s;
    uint32_t now = 100;
    run(s, now, 50, false);
    kill(s, now, false);
    run(s, now, 300, false);
    CHECK(s.scale == one && !slowNow(s));
}

void test_second_kill_starts_the_hold_again() {
    State s;
    uint32_t now = 100;
    kill(s, now, true);
    run(s, now, tune.killHoldMs - 100, true);
    kill(s, now, true);
    run(s, now, tune.killHoldMs - 100, true);
    CHECK(s.scale == tune.slowScale); // without the second kill the ease back would be in progress
}

void test_press_during_a_kill_returns_to_real_speed() {
    State s;
    uint32_t now = 100;
    kill(s, now, true);
    run(s, now, 400, true);
    CHECK(s.scale == tune.slowScale);
    CHECK(press(s, now, true) == Event::off); // time was slow: the press ends it
    CHECK(!slowNow(s));
    run(s, now, tune.toggleEaseMs, true);
    CHECK(s.scale == one);
    run(s, now, tune.killHoldMs + tune.killEaseMs, true);
    CHECK(s.scale == one); // the kill timer was cancelled, not paused
}

void test_kill_during_the_manual_slow_motion_changes_nothing() {
    State s;
    uint32_t now = 100;
    press(s, now, true);
    run(s, now, 500, true);
    kill(s, now, true);
    CHECK(s.manual && !s.kill);
    run(s, now, tune.killHoldMs + tune.killEaseMs + 500, true);
    CHECK(s.scale == tune.slowScale); // still slow: only the key ends the manual slow motion
    CHECK(press(s, now, true) == Event::off);
    run(s, now, tune.toggleEaseMs, true);
    CHECK(s.scale == one);
}

void test_not_allowed_is_real_speed_at_once() {
    State s;
    uint32_t now = 100;
    press(s, now);
    run(s, now, 500);
    Input in;
    in.now = now + 10;
    in.allowed = false;
    CHECK(step(s, tune, in) == Event::off);
    CHECK(s.scale == one && !slowNow(s));
    in.now += 10;
    in.press = true; // a press while not allowed does nothing
    CHECK(step(s, tune, in) == Event::none);
    CHECK(s.scale == one && !slowNow(s));
}

void test_kill_detector() {
    KillWatch w;
    const uintptr_t player = 1, sceneA = 100, sceneB = 200;
    Fighter list[4] = {{1, false}, {2, false}, {3, true}, {4, false}};
    CHECK(killsSince(w, sceneA, list, 4, player) == 0); // the first look only records; 3 is a body already
    CHECK(killsSince(w, sceneA, list, 4, player) == 0);
    list[1].dead = true;
    CHECK(killsSince(w, sceneA, list, 4, player) == 1); // 2 died
    CHECK(killsSince(w, sceneA, list, 4, player) == 0); // one time only
    list[0].dead = true;
    CHECK(killsSince(w, sceneA, list, 4, player) == 0); // the player's own death is not a kill
    list[3].dead = true;
    CHECK(killsSince(w, sceneB, list, 4, player) == 0); // a new scene only records
    Fighter more[3] = {{4, true}, {5, true}, {6, false}};
    CHECK(killsSince(w, sceneB, more, 3, player) == 0); // 5 is new and dead: a body, not a kill
    more[2].dead = true;
    CHECK(killsSince(w, sceneB, more, 3, 0) == 1);
    CHECK(killsSince(w, sceneB, nullptr, 0, 0) == 0);
}

// ---- The lead (study section 7) ----
// The game with the lead: the physics loop reads the clock with debt and lead; a new physics context
// reads it with the debt only.
struct LeadGame {
    Debt debt;
    Lead lead;
    Tune rule = tune;
    uint32_t offset = 0;
    uint64_t packed = 0, packedLead = 0;
    uint32_t frameTime(uint32_t now) const { return now - offset; }
    uint32_t loopTime(uint32_t clock) const { return physicsClock(packed, packedLead, clock) - offset; }
    uint32_t baseTime(uint32_t clock) const { return physicsClock(packed, clock) - offset; }
    void frame(uint32_t now, uint32_t nextScale, bool accrue = true, uint32_t stepMs = 12) {
        offset += advanceDebt(debt, now, accrue, nextScale);
        advanceLead(lead, rule, now, nextScale, stepMs);
        packed = packDebt(debt);
        packedLead = packLead(lead);
    }
};

void test_step_in_milliseconds_is_the_engines() {
    CHECK(stepMsOf(83) == 12); // the game: 1000 / 83, rounded
    CHECK(stepMsOf(60) == 17);
    CHECK(stepMsOf(100) == 10);
    CHECK(stepMsOf(0) == 0 && stepMsOf(5) == 0 && stepMsOf(2000) == 0 && stepMsOf(-83) == 0);
}

void test_lead_is_one_step_when_slow_and_nothing_at_real_speed() {
    LeadGame g;
    uint32_t now = 1000;
    for (int i = 0; i < 50; ++i, now += 16) {
        g.frame(now, one);
        CHECK(g.loopTime(now) == g.frameTime(now)); // real speed: the game as it was made
        CHECK(g.loopTime(now + 9) == now + 9 - g.offset);
    }
    for (int i = 0; i < 60; ++i, now += 16) g.frame(now, one / 4); // 960 ms: the ease is over
    g.frame(now, one / 4);
    CHECK(g.loopTime(now) == g.frameTime(now) + 12); // the loop is one step before the frame
    CHECK(g.baseTime(now) == g.frameTime(now));      // a new context starts at the frame's time
    CHECK(g.loopTime(now + 8) == g.baseTime(now + 8) + 12); // and it stays one step between frames
    for (int i = 0; i < 60; ++i, now += 16) g.frame(now, one);
    g.frame(now, one);
    CHECK(g.loopTime(now) == g.frameTime(now));
    CHECK(g.loopTime(now + 5) == g.frameTime(now) + 5);
}

void test_lead_grows_slowly_and_in_proportion() {
    LeadGame g;
    uint32_t now = 400;
    g.frame(now, one);
    now += 16;
    g.frame(now, one / 4);
    CHECK(g.loopTime(now) == g.baseTime(now));            // no jump at the change
    CHECK(g.loopTime(now + 16) - g.baseTime(now + 16) <= 2); // 12 ms in 150 ms: about 1.3 ms after 16 ms
    const uint32_t half = g.loopTime(now + 75) - g.baseTime(now + 75);
    CHECK(half >= 5 && half <= 7);
    CHECK(g.loopTime(now + 5000) - g.baseTime(now + 5000) == 12); // it stops at the target
    // A speed half way between slow and real speed gives half a step.
    LeadGame h;
    now = 400;
    for (int i = 0; i < 80; ++i, now += 16) h.frame(now, one * 5 / 8);
    CHECK(h.loopTime(now) - h.baseTime(now) == 6);
    // No usable step rate: no lead.
    LeadGame n;
    now = 400;
    for (int i = 0; i < 80; ++i, now += 16) n.frame(now, one / 4, true, 0);
    CHECK(n.loopTime(now) == n.baseTime(now));
}

// leadEaseMs 1 is a lead that wants to move a whole step in one millisecond: the limit on a lead that
// shrinks must still hold the clock.
void physics_clock_never_goes_back(uint32_t leadEaseMs) {
    static const uint32_t scales[] = {one, one / 4, one / 4, one / 2, one * 3 / 4, one};
    uint32_t seed = 7;
    LeadGame g;
    g.rule.leadEaseMs = leadEaseMs;
    uint32_t now = 0xFFFFE000u; // the 32-bit clock wraps in this test
    g.frame(now, one);
    uint32_t last = g.loopTime(now), scale = one;
    int back = 0, jumps = 0;
    for (int i = 0; i < 4000; ++i) {
        const uint32_t ms = 1 + rng(seed) % 40;
        for (uint32_t k = 1; k <= ms; ++k) {
            const uint32_t t = g.loopTime(now + k);
            if (int32_t(t - last) < 0) ++back;
            if (int32_t(t - last) > 2) ++jumps; // a real millisecond gives at most 1 ms and a part of the lead
            last = t;
        }
        now += ms;
        if (rng(seed) % 12 == 0) scale = scales[rng(seed) % 6];
        // The game holds time in some frames (a menu). The physics loop does not read the clock then, and
        // the debt of that time is dropped, so only the other frames must change nothing at their moment.
        const bool held = rng(seed) % 50 == 0;
        const uint32_t before = g.loopTime(now);
        g.frame(now, scale, !held);
        if (!held && g.loopTime(now) != before) ++jumps;
        last = g.loopTime(now);
    }
    CHECK(back == 0);
    CHECK(jumps == 0);
}
void test_physics_clock_with_the_lead_never_goes_back() {
    physics_clock_never_goes_back(tune.leadEaseMs);
    physics_clock_never_goes_back(1);
}

void test_packed_lead_is_the_same_lead() {
    LeadGame g;
    uint32_t now = 9000;
    g.frame(now, one);
    for (int i = 0; i < 7; ++i, now += 13) g.frame(now, one / 4); // in the ease: a lead with a part of a millisecond
    CHECK(g.lead.from > (1u << 16) && (g.lead.from & 0xFFFFu) != 0 && g.lead.target == (12u << 16));
    for (uint32_t k = 0; k < 40; ++k) {
        const uint32_t clock = now - 13 + k;
        const int64_t behind = int64_t(uint64_t(g.debt.carry) + uint64_t(elapsedMs(g.debt.lastNow, clock)) * g.debt.rate) -
                               int64_t(leadAt(g.lead, clock));
        CHECK(physicsClock(g.packed, g.packedLead, clock) == clock - uint32_t(int32_t(behind >> 16)));
    }
    CHECK(physicsClock(0, g.packedLead, 1234) == 1234); // no debt copy yet: the clock as it is
}

// ---- The world clock ----
void test_world_clock_follows_game_time() {
    WorldClock w;
    const uint64_t start = w.ms;
    CHECK(start >= 86400000ull); // code that used the up-time expects a large value
    CHECK(advanceWorld(w, 0xFFFFFF00u) == start); // the first value only records
    CHECK(advanceWorld(w, 0xFFFFFF10u) == start + 16);
    CHECK(advanceWorld(w, 0x00000010u) == start + 16 + 256); // the 32-bit game time wraps
    CHECK(advanceWorld(w, 0x00000010u) == start + 272);      // a pause: game time stands still
    CHECK(advanceWorld(w, 0x00000008u) == start + 272);      // a value that is not newer adds nothing
    CHECK(advanceWorld(w, 0x0000000Cu) == start + 276);
    w.primed = false; // the hooks were off for a time
    CHECK(advanceWorld(w, 0x00500000u) == start + 276); // the clock keeps its value and only records
    CHECK(advanceWorld(w, 0x00500004u) == start + 280);
}

void test_world_clock_is_a_quarter_in_slow_motion() {
    Game g;
    WorldClock w;
    uint32_t now = 70000, lastNow = 0;
    bool have = false;
    const uint64_t start = w.ms;
    for (int i = 0; i <= 250; ++i, now += 16) { // the glue's order: last frame's clock minus the offset now
        if (have) advanceWorld(w, lastNow - g.offset);
        lastNow = now;
        have = true;
        g.frame(now, one / 4);
    }
    // 251 frames, 16 ms apart. The clock is one frame late, so it holds frames 0 to 249: 249 x 4 ms.
    CHECK(w.ms - start == 996);
}

void test_world_clock_between_frames() {
    const uint64_t at = 90000000ull;
    CHECK(worldNow(at, 5000, 5000, false) == at);
    CHECK(worldNow(at, 5000, 5007, false) == at + 7);      // the game time since the recorded frame
    CHECK(worldNow(at, 5000, 4990, false) == at);          // an older game time adds nothing
    CHECK(worldNow(at, 5000, 5007, true) == at);           // the game holds time: the recorded value stands
    CHECK(worldNow(at, 5000, 5250, false) == at + 250);
    CHECK(worldNow(at, 5000, 9000, false) == at + worldAheadLimitMs); // no frame came: a limit
    CHECK(worldNow(at, 0xFFFFFFF0u, 0x00000004u, false) == at + 20);  // the 32-bit game time wraps
}

void test_world_seconds_for_a_speed() {
    CHECK(worldSecondsOf(0.016, 0, false) == 0.016);                 // real speed
    CHECK(worldSecondsOf(0.016, one - one / 4, false) == 0.004);     // a quarter
    CHECK(worldSecondsOf(0.0005, one - one / 4, false) == 0.000125); // parts of a millisecond stay
    CHECK(worldSecondsOf(0.016, one - one / 4, true) == 0.0);        // the game holds time
    CHECK(worldSecondsOf(-0.016, 0, false) == 0.0);
    CHECK(worldSecondsOf(5.0, 0, false) == 0.0); // not a frame time (the game stood still): no step
    CHECK(worldSecondsOf(1.0, 0, false) == 1.0);
}

} // namespace

int main() {
    test_quarter_speed_gives_a_quarter_of_the_time();
    test_real_speed_adds_no_debt();
    test_time_is_continuous_and_monotonic_across_scale_changes();
    test_no_debt_while_the_game_holds_time();
    test_packed_copy_is_the_same_debt();
    test_toggle_goes_to_a_quarter_and_back();
    test_kill_is_timed_and_eases_back();
    test_kill_needs_the_option();
    test_second_kill_starts_the_hold_again();
    test_press_during_a_kill_returns_to_real_speed();
    test_kill_during_the_manual_slow_motion_changes_nothing();
    test_not_allowed_is_real_speed_at_once();
    test_kill_detector();
    test_step_in_milliseconds_is_the_engines();
    test_lead_is_one_step_when_slow_and_nothing_at_real_speed();
    test_lead_grows_slowly_and_in_proportion();
    test_physics_clock_with_the_lead_never_goes_back();
    test_packed_lead_is_the_same_lead();
    test_world_clock_follows_game_time();
    test_world_clock_is_a_quarter_in_slow_motion();
    test_world_clock_between_frames();
    test_world_seconds_for_a_speed();
    if (failures) {
        std::fprintf(stderr, "%d slow motion check(s) failed\n", failures);
        return 1;
    }
    std::printf("slow motion tests passed\n");
    return 0;
}
