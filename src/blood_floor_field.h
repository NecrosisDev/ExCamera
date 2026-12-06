// Blood on the floor as a liquid with a volume. Engine-free.
//
// The floor holds a depth of blood in each cell (cm, which is also mL for each cm2). Nothing here draws a
// shape. Four operations change the field, and each one keeps the total volume:
//   deposit  blood lands (a drop, or the flow of a wound) as millilitres at a place;
//   relax    liquid deeper than the pool depth runs to lower neighbours, so pools form, grow, and merge;
//   sweep    a body part or a foot on the floor takes liquid from the cells under it, carries it, and
//            leaves a thin film until its load is gone. A dry floor gives nothing;
//   dry      wet blood becomes a dried stain. A stain stays, and nothing can move it.
// docs/BLOOD-FLUID-SCOPE.md has the model and what is not built yet (the level's floor height).
#pragma once
#include "blood_fluid.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>

namespace fp::floorfield {

inline constexpr int tileCells = 64;        // cells along one side of a tile
inline constexpr float cellCm = 1.f;        // one cell is 1 cm by 1 cm, so depth (cm) is mL in the cell
inline constexpr unsigned tileLimit = 1024; // 1,024 tiles of 64 cm by 64 cm: 419 m2 of floor with blood on it (50 MB)
inline constexpr unsigned vacatedLimit = 64; // places of recycled tiles that wait for the picture to forget them
inline constexpr int restPasses = 8;        // a tile with no flow for this many passes is at rest
inline constexpr float wetEps = 1e-5f;      // less liquid than this in a cell is none
inline constexpr float restChangeCm = 1e-5f; // a pass that moves less than 0.1 micrometre in each cell is no flow
inline constexpr unsigned stepLimit = 24;   // tiles that one relax pass steps at most
inline constexpr float levelBandCm = 60.f;  // two floors at one place are two levels when they are this far apart

// Tuning values (blood_fluid.h, [BloodTuning]).
inline float filmDepthCm() noexcept { return fp::blood::tune(fp::blood::Tune::floorFilmCm); }     // the film a swept floor keeps
inline float carryDepthCm() noexcept { return fp::blood::tune(fp::blood::Tune::floorCarryCm); }   // the layer a part carries under its contact area
inline float sweepTake() noexcept { return fp::blood::tune(fp::blood::Tune::floorSweepTake); }    // share of the liquid that one pass takes
inline float dryCmPerSec() noexcept { return filmDepthCm() / fp::blood::tune(fp::blood::Tune::floorFilmDrySec); }

struct Tile {
    int tx = 0, tz = 0;
    float y = 0.f;       // the height of its floor (cm): a floor above or below it at the same place has its own tile
    bool used = false;
    bool dirty = false;  // changed after the last takeDirty(): the picture of this tile is old
    uint32_t version = 0; // counts its changes: a picture that holds another version of this tile is old
    bool hasWet = false; // some cell holds wet blood
    int rest = 0;        // passes with no flow in this tile
    uint32_t touched = 0; // the field's pass count when blood last landed or moved here
    float depth[tileCells * tileCells]{}; // wet blood: liquid and film (cm)
    float dry[tileCells * tileCells]{};   // dried blood: a stain (cm). It does not move.
    float delta[tileCells * tileCells]{}; // scratch of relax
    bool pending = false;                 // delta holds something
};

// A thing that touches the floor: a body part, or a foot. It carries its blood in lanes across its width (at
// right angles to its motion). Each lane takes and gives by itself, so one lane runs out before another and a
// trail ends in streaks, not in one straight edge.
inline constexpr int laneCount = 14;
struct Contact {
    float x = 0.f, z = 0.f;
    bool down = false;
    float loadMl = 0.f;       // blood that it carries: the sum of its lanes
    float lane[laneCount]{};  // blood in each lane (mL)
    float dirX = 1.f, dirZ = 0.f; // its last direction of motion: the lanes lie across it
};

// The tiles: one block of memory, taken at the first blood (not at the start of the program, and with no
// exception). Before that, and if the memory is refused, it holds no tile and all blood counts as lost.
class TileStore {
public:
    ~TileStore() { delete[] tiles_; }
    TileStore() = default;
    TileStore(const TileStore&) = delete;
    TileStore& operator=(const TileStore&) = delete;
    bool make() noexcept {
        if (!tiles_ && !refused_) {
            tiles_ = new (std::nothrow) Tile[tileLimit];
            refused_ = !tiles_;
        }
        return tiles_ != nullptr;
    }
    size_t size() const noexcept { return tiles_ ? tileLimit : 0; }
    Tile& operator[](size_t i) noexcept { return tiles_[i]; }
    const Tile& operator[](size_t i) const noexcept { return tiles_[i]; }
    Tile* begin() noexcept { return tiles_; }
    Tile* end() noexcept { return tiles_ ? tiles_ + tileLimit : nullptr; }
    const Tile* begin() const noexcept { return tiles_; }
    const Tile* end() const noexcept { return tiles_ ? tiles_ + tileLimit : nullptr; }
    const Tile* data() const noexcept { return tiles_; }

private:
    Tile* tiles_ = nullptr;
    bool refused_ = false;
};

// A place whose tile went to new blood: the picture must forget what it showed there.
struct Vacated { int tx, tz; float y; };

class Field {
public:

    // The floor's height (cm) at a place, relative to any level. 0 until the level's floor is read; a test
    // gives it a slope.
    float tiltX = 0.f, tiltZ = 0.f;
    float floorHeight(float x, float z) const noexcept { return tiltX * x + tiltZ * z; }

    // The floor that the next deposit, sweep, or read is on (its height, cm). A level is a band of levelBandCm
    // round a tile's own height, so a balcony and the floor under it do not share blood.
    void atFloor(float y) noexcept { if (std::isfinite(y)) level_ = y; }

    void clear() noexcept {
        for (Tile& t : tiles_) t.used = false;
        std::memset(slot_, 0, sizeof slot_);
        lost_ = recycled_ = 0.0;
        pass_ = 0;
        vacatedCount_ = 0;
    }

    // Blood lands: `ml` spread evenly over a disc of `radiusCm` (the splash of a drop; 0 for one cell).
    void deposit(float x, float z, float ml, float radiusCm = 0.f) noexcept {
        if (!(ml > 0.f) || !std::isfinite(x + z + ml)) return;
        const int cx = cellOf(x), cz = cellOf(z), r = int(std::ceil((std::max)(radiusCm, 0.f)));
        int cells = 0;
        for (int dz = -r; dz <= r; ++dz)
            for (int dx = -r; dx <= r; ++dx)
                if (float(dx * dx + dz * dz) <= radiusCm * radiusCm + 0.01f) ++cells;
        const float each = ml / float((std::max)(cells, 1));
        for (int dz = -r; dz <= r; ++dz)
            for (int dx = -r; dx <= r; ++dx)
                if (float(dx * dx + dz * dz) <= radiusCm * radiusCm + 0.01f) add(cx + dx, cz + dz, each);
    }

    // Liquid runs to lower neighbours. A wet cell beside a dry one keeps the pool depth (the edge of a pool
    // stands; it does not thin out without end); wet cells level among themselves. A tile whose liquid is at
    // rest is not stepped, unless a tile beside it is awake. Returns the tiles that were stepped.
    unsigned relax(int iterations = 1) noexcept {
        static const int nx[8] = {1, -1, 0, 0, 1, 1, -1, -1}, nz[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        static const float weight[8] = {0.15f, 0.15f, 0.15f, 0.15f, 0.05f, 0.05f, 0.05f, 0.05f};
        const float pool = fp::blood::tune(fp::blood::Tune::poolDepthCm), film = filmDepthCm();
        const unsigned count = unsigned(tiles_.size());
        const float levelWas = level_;
        raise_ = false; // the flow between tiles does not change a tile's height
        unsigned stepped = 0;
        for (int it = 0; it < iterations; ++it) {
            ++pass_;
            // A tile is stepped when it is awake, or when a tile beside it is awake (its edge may have to give).
            for (unsigned ti = 0; ti < count; ++ti) {
                step_[ti] = tiles_[ti].used && tiles_[ti].hasWet && tiles_[ti].rest < restPasses;
                done_[ti] = false;
            }
            for (unsigned ti = 0; ti < count; ++ti) {
                const Tile& t = tiles_[ti];
                if (!t.used || !t.hasWet || t.rest >= restPasses) continue;
                level_ = t.y;
                for (int k = 0; k < 8; ++k)
                    if (const Tile* n = find(t.tx + nx[k], t.tz + nz[k]))
                        if (n->hasWet) step_[size_t(n - tiles_.data())] = true;
            }
            // The cost of one pass has a ceiling: at most stepLimit tiles. The others wait for the next pass
            // (their blood runs a little later), and the start moves on so that each tile gets its turn.
            unsigned inPass = 0;
            const unsigned start = cursor_;
            for (unsigned n = 0; n < count; ++n) {
                const unsigned ti = (start + n) % count;
                if (!step_[ti]) continue;
                if (inPass == stepLimit) { cursor_ = ti; break; }
                ++inPass;
                ++stepped;
                done_[ti] = true;
                level_ = tiles_[ti].y; // its neighbours are the tiles of its own level
                const int bx = tiles_[ti].tx * tileCells, bz = tiles_[ti].tz * tileCells;
                for (int iz = 0; iz < tileCells; ++iz)
                    for (int ix = 0; ix < tileCells; ++ix) {
                        // Each cell gives to its lower neighbours. (A pair is handled by its higher cell, so a
                        // cell at the border of a tile can give into a tile that does not exist yet.)
                        const float d = tiles_[ti].depth[iz * tileCells + ix];
                        if (!(d > film)) continue;
                        const int x = bx + ix, z = bz + iz;
                        const float hi = d + floorHeight(float(x), float(z)), edge = pool * edgeFactor(x, z);
                        for (int k = 0; k < 8; ++k) {
                            const int ox = x + nx[k], oz = z + nz[k];
                            const float od = depthCell(ox, oz), ho = od + floorHeight(float(ox), float(oz));
                            if (!(hi > ho)) continue;
                            // To a wet cell it gives down to the film (wet cells level). To a dry cell it gives
                            // only what stands above the pool depth: the edge of a pool stands.
                            const float movable = d - (od > film ? film : edge);
                            if (!(movable > 0.f)) continue;
                            const float amount = weight[k] * (std::min)(hi - ho, movable);
                            if (!(amount > 1e-7f)) continue;
                            addDelta(x, z, -amount);
                            addDelta(ox, oz, amount);
                        }
                    }
            }
            for (unsigned ti = 0; ti < count; ++ti) {
                Tile& t = tiles_[ti];
                if (!t.used || (!t.pending && !done_[ti])) continue; // nothing came in and it was not stepped
                t.pending = false;
                float most = 0.f;
                bool wet = false;
                for (int i = 0; i < tileCells * tileCells; ++i) {
                    if (t.delta[i] != 0.f) {
                        most = (std::max)(most, std::fabs(t.delta[i]));
                        t.depth[i] += t.delta[i];
                        t.delta[i] = 0.f;
                    }
                    wet = wet || t.depth[i] > wetEps;
                }
                t.hasWet = wet;
                if (most > restChangeCm) { t.rest = 0; t.dirty = true; ++t.version; t.touched = pass_; }
                else if (done_[ti] && t.rest < restPasses) ++t.rest; // a tile that waited for its turn is not at rest
            }
        }
        level_ = levelWas;
        raise_ = true;
        return stepped;
    }

    // Time passes: wet blood dries from its top at one rate (FloorFilmDrySec for a film), so a film is a stain
    // in minutes and a pool takes much longer. Dried blood stays where it is.
    void dry(float seconds) noexcept {
        const float lose = dryCmPerSec() * seconds;
        if (!(lose > 0.f)) return;
        for (Tile& t : tiles_) {
            if (!t.used || !t.hasWet) continue;
            bool wet = false;
            for (int i = 0; i < tileCells * tileCells; ++i) {
                const float e = (std::min)(t.depth[i], lose);
                if (e > 0.f) { t.depth[i] -= e; t.dry[i] += e; }
                wet = wet || t.depth[i] > wetEps;
            }
            t.hasWet = wet;
            t.dirty = true; ++t.version;
        }
    }

    // The contact is on the floor at (x, z) with a round footprint of `radiusCm`. Call it each step while the
    // part touches the floor, and lift() when it does not. Between two calls the part slid from the last place;
    // a move of more than its own footprint is a lift and a landing (a caller that skipped steps, or a jump of
    // the body), so nothing is drawn between the two places. Returns the millilitres that the part took.
    float sweep(Contact& c, float x, float z, float radiusCm) noexcept {
        if (!std::isfinite(x + z) || !(radiusCm > 0.f)) return 0.f;
        float dx = c.down ? x - c.x : 0.f, dz = c.down ? z - c.z : 0.f;
        float dist = std::sqrt(dx * dx + dz * dz);
        const bool slid = c.down && dist <= 2.f * radiusCm + 4.f;
        if (!slid) dist = 0.f;
        const bool moves = dist > 1e-4f;
        if (moves) { c.dirX = dx / dist; c.dirZ = dz / dist; }
        const int r = int(std::ceil(radiusCm));
        // A part with no blood over a floor with no blood: nothing to do. (Most parts, most of the time.)
        if (!(c.loadMl > 0.f) && !anyTileNear(x, z, float(r) + dist + 1.f)) {
            c.x = x; c.z = z; c.down = true;
            return 0.f;
        }
        const float filmCm = filmDepthCm(), takeShare = sweepTake();
        const float capacity = carryDepthCm() * 3.14159f * radiusCm * radiusCm;
        const int steps = slid ? (std::max)(1, int(std::ceil(dist / 0.5f))) : 1;
        dx = c.dirX; dz = c.dirZ;
        const float fromX = slid ? c.x : x, fromZ = slid ? c.z : z;
        float taken = 0.f;
        // The part presses hardest along its middle line and least at its sides (1 .. 0.35). A lane under more
        // pressure holds less, takes more, and leaves a thinner film.
        auto pressure = [](float u) { return 1.f - 0.65f * u * u; };
        float laneCap[laneCount];
        {
            float sum = 0.f;
            for (int k = 0; k < laneCount; ++k) {
                const float u = (float(k) + 0.5f) / float(laneCount) * 2.f - 1.f;
                laneCap[k] = std::sqrt((std::max)(1.f - u * u, 0.02f)) * (1.6f - pressure(u)); // chord of the disc x how much it holds
                sum += laneCap[k];
            }
            for (float& cap : laneCap) cap *= capacity / sum;
        }
        for (int s = 1; s <= steps; ++s) {
            const float px = fromX + (x - fromX) * float(s) / float(steps), pz = fromZ + (z - fromZ) * float(s) / float(steps);
            const int cx = cellOf(px), cz = cellOf(pz);
            for (int oz = -r; oz <= r; ++oz)
                for (int ox = -r; ox <= r; ++ox) {
                    if (float(ox * ox + oz * oz) > radiusCm * radiusCm) continue;
                    // Where this cell is across the part (-1 .. 1), and its lane.
                    const float u = (float(ox) * -dz + float(oz) * dx) / radiusCm;
                    const int k = (std::min)(laneCount - 1, (std::max)(0, int((u + 1.f) * 0.5f * float(laneCount))));
                    // The contact is not even: skin and cloth touch in streaks that run a long way along the motion,
                    // and in patches. Both come from the place on the floor, so a second pass meets the same floor.
                    const float wx = float(cx + ox), wz = float(cz + oz);
                    const float across = wx * -dz + wz * dx, along = wx * dx + wz * dz;
                    const float streak = noise(across / 1.3f, along / 34.f), patch = noise(wx / 7.f, wz / 7.f);
                    const float touch = (0.25f + 0.75f * streak) * (0.55f + 0.45f * patch);
                    const float d = depthCell(cx + ox, cz + oz);
                    // The film that a lane leaves: thinner under pressure, and thinner the less the lane carries.
                    const float film = filmCm * touch * (1.45f - pressure(u)) * std::sqrt((std::min)(c.lane[k] / laneCap[k], 1.f));
                    if (d > film) {
                        // More wet blood than this lane leaves behind. Liquid (above the film depth): the lane takes
                        // most of it. A film that is thicker than the lane's own: the lane wipes part of it away, so a
                        // line of drops under a body does not stay as a line. Dried blood is not in `d`: it stays.
                        const float liquid = (std::max)(d - (std::max)(film, filmCm), 0.f), wetFilm = d - film - liquid;
                        float take = takeShare * (0.5f + 0.5f * pressure(u)) * (0.4f + 0.6f * touch) * liquid + (moves ? 0.3f * touch * wetFilm : 0.f); // only a part that slides wipes a film
                        // A part that does not move pushes nothing: its lane takes only what it can still hold. So
                        // a body that lies in its pool leaves the pool at rest.
                        if (!moves) take = (std::min)(take, (std::max)(laneCap[k] - c.lane[k], 0.f));
                        if (!(take > 0.f)) continue;
                        add(cx + ox, cz + oz, -take);
                        c.lane[k] += take;
                        taken += take;
                    } else if (d < film) { // a drier floor: the lane leaves a film while its load lasts
                        float give = (std::min)(film - d, c.lane[k]);
                        // The last of a lane (2% of what it can hold) goes down in one piece: the lane is then empty,
                        // and a part that is empty over a dry floor makes no tile.
                        if (c.lane[k] - give < 0.02f * laneCap[k]) give = c.lane[k];
                        if (!(give > 0.f)) continue;
                        add(cx + ox, cz + oz, give);
                        c.lane[k] -= give;
                    }
                }
            // What a lane cannot carry leaves it. A middle lane pushes it ahead (a bow wave). A lane near a side lets
            // it out past that side, so the trail gets ridges at its edges. With no motion it stays below the part.
            for (int k = 0; k < laneCount; ++k) {
                const float excess = c.lane[k] - laneCap[k];
                if (!(excess > 0.f)) continue;
                c.lane[k] = laneCap[k];
                const float u = (float(k) + 0.5f) / float(laneCount) * 2.f - 1.f;
                const float side = std::fabs(u) > 0.45f ? (u > 0.f ? 1.f : -1.f) : 0.f;
                const float ahead = !moves ? 0.f : (side != 0.f ? radiusCm * 0.2f : radiusCm + 1.5f);
                const float out = !moves ? u * radiusCm : (side != 0.f ? side * (radiusCm + 1.5f) : u * radiusCm);
                deposit(px + dx * ahead - dz * out, pz + dz * ahead + dx * out, excess, 1.f);
            }
        }
        c.loadMl = 0.f;
        for (float v : c.lane) c.loadMl += v;
        c.x = x;
        c.z = z;
        c.down = true;
        return taken;
    }
    static void lift(Contact& c) noexcept { c.down = false; }

    float depthAt(float x, float z) const noexcept { return depthCell(cellOf(x), cellOf(z)); } // wet blood
    // True when a tile of the floor that atFloor() named lies within `reachCm` of the place: blood may be there.
    bool bloodNear(float x, float z, float reachCm) const noexcept { return anyTileNear(x, z, reachCm); }
    float dryAt(float x, float z) const noexcept {
        const int cx = cellOf(x), cz = cellOf(z), tx = tileOf(cx), tz = tileOf(cz);
        const Tile* t = find(tx, tz);
        return t ? t->dry[index(cx, cz, tx, tz)] : 0.f;
    }

    // Millilitres on the floor, wet and dried. With the loads of all contacts, lostMl(), and recycledMl() it is constant.
    double totalMl() const noexcept { return wetMl() + dryMl(); }
    double wetMl() const noexcept { return sum(&Tile::depth); }
    double dryMl() const noexcept { return sum(&Tile::dry); }
    double lostMl() const noexcept { return lost_; }         // blood that found no tile (each tile holds wet blood)
    double recycledMl() const noexcept { return recycled_; } // dried stains that gave their tile to new blood
    unsigned tilesUsed() const noexcept {
        unsigned n = 0;
        for (const Tile& t : tiles_) n += t.used ? 1u : 0u;
        return n;
    }
    const TileStore& tiles() const noexcept { return tiles_; }

    // A tile that was saved comes back (blood_floor_memory.h): its place, its floor's height, and its cells of wet
    // and dried blood (a null array is all zero). False: the field has no tile for it, and its blood counts as lost.
    bool restoreTile(int tx, int tz, float y, const float* depth, const float* dry) noexcept {
        const float levelWas = level_;
        level_ = y;
        Tile* t = find(tx, tz) ? nullptr : findOrMake(tx, tz); // a place that holds a tile already is not written over
        level_ = levelWas;
        if (!t) {
            for (int i = 0; i < tileCells * tileCells; ++i) lost_ += double((depth ? depth[i] : 0.f) + (dry ? dry[i] : 0.f)) * double(cellCm * cellCm);
            return false;
        }
        bool wet = false;
        for (int i = 0; i < tileCells * tileCells; ++i) {
            t->depth[i] = depth ? depth[i] : 0.f;
            t->dry[i] = dry ? dry[i] : 0.f;
            wet = wet || t->depth[i] > wetEps;
        }
        t->hasWet = wet;
        return true;
    }

    // The places of recycled tiles since the last call, one time: f(place). The picture clears them.
    template <class F>
    void takeVacated(F&& f) {
        for (unsigned i = 0; i < vacatedCount_; ++i) f(static_cast<const Vacated&>(vacated_[i]));
        vacatedCount_ = 0;
    }
    bool vacatedOverflow() const noexcept { return vacatedCount_ == vacatedLimit; } // the picture must be made again

    // Each tile whose picture is old, one time: f(tile). A tile that was recycled comes with its new place.
    template <class F>
    unsigned takeDirty(F&& f) {
        unsigned n = 0;
        for (Tile& t : tiles_) {
            if (!t.used || !t.dirty) continue;
            t.dirty = false;
            f(static_cast<const Tile&>(t));
            ++n;
        }
        return n;
    }

private:
    static int cellOf(float v) noexcept { return int(std::floor(v / cellCm)); }
    static int tileOf(int cell) noexcept { return cell >= 0 ? cell / tileCells : -((-cell - 1) / tileCells) - 1; }
    // Smooth noise of a place, 0..1: the same place gives the same value.
    static float noise(float fx, float fz) noexcept {
        auto hash = [](int a, int b) {
            uint32_t h = uint32_t(a) * 374761393u + uint32_t(b) * 668265263u;
            h = (h ^ (h >> 13)) * 1274126177u;
            return float((h ^ (h >> 16)) & 0xFFFFu) / 65535.f;
        };
        const int ix = int(std::floor(fx)), iz = int(std::floor(fz));
        float ux = fx - float(ix), uz = fz - float(iz);
        ux = ux * ux * (3.f - 2.f * ux);
        uz = uz * uz * (3.f - 2.f * uz);
        const float a = hash(ix, iz) + (hash(ix + 1, iz) - hash(ix, iz)) * ux;
        const float b = hash(ix, iz + 1) + (hash(ix + 1, iz + 1) - hash(ix, iz + 1)) * ux;
        return a + (b - a) * uz;
    }
    // The pool's edge depth changes a little from place to place (0.9 to 1.1), so that a pool's outline is
    // not a perfect figure of the grid.
    static float edgeFactor(int x, int z) noexcept { return 0.9f + 0.2f * noise(float(x) / 11.f, float(z) / 11.f); }
    double sum(float (Tile::*cells)[tileCells * tileCells]) const noexcept {
        double total = 0.0;
        for (const Tile& t : tiles_)
            if (t.used)
                for (float d : t.*cells) total += double(d);
        return total * double(cellCm * cellCm);
    }
    // Tiles by place: a table of 1024 slots with linear probing. A slot holds a tile's index + 1, or 0.
    static unsigned slotOf(int tx, int tz) noexcept { return (uint32_t(tx) * 73856093u ^ uint32_t(tz) * 19349663u) & (slotCount - 1u); }
    bool onLevel(const Tile& t) const noexcept { return std::fabs(t.y - level_) < levelBandCm; }
    const Tile* find(int tx, int tz) const noexcept {
        if (last_ < tiles_.size() && tiles_[last_].used && tiles_[last_].tx == tx && tiles_[last_].tz == tz && onLevel(tiles_[last_]))
            return &tiles_[last_];
        for (unsigned at = slotOf(tx, tz); slot_[at]; at = (at + 1u) & (slotCount - 1u)) {
            const Tile& t = tiles_[slot_[at] - 1u];
            if (t.tx == tx && t.tz == tz && onLevel(t)) { last_ = size_t(slot_[at] - 1u); return &t; }
        }
        return nullptr;
    }
    void enter(size_t index) noexcept {
        unsigned at = slotOf(tiles_[index].tx, tiles_[index].tz);
        while (slot_[at]) at = (at + 1u) & (slotCount - 1u);
        slot_[at] = uint16_t(index + 1u);
    }
    // True when a tile of this level lies within `reach` of the place.
    bool anyTileNear(float x, float z, float reach) const noexcept {
        const int x0 = tileOf(cellOf(x - reach)), x1 = tileOf(cellOf(x + reach)), z0 = tileOf(cellOf(z - reach)), z1 = tileOf(cellOf(z + reach));
        for (int tz = z0; tz <= z1; ++tz)
            for (int tx = x0; tx <= x1; ++tx)
                if (find(tx, tz)) return true;
        return false;
    }
    Tile* findOrMake(int tx, int tz) noexcept {
        if (const Tile* found = find(tx, tz)) {
            // The tile's height is the highest floor that blood met in it (on its level). The picture hides blood
            // on a surface that is more than a few cm above the stored height, and shows it far below: so a low
            // first value, a step, or a ramp must not fix the height.
            Tile* t = const_cast<Tile*>(found);
            if (raise_ && level_ > t->y + 0.5f) { t->y = level_; t->dirty = true; ++t->version; }
            return t;
        }
        if (!tiles_.make()) return nullptr;
        size_t pick = tiles_.size();
        for (size_t i = 0; i < tiles_.size() && pick == tiles_.size(); ++i)
            if (!tiles_[i].used) pick = i;
        if (pick == tiles_.size()) {
            // The field is full. The dried stain that was touched the longest time ago gives its tile. A tile
            // with wet blood never does.
            for (size_t i = 0; i < tiles_.size(); ++i)
                if (!tiles_[i].hasWet && !tiles_[i].pending && tiles_[i].touched != pass_ &&
                    (pick == tiles_.size() || tiles_[i].touched < tiles_[pick].touched))
                    pick = i; // (not a tile with blood on its way in: `pending`, or made in this pass)
            if (pick == tiles_.size()) return nullptr;
            for (float d : tiles_[pick].dry) recycled_ += double(d) * double(cellCm * cellCm);
            for (float d : tiles_[pick].depth) recycled_ += double(d) * double(cellCm * cellCm);
            // Its old place leaves the table: the table is made again (this is rare). The picture forgets it.
            if (vacatedCount_ < vacatedLimit) vacated_[vacatedCount_++] = {tiles_[pick].tx, tiles_[pick].tz, tiles_[pick].y};
            tiles_[pick].used = false;
            std::memset(slot_, 0, sizeof slot_);
            for (size_t i = 0; i < tiles_.size(); ++i)
                if (tiles_[i].used) enter(i);
        }
        Tile& t = tiles_[pick];
        t.used = true; t.tx = tx; t.tz = tz; t.y = level_; t.pending = false;
        t.dirty = true; ++t.version; t.hasWet = false; t.rest = 0; t.touched = pass_;
        std::memset(t.depth, 0, sizeof t.depth);
        std::memset(t.dry, 0, sizeof t.dry);
        std::memset(t.delta, 0, sizeof t.delta);
        enter(pick);
        last_ = pick;
        return &t;
    }
    static int index(int x, int z, int tx, int tz) noexcept { return (z - tz * tileCells) * tileCells + (x - tx * tileCells); }
    float depthCell(int x, int z) const noexcept {
        const int tx = tileOf(x), tz = tileOf(z);
        const Tile* t = find(tx, tz);
        return t ? t->depth[index(x, z, tx, tz)] : 0.f;
    }
    void add(int x, int z, float amount) noexcept {
        const int tx = tileOf(x), tz = tileOf(z);
        if (Tile* t = findOrMake(tx, tz)) {
            float& d = t->depth[index(x, z, tx, tz)];
            d += amount;
            t->hasWet = t->hasWet || d > wetEps;
            // A change that no eye can see (less than 0.01 micrometre) does not wake the tile or its picture: a
            // part that lies on a film comes to its balance in ever smaller steps.
            if (std::fabs(amount) > 1e-6f) { t->rest = 0; t->dirty = true; ++t->version; t->touched = pass_; }
        } else lost_ += double(amount) * double(cellCm * cellCm);
    }
    void addDelta(int x, int z, float amount) noexcept {
        const int tx = tileOf(x), tz = tileOf(z);
        if (Tile* t = findOrMake(tx, tz)) {
            t->delta[index(x, z, tx, tz)] += amount;
            t->pending = true;
        } else lost_ += double(amount) * double(cellCm * cellCm);
    }

    TileStore tiles_;
    bool step_[tileLimit]{}, done_[tileLimit]{};
    static constexpr unsigned slotCount = 4096; // a probe must meet an empty slot: the table is never more than a quarter full
    static_assert(slotCount >= 4 * tileLimit && (slotCount & (slotCount - 1)) == 0, "the tile table is too small");
    uint16_t slot_[slotCount]{};
    Vacated vacated_[vacatedLimit]{};
    unsigned vacatedCount_ = 0;
    mutable size_t last_ = 0;
    float level_ = 0.f;
    bool raise_ = true;
    uint32_t pass_ = 0;
    unsigned cursor_ = 0; // where the next pass starts when a pass met its limit
    double lost_ = 0.0, recycled_ = 0.0;
};

} // namespace fp::floorfield
