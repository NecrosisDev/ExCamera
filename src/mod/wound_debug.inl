// Wound and blood telemetry. It answers one question for each mark that does not show: at which step was it lost?
//
// Counters: always on (one relaxed atomic add each). They go into first-person-status.json as "wound_funnel".
// Event log: off by default. It is on while [Diagnostics] WoundLog=1 is in first-person.ini, or while the
// Wound debug row or the blood diagnostics are on. The session worker writes it to
// <ini folder>\wounds\wounds-<date>-<time>.log. Game, physics, and render threads only fill a ring in memory.
//
// Blood tuning: the worker reads [BloodTuning] from first-person.ini every 2 s (keys: fp::blood::tuneInfo in
// blood_fluid.h). A changed value applies without a restart, and the log records it.
#include "../blood_fluid.h"

namespace wd {
// X(name): one counter. The order is the order in the log and in the status file.
#define WD_COUNTERS(X) \
    /* 0x1590D0 contact collector (observeWeaponSurfaceContactBody) */ \
    X(contact_calls) X(contact_no_striker) X(contact_too_slow) X(contact_own_body) X(contact_limb_left_to_hit_path) \
    X(contact_target_rigid) X(contact_target_static) X(contact_target_unknown) X(contact_cooldown) X(contact_mark_added) \
    /* 0x159A60 weapon impact (physicalImpactDetour) */ \
    X(impact_calls) X(impact_kind_1) X(impact_kind_2) X(impact_kind_3) X(impact_kind_other) X(impact_made_hit) \
    X(impact_surface_too_slow) X(impact_surface_cooldown) X(impact_surface_mark_added) \
    /* 0x159700 damage (recordNativeHit) */ \
    X(hit_calls) X(hit_no_attacker) X(hit_no_target_part) X(hit_wound_added) X(hit_open_flesh) X(hit_blade_scratch) \
    /* wall sweep (stepWeaponWallImpactsLocked) */ \
    X(sweep_no_level) X(sweep_weapons) X(sweep_fast_enough) X(sweep_wall_found) X(sweep_cooldown) X(sweep_mark_added) \
    /* addWound */ \
    X(add_calls) X(add_rej_no_damage_no_speed) X(add_rej_no_scene) X(add_rej_bad_part) X(add_rej_not_limb) X(add_rej_pose) \
    X(add_merged) X(add_new_limb) X(add_new_rigid) X(add_new_weapon_self) X(add_new_static) \
    /* drops */ \
    X(drop_from_wound) X(drop_from_blade) X(drop_cast_off) X(drop_impact) X(drop_spurt) \
    X(drop_ray_no_level) X(drop_hit_wall) X(drop_hit_character) X(drop_to_floor) X(wall_mark_kept) X(wall_mark_evicted) \
    /* blade */ \
    X(blade_blood_added) X(blade_cast_off_swings) X(blade_swings_dry) X(blade_mark_added) X(blade_mark_merged) X(blade_mark_rejected) \
    /* render */ \
    X(frames_mask_ok) X(frames_mask_off) X(frames_wound_pass) \
    /* static mesh ray (wound_scene_ray.inl) */ \
    X(scene_ray_calls) X(scene_ray_mesh_tests) X(scene_ray_hits) X(scene_ray_faults) X(drop_hit_mesh) X(sweep_mesh_found)     /* the game's own body blood (game_blood.inl) */     X(game_blood_queued) X(game_blood_applied) X(game_blood_dropped) X(game_blood_list_full) X(game_blood_faults) X(game_blood_same_place) \
    /* blood in items' own textures (item_bake.inl) */ \
    X(drop_to_body) X(drop_from_body) X(body_no_slot) X(body_not_human) X(item_blood_from_floor) X(body_run_no_room) X(surface_run_draws) X(surface_run_skin_draws) X(body_gone) X(body_blood_dried) X(floor_landed) X(floor_area_kept) X(floor_area_back) X(floor_wrong_thread) X(floor_no_contact_slot) X(floor_uploads) X(item_mark_off_mesh) X(surface_rewrites) X(surface_not_rewritten) X(surface_programs) X(surface_feeds) X(surface_item_draws) X(surface_condition_known) X(surface_no_program) X(surface_stain_skipped) X(surface_faults) X(item_shine_paints) X(item_mark_added) X(item_mark_merged) X(item_bakes) X(item_bake_failed) X(item_texture_recomposed) X(item_clean_calls) X(worn_clean) \
    /* slicing and deep stabs (blade.inl) */ \
    X(slice_scans) X(slice_after_swing) X(slice_contacts) X(slice_too_slow) X(slice_cuts_queued) X(stab_thrust_contacts) X(stab_started)
enum Counter : unsigned {
#define X(name) name,
    WD_COUNTERS(X)
#undef X
    counterCount
};
static const char* const counterNames[counterCount] = {
#define X(name) #name,
    WD_COUNTERS(X)
#undef X
};
static std::atomic<unsigned> counters[counterCount];
inline void hit(Counter c) noexcept { counters[c].fetch_add(1, std::memory_order_relaxed); }
// For `return wd::reject(reason);` in a function that returns bool: counts the reason and returns false.
inline bool reject(Counter c) noexcept { hit(c); return false; }

// Values of the last frame (render thread writes).
#define WD_GAUGES(X) \
    X(live_limb_open) X(live_limb_dry) X(live_spatter) X(live_rigid) X(live_weapon_self) X(live_static) \
    X(in_reach) X(shown) X(shown_rigid) X(shown_weapon_self) X(shown_static) X(shown_spatter) \
    X(drops_in_air) X(wall_marks) X(wall_marks_shown) X(blades_tracked) X(blades_wet) X(scene_meshes) \
    X(records_body) X(records_item) X(records_world) X(records_item_texture) X(records_wall) X(records_game_blood) X(part_refind_same) X(part_refind_differs) \
    X(item_liquids) X(item_in_ml100) X(item_wet_ml100) X(item_dry_ml100) X(item_dropped_ml100) X(item_step_us) \
    X(floor_tiles) X(floor_tiles_stepped) X(floor_relax_us) X(floor_in_ml10) X(floor_wet_ml10) X(floor_dry_ml10) \
    X(floor_carried_ml10) X(floor_lost_ml10) X(floor_recycled_ml10) X(floor_area_known) X(floor_areas_kept) X(floor_tiles_kept) \
    X(body_bloods) X(body_wet_ml100) X(body_dry_ml100) X(body_run_points)
enum Gauge : unsigned {
#define X(name) g_##name,
    WD_GAUGES(X)
#undef X
    gaugeCount
};
static const char* const gaugeNames[gaugeCount] = {
#define X(name) #name,
    WD_GAUGES(X)
#undef X
};
static std::atomic<unsigned> gauges[gaugeCount];
inline void gauge(Gauge g, unsigned v) noexcept { gauges[g].store(v, std::memory_order_relaxed); }
static std::atomic<float> bladeFreeMlMax{0.f}, bladeAmountMax{0.f};

static std::atomic<bool> on{false};
constexpr unsigned ringSize = 256, lineSize = 232;
struct Line { ULONGLONG at; char text[lineSize]; };
static SRWLOCK ringLock = SRWLOCK_INIT;
static Line ring[ringSize];
static unsigned ringHead = 0, ringCount = 0;
static std::atomic<unsigned> linesDropped{0};

// One event line: "name key=value key=value". Any thread. Does nothing while the log is off.
static void event(const char* format, ...) noexcept {
    // Kept for the file while the log is on, and for the lines on screen while a debug view is on.
    if (!on.load(std::memory_order_relaxed) && !woundDebug.load(std::memory_order_relaxed) && !bloodDiagnose.load(std::memory_order_relaxed)) return;
    Line line{};
    line.at = GetTickCount64();
    va_list args;
    va_start(args, format);
    _vsnprintf_s(line.text, sizeof line.text, _TRUNCATE, format, args);
    va_end(args);
    AcquireSRWLockExclusive(&ringLock);
    if (ringCount == ringSize) {
        linesDropped.fetch_add(1, std::memory_order_relaxed);
    } else {
        ring[(ringHead + ringCount) % ringSize] = line;
        ++ringCount;
    }
    ReleaseSRWLockExclusive(&ringLock);
}

// The Free Pascal class name of a game object, for a target that the code does not know. The layout is the usual
// FPC x64 one (the object's first pointer is its VMT; VMT +0x18 points to a length byte and the name). Each read
// is checked. "?" when it does not read as a name.
static void className(uintptr_t object, char out[32]) noexcept {
    strcpy_s(out, 32, "?");
    __try {
        if (!object || !readable(object, 8)) return;
        const uintptr_t vmt = *reinterpret_cast<const uintptr_t*>(object);
        if (!vmt || !readable(vmt + 0x18, 8)) return;
        const uintptr_t name = *reinterpret_cast<const uintptr_t*>(vmt + 0x18);
        if (!name || !readable(name, 32)) return;
        const unsigned length = *reinterpret_cast<const unsigned char*>(name);
        if (length < 2 || length > 30) return;
        char text[32]{};
        for (unsigned i = 0; i < length; ++i) {
            const char c = *reinterpret_cast<const char*>(name + 1 + i);
            if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_')) return;
            text[i] = c;
        }
        strcpy_s(out, 32, text);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// The class of a mark, for the frame values: 0 open flesh, 1 dry mark on a limb or its gear, 2 spatter, 3 rigid
// body (shield, prop, door), 4 weapon surface, 5 static level surface.
inline unsigned markClass(bool worldStatic, bool weaponSurface, bool nonCharacter, bool spatter, bool openFlesh) noexcept {
    return worldStatic ? 5u : (weaponSurface && nonCharacter) ? 4u : nonCharacter ? 3u : spatter ? 2u : openFlesh ? 0u : 1u;
}
static const char* const markClassNames[6] = {"limb_open", "limb_dry", "spatter", "rigid", "weapon", "static"};
inline void publishMarks(const unsigned live[6], const unsigned shownByClass[6], unsigned inReach, unsigned shownTotal) noexcept {
    gauge(g_live_limb_open, live[0]); gauge(g_live_limb_dry, live[1]); gauge(g_live_spatter, live[2]);
    gauge(g_live_rigid, live[3]); gauge(g_live_weapon_self, live[4]); gauge(g_live_static, live[5]);
    gauge(g_in_reach, inReach); gauge(g_shown, shownTotal);
    gauge(g_shown_spatter, shownByClass[2]); gauge(g_shown_rigid, shownByClass[3]);
    gauge(g_shown_weapon_self, shownByClass[4]); gauge(g_shown_static, shownByClass[5]);
}

// What a weapon touched, when the code does not take it for a body part: its class name and the flag word that
// the static test reads (+0xC). At most four lines a second.
// Each distinct class and flag word is also kept in a small table for the status file, so the answer is there
// when the log was off.
struct TargetSeen { char name[32]; unsigned flags; unsigned count; bool isStatic; };
static SRWLOCK targetLock = SRWLOCK_INIT;
static TargetSeen targetsSeen[12];
static void target(bool isStatic, uintptr_t object, float stepSpeed) noexcept {
    static std::atomic<ULONGLONG> last[2];
    const ULONGLONG now = GetTickCount64();
    ULONGLONG before = last[isStatic ? 1 : 0].load(std::memory_order_relaxed);
    if (now - before < 250 || !last[isStatic ? 1 : 0].compare_exchange_strong(before, now, std::memory_order_relaxed)) return;
    const char* const verdict = isStatic ? "static" : "unknown";
    char name[32];
    className(object, name);
    unsigned flags = 0;
    __try { if (readable(object, 0x10)) flags = *reinterpret_cast<const unsigned*>(object + 0xC); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (TryAcquireSRWLockExclusive(&targetLock)) {
        for (TargetSeen& t : targetsSeen) {
            if (t.count && (t.flags != flags || t.isStatic != isStatic || strcmp(t.name, name) != 0)) continue;
            if (!t.count) { strcpy_s(t.name, name); t.flags = flags; t.isStatic = isStatic; }
            ++t.count;
            break;
        }
        ReleaseSRWLockExclusive(&targetLock);
    }
    event("contact_target verdict=%s class=%s flags_c=0x%X step=%.2f cms=%.0f", verdict, name, flags, double(stepSpeed),
          double(fp::blood::stepSpeedToCmPerSec(stepSpeed)));
}

// ---- Worker side ----
static wchar_t logPath[MAX_PATH]{};
static ULONGLONG logStarted = 0, lastSettingsRead = 0, lastSummary = 0;
static unsigned summaryBase[counterCount]{};

static void append(const char* text) noexcept {
    if (!logPath[0]) return;
    const HANDLE file = CreateFileW(logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, text, DWORD(strlen(text)), &written, nullptr);
    CloseHandle(file);
}
static void appendLine(ULONGLONG at, const char* text) noexcept {
    char row[lineSize + 32];
    _snprintf_s(row, sizeof row, _TRUNCATE, "%9.3f %s\r\n", double(at - logStarted) / 1000.0, text);
    append(row);
}

// Keeps the newest 8 logs of this folder. Only files named wounds-*.log are touched.
static void pruneLogs(const std::wstring& folder) {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW found{};
    const HANDLE find = FindFirstFileW((folder + L"wounds-*.log").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.emplace_back(found.cFileName);
    } while (FindNextFileW(find, &found));
    FindClose(find);
    std::sort(names.begin(), names.end());
    for (size_t i = 0; i + 8 < names.size(); ++i) DeleteFileW((folder + names[i]).c_str());
}

static void logTuning(const char* why) noexcept {
    char row[lineSize];
    for (size_t i = 0; i < size_t(fp::blood::Tune::count); ++i) {
        const auto& info = fp::blood::tuneInfo[i];
        _snprintf_s(row, sizeof row, _TRUNCATE, "tuning %s %s=%g unit=%s default=%g", why, info.name,
                    double(fp::blood::tune(fp::blood::Tune(i))), info.unit, double(info.def));
        appendLine(GetTickCount64(), row);
    }
}

static void startLog() {
    const std::wstring folder = settingsFolderFile(L"wounds\\");
    if (folder.empty() || folder.size() + 40 >= MAX_PATH) return;
    SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
    pruneLogs(folder);
    SYSTEMTIME t;
    GetLocalTime(&t);
    if (_snwprintf_s(logPath, _TRUNCATE, L"%swounds-%04u%02u%02u-%02u%02u%02u.log", folder.c_str(), t.wYear, t.wMonth, t.wDay,
                     t.wHour, t.wMinute, t.wSecond) < 0) {
        logPath[0] = 0;
        return;
    }
    logStarted = lastSummary = GetTickCount64();
    for (unsigned i = 0; i < counterCount; ++i) summaryBase[i] = counters[i].load(std::memory_order_relaxed);
    append("# ExCamera wound and blood log. Build " FP_BUILD ", commit " FP_SOURCE_COMMIT ".\r\n"
           "# Each line: seconds since the log started, then an event name and key=value pairs.\r\n"
           "# Speeds: step = cm a physics step (83 steps a second); cms = cm a second. Volumes: mL. Sizes: cm.\r\n"
           "# 'summary' lines come every 5 s: the counters that changed (+ since the last summary) and the frame values.\r\n");
    logTuning("start");
}

// Applies [BloodTuning] and reads the log switch. Worker, every 2 s.
static void readSettings() {
    if (!settingsPath[0]) return;
    for (size_t i = 0; i < size_t(fp::blood::Tune::count); ++i) {
        const auto& info = fp::blood::tuneInfo[i];
        wchar_t key[48]{}, text[32]{};
        for (size_t k = 0; info.name[k] && k + 1 < std::size(key); ++k) key[k] = wchar_t(info.name[k]);
        GetPrivateProfileStringW(L"BloodTuning", key, L"", text, 32, settingsPath);
        bool changed = false;
        // A key that is not in the file returns to its default value.
        fp::blood::setTune(info.name, text[0] ? float(_wtof(text)) : info.def, &changed);
        if (changed && on.load(std::memory_order_relaxed)) {
            char row[lineSize];
            _snprintf_s(row, sizeof row, _TRUNCATE, "tuning changed %s=%g unit=%s default=%g", info.name,
                        double(fp::blood::tune(fp::blood::Tune(i))), info.unit, double(info.def));
            appendLine(GetTickCount64(), row);
        }
    }
    const bool want = GetPrivateProfileIntW(L"Diagnostics", L"WoundLog", 0, settingsPath) != 0 ||
                      woundDebug.load(std::memory_order_relaxed) || bloodDiagnose.load(std::memory_order_relaxed);
    if (want && !logPath[0]) startLog();
    on.store(want && logPath[0], std::memory_order_relaxed);
}

static void writeSummary(ULONGLONG now) {
    char row[4096];
    int n = _snprintf_s(row, sizeof row, _TRUNCATE, "%9.3f summary", double(now - logStarted) / 1000.0);
    for (unsigned i = 0; i < counterCount && n > 0 && size_t(n) + 64 < sizeof row; ++i) {
        const unsigned value = counters[i].load(std::memory_order_relaxed);
        if (value == summaryBase[i]) continue;
        n += _snprintf_s(row + n, sizeof row - size_t(n), _TRUNCATE, " %s=+%u", counterNames[i], value - summaryBase[i]);
        summaryBase[i] = value;
    }
    for (unsigned i = 0; i < gaugeCount && n > 0 && size_t(n) + 64 < sizeof row; ++i)
        n += _snprintf_s(row + n, sizeof row - size_t(n), _TRUNCATE, " %s=%u", gaugeNames[i],
                         gauges[i].load(std::memory_order_relaxed));
    if (n > 0 && size_t(n) + 96 < sizeof row)
        n += _snprintf_s(row + n, sizeof row - size_t(n), _TRUNCATE, " blade_free_ml=%.3f blade_amount=%.3f lines_dropped=%u\r\n",
                         double(bladeFreeMlMax.load(std::memory_order_relaxed)),
                         double(bladeAmountMax.load(std::memory_order_relaxed)), linesDropped.load(std::memory_order_relaxed));
    if (n > 0) append(row);
}

// ---- One line on screen for each hit and event, in plain words ----
// The file keeps `name key=value ...`. The same line is put into words here for the game's own message log,
// while Wound debug or the blood diagnostics view is on. At most 5 lines a second; the rest are counted.
static double field(const char* text, const char* key, double missing = 0.0) noexcept {
    const size_t n = strlen(key);
    for (const char* at = strstr(text, key); at; at = strstr(at + 1, key))
        if ((at == text || at[-1] == ' ') && at[n] == '=') return atof(at + n + 1);
    return missing;
}
static const wchar_t* partName(int index) noexcept {
    static const wchar_t* const names[18] = {L"pelvis", L"right thigh", L"right shin", L"right foot", L"left thigh", L"left shin",
        L"left foot", L"belly", L"chest", L"head", L"right shoulder", L"right upper arm", L"right forearm", L"left shoulder",
        L"left upper arm", L"left forearm", L"right hand", L"left hand"};
    return index >= 0 && index < 18 ? names[index] : L"a part";
}
static const wchar_t* materialName(int id) noexcept {
    if (id <= 0) return L"bare skin";
    if (id <= 6) return L"cloth";
    if (id <= 10) return L"leather";
    if (id <= 16 || (id >= 19 && id <= 21)) return L"metal";
    if (id <= 18 || id == 25) return L"wood";
    if (id == 26) return L"stone";
    return L"gear";
}
static const wchar_t* kindName(int kind) noexcept { return kind == 1 ? L"cut" : kind == 2 ? L"blunt" : kind == 3 ? L"thrust" : L"blow"; }
// False for an event with no line on screen (a summary, a tuning value, a texture paint).
static bool words(const char* text, wchar_t* out, size_t size) noexcept {
    auto is = [&](const char* name) { const size_t n = strlen(name); return !strncmp(text, name, n) && text[n] == ' '; };
    if (is("hit")) {
        const double perm = field(text, "perm"), rec = field(text, "rec");
        swprintf_s(out, size, L"Hit: %s on %s, %s. Damage %.2f lasting + %.2f passing. Weapon %.1f m/s.%s", kindName(int(field(text, "kind"))),
                   partName(int(field(text, "part"))), materialName(int(field(text, "outer_mat"))), perm, rec, field(text, "cms") / 100.0,
                   perm >= 0.001 ? L" It bleeds." : L" No blood (blocked, or a bruise).");
    } else if (is("blade_hit")) {
        swprintf_s(out, size, L"Blade: +%.2f mL of blood, %.2f mL on it now.", field(text, "added_ml"), field(text, "free_ml"));
    } else if (is("mark")) {
        const char* cls = strstr(text, "class=");
        const bool wall = cls && !strncmp(cls + 6, "static", 6), prop = cls && !strncmp(cls + 6, "rigid", 5), weapon = cls && !strncmp(cls + 6, "weapon", 6);
        if (!wall && !prop && !weapon) return false; // a wound on a limb: the Hit line has it
        swprintf_s(out, size, L"Mark on %s (%s): %s, %.1f x %.1f cm, weapon %.1f m/s.", wall ? L"a wall or floor" : prop ? L"a prop or shield" : L"a weapon",
                   materialName(int(field(text, "mat"))), kindName(int(field(text, "kind"))), field(text, "half_len") * 2.0,
                   field(text, "half_w") * 2.0, field(text, "cms") / 100.0);
    } else if (is("impact_too_slow")) {
        swprintf_s(out, size, L"No mark: the weapon moved %.1f m/s, a mark needs %.1f m/s.", field(text, "cms") / 100.0,
                   field(text, "need_step") * fp::blood::tune(fp::blood::Tune::stepHz) / 100.0);
    } else if (is("slice")) {
        swprintf_s(out, size, L"Slice: %.0f%% along the blade, edge speed %.2f m/s.", field(text, "place") * 100.0, std::fabs(field(text, "along_cms")) / 100.0);
    } else if (is("stab_contact")) {
        const bool sinks = field(text, "place") >= field(text, "need_place") && field(text, "along_cms") >= field(text, "need_cms") && field(text, "soft") > 0.5;
        swprintf_s(out, size, L"Thrust touched: %.0f%% along the blade (needs %.0f%%), %.1f m/s along it (needs %.1f), %s. %s",
                   field(text, "place") * 100.0, field(text, "need_place") * 100.0, field(text, "along_cms") / 100.0,
                   field(text, "need_cms") / 100.0, field(text, "soft") > 0.5 ? L"soft part" : L"armoured part or head",
                   sinks ? L"It sinks." : L"It does not sink.");
    } else if (is("item_clean")) {
        swprintf_s(out, size, L"Brush: item %d. Blood marks removed %d, game stains cleared %d.", int(field(text, "id")),
                   int(field(text, "marks_removed")), int(field(text, "game_stains_cleared")));
    } else if (is("worn_clean")) {
        swprintf_s(out, size, L"Brush on worn item %d: %d pieces cleaned (%d vertices), skin %d vertices.", int(field(text, "id")),
                   int(field(text, "materials")), int(field(text, "vertices")), int(field(text, "skin_vertices")));
    } else if (is("wall_mark")) {
        swprintf_s(out, size, L"Blood on a wall: a mark %.1f cm wide.", field(text, "radius") * 2.0 * fp::blood::tune(fp::blood::Tune::wallMarkScale));
    } else if (is("cast_off")) {
        swprintf_s(out, size, L"Swing threw %d drops off the blade (tip %.1f m/s, %.2f mL left).", int(field(text, "drops")),
                   field(text, "tip_cms") / 100.0, field(text, "free_ml_left"));
    } else if (is("blade_drip_end")) {
        swprintf_s(out, size, L"Blade stopped dripping.");
    } else {
        return false;
    }
    return true;
}

// The numbers as text in the game's own message log, for each press of the Diagnostics key, and every 6 s while
// the blood diagnostics view is on. Colours show where a test passed; these lines show how many and how much.
static unsigned reportBase[counterCount]{};
static ULONGLONG lastLiveReport = 0;
static void report(bool full) {
    auto total = [](Counter c) { return counters[c].load(std::memory_order_relaxed); };
    auto since = [](Counter c) { return counters[c].load(std::memory_order_relaxed) - reportBase[c]; };
    auto value = [](Gauge g) { return gauges[g].load(std::memory_order_relaxed); };
    wchar_t text[256];
    auto say = [&]() { modMessage(NoticeKind::info, text); };
    swprintf_s(text, L"Blood 1: marks %u open, %u dry, %u spatter, %u prop, %u weapon, %u wall. Drawn %u of 96 (%u in reach).",
               value(g_live_limb_open), value(g_live_limb_dry), value(g_live_spatter), value(g_live_rigid), value(g_live_weapon_self),
               value(g_live_static), value(g_shown), value(g_in_reach));
    say();
    swprintf_s(text, L"Blood 2: blade liquid %.2f mL, game stain %.0f%%. Weapon paints %u (failed %u). Drops in air %u, wall marks %u.",
               double(bladeFreeMlMax.load()), double(bladeAmountMax.load()) * 100.0, total(item_bakes), total(item_bake_failed),
               value(g_drops_in_air), value(g_wall_marks));
    say();
    if (full) {
        swprintf_s(text, L"Blood 3 (since last report): hits %u, wounds %u, body stains applied %u, skipped (same place) %u, cleans %u.",
                   since(hit_calls), since(hit_wound_added), since(game_blood_applied), since(game_blood_same_place), since(item_clean_calls));
        say();
        swprintf_s(text, L"Blood 4: walls: %u meshes, ray hits %u, drops stopped %u, swing marks %u (too slow %u, cooldown %u).",
                   value(g_scene_meshes), since(scene_ray_hits), since(drop_hit_mesh) + since(drop_hit_wall), since(sweep_mark_added),
                   since(impact_surface_too_slow), since(sweep_cooldown));
        say();
        swprintf_s(text, L"Blood 5: slicing: contacts %u, too slow %u, after a swing %u, cuts %u. Stabs: thrusts that touched %u, sunk %u.",
                   since(slice_contacts), since(slice_too_slow), since(slice_after_swing), since(slice_cuts_queued),
                   since(stab_thrust_contacts), since(stab_started));
        say();
        swprintf_s(text, L"Blood 6: faults %u. Log %s%s", total(scene_ray_faults) + total(game_blood_faults),
                   on.load() ? L"on: Documents\\ExCamera\\wounds" : L"off: set [Diagnostics] WoundLog=1", L".");
        say();
        for (unsigned i = 0; i < counterCount; ++i) reportBase[i] = counters[i].load(std::memory_order_relaxed);
    }
}

// Session worker, every loop pass (100 ms).
static void pulse() {
    const ULONGLONG now = GetTickCount64();
    // The full report: at the Diagnostics key, and when the Wound debug row is switched on (the key is not bound by
    // default). The two short lines: every 6 s while Wound debug or the blood diagnostics view is on.
    static bool debugWasOn = false;
    const bool debugOn = woundDebug.load(std::memory_order_relaxed) || bloodDiagnose.load(std::memory_order_relaxed);
    const bool switchedOn = debugOn && !debugWasOn;
    debugWasOn = debugOn;
    if (woundReportRequested.exchange(false, std::memory_order_relaxed) || switchedOn) { report(true); lastLiveReport = now; }
    else if (debugOn && now - lastLiveReport >= 6000) { report(false); lastLiveReport = now; }
    if (now - lastSettingsRead >= 2000) {
        lastSettingsRead = now;
        readSettings();
    }
    static Line drained[ringSize];
    unsigned count = 0;
    AcquireSRWLockExclusive(&ringLock);
    while (ringCount) {
        drained[count++] = ring[ringHead];
        ringHead = (ringHead + 1) % ringSize;
        --ringCount;
    }
    ReleaseSRWLockExclusive(&ringLock);
    if (count) {
        static char text[ringSize * (lineSize + 32)];
        int n = 0;
        for (unsigned i = 0; i < count && n >= 0 && size_t(n) + lineSize + 32 < sizeof text; ++i)
            n += _snprintf_s(text + n, sizeof text - size_t(n), _TRUNCATE, "%9.3f %s\r\n",
                             double(drained[i].at - logStarted) / 1000.0, drained[i].text);
        if (n > 0 && logPath[0] && on.load(std::memory_order_relaxed)) append(text);
        if (debugOn) { // the same events in words, in the game's own message log
            static ULONGLONG shownSecond = 0;
            static unsigned shownInSecond = 0, shownSkipped = 0;
            for (unsigned i = 0; i < count; ++i) {
                wchar_t line[256];
                if (!words(drained[i].text, line, std::size(line))) continue;
                if (now / 1000 != shownSecond) { shownSecond = now / 1000; shownInSecond = 0; }
                if (shownInSecond >= 5) { ++shownSkipped; continue; }
                ++shownInSecond;
                if (shownSkipped) {
                    wchar_t more[280];
                    swprintf_s(more, L"%s (+%u lines not shown)", line, shownSkipped);
                    shownSkipped = 0;
                    modMessage(NoticeKind::info, more);
                } else {
                    modMessage(NoticeKind::info, line);
                }
            }
        }
    }
    if (!logPath[0]) return;
    if (on.load(std::memory_order_relaxed) && now - lastSummary >= 5000) {
        lastSummary = now;
        writeSummary(now);
    }
}

// Every counter and frame value, for first-person-status.json.
static void status(fp::JsonOut& j) {
    j.object("wound_funnel");
    for (unsigned i = 0; i < counterCount; ++i) j.unum(counterNames[i], counters[i].load(std::memory_order_relaxed));
    for (unsigned i = 0; i < gaugeCount; ++i) j.unum(gaugeNames[i], gauges[i].load(std::memory_order_relaxed));
    j.real("blade_free_ml", double(bladeFreeMlMax.load(std::memory_order_relaxed)), 3);
    j.real("blade_amount", double(bladeAmountMax.load(std::memory_order_relaxed)), 3);
    {   // What weapons touched that is not a body part: "verdict class flags=count" for each distinct one.
        char text[12 * 64]{};
        int n = 0;
        AcquireSRWLockShared(&targetLock);
        for (const TargetSeen& t : targetsSeen)
            if (t.count && n >= 0 && size_t(n) + 64 < sizeof text)
                n += _snprintf_s(text + n, sizeof text - size_t(n), _TRUNCATE, "%s%s %s 0x%X=%u", n ? "; " : "",
                                 t.isStatic ? "static" : "unknown", t.name, t.flags, t.count);
        ReleaseSRWLockShared(&targetLock);
        j.str("contact_targets", text);
    }
    j.boolean("log_on", on.load(std::memory_order_relaxed));
    j.unum("log_lines_dropped", linesDropped.load(std::memory_order_relaxed));
    j.end();
}
} // namespace wd
