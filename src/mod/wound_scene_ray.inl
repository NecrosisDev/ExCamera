// A ray against the static meshes of the level: walls, pillars, steps, fixed furniture. Included inside wounds.inl.
//
// Why: the level grid ray (levelBlocked) does not see these meshes. In a play session it found no wall in 3670 fast
// weapon sweeps and stopped none of about 1100 flung drops, which flew through the arena walls.
//
// How: each ordinary mesh node carries the game's own ray test (sceneNode::rayRoutine with rayContext, the test
// the game's picking calls; game_structs.h meshRayQuery). The query is in the mesh's own frame. Positions here are
// sector-local, as the part poses and the node transforms are, so no sector origin is added.
//
// Rules:
//  - Render thread only. The ray backend uses scratch bank 1 (viewQueryScratchBank), which the game's own picking
//    uses on that thread. A call from another thread returns "not tested".
//  - Static meshes only (no physics body): a mark on a wall does not move, and a prop does.
//  - One fault stops all further calls for the session.
struct SceneRayMesh { uintptr_t node; float centre[3]; float radius; };
static SceneRayMesh sceneRayMeshes[1024];
static unsigned sceneRayMeshCount = 0;
static uintptr_t sceneRaySector = 0;
static ULONGLONG sceneRayBuiltMs = 0;
static std::atomic<bool> sceneRayFault{false};
static std::atomic<unsigned> sceneRayThread{0}; // the render thread (set by the wound view pass)

static bool sceneRayNodeUsable(uintptr_t node, uintptr_t& rayOut, uintptr_t& contextOut) noexcept {
    if (!readable(node, 0x3c0) || (*reinterpret_cast<const unsigned*>(node + 8) & 0x89) != 0x89) return false;
    rayOut = *reinterpret_cast<const uintptr_t*>(node + field::sceneNode::rayRoutine);
    contextOut = *reinterpret_cast<const uintptr_t*>(node + field::sceneNode::rayContext);
    return contextOut && rayOut >= base + layout.textBegin && rayOut < base + layout.textEnd;
}

// The sector's static meshes with their bounding spheres. Rebuilt every 3 s and when the sector changes.
static void sceneRayRefresh(uintptr_t sector, ULONGLONG now) noexcept {
    if (sector == sceneRaySector && now - sceneRayBuiltMs < 3000) return;
    sceneRaySector = sector;
    sceneRayBuiltMs = now;
    sceneRayMeshCount = 0;
    unsigned listed = 0, withBody = 0, notRayMesh = 0;
    if (!sector || !readable(sector, field::sector::meshes + 8)) return;
    const int last = *reinterpret_cast<const int*>(sector + field::sector::lastMesh);
    const uintptr_t list = *reinterpret_cast<const uintptr_t*>(sector + field::sector::meshes);
    if (last < 0 || last >= 16384 || !readable(list, (size_t(last) + 1) * 8)) return;
    for (int j = 0; j <= last && sceneRayMeshCount < std::size(sceneRayMeshes); ++j) {
        const uintptr_t m = *reinterpret_cast<const uintptr_t*>(list + size_t(j) * 8);
        if (!m) continue;
        ++listed;
        uintptr_t ray = 0, context = 0;
        if (!sceneRayNodeUsable(m, ray, context)) { ++notRayMesh; continue; }
        if (*reinterpret_cast<const uintptr_t*>(m + field::sceneNode::bodyPart)) { ++withBody; continue; }
        SceneRayMesh& out = sceneRayMeshes[sceneRayMeshCount];
        std::memcpy(out.centre, reinterpret_cast<const void*>(m + field::sceneNode::boundsCentre), 12);
        out.radius = *reinterpret_cast<const float*>(m + field::sceneNode::boundsRadius);
        if (!std::isfinite(out.centre[0] + out.centre[1] + out.centre[2] + out.radius) || !(out.radius > 0.5f)) continue;
        out.node = m;
        ++sceneRayMeshCount;
    }
    wd::gauge(wd::g_scene_meshes, sceneRayMeshCount);
    static unsigned lastLogged = ~0u;
    if (lastLogged == sceneRayMeshCount + listed * 4096u) return; // one line for each change, not one every 3 s
    lastLogged = sceneRayMeshCount + listed * 4096u;
    wd::event("scene_meshes sector=%llx listed=%u static_ray=%u with_body=%u not_ray_mesh=%u", (unsigned long long)sector, listed,
              sceneRayMeshCount, withBody, notRayMesh);
}

static float sceneRayHitBody(uintptr_t sector, const float start[3], const float end[3]) {
    const float seg[3] = {end[0] - start[0], end[1] - start[1], end[2] - start[2]};
    const float length = std::sqrt(seg[0] * seg[0] + seg[1] * seg[1] + seg[2] * seg[2]);
    if (!std::isfinite(length) || length < 2.f || length > 900.f) return -1.f;
    const float dir[3] = {seg[0] / length, seg[1] / length, seg[2] / length};
    sceneRayRefresh(sector, GetTickCount64());
    float best = length;
    bool hit = false;
    for (unsigned i = 0; i < sceneRayMeshCount; ++i) {
        const SceneRayMesh& m = sceneRayMeshes[i];
        // The sphere against the segment: the nearest point of the segment to the sphere's centre.
        const float rel[3] = {m.centre[0] - start[0], m.centre[1] - start[1], m.centre[2] - start[2]};
        const float t = std::clamp(rel[0] * dir[0] + rel[1] * dir[1] + rel[2] * dir[2], 0.f, best);
        const float off[3] = {rel[0] - dir[0] * t, rel[1] - dir[1] * t, rel[2] - dir[2] * t};
        if (off[0] * off[0] + off[1] * off[1] + off[2] * off[2] > m.radius * m.radius) continue;
        uintptr_t ray = 0, context = 0;
        if (!sceneRayNodeUsable(m.node, ray, context)) continue; // the node went since the list was built
        const float* const transform = reinterpret_cast<const float*>(m.node + field::sceneNode::transform);
        RayQuery q{};
        q.scratchBank = fp::game::viewQueryScratchBank;
        q.distance = best;
        fp::worldToLocalPoint(transform, start, q.origin);
        fp::worldToLocalDirection(transform, dir, q.direction);
        wd::hit(wd::scene_ray_mesh_tests);
        if (meshRay(ray, context, &q) >= 0 && std::isfinite(q.distance) && q.distance >= 0.f && q.distance < best) {
            best = q.distance;
            hit = true;
        }
    }
    return hit ? best / length : -1.f;
}

// The share (0 to 1) of the way from `start` to `end` at which the segment meets a static mesh of the sector of
// `sectorChar` (the player when 0). Below 0: no mesh in the way, or not tested (another thread, a fault).
static float sceneRayHit(uintptr_t sectorChar, const float start[3], const float end[3]) noexcept {
    if (sceneRayFault.load(std::memory_order_relaxed) || !base) return -1.f;
    if (sceneRayThread.load(std::memory_order_relaxed) != GetCurrentThreadId()) return -1.f;
    __try {
        uintptr_t root = sectorChar;
        if (!root || !readable(root, 0x100)) {
            const uintptr_t playerPtr = gameAt(fp::sig::playerRoot);
            root = playerPtr && readable(playerPtr, 8) ? *reinterpret_cast<const uintptr_t*>(playerPtr) : 0;
        }
        const uintptr_t sector = root ? characterSector(root) : 0;
        if (!sector) return -1.f;
        wd::hit(wd::scene_ray_calls);
        const float at = sceneRayHitBody(sector, start, end);
        if (at >= 0.f) wd::hit(wd::scene_ray_hits);
        return at;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        sceneRayFault.store(true, std::memory_order_relaxed);
        wd::hit(wd::scene_ray_faults);
        woundFaults.fetch_add(1, std::memory_order_relaxed);
        return -1.f;
    }
}
