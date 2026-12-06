// Saved blood, stage 2 (docs/BLOOD-FLUID-SCOPE.md section 6d): the floor blood follows the game's save. The mod sees
// when the game saves, loads a save, starts a new game, and makes a checkpoint, and keeps one blood file for each
// game save in the mod's own folder (blood\). Included after wounds.inl (the field, the log) and before session.inl.
//
// Rules:
//  - Each hook calls the game's routine with its own arguments and gives back its own result. The mod's part runs
//    after it, in a guard, so a fault in it cannot stop a save or a load.
//  - The mod never writes, moves, or deletes a file of the game. It reads only if a file exists, its size, and its time.
//  - The blood of a save is written inside the save hook: after the save of a quit no frame comes. The field has one
//    thread (blood_field.inl), so the hook writes only when it runs on that thread; if not, it counts that and the
//    older blood file stays (its stamp then does not agree with the save, so it is not loaded).
//  - A load and a new game do not touch the field in the hook. They leave a note that the field's thread takes in
//    its next step (floorSaveDrain), or in the next save hook on that thread, which comes first.
//  - Which blood belongs to a loaded save is decided by the stamp in the blood file (blood_floor_save.h): the size
//    of the game's save file and a mark from its bytes (contentStamp). No blood file with that stamp: a clean floor.
//  - Each event writes one line `save_event ...` to the wound log at once (not through the log's ring).
#include "../blood_floor_save.h"

namespace bsave {
using Routine = uintptr_t(__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t); // the four register arguments, as they came
using fp::floorfield::SaveStamp;
static Routine originalSave = nullptr, originalLoad = nullptr, originalNewSlot = nullptr, originalCheckpoint = nullptr;
static std::atomic<bool> admitted{false}, hooked{false};
static std::atomic<unsigned> saves{0}, loads{0}, newSlots{0}, checkpoints{0}, faults{0};
static std::atomic<unsigned> restamped{0};
static std::atomic<unsigned> written{0}, writeFailed{0}, wrongThread{0}, loadedSave{0}, loadedCheckpoint{0}, noBloodForSave{0}, badFile{0};

// What the game says of its save at one moment. Each read is checked; a value that does not read stays empty.
struct Seen {
    char prefix[16]{};      // the manager's file name prefix ("Exanima", "Arena")
    int slot = -9;          // its slot number; -9: not read
    char full[MAX_PATH]{};  // the path of the game's save file (the save container's path, with the save's extension)
    char checkpointFull[MAX_PATH]{}; // the same path with the checkpoint's extension
    bool file = false, checkpointFile = false; // the save file and its checkpoint file exist
    uint64_t size = 0, fileTime = 0, checkpointSize = 0, checkpointTime = 0; // for the log (a time can be late)
    char area[17]{};
    const char* name() const noexcept { // the path without its folders
        const char* n = full;
        for (const char* p = full; *p; ++p)
            if (*p == '\\' || *p == '/') n = p + 1;
        return n;
    }
};

static void text(char* out, size_t size, const char* from, size_t most) noexcept {
    size_t n = 0;
    for (; n + 1 < size && n < most && from[n]; ++n) out[n] = from[n] >= 0x20 && from[n] <= 0x7E ? from[n] : '?';
    out[n] = 0;
}

static bool fileOf(const char* path, uint64_t& size, uint64_t& time) noexcept {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    size = time = 0;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &data) || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    size = (uint64_t(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    time = (uint64_t(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
    return true;
}

// The stamp of a game file: its size and a mark from each of its bytes (FNV-1a). The file is only read, and the
// game can have it open. Not known: the file is not there, cannot be read now, or is larger than a save can be.
static SaveStamp contentStamp(const char* path) noexcept {
    SaveStamp stamp;
    if (!path[0]) return stamp;
    const HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return stamp;
    static uint8_t block[1 << 16]; // the hooks run on one thread at a time (the game's save code is not re-entered)
    static SRWLOCK blockLock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&blockLock);
    uint64_t h = 1469598103934665603ull, size = 0;
    bool ok = true;
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(file, block, sizeof block, &got, nullptr)) { ok = false; break; }
        if (!got) break;
        for (DWORD i = 0; i < got; ++i) h = (h ^ block[i]) * 1099511628211ull;
        size += got;
        if (size > (256ull << 20)) { ok = false; break; }
    }
    ReleaseSRWLockExclusive(&blockLock);
    CloseHandle(file);
    if (ok && size) { stamp.size = size; stamp.mark = h ? h : 1; }
    return stamp;
}

// `manager`: the save manager to read; 0 for the active one.
static void see(uintptr_t manager, Seen& s) noexcept {
    __try {
        if (!manager) {
            const uintptr_t at = gameAt(fp::sig::activeSaveManager);
            if (at && readable(at, sizeof(uintptr_t))) manager = *reinterpret_cast<const uintptr_t*>(at);
        }
        if (manager && readable(manager, 0x38)) {
            text(s.prefix, sizeof s.prefix, reinterpret_cast<const char*>(manager + fp::game::saveManager::prefix), 15);
            s.slot = *reinterpret_cast<const int*>(manager + fp::game::saveManager::slot);
        }
        const uintptr_t containerAt = gameAt(fp::sig::saveContainer);
        const uintptr_t container = containerAt && readable(containerAt, sizeof(uintptr_t)) ? *reinterpret_cast<const uintptr_t*>(containerAt) : 0;
        const uintptr_t chars = container && readable(container, 0x28) ? *reinterpret_cast<const uintptr_t*>(container + fp::game::saveContainer::path) : 0;
        // A Free Pascal AnsiString: the pointer is to its characters, with its length in the 8 bytes before them.
        if (chars && readable(chars - 8, 8)) {
            const int64_t length = *reinterpret_cast<const int64_t*>(chars - 8);
            if (length > 4 && length < MAX_PATH - 1 && readable(chars, size_t(length) + 1)) {
                std::memcpy(s.full, reinterpret_cast<const void*>(chars), size_t(length));
                s.full[length] = 0;
                // The save and its checkpoint have one path with two extensions (the game makes the second at 0x26F839).
                if (char* dot = std::strrchr(s.full, '.'); dot && std::strlen(dot) == 4) {
                    std::memcpy(dot, ".rsg", 4);
                    strcpy_s(s.checkpointFull, s.full);
                    std::memcpy(s.checkpointFull + (dot - s.full), ".rcp", 4);
                    s.file = fileOf(s.full, s.size, s.fileTime);
                    s.checkpointFile = fileOf(s.checkpointFull, s.checkpointSize, s.checkpointTime);
                } else s.full[0] = 0; // not a save's path
            }
        }
        const uintptr_t worldAt = gameAt(fp::sig::world);
        const uintptr_t world = worldAt && readable(worldAt, sizeof(uintptr_t)) ? *reinterpret_cast<const uintptr_t*>(worldAt) : 0;
        if (world && readable(world + fp::game::scene::areaName, 16))
            text(s.area, sizeof s.area, reinterpret_cast<const char*>(world + fp::game::scene::areaName), 16);
    } __except (EXCEPTION_EXECUTE_HANDLER) { faults.fetch_add(1, std::memory_order_relaxed); }
}

// One line of the wound log, written at once. `argument` and `result` are the routine's own (their low bytes);
// `did` is what the mod did with the blood.
static void line(const char* what, const Seen& before, const Seen& after, unsigned argument, unsigned result, const char* did, double modMs) noexcept {
    __try {
        if (!wd::on.load(std::memory_order_relaxed)) return;
        char one[2][260];
        const Seen* seen[2] = {&before, &after};
        for (int i = 0; i < 2; ++i) {
            char name[100];
            text(name, sizeof name, seen[i]->name(), sizeof name);
            _snprintf_s(one[i], sizeof one[i], _TRUNCATE, "save=%s%d path=%s file=%d size=%llu time=%016llX checkpoint=%d cp_time=%016llX area=%s",
                        seen[i]->prefix, seen[i]->slot, name, seen[i]->file ? 1 : 0, static_cast<unsigned long long>(seen[i]->size),
                        static_cast<unsigned long long>(seen[i]->fileTime), seen[i]->checkpointFile ? 1 : 0,
                        static_cast<unsigned long long>(seen[i]->checkpointTime), seen[i]->area);
        }
        char row[1000]; // longer than a line of the log's ring: written with its own time stamp
        _snprintf_s(row, sizeof row, _TRUNCATE, "%9.3f save_event %s arg=%u result=%u thread=%lu field_thread=%lu mod_ms=%.1f blood=[%s] | before: %s | after: %s\r\n",
                    double(GetTickCount64() - wd::logStarted) / 1000.0, what, argument, result, GetCurrentThreadId(),
                    floorFieldThread.load(std::memory_order_relaxed), modMs, did, one[0], one[1]);
        wd::append(row);
    } __except (EXCEPTION_EXECUTE_HANDLER) { faults.fetch_add(1, std::memory_order_relaxed); }
}

// ---- The blood files ----
// blood\<the save file's name>-<a number from its full path>.sav, and .cp for the save's checkpoint. The number
// keeps two saves of one name in two folders apart (a standard and a Hellmode install).
static std::wstring bloodPath(const Seen& s, const wchar_t* extension) {
    if (!s.full[0]) return {};
    const std::wstring folder = settingsFolderFile(L"blood\\");
    if (folder.empty()) return {};
    uint64_t h = 1469598103934665603ull;
    for (const char* p = s.full; *p; ++p) h = (h ^ static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(*p)))) * 1099511628211ull;
    wchar_t name[80]{};
    size_t n = 0;
    for (const char* p = s.name(); *p && *p != '.' && n < 40; ++p)
        name[n++] = (std::isalnum(static_cast<unsigned char>(*p)) || *p == '_' || *p == '-') ? wchar_t(*p) : L'_';
    swprintf_s(name + n, std::size(name) - n, L"-%016llX.%s", static_cast<unsigned long long>(h), extension);
    return folder + name;
}

constexpr DWORD bloodFileMost = 16u * 1024u * 1024u; // a larger file is not one of the mod's
static bool readBlood(const std::wstring& path, std::vector<uint8_t>& out) {
    out.clear();
    if (path.empty()) return false;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= LONGLONG(bloodFileMost);
    if (ok) {
        out.resize(size_t(size.QuadPart));
        DWORD got = 0;
        ok = ReadFile(file, out.data(), DWORD(out.size()), &got, nullptr) && got == out.size();
    }
    CloseHandle(file);
    if (!ok) out.clear();
    return ok;
}
static SaveStamp bloodStamp(const std::wstring& path) {
    SaveStamp stamp;
    uint8_t head[fp::floorfield::stampBytes]{};
    if (path.empty()) return stamp;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return stamp;
    DWORD got = 0;
    if (!ReadFile(file, head, sizeof head, &got, nullptr) || got != sizeof head || !fp::floorfield::fileStamp(head, sizeof head, stamp)) stamp = {};
    CloseHandle(file);
    return stamp;
}
// Writes beside the file and then puts it in the file's place, so a stop in the middle leaves the old file.
static bool writeBlood(const std::wstring& path, const std::vector<uint8_t>& bytes) {
    if (path.empty() || bytes.empty() || bytes.size() > bloodFileMost) return false;
    const std::wstring folder = settingsFolderFile(L"blood\\");
    SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
    const std::wstring part = path + L".part";
    const HANDLE file = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    const bool ok = WriteFile(file, bytes.data(), DWORD(bytes.size()), &put, nullptr) && put == bytes.size();
    CloseHandle(file);
    if (ok && MoveFileExW(part.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(part.c_str());
    return false;
}
// Keeps the 60 blood files that were written last. Only files named *.sav and *.cp of the blood folder are touched.
static void pruneBlood() {
    const std::wstring folder = settingsFolderFile(L"blood\\");
    if (folder.empty()) return;
    std::vector<std::pair<uint64_t, std::wstring>> files;
    WIN32_FIND_DATAW found{};
    const HANDLE find = FindFirstFileW((folder + L"*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = found.cFileName;
        const bool ours = (name.size() > 4 && !_wcsicmp(name.c_str() + name.size() - 4, L".sav")) || (name.size() > 3 && !_wcsicmp(name.c_str() + name.size() - 3, L".cp"));
        if (ours && !(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            files.emplace_back((uint64_t(found.ftLastWriteTime.dwHighDateTime) << 32) | found.ftLastWriteTime.dwLowDateTime, name);
    } while (FindNextFileW(find, &found));
    FindClose(find);
    std::sort(files.begin(), files.end());
    for (size_t i = 0; i + 60 < files.size(); ++i) DeleteFileW((folder + files[i].second).c_str());
}

// ---- The note of a load or a new game, for the field's thread ----
static SRWLOCK noteLock = SRWLOCK_INIT;
static int noteKind = 0; // 0: none; 1: a save was loaded (noteBytes: its blood file, or empty); 2: a new game
static std::vector<uint8_t> noteBytes;
static std::atomic<bool> noteWaits{false};

static void leaveNote(int kind, std::vector<uint8_t>&& bytes) {
    AcquireSRWLockExclusive(&noteLock);
    noteKind = kind;
    noteBytes = std::move(bytes);
    ReleaseSRWLockExclusive(&noteLock);
    noteWaits.store(true, std::memory_order_release);
}

// The field's thread only: the blood of before goes, and the blood of the loaded save (if it has one) is in the
// memory. The area that the player is in comes back through the keeper's step.
static void drain(ULONGLONG now) {
    if (!noteWaits.exchange(false, std::memory_order_acquire)) return;
    int kind = 0;
    std::vector<uint8_t> bytes;
    AcquireSRWLockExclusive(&noteLock);
    kind = noteKind;
    noteKind = 0;
    bytes.swap(noteBytes);
    ReleaseSRWLockExclusive(&noteLock);
    if (!kind) return;
    fp::floorfield::Memory loaded;
    unsigned areas = 0;
    if (kind == 1 && !bytes.empty()) {
        SaveStamp stamp;
        const uint8_t* snapshot = nullptr;
        size_t size = 0;
        if (fp::floorfield::fileStamp(bytes.data(), bytes.size(), stamp, &snapshot, &size) &&
            fp::floorfield::decode(snapshot, size, double(now) * 0.001, loaded))
            areas = loaded.areas();
        else
            badFile.fetch_add(1, std::memory_order_relaxed);
    }
    floorFieldClear();
    floorKeeper.replace(std::move(loaded), floorField, double(now) * 0.001);
    wd::event("floor_save %s areas=%u tiles=%u", kind == 1 ? "loaded" : "new_game", areas, floorKeeper.memory.tiles());
}

// The arena (owner, 2026-12-04: "arena: clean after you leave"): an arena save has no blood file. While the player
// is in the arena, the blood of each room stays in the memory from fight to fight. When the player leaves the arena
// and comes back (the game loads the arena save), the floor is clean. The arena's save manager has the file name
// prefix "Arena" (its saves are Arena001.rsg and so on).
static bool arenaSave(const Seen& s) noexcept { return _stricmp(s.prefix, "Arena") == 0; }

static bool onFieldThread() noexcept {
    const DWORD owner = floorFieldThread.load(std::memory_order_relaxed);
    return owner && owner == GetCurrentThreadId();
}

// ---- What the mod does after each of the game's routines (C++ parts; the hooks guard them) ----
// `was`: the stamp of the save file before the game's routine ran.
static void afterSave(const Seen& before, const Seen& after, const SaveStamp& was, char* did, size_t didSize) {
    strcpy_s(did, didSize, "none");
    if (arenaSave(after)) { // no blood in an arena save; a file of an older build goes
        const std::wstring save = bloodPath(after, L"sav"), checkpoint = bloodPath(after, L"cp");
        if (!save.empty()) { DeleteFileW(save.c_str()); DeleteFileW(checkpoint.c_str()); }
        strcpy_s(did, didSize, "arena_no_blood_file");
        return;
    }
    const SaveStamp stamp = contentStamp(after.full);
    if (!stamp.known()) { strcpy_s(did, didSize, "no_save_file"); return; }
    // The game wrote its save file now when the file is new or its bytes changed.
    const bool changed = !was.known() || _stricmp(before.full, after.full) != 0 || !(was == stamp);
    if (!changed) { strcpy_s(did, didSize, "save_not_written"); return; }
    // (Also with Wounds off: the blood of the other areas of this save must stay with the save.)
    if (!onFieldThread()) {
        // No snapshot can be taken here (Wounds was off for the whole run, so the field has no thread yet; or the
        // game saves on another thread). The blood file of the save as it was before this write follows the save.
        wrongThread.fetch_add(1, std::memory_order_relaxed);
        const std::wstring path = bloodPath(after, L"sav");
        std::vector<uint8_t> file;
        if (readBlood(path, file) && fp::floorfield::restamp(file, was, stamp) && writeBlood(path, file)) {
            restamped.fetch_add(1, std::memory_order_relaxed);
            strcpy_s(did, didSize, "not_the_field_thread_blood_kept");
        } else strcpy_s(did, didSize, "not_the_field_thread");
        return;
    }
    const ULONGLONG now = GetTickCount64();
    drain(now); // a load that no frame followed: its blood first
    std::vector<uint8_t> snapshot, file;
    unsigned dropped = 0;
    fp::floorfield::encode(floorKeeper.memory, floorField, floorKeeper.area(), double(now) * 0.001, snapshot, &dropped);
    fp::floorfield::encodeFile(stamp, snapshot, file);
    if (writeBlood(bloodPath(after, L"sav"), file)) {
        written.fetch_add(1, std::memory_order_relaxed);
        _snprintf_s(did, didSize, _TRUNCATE, "written bytes=%zu areas_in_memory=%u area_known=%d dropped=%u mark=%016llX", file.size(),
                    floorKeeper.memory.areas(), floorKeeper.area() ? 1 : 0, dropped, static_cast<unsigned long long>(stamp.mark));
        pruneBlood();
    } else {
        writeFailed.fetch_add(1, std::memory_order_relaxed);
        strcpy_s(did, didSize, "write_failed");
    }
}

static void afterCheckpoint(const Seen& after, char* did, size_t didSize) {
    strcpy_s(did, didSize, "none");
    if (arenaSave(after)) { strcpy_s(did, didSize, "arena_no_blood_file"); return; }
    const std::wstring save = bloodPath(after, L"sav"), checkpoint = bloodPath(after, L"cp");
    const SaveStamp stamp = contentStamp(after.checkpointFull);
    if (save.empty() || !stamp.known()) { strcpy_s(did, didSize, "no_checkpoint_file"); return; }
    // The game's checkpoint is a copy of its save. The blood's checkpoint is a copy of the blood, when that blood is
    // of this save; if not, there is no blood for this checkpoint.
    if (bloodStamp(save) == stamp && CopyFileW(save.c_str(), checkpoint.c_str(), FALSE)) strcpy_s(did, didSize, "checkpoint_copied");
    else { DeleteFileW(checkpoint.c_str()); strcpy_s(did, didSize, "no_blood_for_this_checkpoint"); }
}

static void afterLoad(const Seen& after, bool success, char* did, size_t didSize) {
    strcpy_s(did, didSize, "none");
    if (!success) { // the game then starts its first level with no save (0x126F43): no blood of before
        leaveNote(2, {});
        strcpy_s(did, didSize, "load_failed_clean");
        return;
    }
    if (arenaSave(after)) { // the player comes back to the arena: a clean floor
        leaveNote(2, {});
        strcpy_s(did, didSize, "arena_clean");
        return;
    }
    const std::wstring save = bloodPath(after, L"sav"), checkpoint = bloodPath(after, L"cp");
    std::vector<uint8_t> bytes;
    const SaveStamp stamp = contentStamp(after.full);
    const fp::floorfield::BloodFile pick = fp::floorfield::bloodFileFor(stamp, bloodStamp(save), bloodStamp(checkpoint));
    if (pick == fp::floorfield::BloodFile::save) {
        readBlood(save, bytes);
        loadedSave.fetch_add(1, std::memory_order_relaxed);
    } else if (pick == fp::floorfield::BloodFile::checkpoint) {
        readBlood(checkpoint, bytes);
        CopyFileW(checkpoint.c_str(), save.c_str(), FALSE); // as the game put its checkpoint back in the save's place
        loadedCheckpoint.fetch_add(1, std::memory_order_relaxed);
    } else {
        noBloodForSave.fetch_add(1, std::memory_order_relaxed);
    }
    _snprintf_s(did, didSize, _TRUNCATE, "%s bytes=%zu mark=%016llX", pick == fp::floorfield::BloodFile::save ? "blood_of_save" :
                pick == fp::floorfield::BloodFile::checkpoint ? "blood_of_checkpoint" : "no_blood_for_this_save", bytes.size(),
                static_cast<unsigned long long>(stamp.mark));
    leaveNote(1, std::move(bytes));
}

static void afterNewSlot(const Seen& after, char* did, size_t didSize) {
    // A new game: no blood, also when the game gave it the slot number of a save that is gone.
    const std::wstring save = bloodPath(after, L"sav"), checkpoint = bloodPath(after, L"cp");
    if (!save.empty()) { DeleteFileW(save.c_str()); DeleteFileW(checkpoint.c_str()); }
    leaveNote(2, {});
    strcpy_s(did, didSize, "new_game_clean");
}

// The time that the mod's part of a hook takes (ms), for the log: Clock c; ... c.ms().
struct Clock {
    LARGE_INTEGER start{}, perSec{};
    double spent = 0.0;
    Clock() noexcept { QueryPerformanceFrequency(&perSec); QueryPerformanceCounter(&start); }
    void pause() noexcept { LARGE_INTEGER t; QueryPerformanceCounter(&t); spent += double(t.QuadPart - start.QuadPart); } // before the game's routine
    void go() noexcept { QueryPerformanceCounter(&start); }                                                               // after it
    double ms() noexcept { pause(); go(); return spent * 1000.0 / double((std::max)(perSec.QuadPart, 1ll)); }
};

// The guards: a C++ exception (no memory) or a fault in the mod's part is counted, and the game goes on.
template <class F>
static void guarded(F&& f) noexcept {
    try { f(); } catch (...) { faults.fetch_add(1, std::memory_order_relaxed); }
}
template <class F>
static void guardedSeh(F&& f) noexcept {
    __try { guarded(f); } __except (EXCEPTION_EXECUTE_HANDLER) { faults.fetch_add(1, std::memory_order_relaxed); }
}

// The save writer. rcx: 1 when the player leaves the game.
static uintptr_t __fastcall saveHook(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    Clock clock;
    Seen before, after;
    see(0, before);
    const SaveStamp was = contentStamp(before.full);
    clock.pause();
    const uintptr_t result = originalSave(a, b, c, d);
    clock.go();
    see(0, after);
    saves.fetch_add(1, std::memory_order_relaxed);
    char did[160] = "fault";
    guardedSeh([&] { afterSave(before, after, was, did, sizeof did); });
    line("save", before, after, unsigned(a & 0xFF), unsigned(result & 0xFF), did, clock.ms());
    return result;
}
// The save loader. rcx: the save manager; edx: the file that it tries first (2: the checkpoint); al: success.
static uintptr_t __fastcall loadHook(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    Clock clock;
    Seen before, after;
    see(a, before);
    clock.pause();
    const uintptr_t result = originalLoad(a, b, c, d);
    clock.go();
    see(a, after);
    loads.fetch_add(1, std::memory_order_relaxed);
    char did[120] = "fault";
    guardedSeh([&] { afterLoad(after, (result & 0xFF) != 0, did, sizeof did); });
    line("load", before, after, unsigned(b & 0xFF), unsigned(result & 0xFF), did, clock.ms());
    return result;
}
// The slot of a new game. rcx: the save manager.
static uintptr_t __fastcall newSlotHook(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    Clock clock;
    Seen before, after;
    see(a, before);
    clock.pause();
    const uintptr_t result = originalNewSlot(a, b, c, d);
    clock.go();
    see(a, after);
    newSlots.fetch_add(1, std::memory_order_relaxed);
    char did[120] = "fault";
    guardedSeh([&] { afterNewSlot(after, did, sizeof did); });
    line("new_slot", before, after, 0, unsigned(result & 0xFF), did, clock.ms());
    return result;
}
// The copy of the save file to its checkpoint. rcx: the save container.
static uintptr_t __fastcall checkpointHook(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    Clock clock;
    Seen before, after;
    see(0, before);
    clock.pause();
    const uintptr_t result = originalCheckpoint(a, b, c, d);
    clock.go();
    see(0, after);
    checkpoints.fetch_add(1, std::memory_order_relaxed);
    char did[120] = "fault";
    guardedSeh([&] { afterCheckpoint(after, did, sizeof did); });
    line("checkpoint", before, after, 0, unsigned(result & 0xFF), did, clock.ms());
    return result;
}
} // namespace bsave

// blood_field.inl floorFieldStep calls this each frame, on the field's thread.
static void floorSaveDrain(ULONGLONG now) noexcept {
    bsave::guarded([&] { bsave::drain(now); });
}

// The game addresses and fields of saved blood (also the area's name, blood_field.inl floorAreaKey). A game build
// where one of them does not agree keeps saved blood off; nothing else changes.
static bool admitSavedBloodEntries(const fp::ImageView& file) {
    bool admitted = false;
    __try {
        admitted = layout.optionalGroupAvailable("savedBlood") && loadedOptionalContractsImpl(file, "savedBlood");
    } __except (EXCEPTION_EXECUTE_HANDLER) { admitted = false; }
    if (!admitted && bsave::hooked.load()) {
        snprintf(faultDetail, sizeof faultDetail, "saved blood contracts changed after hook creation; restart required");
        return false;
    }
    if (!admitted)
        for (unsigned t = 0; t < fp::sig::targetCount; ++t) {
            const char* group = fp::sig::targetOptionalGroups[t];
            if (group && !strcmp(group, "savedBlood")) layout.rva[t] = 0;
        }
    bsave::admitted = admitted;
    floorAreaAdmitted.store(admitted, std::memory_order_relaxed);
    return true;
}

static void createSavedBloodHooks() {
    if (!bsave::admitted.load() || bsave::hooked.load()) return;
    const struct { fp::sig::Target target; bsave::Routine hook; bsave::Routine* original; } hooks[] = {
        {fp::sig::saveGame, bsave::saveHook, &bsave::originalSave},
        {fp::sig::loadSave, bsave::loadHook, &bsave::originalLoad},
        {fp::sig::newSaveSlot, bsave::newSlotHook, &bsave::originalNewSlot},
        {fp::sig::checkpointCopy, bsave::checkpointHook, &bsave::originalCheckpoint},
    };
    unsigned made = 0;
    for (const auto& h : hooks) {
        if (MH_CreateHook(reinterpret_cast<void*>(gameAt(h.target)), reinterpret_cast<void*>(h.hook), reinterpret_cast<void**>(h.original)) != MH_OK) break;
        ++made;
    }
    if (made != std::size(hooks)) { // all or none
        for (unsigned i = 0; i < made; ++i) MH_RemoveHook(reinterpret_cast<void*>(gameAt(hooks[i].target)));
        return;
    }
    bsave::hooked = true;
}

static void savedBloodStatus(fp::JsonOut& j) {
    j.object("saved_blood")
        .boolean("admitted", bsave::admitted.load())
        .boolean("hooked", bsave::hooked.load())
        .unum("saves", bsave::saves.load())
        .unum("loads", bsave::loads.load())
        .unum("new_slots", bsave::newSlots.load())
        .unum("checkpoints", bsave::checkpoints.load())
        .unum("blood_written", bsave::written.load())
        .unum("blood_write_failed", bsave::writeFailed.load())
        .unum("not_the_field_thread", bsave::wrongThread.load())
        .unum("blood_kept_with_no_snapshot", bsave::restamped.load())
        .unum("loaded_blood_of_save", bsave::loadedSave.load())
        .unum("loaded_blood_of_checkpoint", bsave::loadedCheckpoint.load())
        .unum("no_blood_for_save", bsave::noBloodForSave.load())
        .unum("bad_blood_file", bsave::badFile.load())
        .unum("faults", bsave::faults.load())
        .end();
}
