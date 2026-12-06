// Slow motion: the engine-free rule. docs/SLOW-MOTION-STUDY.md tells why this is the method.
//
// The game computes game time as real time minus a pause offset. The mod makes game time slow by
// growing that offset: each real millisecond adds (1 - scale) milliseconds of "debt". The debt only
// grows, so game time never goes back. All times are the game's own clock values: 32-bit milliseconds.
#pragma once
#include <cstdint>

namespace fp::slowmo {

// Tuning data. Times are real milliseconds; a scale is a part of `one` (65536 is real speed).
inline constexpr uint32_t one = 1u << 16;
struct Tune {
    uint32_t slowScale = one / 4; // the speed of the key and of a kill: 0.25
    uint32_t toggleEaseMs = 150;  // real time for the change between real speed and slow speed
    uint32_t killHoldMs = 1200;   // real time a kill stays at slow speed
    uint32_t killEaseMs = 600;    // real time a kill takes to return to real speed
    uint32_t leadEaseMs = 150;    // real time for the physics lead to grow by one step (see "The lead")
};
inline constexpr Tune tune{};

// Milliseconds from an older clock value to a newer one. A clock value that is not newer gives 0.
inline uint32_t elapsedMs(uint32_t older, uint32_t newer) {
    const uint32_t delta = newer - older;
    return delta > 0x7FFFFFFFu ? 0 : delta;
}

// ---- The debt -------------------------------------------------------------------------------------------
// `rate` is (one - scale): the debt that one real millisecond adds, as a part of `one`. `carry` is the
// part of a millisecond not yet paid into the game's offset. The frame is the only writer; the physics
// thread reads a packed copy.
struct Debt {
    uint32_t lastNow = 0; // the clock value of the last frame
    uint32_t carry = 0;   // 0 .. one - 1
    uint32_t rate = 0;    // 0 (real speed) .. one - 1
    bool primed = false;
};

// Whole milliseconds of debt at clock value `now` that the offset does not hold yet.
inline uint32_t pendingDebt(const Debt& d, uint32_t now) {
    if (!d.primed) return 0;
    return uint32_t((uint64_t(d.carry) + uint64_t(elapsedMs(d.lastNow, now)) * d.rate) >> 16);
}

// One frame at clock value `now`. Returns the milliseconds to add to the game's offset now, and sets the
// rate for the time after `now`. With accrue false (the game holds or pauses game time itself) the time
// since the last frame adds no debt.
inline uint32_t advanceDebt(Debt& d, uint32_t now, bool accrue, uint32_t nextScale) {
    uint32_t pay = 0;
    if (d.primed && accrue) {
        const uint64_t total = uint64_t(d.carry) + uint64_t(elapsedMs(d.lastNow, now)) * d.rate;
        pay = uint32_t(total >> 16);
        d.carry = uint32_t(total & (one - 1));
    }
    if (!d.primed || elapsedMs(d.lastNow, now) > 0) d.lastNow = now;
    d.primed = true;
    const uint32_t scale = nextScale > one ? one : nextScale;
    d.rate = one - scale > one - 1 ? one - 1 : one - scale;
    return pay;
}

// The copy for the physics thread: one 64-bit value, so a read is never half of an update.
inline uint64_t packDebt(const Debt& d) {
    return (uint64_t(d.lastNow) << 32) | (uint64_t(d.carry & 0xFFFFu) << 16) | uint64_t(d.rate & 0xFFFFu);
}
inline Debt unpackDebt(uint64_t packed) {
    Debt d;
    d.lastNow = uint32_t(packed >> 32);
    d.carry = uint32_t(packed >> 16) & 0xFFFFu;
    d.rate = uint32_t(packed) & 0xFFFFu;
    d.primed = true;
    return d;
}
// The clock value the physics thread must see in place of `clock`.
inline uint32_t physicsClock(uint64_t packed, uint32_t clock) {
    return packed ? clock - pendingDebt(unpackDebt(packed), clock) : clock;
}

// ---- The lead ------------------------------------------------------------------------------------------
// docs/SLOW-MOTION-STUDY.md section 7. The game draws a body from its last two physics states. When the
// physics thread is not before the frame, the game extrapolates and corrects the place at each step. At
// slow speed the eye sees each correction. With a lead of one step on the physics clock, the thread makes
// each step before the frame gets there, and the game's own code blends between two known states.
// A lead is game milliseconds as a part of `one` (16.16). It moves to its target at `rate` for each real
// millisecond. It is 0 at real speed, so real speed stays as the game made it.
struct Lead {
    uint32_t lastNow = 0;
    uint32_t from = 0;   // the lead at lastNow
    uint32_t target = 0; // where it goes
    uint32_t rate = 0;   // 16.16 milliseconds for each real millisecond, 0 .. one - 1
    bool primed = false;
};
// A lead fits in 24 bits: at most 255 game milliseconds.

// The engine's step in whole milliseconds for a step rate (it rounds 1000 / rate). 0: no usable rate.
inline uint32_t stepMsOf(int hz) { return hz >= 10 && hz <= 1000 ? uint32_t((2000 + hz) / (2 * hz)) : 0; }

inline uint32_t leadAt(const Lead& l, uint32_t now) {
    if (!l.primed) return 0;
    const uint64_t moved = uint64_t(elapsedMs(l.lastNow, now)) * l.rate;
    if (l.from < l.target) return l.target - l.from <= moved ? l.target : l.from + uint32_t(moved);
    return l.from - l.target <= moved ? l.target : l.from - uint32_t(moved);
}

// One frame at clock value `now`: keeps the lead of this moment and sets the target and the rate for the
// time after `now`. `scale` is the speed after `now`; `stepMs` is the physics step. The target is one
// step at the slow speed and in proportion between that and real speed. A lead that shrinks takes at
// most half of the speed, so the physics clock (debt and lead together) never goes back.
inline void advanceLead(Lead& l, const Tune& t, uint32_t now, uint32_t scale, uint32_t stepMs) {
    l.from = leadAt(l, now);
    if (!l.primed || elapsedMs(l.lastNow, now) > 0) l.lastNow = now;
    l.primed = true;
    if (scale > one) scale = one;
    const uint64_t full = uint64_t(stepMs > 255 ? 255 : stepMs) << 16;
    const uint32_t span = t.slowScale < one ? one - t.slowScale : 0;
    const uint64_t want = span ? full * (one - scale) / span : 0;
    l.target = uint32_t(want > full ? full : want);
    const uint64_t rise = t.leadEaseMs ? full / t.leadEaseMs : one - 1;
    l.rate = uint32_t(rise > one - 1 ? one - 1 : rise);
    if (l.target < l.from && l.rate > scale / 2) l.rate = scale / 2;
}

// The lead's copy for the physics thread. The clock value of the last frame is in the debt's copy.
inline uint64_t packLead(const Lead& l) {
    return (uint64_t(l.from & 0xFFFFFFu) << 40) | (uint64_t(l.target & 0xFFFFFFu) << 16) | uint64_t(l.rate & 0xFFFFu);
}
// The clock value the physics loop must see: the debt taken away and the lead added. The two are put
// together before the cut to whole milliseconds, so the result never goes back.
inline uint32_t physicsClock(uint64_t packedDebt, uint64_t packedLead, uint32_t clock) {
    if (!packedDebt) return clock;
    const Debt d = unpackDebt(packedDebt);
    Lead l;
    l.lastNow = d.lastNow;
    l.from = uint32_t(packedLead >> 40) & 0xFFFFFFu;
    l.target = uint32_t(packedLead >> 16) & 0xFFFFFFu;
    l.rate = uint32_t(packedLead) & 0xFFFFu;
    l.primed = true;
    const int64_t behind = int64_t(uint64_t(d.carry) + uint64_t(elapsedMs(d.lastNow, clock)) * d.rate) - int64_t(leadAt(l, clock));
    return clock - uint32_t(int32_t(behind >> 16));
}

// ---- The world clock ------------------------------------------------------------------------------------
// One clock for each timer of the mod that tells a thing in the game world (blood, a kick, a throw). It
// counts the game's own game time in milliseconds, so it is slow in slow motion and stops when the game
// pauses. It starts at one day, because code that used the system's up-time expects a large value.
struct WorldClock {
    uint64_t ms = 86400000ull;
    uint32_t lastGameTime = 0;
    bool primed = false;
};
// One frame: `gameTime` is the game's game time (32-bit milliseconds). A value that is not newer adds
// nothing. The first value after a start or a reset only records.
inline uint64_t advanceWorld(WorldClock& w, uint32_t gameTime) {
    if (w.primed) w.ms += elapsedMs(w.lastGameTime, gameTime);
    w.lastGameTime = gameTime;
    w.primed = true;
    return w.ms;
}
// The world clock between two frames. `latchedMs` and `latchedGame` are the clock and the game time of
// the last recorded frame; `liveGame` is the game time now. While the game holds time (a full-screen
// state) the recorded value stands. The part after the record has a limit, so a frame that never comes
// (the mod is stopped) cannot let the clock run away.
inline constexpr uint32_t worldAheadLimitMs = 250;
inline uint64_t worldNow(uint64_t latchedMs, uint32_t latchedGame, uint32_t liveGame, bool held) {
    if (held) return latchedMs;
    const uint32_t ahead = elapsedMs(latchedGame, liveGame);
    return latchedMs + (ahead > worldAheadLimitMs ? worldAheadLimitMs : ahead);
}
// World seconds for a speed (distance / time), which needs parts of a millisecond. `realSeconds` is the
// real time of one frame and `rate` is the debt rate of that time (Debt::rate). A frame in which the game
// holds time, and a time that is not a usable frame time, give 0.
inline double worldSecondsOf(double realSeconds, uint32_t rate, bool held) {
    if (held || !(realSeconds > 0.0) || realSeconds > 1.0) return 0.0;
    return realSeconds * double(one - (rate > one ? one : rate)) / double(one);
}

// ---- The speed rule -------------------------------------------------------------------------------------
// The key is a toggle. A kill starts a timed slow motion (hold, then ease back) when the option is on.
// A press while time is slow for any reason returns to real speed and cancels the kill timer. A press at
// real speed turns the manual slow motion on. A kill during the manual slow motion changes nothing.
enum class Event { none, on, off };
struct State {
    uint32_t scale = one; // the speed for the time after this frame
    uint32_t lastNow = 0;
    uint32_t killStart = 0;
    bool manual = false, kill = false, primed = false;
};
struct Input {
    uint32_t now = 0;        // the frame's clock value
    bool press = false;      // the key went down since the last frame
    bool killed = false;     // a fighter died since the last frame
    bool killOption = false; // the "slow motion on a kill" setting
    bool allowed = true;     // false: the mod is off or stops; time must be real at once
};
inline bool slowNow(const State& s) { return s.manual || s.kill; }

inline uint32_t easeToward(uint32_t scale, uint32_t target, uint32_t span, uint32_t ms, uint32_t easeMs) {
    const uint64_t step = easeMs ? uint64_t(span) * ms / easeMs : span;
    if (scale < target) return target - scale <= step ? target : scale + uint32_t(step);
    return scale - target <= step ? target : scale - uint32_t(step);
}

inline Event step(State& s, const Tune& t, const Input& in) {
    const uint32_t ms = s.primed ? elapsedMs(s.lastNow, in.now) : 0;
    s.lastNow = in.now;
    s.primed = true;
    if (!in.allowed) {
        const bool was = slowNow(s);
        s.manual = s.kill = false;
        s.scale = one;
        return was ? Event::off : Event::none;
    }
    Event event = Event::none;
    if (in.press) {
        if (slowNow(s)) {
            s.manual = s.kill = false;
            event = Event::off;
        } else {
            s.manual = true;
            event = Event::on;
        }
    }
    if (in.killed && in.killOption && !s.manual && !(in.press && event == Event::off)) {
        s.kill = true;
        s.killStart = in.now; // a second kill starts the hold again
    }
    const uint32_t killAge = s.kill ? elapsedMs(s.killStart, in.now) : 0;
    if (s.kill && killAge >= t.killHoldMs + t.killEaseMs) s.kill = false;
    const uint32_t span = one - t.slowScale;
    if (s.manual || (s.kill && killAge < t.killHoldMs))
        s.scale = easeToward(s.scale, t.slowScale, span, ms, t.toggleEaseMs);
    else if (s.kill)
        s.scale = easeToward(s.scale, one, span, ms, t.killEaseMs);
    else
        s.scale = easeToward(s.scale, one, span, ms, t.toggleEaseMs);
    return event;
}

// ---- The kill detector ----------------------------------------------------------------------------------
// The caller gives the fighters of the world each time (an identity and the game's "dead" test). A kill is
// a fighter that was alive at the last look and is dead now. The first look at a scene only records, so
// the bodies already there do not count. `except` is the player: the player's own death is not a kill.
struct Fighter {
    uintptr_t id = 0;
    bool dead = false;
};
struct KillWatch {
    static constexpr int capacity = 256;
    Fighter seen[capacity]{};
    int count = 0;
    uintptr_t scene = 0;
    bool primed = false;
};
inline unsigned killsSince(KillWatch& w, uintptr_t scene, const Fighter* now, int count, uintptr_t except) {
    if (count < 0) count = 0;
    if (count > KillWatch::capacity) count = KillWatch::capacity;
    unsigned kills = 0;
    if (w.primed && scene == w.scene)
        for (int i = 0; i < count; ++i) {
            if (!now[i].dead || now[i].id == except) continue;
            for (int j = 0; j < w.count; ++j)
                if (w.seen[j].id == now[i].id) {
                    if (!w.seen[j].dead) ++kills;
                    break;
                }
        }
    for (int i = 0; i < count; ++i) w.seen[i] = now[i];
    w.count = count;
    w.scene = scene;
    w.primed = true;
    return kills;
}

} // namespace fp::slowmo
