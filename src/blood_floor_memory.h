// The floor blood of the areas that the player left (docs/BLOOD-FLUID-SCOPE.md, "Saved blood"). Engine-free.
//
// The field (blood_floor_field.h) holds the blood of the area that the player is in. When the player leaves an
// area, its blood goes into this memory under the area's key. When the player comes back, the blood goes back
// into the field, and the time away dries it by the field's own rule. The key is a number that the caller gets
// from the game: the same area gives the same key, and 0 is "no area" (nothing is kept, nothing comes back).
//
// The memory lives as long as the program: it is not a file. Its size has a ceiling (savedTileLimit tiles in
// all areas). When a new save does not fit, the area that was left the longest time ago goes, whole.
#pragma once
#include "blood_floor_field.h"
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>

namespace fp::floorfield {

inline constexpr unsigned savedAreaLimit = 32;   // areas with blood that the memory holds at most
inline constexpr unsigned savedTileLimit = 2048; // tiles in all areas: 64 MB at most (a tile with wet and dried blood is 32 KB)

class Memory {
public:
    // The player leaves the area `key` at `nowSec`: the field's blood is kept. An older save of that key is
    // replaced. Returns the tiles that were kept. The field is not changed (the caller clears it).
    unsigned save(uint64_t key, const Field& field, double nowSec) noexcept {
        if (!key) return 0;
        drop(key);
        unsigned count = 0;
        for (const Tile& t : field.tiles()) count += t.used && has(t) ? 1u : 0u;
        if (!count) return 0;
        if (count > savedTileLimit) { ++refused_; return 0; }
        while (tiles_ + count > savedTileLimit || areaCount_ == savedAreaLimit) evictOldest();
        Area area;
        area.tiles.reset(new (std::nothrow) SavedTile[count]);
        if (!area.tiles) { ++refused_; return 0; }
        unsigned n = 0;
        for (const Tile& t : field.tiles()) {
            if (!t.used || !has(t)) continue;
            SavedTile& s = area.tiles[n];
            s.tx = t.tx; s.tz = t.tz; s.y = t.y;
            if (!copy(s.depth, t.depth) || !copy(s.dry, t.dry)) { ++refused_; return 0; } // no memory: this area is not kept
            ++n;
        }
        area.key = key; area.count = n; area.leftAtSec = nowSec;
        tiles_ += n;
        areas_[areaCount_++] = std::move(area);
        return n;
    }

    // The player is in the area `key` at `nowSec`: its blood goes back into the field (which the caller cleared),
    // and the time away dries it. The memory forgets that area: the field is its blood now. Returns the tiles
    // that came back; `awaySec`, when given, gets the time away.
    unsigned restore(uint64_t key, Field& field, double nowSec, double* awaySec = nullptr) noexcept {
        if (awaySec) *awaySec = 0.0;
        Area* area = find(key);
        if (!area) return 0;
        unsigned back = 0;
        for (unsigned i = 0; i < area->count; ++i) {
            const SavedTile& s = area->tiles[i];
            back += field.restoreTile(s.tx, s.tz, s.y, s.depth.get(), s.dry.get()) ? 1u : 0u;
        }
        const double away = nowSec > area->leftAtSec ? nowSec - area->leftAtSec : 0.0;
        if (away > 0.0) field.dry(float(away));
        if (awaySec) *awaySec = away;
        drop(key);
        return back;
    }

    void clear() noexcept {
        for (Area& a : areas_) a = {};
        areaCount_ = tiles_ = 0;
    }

    // The areas as they are kept, for the save file (blood_floor_save.h). A null array of a tile is all zero.
    struct TileView { int tx = 0, tz = 0; float y = 0.f; const float* depth = nullptr; const float* dry = nullptr; };
    uint64_t areaKey(unsigned area) const noexcept { return areas_[area].key; }
    double areaLeftAt(unsigned area) const noexcept { return areas_[area].leftAtSec; }
    unsigned areaTiles(unsigned area) const noexcept { return areas_[area].count; }
    TileView areaTile(unsigned area, unsigned tile) const noexcept {
        const SavedTile& s = areas_[area].tiles[tile];
        return {s.tx, s.tz, s.y, s.depth.get(), s.dry.get()};
    }
    // An area from a save file: `count` tiles, left at `leftAtSec`. It replaces an older save of that key, and the
    // ceilings of save() apply. False: it was not kept.
    bool add(uint64_t key, double leftAtSec, const TileView* tiles, unsigned count) noexcept {
        if (!key || !count || count > savedTileLimit) return false;
        drop(key);
        while (tiles_ + count > savedTileLimit || areaCount_ == savedAreaLimit) evictOldest();
        Area area;
        area.tiles.reset(new (std::nothrow) SavedTile[count]);
        if (!area.tiles) { ++refused_; return false; }
        static const float none[cells]{};
        for (unsigned i = 0; i < count; ++i) {
            SavedTile& s = area.tiles[i];
            s.tx = tiles[i].tx; s.tz = tiles[i].tz; s.y = tiles[i].y;
            if (!copy(s.depth, tiles[i].depth ? tiles[i].depth : none) || !copy(s.dry, tiles[i].dry ? tiles[i].dry : none)) { ++refused_; return false; }
        }
        area.key = key; area.count = count; area.leftAtSec = leftAtSec;
        tiles_ += count;
        areas_[areaCount_++] = std::move(area);
        return true;
    }
    bool holds(uint64_t key) const noexcept { return key && const_cast<Memory*>(this)->find(key) != nullptr; }
    unsigned areas() const noexcept { return areaCount_; }
    unsigned tiles() const noexcept { return tiles_; }
    unsigned evicted() const noexcept { return evicted_; } // areas that went because the memory was full
    unsigned refused() const noexcept { return refused_; } // saves that were not kept (too large, or no memory)

private:
    static constexpr int cells = tileCells * tileCells;
    struct SavedTile {
        int tx = 0, tz = 0;
        float y = 0.f;
        std::unique_ptr<float[]> depth, dry; // null: each cell is zero
    };
    struct Area {
        uint64_t key = 0;
        double leftAtSec = 0.0;
        unsigned count = 0;
        std::unique_ptr<SavedTile[]> tiles;
    };
    static bool any(const float* v) noexcept {
        for (int i = 0; i < cells; ++i)
            if (v[i] > 0.f) return true;
        return false;
    }
    static bool has(const Tile& t) noexcept { return any(t.depth) || any(t.dry); }
    static bool copy(std::unique_ptr<float[]>& to, const float* from) noexcept {
        if (!any(from)) return true;
        to.reset(new (std::nothrow) float[cells]);
        if (!to) return false;
        std::memcpy(to.get(), from, sizeof(float) * size_t(cells));
        return true;
    }
    Area* find(uint64_t key) noexcept {
        for (unsigned i = 0; i < areaCount_; ++i)
            if (areas_[i].key == key && key) return &areas_[i];
        return nullptr;
    }
    void remove(unsigned index) noexcept {
        tiles_ -= areas_[index].count;
        for (unsigned i = index; i + 1 < areaCount_; ++i) areas_[i] = std::move(areas_[i + 1]);
        areas_[--areaCount_] = {};
    }
    void drop(uint64_t key) noexcept {
        if (Area* a = find(key)) remove(unsigned(a - areas_));
    }
    void evictOldest() noexcept {
        if (!areaCount_) return;
        unsigned oldest = 0;
        for (unsigned i = 1; i < areaCount_; ++i)
            if (areas_[i].leftAtSec < areas_[oldest].leftAtSec) oldest = i;
        remove(oldest);
        ++evicted_;
    }

    Area areas_[savedAreaLimit];
    unsigned areaCount_ = 0, tiles_ = 0, evicted_ = 0, refused_ = 0;
};

// The key of an area from the 16 bytes of its name as the game keeps them: text, then zero bytes to the end.
// 0: the bytes are not a name (no first character, a byte that is not printable text, or text after a zero).
// `name`, when given, gets the text (17 bytes). The key is never 0 for a name.
inline uint64_t areaKeyOf(const char bytes[16], char* name = nullptr) noexcept {
    if (name) name[0] = 0;
    bool ended = false;
    uint64_t h = 1469598103934665603ull; // FNV-1a
    for (int i = 0; i < 16; ++i) {
        const unsigned char c = static_cast<unsigned char>(bytes[i]);
        if (c == 0) ended = true;
        else if (ended || c < 0x20 || c > 0x7E) return 0;
        h = (h ^ c) * 1099511628211ull;
    }
    if (!bytes[0]) return 0;
    if (name) { std::memcpy(name, bytes, 16); name[16] = 0; }
    return h ? h : 1;
}

// Which area's blood the field holds, and when the blood of an area comes back. The caller tells it each scene
// change (left) and gives it the area's key some times each second (step).
class Keeper {
public:
    static constexpr double settleSec = 0.5; // after a scene change the game's name of the area is not sure for a moment

    Memory memory;

    // The game loaded a scene (a new area, or the same area again): the field's blood is kept under the area
    // that it is of. The caller clears the field after this. Returns the tiles that were kept.
    unsigned left(const Field& field, double nowSec) noexcept {
        const unsigned kept = memory.save(area_, field, nowSec);
        area_ = 0;
        waitFrom_ = nowSec;
        return kept;
    }

    struct Arrival {
        bool arrived = false; // the field is of the area `key` from now
        bool swapped = false; // the field held another area's blood: that went to the memory, and the field was cleared
        unsigned tiles = 0;   // tiles that came back from the memory
        double awaySec = 0.0;
    };
    // `key` is the area that the player is in (0: not known now).
    Arrival step(Field& field, uint64_t key, double nowSec) noexcept {
        Arrival a;
        if (!key || key == area_) return a;
        if (!area_) {
            if (nowSec - waitFrom_ < settleSec) return a;
        } else {
            // The name changed with no scene change: the field's blood is of the old name.
            memory.save(area_, field, nowSec);
            field.clear();
            a.swapped = true;
        }
        a.tiles = memory.restore(key, field, nowSec, &a.awaySec);
        area_ = key;
        a.arrived = true;
        return a;
    }

    // The game loaded a save: `loaded` is the blood of that save (blood_floor_save.h decode). The blood of before
    // goes, also the field's (the caller clears what it keeps beside the field). The area that the player is in
    // comes back through step().
    void replace(Memory&& loaded, Field& field, double nowSec) noexcept {
        memory = std::move(loaded);
        field.clear();
        area_ = 0;
        waitFrom_ = nowSec;
    }

    // Wounds off, or a stop of the mod: no area's blood comes back.
    void forget() noexcept {
        if (memory.areas()) memory.clear();
        area_ = 0;
    }
    uint64_t area() const noexcept { return area_; }

private:
    uint64_t area_ = 0;      // the area that the field's blood is of; 0: not known (the field may hold new blood)
    double waitFrom_ = -1e9; // the last scene change
};

} // namespace fp::floorfield
