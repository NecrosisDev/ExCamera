// The floor blood of a save as bytes (docs/BLOOD-FLUID-SCOPE.md section 6d, stage 2). Engine-free.
//
// A snapshot holds the blood of each area in the memory (blood_floor_memory.h) and the blood of the area that the
// player is in (the field). Each area has its age: the seconds from the moment the player left it to the moment of
// the snapshot (0 for the field's area). On a load the ages count from the moment of the load, so the time in
// which the game was closed dries nothing.
//
// The bytes (little endian, as the PC keeps them):
//   "XCBL", u32 version (1), u32 areas
//   area:  u64 key, f32 age in seconds, u32 tiles
//   tile:  i32 tx, i32 tz, f32 y, plane of wet blood, plane of dried blood
//   plane: u16 runs, then for each run: u16 cells of zero, u16 cells with a value, f32 for each of those cells.
//          The cells after the last run are zero. A plane has tileCells * tileCells cells.
// A cell's value is a depth in cm: finite, above 0, and not above maxDepthCm. Bytes that break a rule load nothing.
#pragma once
#include "blood_floor_memory.h"
#include <cmath>
#include <vector>

namespace fp::floorfield {

inline constexpr uint32_t saveVersion = 1;
inline constexpr float maxDepthCm = 100.f;                 // a value above this is not a depth of blood
inline constexpr size_t saveBytesCeiling = 4u * 1024u * 1024u; // one save's blood file: 4 MB at most

namespace save_detail {
inline constexpr int cells = tileCells * tileCells;
template <class T>
void put(std::vector<uint8_t>& out, T v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    out.insert(out.end(), p, p + sizeof v);
}
inline void putPlane(std::vector<uint8_t>& out, const float* v) {
    const size_t countAt = out.size();
    put<uint16_t>(out, 0);
    uint16_t runs = 0;
    int i = 0;
    while (v && i < cells) {
        int zeros = 0;
        while (i + zeros < cells && !(v[i + zeros] > 0.f)) ++zeros;
        if (i + zeros == cells) break; // only zero cells are left
        int values = 0;
        while (i + zeros + values < cells && v[i + zeros + values] > 0.f) ++values;
        put<uint16_t>(out, uint16_t(zeros));
        put<uint16_t>(out, uint16_t(values));
        for (int k = 0; k < values; ++k) put<float>(out, v[i + zeros + k]);
        i += zeros + values;
        ++runs;
    }
    std::memcpy(out.data() + countAt, &runs, sizeof runs);
}
struct Reader {
    const uint8_t* at;
    size_t left;
    template <class T>
    bool get(T& v) noexcept {
        if (left < sizeof v) return false;
        std::memcpy(&v, at, sizeof v);
        at += sizeof v;
        left -= sizeof v;
        return true;
    }
};
// False: the bytes are not a plane. `any` gets true when a cell has a value.
inline bool getPlane(Reader& r, float* v, bool& any) noexcept {
    std::memset(v, 0, sizeof(float) * size_t(cells));
    any = false;
    uint16_t runs = 0;
    if (!r.get(runs)) return false;
    int i = 0;
    for (unsigned n = 0; n < runs; ++n) {
        uint16_t zeros = 0, values = 0;
        if (!r.get(zeros) || !r.get(values) || !values || i + int(zeros) + int(values) > cells) return false;
        i += zeros;
        for (int k = 0; k < values; ++k, ++i) {
            if (!r.get(v[i]) || !(v[i] > 0.f) || v[i] > maxDepthCm) return false; // (a value that is not a number fails the first test)
        }
        any = true;
    }
    return true;
}
inline void putTile(std::vector<uint8_t>& out, const Memory::TileView& t) {
    put<int32_t>(out, t.tx);
    put<int32_t>(out, t.tz);
    put<float>(out, t.y);
    putPlane(out, t.depth);
    putPlane(out, t.dry);
}
} // namespace save_detail

// The snapshot of this moment (`nowSec`): the field's blood under `fieldArea` (0: the field's area is not known,
// and its blood is not in the snapshot), then the memory's areas, the one that was left last first. An area that
// would make the bytes longer than `ceiling` is left out with each area that is older; `dropped` gets their count.
// It can throw std::bad_alloc.
inline void encode(const Memory& memory, const Field& field, uint64_t fieldArea, double nowSec, std::vector<uint8_t>& out,
                   unsigned* dropped = nullptr, size_t ceiling = saveBytesCeiling) {
    using namespace save_detail;
    out.clear();
    out.insert(out.end(), {'X', 'C', 'B', 'L'});
    put<uint32_t>(out, saveVersion);
    const size_t areasAt = out.size();
    put<uint32_t>(out, 0);
    uint32_t areas = 0;
    unsigned left = 0;
    auto finish = [&](size_t areaStart, bool had) { // false: the area did not fit
        if (had && out.size() <= ceiling) { ++areas; return true; }
        out.resize(areaStart);
        return !had;
    };
    bool full = false;
    if (fieldArea) {
        const size_t start = out.size();
        put<uint64_t>(out, fieldArea);
        put<float>(out, 0.f);
        const size_t tilesAt = out.size();
        put<uint32_t>(out, 0);
        uint32_t tiles = 0;
        for (const Tile& t : field.tiles()) {
            if (!t.used) continue;
            const size_t tileStart = out.size();
            putTile(out, {t.tx, t.tz, t.y, t.depth, t.dry});
            // A tile with no blood: its two planes have no run (2 bytes each).
            if (out.size() - tileStart == 12 + 2 + 2) { out.resize(tileStart); continue; }
            ++tiles;
        }
        std::memcpy(out.data() + tilesAt, &tiles, sizeof tiles);
        if (!finish(start, tiles > 0)) { full = true; ++left; }
    }
    // The memory's areas from the newest to the oldest.
    bool taken[savedAreaLimit]{};
    for (unsigned n = 0; n < memory.areas(); ++n) {
        unsigned pick = savedAreaLimit;
        for (unsigned i = 0; i < memory.areas(); ++i)
            if (!taken[i] && (pick == savedAreaLimit || memory.areaLeftAt(i) > memory.areaLeftAt(pick))) pick = i;
        taken[pick] = true;
        if (memory.areaKey(pick) == fieldArea && fieldArea) continue; // the field is the newer blood of that area
        if (full) { ++left; continue; }
        const size_t start = out.size();
        put<uint64_t>(out, memory.areaKey(pick));
        const double age = nowSec - memory.areaLeftAt(pick);
        put<float>(out, float(age > 0.0 ? age : 0.0));
        put<uint32_t>(out, memory.areaTiles(pick));
        for (unsigned t = 0; t < memory.areaTiles(pick); ++t) putTile(out, memory.areaTile(pick, t));
        if (!finish(start, true)) { full = true; ++left; }
    }
    std::memcpy(out.data() + areasAt, &areas, sizeof areas);
    if (dropped) *dropped = left;
}

// The blood of a save into `memory`, as left at `nowSec` minus each area's age. False: the bytes break a rule,
// and `memory` is as it was. It can throw std::bad_alloc.
inline bool decode(const uint8_t* data, size_t size, double nowSec, Memory& memory) {
    using namespace save_detail;
    Reader r{data, size};
    char magic[4];
    uint32_t version = 0, areas = 0;
    if (!data || !r.get(magic) || std::memcmp(magic, "XCBL", 4) != 0 || !r.get(version) || version != saveVersion || !r.get(areas) ||
        areas > savedAreaLimit)
        return false;
    Memory loaded;
    std::vector<float> planes;
    std::vector<Memory::TileView> views;
    unsigned total = 0;
    for (uint32_t a = 0; a < areas; ++a) {
        uint64_t key = 0;
        float age = 0.f;
        uint32_t tiles = 0;
        if (!r.get(key) || !key || loaded.holds(key) || !r.get(age) || !std::isfinite(age) || age < 0.f || !r.get(tiles) || !tiles ||
            tiles > tileLimit || total + tiles > savedTileLimit)
            return false;
        total += tiles;
        planes.assign(size_t(tiles) * 2u * size_t(cells), 0.f);
        views.assign(tiles, {});
        for (uint32_t t = 0; t < tiles; ++t) {
            int32_t tx = 0, tz = 0;
            float y = 0.f;
            float* depth = planes.data() + size_t(t) * 2u * size_t(cells);
            float* dry = depth + cells;
            bool anyDepth = false, anyDry = false;
            if (!r.get(tx) || !r.get(tz) || !r.get(y) || !std::isfinite(y) || !getPlane(r, depth, anyDepth) || !getPlane(r, dry, anyDry) ||
                (!anyDepth && !anyDry))
                return false;
            views[t] = {tx, tz, y, anyDepth ? depth : nullptr, anyDry ? dry : nullptr};
        }
        if (!loaded.add(key, nowSec - double(age), views.data(), tiles)) return false;
    }
    if (r.left) return false; // bytes after the last area
    memory = std::move(loaded);
    return true;
}

// ---- The blood file of one game save ----
// The file starts with the stamp of the game's save file that its blood belongs to: that file's size and a mark
// that the caller computes from its bytes, as they were right after the game wrote it. (Not the file's time: a
// time can be late while the game has the file open.) The game's own copy of a save (its checkpoint, and the copy
// back at a load from a checkpoint) has the same bytes, so the stamp tells which blood belongs to the save that the
// game loaded. Blood with another stamp is of another state of the world: it is not loaded.
//   "XCBS", u64 size, u64 mark, then the snapshot ("XCBL" ...).
struct SaveStamp {
    uint64_t size = 0, mark = 0;
    bool known() const noexcept { return size != 0 || mark != 0; }
    bool operator==(const SaveStamp& o) const noexcept { return size == o.size && mark == o.mark; }
};
inline constexpr size_t stampBytes = 4 + 8 + 8;

inline void encodeFile(const SaveStamp& stamp, const std::vector<uint8_t>& snapshot, std::vector<uint8_t>& out) {
    out.clear();
    out.insert(out.end(), {'X', 'C', 'B', 'S'});
    save_detail::put<uint64_t>(out, stamp.size);
    save_detail::put<uint64_t>(out, stamp.mark);
    out.insert(out.end(), snapshot.begin(), snapshot.end());
}
// The stamp of a blood file and the place of its snapshot. False: the bytes are not a blood file.
inline bool fileStamp(const uint8_t* data, size_t size, SaveStamp& stamp, const uint8_t** snapshot = nullptr, size_t* snapshotSize = nullptr) noexcept {
    if (!data || size < stampBytes || std::memcmp(data, "XCBS", 4) != 0) return false;
    std::memcpy(&stamp.size, data + 4, 8);
    std::memcpy(&stamp.mark, data + 12, 8);
    if (snapshot) *snapshot = data + stampBytes;
    if (snapshotSize) *snapshotSize = size - stampBytes;
    return stamp.known();
}

// The game wrote its save, and the mod could take no snapshot of the blood (Wounds was off for the whole run, or the
// save ran on a thread that is not the field's). The blood file of the save as it was BEFORE this write (`was`)
// still holds the blood of this save: it gets the new stamp (`now`), so the next load finds it. True: `file` was
// of the save before the write and has the new stamp now. False: `file` is not such a file, and it is not changed.
inline bool restamp(std::vector<uint8_t>& file, const SaveStamp& was, const SaveStamp& now) noexcept {
    SaveStamp held;
    if (!was.known() || !now.known() || !fileStamp(file.data(), file.size(), held) || !(held == was)) return false;
    std::memcpy(file.data() + 4, &now.size, 8);
    std::memcpy(file.data() + 12, &now.mark, 8);
    return true;
}

// Which blood file belongs to the save that the game loaded. `loaded` is the stamp of the game's save file after
// the load; `save` and `checkpoint` are the stamps of the two blood files (not known: no such file).
enum class BloodFile { none, save, checkpoint };
inline BloodFile bloodFileFor(const SaveStamp& loaded, const SaveStamp& save, const SaveStamp& checkpoint) noexcept {
    if (save.known() && save == loaded) return BloodFile::save; // (a stamp that is not known agrees with no file)
    if (checkpoint.known() && checkpoint == loaded) return BloodFile::checkpoint;
    return BloodFile::none;
}

} // namespace fp::floorfield
