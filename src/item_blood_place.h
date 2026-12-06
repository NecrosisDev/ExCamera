// Where a mark of blood lies on an item's mesh. Engine-free.
//
// A hit gives a point near the weapon, not on it: the point is where the blade met the body, and it can lie a
// few centimetres off the blade's surface. The paint step measures a mark from its own point, so the point is
// first put onto the nearest place of the mesh. Then both faces of a thin blade are near it.
#pragma once
#include <cmath>
#include <cstddef>

namespace fp::itemblood {

struct Snap {
    float point[3]{};  // the nearest place on the mesh
    float normal[3]{}; // the unit normal of the face it lies on
    float distanceCm = 1e9f;
    bool found = false;
};

// The point of triangle (a, b, c) that is nearest to p.
inline void nearestOnTriangle(const float a[3], const float b[3], const float c[3], const float p[3], float out[3]) noexcept {
    auto sub = [](const float u[3], const float v[3], float r[3]) { r[0] = u[0] - v[0]; r[1] = u[1] - v[1]; r[2] = u[2] - v[2]; };
    auto dot = [](const float u[3], const float v[3]) { return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]; };
    auto at = [&](const float base[3], const float dir[3], float t, const float dir2[3], float s) {
        for (int k = 0; k < 3; ++k) out[k] = base[k] + dir[k] * t + (dir2 ? dir2[k] * s : 0.f);
    };
    float ab[3], ac[3], ap[3], bp[3], cp[3];
    sub(b, a, ab); sub(c, a, ac); sub(p, a, ap);
    const float d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0.f && d2 <= 0.f) { at(a, ab, 0.f, nullptr, 0.f); return; }
    sub(p, b, bp);
    const float d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0.f && d4 <= d3) { at(b, ab, 0.f, nullptr, 0.f); return; }
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.f && d1 >= 0.f && d3 <= 0.f) { at(a, ab, d1 / (d1 - d3), nullptr, 0.f); return; }
    sub(p, c, cp);
    const float d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0.f && d5 <= d6) { at(c, ab, 0.f, nullptr, 0.f); return; }
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.f && d2 >= 0.f && d6 <= 0.f) { at(a, ac, d2 / (d2 - d6), nullptr, 0.f); return; }
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.f && (d4 - d3) >= 0.f && (d5 - d6) >= 0.f) {
        float bc[3];
        sub(c, b, bc);
        at(b, bc, (d4 - d3) / ((d4 - d3) + (d5 - d6)), nullptr, 0.f);
        return;
    }
    const float denom = 1.f / (va + vb + vc);
    at(a, ab, vb * denom, ac, vc * denom);
}

// The nearest place on a mesh. `vertices` holds `vertexCount` vertices of 5 floats (u, v, x, y, z), three for
// each face (the layout that the item bake draws).
inline Snap snapToMesh(const float* vertices, size_t vertexCount, const float point[3]) noexcept {
    Snap best;
    if (!vertices || !point || !std::isfinite(point[0] + point[1] + point[2])) return best;
    for (size_t f = 0; f + 2 < vertexCount; f += 3) {
        const float* a = vertices + f * 5 + 2;
        const float* b = a + 5;
        const float* c = b + 5;
        float q[3];
        nearestOnTriangle(a, b, c, point, q);
        const float dx = q[0] - point[0], dy = q[1] - point[1], dz = q[2] - point[2];
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!(distance < best.distanceCm)) continue;
        const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (!(length > 1e-12f)) continue; // a face with no area
        best.found = true;
        best.distanceCm = distance;
        for (int k = 0; k < 3; ++k) { best.point[k] = q[k]; best.normal[k] = n[k] / length; }
    }
    return best;
}

// Where a drop leaves the item. Blood runs from `from` (a place on the mesh) down the item's long axis. The long
// axis is the centre line (the other two coordinates are 0 there). `down` is the direction of gravity in the
// mesh's frame (unit). The run ends at the first part that is wider than the blade (a guard, a head), or at the
// end of the item. The drop leaves from the lowest place of the mesh there. When the item is almost level, the
// blood does not run along it: the drop leaves from the edge of the mesh that is below `from`.
struct DripPlace {
    float point[3]{};
    bool found = false;
};
inline constexpr float dripLevelSlope = 0.2f, dripSliceCm = 2.5f, dripGuardExtraCm = 1.5f, dripLevelReachCm = 40.f;
inline DripPlace dripPlace(const float* vertices, size_t vertexCount, const float from[3], const float down[3], int longAxis,
                           float bladeHalfWidthCm) noexcept {
    DripPlace out;
    if (!vertices || !from || !down || longAxis < 0 || longAxis > 2 || vertexCount < 3) return out;
    if (!std::isfinite(from[0] + from[1] + from[2] + down[0] + down[1] + down[2])) return out;
    const int a1 = (longAxis + 1) % 3, a2 = (longAxis + 2) % 3;
    const float slope = down[longAxis];
    const float dir = slope > 0.f ? 1.f : -1.f;
    if (std::fabs(slope) < dripLevelSlope) {
        // Level: the place of the mesh that is nearest to a point far below `from`. (A blade can have corners only
        // at its ends, so the corners cannot give this place.)
        float across[3] = {down[0], down[1], down[2]}, below[3];
        across[longAxis] = 0.f;
        const float length = std::sqrt(across[0] * across[0] + across[1] * across[1] + across[2] * across[2]);
        for (int k = 0; k < 3; ++k) below[k] = from[k] + across[k] / length * dripLevelReachCm;
        const Snap snap = snapToMesh(vertices, vertexCount, below);
        out.found = snap.found;
        for (int k = 0; k < 3; ++k) out.point[k] = snap.point[k];
        return out;
    }
    float stopAt = 0.f; // the distance along the run where the drop leaves
    {
        float guardAt = 1e9f, endAt = 0.f;
        for (size_t i = 0; i < vertexCount; ++i) {
            const float* v = vertices + i * 5 + 2;
            const float t = (v[longAxis] - from[longAxis]) * dir;
            if (!(t >= 0.f)) continue;
            if (t > endAt) endAt = t;
            if (std::sqrt(v[a1] * v[a1] + v[a2] * v[a2]) > bladeHalfWidthCm + dripGuardExtraCm && t < guardAt) guardAt = t;
        }
        stopAt = guardAt < 1e9f ? guardAt : endAt;
    }
    float lowest = -1e30f;
    for (size_t i = 0; i < vertexCount; ++i) {
        const float* v = vertices + i * 5 + 2;
        if (std::fabs((v[longAxis] - from[longAxis]) * dir - stopAt) > dripSliceCm) continue;
        const float depth = v[0] * down[0] + v[1] * down[1] + v[2] * down[2];
        if (!(depth > lowest)) continue;
        lowest = depth;
        out.found = true;
        for (int k = 0; k < 3; ++k) out.point[k] = v[k];
    }
    return out;
}

// A mark this far from the mesh is not on this item: the hit point and the item do not belong together.
inline constexpr float offMeshCm = 8.f;

} // namespace fp::itemblood
