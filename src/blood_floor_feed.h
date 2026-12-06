// What goes into the floor field, and what comes out of it for the picture. Engine-free.
//
//   in:  a stain event (blood_fluid.h: a drop, a spatter of a blow, cast-off, an arterial spurt) lands as its
//        own volume over its own outline. No number is new here: the sizes and the volume come from sampleStain.
//   out: a tile as texels of the floor map (RGBA, 16 bits each), which the game's floor pass reads.
#pragma once
#include "blood_floor_field.h"

namespace fp::floorfield {

// A stain lands at (x, z) on the floor that atFloor() named. `dirX, dirZ` is the direction the drop flew along
// the floor (any length; 0, 0 for a drop that fell straight down). Its volume goes over an ellipse of its
// half width and half length, the long axis along the flight. A stain that is smaller than a cell goes into
// the cell it lands in: the cell then holds a thin layer, which the picture shows as a faint mark.
inline void depositStain(Field& field, float x, float z, float dirX, float dirZ, const fp::blood::Stain& stain) noexcept {
    if (!(stain.volumeMl > 0.f) || !std::isfinite(x + z)) return;
    const float len = std::sqrt(dirX * dirX + dirZ * dirZ);
    const float across = (std::max)(stain.across, 0.f), along = (std::max)(stain.along, across);
    if (!(len > 1e-4f) || along - across < 0.5f * cellCm) { // round, or too short to show a direction in this grid
        field.deposit(x, z, stain.volumeMl, std::sqrt(across * along));
        return;
    }
    // A row of discs along the flight, one for each cell of its length; each gets an equal share.
    const float ux = dirX / len, uz = dirZ / len;
    const int discs = (std::max)(2, int(std::ceil(2.f * (along - across) / cellCm)) + 1);
    for (int i = 0; i < discs; ++i) {
        const float t = (float(i) / float(discs - 1) * 2.f - 1.f) * (along - across);
        field.deposit(x + ux * t, z + uz * t, stain.volumeMl / float(discs), across);
    }
}

// A fine mist lands in a fan of half width `across` and half length `along` along the flight (dirX, dirZ):
// 16 to 24 specks of 2 to 6 mm, each as its own volume (stainVolumeMl). `seed` (0..1) places them. Returns the
// millilitres that landed.
inline float depositMist(Field& field, float x, float z, float dirX, float dirZ, float across, float along, float seed) noexcept {
    if (!std::isfinite(x + z + across + along) || !(across > 0.f) || !(along > 0.f)) return 0.f;
    float total = 0.f;
    const float len = std::sqrt(dirX * dirX + dirZ * dirZ);
    const float ux = len > 1e-4f ? dirX / len : 1.f, uz = len > 1e-4f ? dirZ / len : 0.f;
    uint32_t state = uint32_t(std::clamp(seed, 0.f, 1.f) * 65535.f) * 2654435761u + 12345u;
    auto next = [&] { state = state * 1664525u + 1013904223u; return float((state >> 8) & 0xFFFFu) / 65535.f; };
    const int specks = 16 + int(next() * 8.99f);
    for (int i = 0; i < specks; ++i) {
        // Even over the fan's ellipse: a radius of sqrt(u) and an angle.
        const float radius = std::sqrt(next()), angle = 6.2831853f * next();
        const float a = radius * std::cos(angle) * along, b = radius * std::sin(angle) * across;
        const float half = 0.1f + 0.2f * next(); // a speck of 2 to 6 mm
        field.deposit(x + ux * a - uz * b, z + uz * a + ux * b, fp::blood::stainVolumeMl(half, half));
        total += fp::blood::stainVolumeMl(half, half);
    }
    return total;
}

// The texel format of one cell. It is the format of the game's floor map, so the pass that draws the map
// reads the field with no second texture:
//   r  the floor's height, as (y - baseY) / heightScale + 0.5
//   g  the dried share of the blood here: 0 all wet, 1 a dried stain
//   b  1: this texel belongs to a tile of the field
//   a  the depth of all blood here, wet and dried, as depth / depthFullCm
inline constexpr float depthFullCm = 0.64f; // the depth that the texel's full value stands for (1e-5 cm for each step)
inline constexpr int texelWords = 4;

inline uint16_t toUnorm16(float v) noexcept { return uint16_t(std::lround(std::clamp(v, 0.f, 1.f) * 65535.f)); }

// `out` takes tileCells * tileCells * texelWords values, row by row (z), each row along x.
inline void encodeTile(const Tile& tile, float baseY, float heightScale, uint16_t* out) noexcept {
    const uint16_t height = toUnorm16((tile.y - baseY) / heightScale + 0.5f);
    for (int i = 0; i < tileCells * tileCells; ++i) {
        const float wet = (std::max)(tile.depth[i], 0.f), dry = (std::max)(tile.dry[i], 0.f), all = wet + dry;
        out[i * texelWords + 0] = height;
        out[i * texelWords + 1] = toUnorm16(all > 0.f ? dry / all : 0.f);
        out[i * texelWords + 2] = 65535;
        out[i * texelWords + 3] = toUnorm16(all / depthFullCm);
    }
}

// Where a tile lies in a map of `mapTexels` by `mapTexels` texels that repeats (one texel is one cell): the
// texel of its first cell. `mapTexels` is a multiple of tileCells, so a tile never crosses the map's edge.
inline void tileTexel(const Tile& tile, int mapTexels, int& texelX, int& texelZ) noexcept {
    const int tilesAcross = mapTexels / tileCells;
    texelX = ((tile.tx % tilesAcross) + tilesAcross) % tilesAcross * tileCells;
    texelZ = ((tile.tz % tilesAcross) + tilesAcross) % tilesAcross * tileCells;
}

} // namespace fp::floorfield
