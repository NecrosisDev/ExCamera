// Blood on an item (a blade) as a liquid with a volume. Engine-free.
//
// The same idea as the floor field (blood_floor_field.h), on the item: a grid in the item's own frame holds a depth
// of wet blood in each cell (cm, which is mL for each cm2). Nothing here draws a shape.
//   build    the grid is made from the item's mesh: its long axis, its wide axis, and which cells are on the item;
//   deposit  a hit puts millilitres at a place on the item;
//   step     the film runs where gravity and the item's own motion push it (thin-film flow: speed = a h^2 / 3 nu).
//            A thin film stays behind. At an edge with nothing below it the blood collects as a hanging drop, and
//            the drop leaves when it holds one drop's volume. A swing gives a large push, so drops leave the tip
//            and are small;
//   dry      wet blood becomes a dried stain. A stain stays, and nothing moves it.
// Each operation keeps the total: in = wet + dry + hanging + dropped + dried beads.
// One layer: the two faces of a blade share it (docs/BLOOD-FLUID-SCOPE.md section 6c has why, and what is not built).
#pragma once
#include "blood_fluid.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

namespace fp::itemfield {

inline constexpr int maxAlong = 512, maxAcross = 96; // cells at most: along the long axis, across it
inline constexpr float baseCellCm = 0.25f;           // a cell is this size, or larger for an item that is too long or wide
inline constexpr float gravityCmS2 = 981.f;
// Whole blood: 3.5 mPa s and 1.06 g/cm3 (docs/BLOOD-TUNING.md has the sources). Kinematic viscosity in cm2/s.
inline constexpr float viscosityCm2S = 0.033f;
inline constexpr float holdCm = 0.003f;      // the film that stays on the surface (30 micrometres, 0.35 to 1.65 times this from place to place): it does not run
// Blood does not wet steel well (a contact angle of about 87 degrees on polished metal; docs/BLOOD-TUNING.md). So a
// thin film does not go onto a dry place: only liquid deeper than this above the film has a front that moves, under
// gravity. A harder push moves a thinner front. From place to place it is 0.5 to 1.5 times this. A game value: the
// real depth is larger, and then the blood of one hit (about 1 mL, an assumption) would not run at all.
inline constexpr float frontCm = 0.012f;
inline constexpr float holdLeastCm = 0.35f * holdCm; // the least film that a place holds
inline constexpr float flowEps = 1e-4f;      // free liquid less deep than this (1 micrometre) stays where it is
inline constexpr float wetEps = 1e-6f;       // less liquid than this in a cell is none
inline constexpr int subStepsMost = 8;       // a hard push (a swing) is stepped in parts, so the liquid can go 8 cells in one step
inline constexpr float stepShare = 0.5f;     // the largest share of a cell's free liquid that one step moves
inline constexpr float dropMinMl = 0.002f, dropMaxMl = 0.122f; // a drop under a hard swing; the largest measured drop from a weapon
inline constexpr float beadReachCm = 1.25f;  // hanging liquid within this distance collects into one bead
inline constexpr int restSteps = 8;         // steps with no flow before the field is at rest
inline constexpr float depthFullCm = 0.64f;  // the depth that a picture's texel holds at most (as the floor map)

// The push on an item's liquid from how the item's tip moves: gravity minus the tip's own acceleration (cm/s2, in
// the world, Y up). The acceleration comes from three places of the tip, so it is noisy: it is smoothed, and it is
// held to pushMostCmS2. A tip that goes faster than jumpCmS did not move there (the item was picked up, put away,
// or its pose was set): the motion starts again and that frame gives gravity only. So does a first frame, a
// frame of no time, and a frame after a pause.
inline constexpr float pushMostCmS2 = 40.f * 981.f, jumpCmS = 6000.f, pushSmooth = 0.35f, pushPauseSec = 0.25f;
struct Motion {
    float tip[3]{}, velocity[3]{}, accel[3]{};
    bool known = false;       // the tip's place is known
    bool hasVelocity = false; // and its velocity: the first velocity after a start is not an acceleration
};
// Returns the size of the tip's smoothed acceleration (cm/s2).
inline float pushFromMotion(Motion& m, const float tip[3], float dtSec, float pushWorld[3]) noexcept {
    pushWorld[0] = 0.f; pushWorld[1] = -981.f; pushWorld[2] = 0.f;
    auto restart = [&] {
        m = Motion{};
        if (tip && std::isfinite(tip[0] + tip[1] + tip[2])) { m.tip[0] = tip[0]; m.tip[1] = tip[1]; m.tip[2] = tip[2]; m.known = true; }
        return 0.f;
    };
    if (!tip || !std::isfinite(tip[0] + tip[1] + tip[2] + dtSec) || !m.known || !(dtSec > 0.001f) || dtSec > pushPauseSec) return restart();
    float velocity[3], speedSq = 0.f;
    for (int k = 0; k < 3; ++k) { velocity[k] = (tip[k] - m.tip[k]) / dtSec; speedSq += velocity[k] * velocity[k]; }
    if (speedSq > jumpCmS * jumpCmS) return restart();
    if (!m.hasVelocity) {
        for (int k = 0; k < 3; ++k) { m.velocity[k] = velocity[k]; m.tip[k] = tip[k]; }
        m.hasVelocity = true;
        return 0.f;
    }
    float sizeSq = 0.f;
    for (int k = 0; k < 3; ++k) {
        m.accel[k] += pushSmooth * ((velocity[k] - m.velocity[k]) / dtSec - m.accel[k]);
        m.velocity[k] = velocity[k];
        m.tip[k] = tip[k];
        sizeSq += m.accel[k] * m.accel[k];
    }
    float size = std::sqrt(sizeSq);
    if (!std::isfinite(size)) return restart();
    if (size > pushMostCmS2) { // the stored value is held too, so one bad frame is not felt for many frames
        for (float& a : m.accel) a *= pushMostCmS2 / size;
        size = pushMostCmS2;
    }
    for (int k = 0; k < 3; ++k) pushWorld[k] -= m.accel[k];
    return size;
}

struct Drop {
    float local[3]{}; // where it leaves the item, in the mesh's frame
    float ml = 0.f;
};

class Field {
public:
    Field() = default;
    Field(const Field&) = delete;
    Field& operator=(const Field&) = delete;
    ~Field() { release(); }

    // Makes the grid from a mesh: `vertexCount` vertices of 5 floats (u, v, x, y, z), three for each face. The long
    // axis is `longAxis` (0 to 2) or, when that is not valid, the axis with the largest size. Of the other two, the
    // larger size is the wide axis and the smaller is the thin axis (a blade's faces look along it). False: no grid.
    bool build(const float* vertices, size_t vertexCount, int longAxis) noexcept {
        release();
        if (!vertices || vertexCount < 3) return false;
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t i = 0; i < vertexCount; ++i) {
            const float* v = vertices + i * 5 + 2;
            if (!std::isfinite(v[0] + v[1] + v[2])) return false;
            for (int k = 0; k < 3; ++k) { lo[k] = (std::min)(lo[k], v[k]); hi[k] = (std::max)(hi[k], v[k]); }
        }
        const float size[3] = {hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]};
        if (longAxis < 0 || longAxis > 2) longAxis = size[0] >= size[1] && size[0] >= size[2] ? 0 : size[1] >= size[2] ? 1 : 2;
        const int a = (longAxis + 1) % 3, b = (longAxis + 2) % 3;
        long_ = longAxis;
        wide_ = size[a] >= size[b] ? a : b;
        thin_ = size[a] >= size[b] ? b : a;
        if (!(size[long_] > 0.5f)) return false;
        cell_ = (std::max)(baseCellCm, (std::max)(size[long_] / float(maxAlong - 1), size[wide_] / float(maxAcross - 1)));
        s0_ = lo[long_]; u0_ = lo[wide_];
        thinMid_ = 0.5f * (lo[thin_] + hi[thin_]);
        ns_ = (std::min)(int(size[long_] / cell_) + 1, maxAlong);
        nu_ = (std::min)(int(size[wide_] / cell_) + 1, maxAcross);
        const size_t n = size_t(ns_) * size_t(nu_);
        wet_ = new (std::nothrow) float[n](); dry_ = new (std::nothrow) float[n]();
        delta_ = new (std::nothrow) float[n](); hang_ = new (std::nothrow) float[n]();
        solid_ = new (std::nothrow) uint8_t[n]();
        surface_ = new (std::nothrow) Surface[n];
        if (!wet_ || !dry_ || !delta_ || !hang_ || !solid_ || !surface_) { release(); return false; }
        for (size_t f = 0; f + 2 < vertexCount; f += 3) rasterize(vertices + f * 5);
        // How the surface is at each cell. It does not change, so it is worked out one time here.
        for (int i = 0; i < ns_; ++i)
            for (int j = 0; j < nu_; ++j)
                surface_[at(i, j)] = {holdAt(i, j), grip(i, j),
                                      frontCm * (0.5f + smooth(float(i) * cell_ / 0.9f, float(j) * cell_ / 0.9f, 0x3C6EF372u))};
        resetCounts();
        return true;
    }
    bool built() const noexcept { return wet_ != nullptr; }
    int along() const noexcept { return ns_; }
    int across() const noexcept { return nu_; }
    float cellCm() const noexcept { return cell_; }
    int longAxis() const noexcept { return long_; }
    int wideAxis() const noexcept { return wide_; }
    int thinAxis() const noexcept { return thin_; }
    float originAlong() const noexcept { return s0_; }  // the mesh coordinate (cm) of cell 0 along the long axis
    float originAcross() const noexcept { return u0_; } // and along the wide axis
    bool solid(int i, int j) const noexcept { return inside(i, j) && solid_[at(i, j)] != 0; }
    float wet(int i, int j) const noexcept { return inside(i, j) ? wet_[at(i, j)] : 0.f; }
    float dried(int i, int j) const noexcept { return inside(i, j) ? dry_[at(i, j)] : 0.f; }
    float hanging(int i, int j) const noexcept { return inside(i, j) ? hang_[at(i, j)] : 0.f; }
    uint32_t version() const noexcept { return version_; } // counts the changes: a picture of another version is old
    bool atRest() const noexcept { return rest_ || i0_ > i1_; } // nothing runs: no step does work

    // The cell of a place in the mesh's frame. False: the place is outside the grid.
    bool cellOf(const float local[3], int& i, int& j) const noexcept {
        if (!built() || !local) return false;
        i = int(std::floor((local[long_] - s0_) / cell_));
        j = int(std::floor((local[wide_] - u0_) / cell_));
        return inside(i, j);
    }
    // The middle of a cell in the mesh's frame, on the item's middle plane.
    void place(int i, int j, float out[3]) const noexcept {
        out[long_] = s0_ + (float(i) + 0.5f) * cell_;
        out[wide_] = u0_ + (float(j) + 0.5f) * cell_;
        out[thin_] = thinMid_;
    }

    // A hit puts `ml` on the item round `local`: over an ellipse of `halfAlongCm` along the long axis and
    // `halfAcrossCm` across it, only in cells that are on the item. With no such cell in the ellipse, the nearest
    // cell of the item within 8 cm takes all of it. Returns the millilitres that landed (0: no place on the item).
    float deposit(const float local[3], float halfAlongCm, float halfAcrossCm, float ml) noexcept {
        if (!built() || !local || !(ml > 0.f) || !std::isfinite(local[0] + local[1] + local[2] + ml)) return 0.f;
        const float cs = (local[long_] - s0_) / cell_, cu = (local[wide_] - u0_) / cell_;
        const float rs = (std::max)(halfAlongCm, cell_) / cell_, ru = (std::max)(halfAcrossCm, cell_) / cell_;
        const int i0 = (std::max)(int(std::floor(cs - rs)), 0), i1 = (std::min)(int(std::ceil(cs + rs)), ns_ - 1);
        const int j0 = (std::max)(int(std::floor(cu - ru)), 0), j1 = (std::min)(int(std::ceil(cu + ru)), nu_ - 1);
        // A cut does not leave an even oval. The outline is ragged, and the blood lies in streaks along the item (the
        // blade was pulled through the wound along its length). Each hit has its own shape, from its place.
        const uint32_t seed = uint32_t(int(cs * 7.f)) * 0x9E3779B1u ^ uint32_t(int(cu * 13.f)) * 0x85EBCA77u ^ uint32_t(inMl_ * 977.0);
        auto weight = [&](int i, int j) {
            if (!solid_[at(i, j)]) return 0.f;
            const float ds = (float(i) + 0.5f - cs) / rs, du = (float(j) + 0.5f - cu) / ru;
            const float ragged = 0.55f + 0.9f * smooth(float(i) * cell_ / 1.1f, float(j) * cell_ / 0.6f, seed);
            const float r2 = (ds * ds + du * du) / ragged;
            if (!(r2 < 1.f)) return 0.f;
            const float streak = smooth(float(i) * cell_ / 5.f, float(j) * cell_ / 0.35f, seed ^ 0x51ED27u);
            return (1.1f - r2) * (0.15f + 1.7f * streak * streak);
        };
        double sum = 0.0;
        for (int i = i0; i <= i1; ++i)
            for (int j = j0; j <= j1; ++j) sum += double(weight(i, j));
        const float area = cell_ * cell_;
        if (sum > 0.0) {
            for (int i = i0; i <= i1; ++i)
                for (int j = j0; j <= j1; ++j)
                    if (const float w = weight(i, j); w > 0.f) wet_[at(i, j)] += ml * float(double(w) / sum) / area;
            grow(i0, i1, j0, j1);
        } else {
            const int reach = int(8.f / cell_);
            int bi = -1, bj = -1;
            float best = 1e30f;
            for (int i = (std::max)(int(cs) - reach, 0); i <= (std::min)(int(cs) + reach, ns_ - 1); ++i)
                for (int j = (std::max)(int(cu) - reach, 0); j <= (std::min)(int(cu) + reach, nu_ - 1); ++j) {
                    const float ds = float(i) + 0.5f - cs, du = float(j) + 0.5f - cu, d2 = ds * ds + du * du;
                    if (solid_[at(i, j)] && d2 < best) { best = d2; bi = i; bj = j; }
                }
            if (bi < 0 || best > float(reach) * float(reach)) return 0.f;
            wet_[at(bi, bj)] += ml / area;
            grow(bi, bi, bj, bj);
        }
        inMl_ += double(ml);
        rest_ = false; restCount_ = 0;
        ++version_;
        return ml;
    }

    // One step of `dtSec`. `accel` is the push on the liquid in the mesh's frame (cm/s2): gravity, minus the item's
    // own acceleration in a swing. `onDrop(const Drop&)` gets each drop that leaves. Returns the number of drops.
    template <class OnDrop>
    unsigned step(float dtSec, const float accel[3], OnDrop&& onDrop) noexcept {
        if (!built() || !accel || !(dtSec > 0.f) || !std::isfinite(dtSec + accel[0] + accel[1] + accel[2]) || i0_ > i1_) return 0;
        const float as = accel[long_], au = accel[wide_], inPlane = std::sqrt(as * as + au * au);
        if (rest_ && std::fabs(as - restAs_) + std::fabs(au - restAu_) < 0.1f * (std::max)(inPlane, restIn_) + 25.f) return 0;
        const float total = (std::max)(std::sqrt(inPlane * inPlane + accel[thin_] * accel[thin_]), 0.5f * gravityCmS2);
        const int ds = as > 0.f ? 1 : -1, du = au > 0.f ? 1 : -1;
        const float shareS = inPlane > 1e-3f ? std::fabs(as) / (std::fabs(as) + std::fabs(au)) : 0.f;
        // A push of more than 4 g is stepped in parts: one part moves at most half of a cell's free liquid by one cell.
        const int parts = std::clamp(int(std::ceil(inPlane / (4.f * gravityCmS2))), 1, subStepsMost);
        const float area = cell_ * cell_, rate = inPlane / (3.f * viscosityCm2S) * (std::min)(dtSec, 0.05f) / float(parts) / cell_;
        auto open = [&](int i, int j) { return !inside(i, j) || !solid_[at(i, j)]; };
        float moved = 0.f;
        unsigned drops = 0;
        const float dropMl = std::clamp(fp::blood::tune(fp::blood::Tune::bladeDropMl) * std::pow(gravityCmS2 / total, 1.5f), dropMinMl, dropMaxMl);
        const float frontScale = std::clamp(gravityCmS2 / total, 0.02f, 2.f);
        for (int part = 0; part < parts && i0_ <= i1_; ++part) {
        // The flow of this part, from the depths at its start.
        for (int i = i0_; i <= i1_; ++i)
            for (int j = j0_; j <= j1_; ++j) {
                const size_t c = at(i, j);
                const float h = wet_[c];
                if (!(h > holdLeastCm) || !(rate > 0.f)) continue; // no cell holds less film than this: nothing here runs
                const Surface& surface = surface_[c];
                const float hold = surface.hold;
                if (!(h > hold + flowEps)) continue;
                const float out = (h - hold) * (std::min)(rate * h * h, stepShare) * surface.grip;
                if (!(out > 1e-9f)) continue;
                // A share goes to the next cell along the item and a share to the next cell across it. A dry cell
                // takes it only from liquid that is deep enough to wet it; else that share stays where it is.
                const float front = surface.front * frontScale;
                auto give = [&](int ti, int tj, float amount) {
                    if (!(amount > 0.f)) return;
                    if (open(ti, tj)) { hang_[c] += amount * area; delta_[c] -= amount; moved = (std::max)(moved, amount); return; }
                    const size_t t = at(ti, tj);
                    if (!(wet_[t] > wetEps) && !(dry_[t] > 0.f) && h - hold < front) return;
                    delta_[t] += amount;
                    delta_[c] -= amount;
                    moved = (std::max)(moved, amount);
                };
                give(i + ds, j, out * shareS);
                give(i, j + du, out - out * shareS);
            }
        // Apply it. Then the hanging drops: one leaves when it holds a drop's volume. A hanging drop with nothing
        // open below it now (the item turned) goes back into the film.
        const int a0 = (std::max)(i0_ - 1, 0), a1 = (std::min)(i1_ + 1, ns_ - 1), b0 = (std::max)(j0_ - 1, 0), b1 = (std::min)(j1_ + 1, nu_ - 1);
        int ni0 = ns_, ni1 = -1, nj0 = nu_, nj1 = -1;
        for (int i = a0; i <= a1; ++i)
            for (int j = b0; j <= b1; ++j) {
                const size_t c = at(i, j);
                if (delta_[c] != 0.f) { wet_[c] = (std::max)(wet_[c] + delta_[c], 0.f); delta_[c] = 0.f; }
                if (hang_[c] > 0.f) {
                    const bool below = (shareS > 0.f && open(i + ds, j)) || (shareS < 1.f && inPlane > 1e-3f && open(i, j + du));
                    if (!below) { wet_[c] += hang_[c] / area; hang_[c] = 0.f; moved = (std::max)(moved, 1e-6f); }
                    // Liquid that hangs along an edge collects into beads: a cell gives what it holds to the
                    // largest bead within beadReachCm. (Else a long edge held much blood and no drop was ever full.)
                    if (hang_[c] > 0.f) {
                        const int reach = (std::max)(int(beadReachCm / cell_), 1);
                        size_t most = c;
                        for (int p = (std::max)(i - reach, a0); p <= (std::min)(i + reach, a1); ++p)
                            for (int q = (std::max)(j - reach, b0); q <= (std::min)(j + reach, b1); ++q)
                                if (hang_[at(p, q)] > hang_[most]) most = at(p, q);
                        if (most != c) { hang_[most] += hang_[c]; hang_[c] = 0.f; }
                    }
                    while (hang_[c] >= dropMl && drops < 64) {
                        Drop drop;
                        place(i, j, drop.local);
                        drop.ml = dropMl;
                        hang_[c] -= dropMl;
                        droppedMl_ += double(dropMl);
                        ++drops;
                        onDrop(static_cast<const Drop&>(drop));
                    }
                }
                if (wet_[c] > wetEps || hang_[c] > 0.f) {
                    ni0 = (std::min)(ni0, i); ni1 = (std::max)(ni1, i); nj0 = (std::min)(nj0, j); nj1 = (std::max)(nj1, j);
                }
            }
        i0_ = ni0; i1_ = ni1; j0_ = nj0; j1_ = nj1;
        }
        if (moved > 1e-8f || drops) { restCount_ = 0; rest_ = false; ++version_; }
        else if (++restCount_ >= restSteps) { rest_ = true; restAs_ = as; restAu_ = au; restIn_ = inPlane; }
        return drops;
    }

    // Wet blood dries to a stain, at the rate of all blood in the mod: the film of FloorFilmCm in FloorFilmDrySec.
    // A hanging drop that is too small to fall dries where it hangs (it is counted, and it leaves no stain).
    void dry(float seconds) noexcept {
        if (!built() || !(seconds > 0.f) || i0_ > i1_) return;
        const float lose = fp::blood::tune(fp::blood::Tune::floorFilmCm) / fp::blood::tune(fp::blood::Tune::floorFilmDrySec) * seconds;
        bool changed = false;
        for (int i = i0_; i <= i1_; ++i)
            for (int j = j0_; j <= j1_; ++j) {
                const size_t c = at(i, j);
                const float e = (std::min)(wet_[c], lose);
                if (e > 0.f) { wet_[c] -= e; dry_[c] += e; changed = true; }
                if (hang_[c] > 0.f && !(wet_[c] > wetEps)) { beadDryMl_ += double(hang_[c]); hang_[c] = 0.f; changed = true; }
            }
        if (changed) ++version_;
    }

    // A clean (the brush), or a new scene: no blood.
    void clear() noexcept {
        if (!built()) return;
        const size_t n = size_t(ns_) * size_t(nu_);
        std::memset(wet_, 0, n * sizeof(float)); std::memset(dry_, 0, n * sizeof(float));
        std::memset(delta_, 0, n * sizeof(float)); std::memset(hang_, 0, n * sizeof(float));
        resetCounts();
        ++version_;
    }

    double inMl() const noexcept { return inMl_; }
    double droppedMl() const noexcept { return droppedMl_; }
    double beadDryMl() const noexcept { return beadDryMl_; }
    double wetMl() const noexcept { return sum(wet_) * double(cell_) * double(cell_); }
    double dryMl() const noexcept { return sum(dry_) * double(cell_) * double(cell_); }
    double hangMl() const noexcept { return sum(hang_); }

    // One cell as a texel of the floor map's format (blood_floor_feed.h): g the dried share, a the depth of all
    // blood, b 65535 for a cell on the item and 0 for a cell beside it. So one colour rule shows floor and item.
    void texel(int i, int j, uint16_t out[4]) const noexcept {
        const float w = wet(i, j), d = dried(i, j), all = w + d;
        out[0] = 32768;
        out[1] = uint16_t(all > 0.f ? std::lround(std::clamp(d / all, 0.f, 1.f) * 65535.f) : 0);
        out[2] = solid(i, j) ? 65535 : 0;
        out[3] = uint16_t(std::lround(std::clamp(all / depthFullCm, 0.f, 1.f) * 65535.f));
    }

private:
    float* wet_ = nullptr;   // wet blood: film and free liquid (cm)
    float* dry_ = nullptr;   // dried blood: a stain (cm)
    float* delta_ = nullptr; // scratch of step
    struct Surface { float hold, grip, front; }; // the film that stays, how easily the film runs, the depth that wets a dry place
    Surface* surface_ = nullptr;
    float* hang_ = nullptr;  // the hanging drop at an edge cell (mL): not a depth, so a picture does not show a dot
    uint8_t* solid_ = nullptr; // 1: the cell is on the item
    int ns_ = 0, nu_ = 0, long_ = 1, wide_ = 0, thin_ = 2;
    float cell_ = baseCellCm, s0_ = 0.f, u0_ = 0.f, thinMid_ = 0.f;
    int i0_ = 0, i1_ = -1, j0_ = 0, j1_ = -1; // the box of cells that can hold wet blood; empty when i0_ > i1_
    double inMl_ = 0.0, droppedMl_ = 0.0, beadDryMl_ = 0.0;
    uint32_t version_ = 0;
    bool rest_ = false;
    int restCount_ = 0;
    float restAs_ = 0.f, restAu_ = 0.f, restIn_ = 0.f;

    bool inside(int i, int j) const noexcept { return i >= 0 && j >= 0 && i < ns_ && j < nu_; }
    size_t at(int i, int j) const noexcept { return size_t(i) * size_t(nu_) + size_t(j); }
    void grow(int i0, int i1, int j0, int j1) noexcept {
        if (i0_ > i1_) { i0_ = i0; i1_ = i1; j0_ = j0; j1_ = j1; return; }
        i0_ = (std::min)(i0_, i0); i1_ = (std::max)(i1_, i1); j0_ = (std::min)(j0_, j0); j1_ = (std::max)(j1_, j1);
    }
    void resetCounts() noexcept {
        i0_ = 0; i1_ = -1; j0_ = 0; j1_ = -1;
        inMl_ = droppedMl_ = beadDryMl_ = 0.0;
        rest_ = false; restCount_ = 0;
    }
    void release() noexcept {
        delete[] wet_; delete[] dry_; delete[] delta_; delete[] hang_; delete[] solid_; delete[] surface_;
        wet_ = dry_ = delta_ = hang_ = nullptr; solid_ = nullptr; surface_ = nullptr;
        ns_ = nu_ = 0;
        resetCounts();
    }
    double sum(const float* cells) const noexcept {
        double total = 0.0;
        if (cells)
            for (size_t c = 0, n = size_t(ns_) * size_t(nu_); c < n; ++c) total += double(cells[c]);
        return total;
    }
    // The film that stays at a cell. A surface does not hold an even film: it holds more in some places (scratches,
    // dirt, the grind) than in others. Smooth patches of about 1.5 cm, with a finer grain in them. So what a run
    // leaves behind is uneven, not a flat patch.
    static float hash01(uint32_t x) noexcept {
        x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
        return float(x & 0xFFFFu) / 65535.f;
    }
    // Smooth noise, 0 to 1, with one value for each whole step of x and of y.
    static float smooth(float x, float y, uint32_t seed) noexcept {
        const float fx = std::floor(x), fy = std::floor(y);
        const int px = int(fx), py = int(fy);
        float tx = x - fx, ty = y - fy;
        tx = tx * tx * (3.f - 2.f * tx); ty = ty * ty * (3.f - 2.f * ty);
        auto corner = [seed](int a, int b) { return hash01(uint32_t(a) * 0x9E3779B1u ^ uint32_t(b) * 0x85EBCA77u ^ seed); };
        return (corner(px, py) * (1.f - tx) + corner(px + 1, py) * tx) * (1.f - ty) +
               (corner(px, py + 1) * (1.f - tx) + corner(px + 1, py + 1) * tx) * ty;
    }
    float holdAt(int i, int j) const noexcept {
        const float patch = smooth(float(i) * cell_ / 1.5f, float(j) * cell_ / 1.5f, 0u);
        const float grain = hash01(uint32_t(i) * 0xC2B2AE3Du ^ uint32_t(j) * 0x27D4EB2Fu);
        return holdCm * (0.35f + 1.3f * (0.75f * patch + 0.25f * grain));
    }
    // How easily the film runs at a cell, 0.2 to 1: the surface is not even, so a front breaks into runs (some lines
    // go ahead, the lines between them stay behind). It changes over about 0.6 cm across the item and over about
    // 8 cm along it. It also holds when a step moves the most that it can, so thick blood has no straight front.
    float grip(int i, int j) const noexcept {
        const float n = smooth(float(i) * cell_ / 8.f, float(j) * cell_ / 0.6f, 0xA511E9B3u);
        return 0.2f + 0.8f * n * n;
    }
    // Marks the cells of one face (3 vertices of 5 floats) as on the item: each cell whose middle is in the face's
    // outline on the grid, and each cell that an edge of the face passes through (for a face thinner than a cell).
    void rasterize(const float* face) noexcept {
        float x[3], y[3];
        for (int k = 0; k < 3; ++k) {
            x[k] = (face[k * 5 + 2 + long_] - s0_) / cell_;
            y[k] = (face[k * 5 + 2 + wide_] - u0_) / cell_;
        }
        auto mark = [&](float fx, float fy) {
            const int i = (std::min)(int(fx), ns_ - 1), j = (std::min)(int(fy), nu_ - 1);
            if (inside(i, j)) solid_[at(i, j)] = 1;
        };
        for (int k = 0; k < 3; ++k) {
            const int n = (k + 1) % 3;
            const int steps = int(2.f * (std::fabs(x[n] - x[k]) + std::fabs(y[n] - y[k]))) + 1;
            for (int s = 0; s <= steps; ++s) {
                const float t = float(s) / float(steps);
                mark(x[k] + (x[n] - x[k]) * t, y[k] + (y[n] - y[k]) * t);
            }
        }
        const float areaTwice = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
        if (std::fabs(areaTwice) < 1e-6f) return;
        const int i0 = (std::max)(int((std::min)((std::min)(x[0], x[1]), x[2])), 0), i1 = (std::min)(int((std::max)((std::max)(x[0], x[1]), x[2])), ns_ - 1);
        const int j0 = (std::max)(int((std::min)((std::min)(y[0], y[1]), y[2])), 0), j1 = (std::min)(int((std::max)((std::max)(y[0], y[1]), y[2])), nu_ - 1);
        for (int i = i0; i <= i1; ++i)
            for (int j = j0; j <= j1; ++j) {
                const float px = float(i) + 0.5f, py = float(j) + 0.5f;
                bool in = true;
                for (int k = 0; k < 3 && in; ++k) {
                    const int n = (k + 1) % 3;
                    in = ((x[n] - x[k]) * (py - y[k]) - (y[n] - y[k]) * (px - x[k])) * areaTwice >= 0.f;
                }
                if (in) solid_[at(i, j)] = 1;
            }
    }
};

} // namespace fp::itemfield
