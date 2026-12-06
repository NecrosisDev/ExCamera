// Blood painted into an item's own texture (weapons first). Included after wounds_bake.inl.
//
// Why here: an item (weapon, armour, loose object) has its own texture set, composed for that one item
// (docs/BLOOD-RENDER-STUDY.md). The game draws the item with that texture and lights it. So blood that is in
// that texture is on the mesh: it cannot slide, cannot pop, has no count limit in view, and takes the game's
// own lighting.
//
// How: the item's own triangles are drawn into its colour texture, each vertex at its texture coordinate, and
// each vertex carries its position in the mesh's own frame. The fragment shader reads the clean texture (a
// copy kept from before the first mark) and measures each mark in that 3D frame. So a mark is one shape on
// the mesh: it joins across texture seams and shows on both faces of a thin blade. No triangle search is
// needed, only the mark's place in the mesh's frame.
//
// Proven facts this rests on: positions are attribute 1 and UVs attribute 0x10 of the node's attribute table,
// with index streams and faces at +0x290 (headwear_render.inl's contracts; 0x62DA0 reads rigid meshes the same
// way); a material draws the face range +0xB0..+0xB4; the item's colour texture is material+0x100 -> set+0x10,
// and set+8 is the item's node; the game's composer renders into that texture, so it can be rendered into.
//
// Rules:
//  - Only a texture whose set names this item's node is painted. A shared texture (level, skin) never is.
//  - GL work is on the render thread, inside the view-effects pass's state snapshot (as the skin bake).
//  - When the game composes the texture again, the clean copy is taken again and the marks are painted again.

// The entry is the record itself (mark_record.h): target item, owner = the mesh node whose frame the mark is in.
struct ItemMark : fp::mark::MarkRecord {
    bool onMesh = false; // its place was put onto the item's mesh (item_blood_place.h); before that it is the hit point
    float volumeMl = 0.f; // above 0: the mark's volume is known (blood that the item took from the floor)
};
constexpr unsigned itemMarkLimit = 48, itemMarksPerNode = 10, itemTextureLimit = 12;
static ItemMark itemMarks[itemMarkLimit]; // woundLock
static unsigned itemMarkVersion = 1;      // woundLock: bumped when a mark is added, merged, or removed
static std::atomic<unsigned> itemMarkCount{0};

// How the item's tip moved, for the push on its liquid (item_liquid.inl).
struct ItemLiquidMotion {
    fp::itemfield::Motion motion;
    LONGLONG ticks = 0;    // the fine clock at the last frame
    ULONGLONG driedAt = 0;
    float carry = 0.f;     // time that waits for the next fixed step
};
struct ItemTexture {
    uintptr_t node = 0, material = 0;
    GLuint gameName = 0, pristine = 0;
    GLint width = 0, height = 0;
    GLenum format = 0;
    unsigned generation = 0, bakedVersion = 0;
    ULONGLONG bakedAt = 0;
    bool failed = false, stale = false, ages = false;
    bool painted = false;     // the game's texture holds our blood now
    std::vector<float>* vertices = nullptr; // u, v, x, y, z for each corner of each face of the material
    fp::itemfield::Field* liquid = nullptr; // the blood on this item (item_liquid.inl): the one store of it
    uint32_t paintedLiquid = ~0u;           // the liquid's version that the texture shows
    ItemLiquidMotion motion;
    GLuint shineName = 0, shinePristine = 0; // the item's shine map and its clean copy (item_shine.inl)
    GLint shineWidth = 0, shineHeight = 0;
    bool shineRefused = false, shineLogged = false, shineWas = true; // shineWas: WeaponBloodShine at the last paint
    SurfaceFeed feed;              // the liquid as a texture for the game's own draw (item_surface.inl)
    bool paintedForShader = false; // the last paint had no blood, because the game's shader draws it
    bool gone = false; // its item went: one paint with no blood puts the texture back, then the entry is given back
};
static ItemTexture itemTextures[itemTextureLimit]; // render thread
static std::atomic<unsigned> itemComposed[8];       // GL names of colour textures the game composed again
static std::atomic<unsigned> itemComposedNext{0};

// The game composed a colour texture again (material_ids.inl's composer hook, any thread). The job's colour
// texture object is at job+0xC (matid::job::colour).
static void itemBakeComposedJob(uintptr_t composerJob) {
    __try {
        if (!readable(composerJob, 0x14)) return;
        const uintptr_t colourObject = *reinterpret_cast<const uintptr_t*>(composerJob + 0xC);
        if (!readable(colourObject, field::texture::glName + 4)) return;
        const unsigned name = *reinterpret_cast<const unsigned*>(colourObject + field::texture::glName);
        if (!name) return;
        surfaceNoteCondition(composerJob, name); // item_surface.inl: the item's wear, dirt, and quality
        itemComposed[itemComposedNext.fetch_add(1, std::memory_order_relaxed) & 7u].store(name, std::memory_order_relaxed);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// ---- The brush ----
// The game's clean routine (game_blood_pattern.h) is hooked. A clean of an item takes the blood off that item: the
// marks in its texture, the game's own stain amount, the free liquid, and the blood marks of the screen pass.
// The game's routine does nothing for an item that is not dirty, so the texture is put back by our own paint.
using CleanItemFn = uintptr_t (*)(uintptr_t manager, int itemId, uintptr_t object);
static CleanItemFn originalCleanItem = nullptr;
struct ItemClean { std::atomic<int> id{0}; std::atomic<uintptr_t> object{0}; };
static ItemClean itemCleans[8];
static std::atomic<unsigned> itemCleanNext{0}, itemCleanPending{0}, itemPaintedTextures{0};
static std::atomic<int> itemCleanFound{0}; // 1 hooked, -1 not found, 0 not looked for

static uintptr_t cleanItemDetour(uintptr_t manager, int itemId, uintptr_t object) {
    const uintptr_t result = originalCleanItem(manager, itemId, object);
    ItemClean& slot = itemCleans[itemCleanNext.fetch_add(1, std::memory_order_relaxed) & 7u];
    slot.object.store(object, std::memory_order_relaxed);
    slot.id.store(itemId ? itemId : -1, std::memory_order_relaxed);
    itemCleanPending.fetch_add(1, std::memory_order_relaxed);
    wd::hit(wd::item_clean_calls);
    return result;
}

// Session start, with the wound hooks. The image is scanned in readable blocks; a block that cannot be read ends it.
static void createItemCleanHook() {
    if (!layout.optionalGroupAvailable("wounds") || !base) return;
    itemCleanFound = -1;
    constexpr size_t span = 0x700000;
    size_t readableSize = 0;
    while (readableSize < span && readable(base + readableSize, 0x10000)) readableSize += 0x10000;
    if (readableSize <= layout.textEnd) return;
    ptrdiff_t at = -1;
    __try {
        at = fp::gameblood::findCleanRoutine(reinterpret_cast<const uint8_t*>(base), readableSize, layout.textBegin, layout.textEnd);
    } __except (EXCEPTION_EXECUTE_HANDLER) { at = -1; }
    if (at < 0) return;
    if (MH_CreateHook(reinterpret_cast<void*>(base + size_t(at)), reinterpret_cast<void*>(cleanItemDetour),
                      reinterpret_cast<void**>(&originalCleanItem)) == MH_OK)
        itemCleanFound = 1;
}

// True when `node` is the mesh of the cleaned item: the object that was cleaned (or a node under it), or a node
// that carries the item's id (the item builder stores it at node+0x184; the brush's caller reads +0x180).
// The game's id of the item that a mesh node shows: +0x184 when the builder wrote one there, else +0x180. Measured
// in two sessions of 2026-12-03 on weapons: +0x184 was 0, and +0x180 had the high bit set (0x80000006, 0x8000000A).
// The brush's caller passes [object+0x180] as it is (BLOOD-RENDER-STUDY.md section 11), so the id can be below 0.
// Not proven: that +0x180 is one item and not one kind of item. An item_clean line beside an item_mark line is the proof.
static int itemIdOfNode(uintptr_t node, size_t at = 0) noexcept {
    __try {
        if (!readable(node, 0x188)) return 0;
        if (at) return *reinterpret_cast<const int*>(node + at);
        const int built = *reinterpret_cast<const int*>(node + 0x184);
        return built ? built : *reinterpret_cast<const int*>(node + 0x180);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static bool itemNodeCleaned(uintptr_t node, int id, uintptr_t object) {
    if (!node || !readable(node, 0x188)) return false;
    if (object && (node == object || nodeUnderWeapon(node, object))) return true;
    // -1 is the hook's word for "the game gave no id". An id with the high bit set is below 0 and is a real id.
    return id != 0 && id != -1 && (*reinterpret_cast<const int*>(node + 0x184) == id || *reinterpret_cast<const int*>(node + 0x180) == id);
}

// ---- The brush on worn things: the game's own blood, which is in the vertex colours ----
// How the game stores it (docs/BLOOD-RENDER-STUDY.md, 0x62DA0, 0xE12C0, 0x6B520): a material's vertices are in a
// GL buffer (`material+0x14` is its name); the colours are one block in it at the byte offset `material+0x40`,
// 4 bytes a vertex, for the vertices `material+0xB8 .. +0xBC`; the alpha byte is the blood (255: none). A rigid
// mesh also keeps the colours on the CPU (attribute 0x100's data, else `node+0x378`), reached through the first
// index stream (`[node+0x270]+8`); a skinned mesh can keep a copy of the buffer at `[skin object+0x198][material]`.
// Only a material with a colour stream takes it (`+0x1C & 4`, and not `+0xF0 & 0x80000`).
// A clean writes 255 into those alpha bytes: in the GL buffer, and in the CPU copy that the game would write
// back at the next blood.
using ItemBufferSubData = void (APIENTRY*)(GLenum, ptrdiff_t, ptrdiff_t, const void*);
using ItemGetBufferSubData = void (APIENTRY*)(GLenum, ptrdiff_t, ptrdiff_t, void*);
static ItemBufferSubData itemBufferSubData = nullptr;
static ItemGetBufferSubData itemGetBufferSubData = nullptr;

// One material of `node`: its vertices' blood alpha back to 255. Returns the number of vertices.
static unsigned vertexBloodReset(gl::Api& g, uintptr_t node, uintptr_t material, int materialIndex) {
    if (!readable(material, 0xf8) || !readable(node, 0x380)) return 0;
    if (!(*reinterpret_cast<const unsigned*>(material + 0x1c) & 4u) || (*reinterpret_cast<const unsigned*>(material + 0xf0) & 0x80000u)) return 0;
    const int first = *reinterpret_cast<const int*>(material + 0xb8), last = *reinterpret_cast<const int*>(material + 0xbc);
    const unsigned name = *reinterpret_cast<const unsigned*>(material + 0x14);
    const ptrdiff_t offset = ptrdiff_t(*reinterpret_cast<const uintptr_t*>(material + 0x40));
    if (first < 0 || last < first || last - first >= 400000 || offset < 0 || offset > (ptrdiff_t(1) << 30)) return 0;
    const unsigned count = unsigned(last - first + 1);
    const uintptr_t object = *reinterpret_cast<const uintptr_t*>(node + field::sceneNode::bodyPart); // +0x160: the skin object of a skinned mesh
    const bool skinned = readable(object, 0x1a0) && (*reinterpret_cast<const unsigned*>(object + 0xc) & 0xff000000u) == 0x60000000u;
    if (skinned) {
        const uintptr_t shadows = *reinterpret_cast<const uintptr_t*>(object + 0x198);
        const uintptr_t shadow = shadows && readable(shadows, size_t(materialIndex + 1) * 8) ? *reinterpret_cast<const uintptr_t*>(shadows + size_t(materialIndex) * 8) : 0;
        if (shadow) { // the game's own copy of the buffer: it writes the buffer from it
            if (!readable(shadow + size_t(offset), size_t(count) * 4)) return 0;
            for (unsigned i = 0; i < count; ++i) *reinterpret_cast<unsigned char*>(shadow + size_t(offset) + size_t(i) * 4 + 3) = 255;
            return count;
        }
        if (*reinterpret_cast<const unsigned*>(material + 0xc4)) return 0; // the game does not write this one either
    } else {
        // The rigid mesh's CPU colours, as 0x62DA0 finds them.
        WearAttribute colours{}, positions{};
        uintptr_t data = wearAttribute(node, 0x100, colours) ? colours.data : *reinterpret_cast<const uintptr_t*>(node + 0x378);
        const uintptr_t streams = *reinterpret_cast<const uintptr_t*>(node + 0x270);
        const uintptr_t map = readable(streams, 16) ? *reinterpret_cast<const uintptr_t*>(streams + 8) : 0;
        if (data && map && wearAttribute(node, 1, positions) && positions.count && readable(data, size_t(positions.count) * 4) &&
            readable(map + size_t(first) * 4, size_t(count) * 4)) {
            for (unsigned i = 0; i < count; ++i) {
                const unsigned index = *reinterpret_cast<const unsigned*>(map + (size_t(first) + i) * 4);
                if (index < positions.count) *reinterpret_cast<unsigned char*>(data + size_t(index) * 4 + 3) = 255;
            }
        }
    }
    if (!name || !itemBufferSubData || !itemGetBufferSubData || !g.bindBuffer) return 0;
    static std::vector<unsigned char> bytes; // render thread only
    bytes.assign(size_t(count) * 4, 255);
    g.bindBuffer(glc::arrayBuffer, name);
    while (glGetError() != GL_NO_ERROR) {}
    itemGetBufferSubData(glc::arrayBuffer, offset, ptrdiff_t(bytes.size()), bytes.data());
    if (glGetError() != GL_NO_ERROR) { while (glGetError() != GL_NO_ERROR) {} return 0; }
    for (unsigned i = 0; i < count; ++i) bytes[size_t(i) * 4 + 3] = 255;
    itemBufferSubData(glc::arrayBuffer, offset, ptrdiff_t(bytes.size()), bytes.data());
    return glGetError() == GL_NO_ERROR ? count : 0;
}

// True when `node` is the node of the item `id`, and its own texture set says so (`set+8 == node`): the check
// that a pointer taken from a material's set still is that item's node.
static bool itemNodeHasId(uintptr_t node, int id) {
    if (id <= 0 || !readable(node, 0x1d8)) return false;
    return *reinterpret_cast<const int*>(node + 0x184) == id || *reinterpret_cast<const int*>(node + 0x180) == id;
}

// The brush on something the player wears: every mesh piece of the player that is the item `id`, and the
// pieces of that item that were merged into the skinned body mesh. ASSUMPTION (owner's request "clothing, body,
// and armor"; the game has no clean of the body itself): a clean of any worn piece also cleans the bare skin.
static void wornBloodClean(gl::Api& g, int id) {
    const uintptr_t playerAt = gameAt(fp::sig::playerRoot);
    const uintptr_t player = playerAt && readable(playerAt, 8) ? *reinterpret_cast<const uintptr_t*>(playerAt) : 0;
    if (!player || !readable(player, field::character::sceneNode + 8)) return;
    const uintptr_t actor = *reinterpret_cast<const uintptr_t*>(player + field::character::sceneNode);
    if (!readable(actor, 0x2a0)) return;
    const int lastChild = *reinterpret_cast<const int*>(actor + field::sceneNode::lastChild);
    const uintptr_t children = *reinterpret_cast<const uintptr_t*>(actor + field::sceneNode::children);
    if (lastChild < 0 || lastChild >= 512 || !readable(children, size_t(lastChild + 1) * 8)) return;
    if (!itemBufferSubData) { loadGl(itemBufferSubData, "glBufferSubData"); loadGl(itemGetBufferSubData, "glGetBufferSubData"); }
    GLint boundBefore = 0;
    glGetIntegerv(glc::arrayBufferBinding, &boundBefore);
    // Pass 0: the pieces of the item. Pass 1, only when a piece was found (the item is worn): the bare skin.
    unsigned pieces = 0, vertices = 0, skinVertices = 0;
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1 && !pieces) break;
        for (int c = 0; c <= lastChild; ++c) {
            const uintptr_t node = *reinterpret_cast<const uintptr_t*>(children + size_t(c) * 8);
            if (!readable(node, 0x380)) continue;
            const int lastMaterial = *reinterpret_cast<const int*>(node + 0x1c8);
            const uintptr_t materials = *reinterpret_cast<const uintptr_t*>(node + 0x1d0);
            if (lastMaterial < 0 || lastMaterial >= 64 || !readable(materials, size_t(lastMaterial + 1) * 8)) continue;
            const bool wholeNode = pass == 0 && itemNodeHasId(node, id);
            for (int m = 0; m <= lastMaterial; ++m) {
                const uintptr_t material = *reinterpret_cast<const uintptr_t*>(materials + size_t(m) * 8);
                if (!readable(material, 0x108)) continue;
                bool take = wholeNode;
                if (pass == 0 && !take) { // a piece merged into this mesh keeps its own set, which names its own node
                    const uintptr_t set = *reinterpret_cast<const uintptr_t*>(material + 0x100);
                    const uintptr_t owner = readable(set, 0x10) ? *reinterpret_cast<const uintptr_t*>(set + 8) : 0;
                    take = owner && owner != node && itemNodeHasId(owner, id);
                }
                if (pass == 1) take = woundSkinMaterial(material);
                if (!take) continue;
                const unsigned n = vertexBloodReset(g, node, material, m);
                if (pass == 0) { vertices += n; if (n) ++pieces; } else skinVertices += n;
            }
        }
    }
    g.bindBuffer(glc::arrayBuffer, GLuint(boundBefore));
    if (pieces) wd::hit(wd::worn_clean);
    wd::event("worn_clean id=%d materials=%u vertices=%u skin_vertices=%u", id, pieces, vertices, skinVertices);
}
static void wornBloodCleanGuarded(gl::Api& g, int id) { // SEH-only frame
    __try { wornBloodClean(g, id); }
    __except (EXCEPTION_EXECUTE_HANDLER) { woundFaults.fetch_add(1, std::memory_order_relaxed); }
}

// The marks of one cleaned item go (mark_record.h: the one remove). Its own function: the caller has an SEH frame.
static unsigned itemMarksCleaned(int id, uintptr_t object) {
    return fp::mark::removeWhere(itemMarks, itemMarkLimit, [&](const ItemMark& mark) { return itemNodeCleaned(mark.owner, id, object); });
}
// The blood marks of the screen pass on one cleaned weapon go (nicks stay: they are damage).
static unsigned woundMarksCleaned(int id, uintptr_t object) {
    return fp::mark::removeWhere(woundStore, woundLimit, [&](const Wound& w) {
        return w.weaponSurface && w.kind == woundSpatter && readable(w.part, field::bodyPart::meshNode + 8) &&
               itemNodeCleaned(*reinterpret_cast<const uintptr_t*>(w.part + field::bodyPart::meshNode), id, object);
    });
}
// The live records of each store, for the status file (once a second; a busy lock skips one reading).
#include "item_liquid.inl"
static void markRecordGauges(ULONGLONG now) {
    static ULONGLONG last = 0;
    if (now - last < 1000 || !TryAcquireSRWLockShared(&woundLock)) return;
    last = now;
    unsigned byTarget[4]{}, items = 0, walls = 0, game = 0, refind[2]{}, bodies = 0;
    struct Body { uintptr_t owner, part; int index; };
    static Body body[woundLimit]; // render thread only
    for (const Wound& w : woundStore) {
        ++byTarget[unsigned(w.target) & 3u];
        if (w.target == fp::mark::Target::body && w.partIndex >= 0) body[bodies++] = {w.owner, w.part, w.partIndex};
    }
    for (const ItemMark& m : itemMarks) items += m.live() ? 1u : 0u;
    for (const WallMark& m : woundWallMarks) walls += m.live() ? 1u : 0u;
    ReleaseSRWLockShared(&woundLock);
    if (TryAcquireSRWLockShared(&gameBloodLock)) {
        for (const GameBloodLast& m : gameBloodLast) game += m.live() ? 1u : 0u;
        ReleaseSRWLockShared(&gameBloodLock);
        wd::gauge(wd::g_records_game_blood, game);
    }
    // Does (owner, partIndex) find the same part that the wound holds? The proof for a wound without its cache.
    // Game memory is read after the lock is released.
    for (unsigned i = 0; i < bodies; ++i) ++refind[bodyPartAt(body[i].owner, body[i].index) == body[i].part ? 0 : 1];
    wd::gauge(wd::g_records_body, byTarget[1]); wd::gauge(wd::g_records_item, byTarget[2]); wd::gauge(wd::g_records_world, byTarget[3]);
    wd::gauge(wd::g_records_item_texture, items); wd::gauge(wd::g_records_wall, walls);
    wd::gauge(wd::g_part_refind_same, refind[0]); wd::gauge(wd::g_part_refind_differs, refind[1]);
    itemLiquidGauges();
}
// Render thread, woundLock held: the cleans since the last frame.
static void itemApplyCleansLocked(gl::Api& g) {
    if (!itemCleanPending.exchange(0, std::memory_order_relaxed)) return;
    for (ItemClean& clean : itemCleans) {
        const int id = clean.id.exchange(0, std::memory_order_relaxed);
        if (!id) continue;
        const uintptr_t object = clean.object.load(std::memory_order_relaxed);
        unsigned marks = 0, stains = 0;
        __try {
            marks += itemMarksCleaned(id, object);
            for (WeaponBlood& wb : weaponBlood) {
                if (!wb.node || !itemNodeCleaned(wb.node, id, object)) continue;
                wb.film = {};
                for (float& a : wb.amount) a = 0.f;
                if (float* amount = gameWeaponBloodAmount(wb.node)) { *amount = 0.f; ++stains; } // the game's own stain
            }
            marks += woundMarksCleaned(id, object);
            marks += itemLiquidCleaned(id, object);
        } __except (EXCEPTION_EXECUTE_HANDLER) { woundFaults.fetch_add(1, std::memory_order_relaxed); }
        if (marks) ++itemMarkVersion;
        if (id > 0) wornBloodCleanGuarded(g, id); // a worn piece: the game's own blood in its vertex colours
        wd::event("item_clean id=%d object=%llx marks_removed=%u game_stains_cleared=%u", id, (unsigned long long)object, marks, stains);
    }
}

// Blood that an item took from the floor (blood_contact.inl): `ml` at the place `local` of the item's own frame.
// woundLock held. It waits as a mark and is poured into the item's liquid at the next paint step, as a hit is.
// False: no room for a mark (the caller gives the blood back to the floor).
static bool itemBloodFromFloor(uintptr_t node, const float local[3], float ml) {
    if (woundSkinBroken || !headwearRenderReady.load(std::memory_order_relaxed) || !node || !(ml > 0.f)) return false;
    // A weapon that lies in a pool does not take blood without end: a surface onItemMl a film and no more. The
    // ceiling is the film of a fully bloody blade (BladeFilmCm) on 300 cm2, 1.8 mL with the default (an ASSUMPTION:
    // the area is not measured from the mesh). Blood that waits as a mark counts too.
    float onItemMl = 0.f;
    for (const ItemTexture& t : itemTextures)
        if (t.node == node && t.liquid && t.liquid->built()) onItemMl += float(t.liquid->wetMl());
    for (const ItemMark& e : itemMarks)
        if (e.live() && e.owner == node) onItemMl += e.volumeMl;
    if (onItemMl + ml > fp::blood::tune(fp::blood::Tune::bladeFilmCm) * 300.f) return false;
    ItemMark mark{};
    mark.owner = node;
    std::memcpy(mark.local, local, sizeof mark.local);
    mark.along[readWeaponBox(node).longAxis] = 1.f;
    mark.halfLength = 5.f;
    mark.halfWidth = 2.f;
    mark.volumeMl = ml;
    mark.severity = std::clamp(std::sqrt(ml), 0.1f, 1.f);
    mark.born = GetTickCount64();
    mark.seed = float((uint32_t(mark.born) * 2654435761u) >> 8) / float(1u << 24);
    mark.target = fp::mark::Target::item;
    mark.itemId = itemIdOfNode(mark.owner);
    for (ItemMark& e : itemMarks) {
        if (e.live()) continue;
        e = mark;
        ++itemMarkVersion;
        return true;
    }
    return false; // each place holds a hit that is not poured yet
}

// A mark of blood on a weapon, at a point of the world, along a direction of the world. woundLock held, any
// thread. False when the weapon's mesh cannot be read: the caller keeps its old path.
static bool itemBloodAdd(uintptr_t weaponPart, const float pointWorld[3], const float alongWorld[3], float halfLength,
                         float halfWidth, float severity) {
    if (woundSkinBroken || !headwearRenderReady.load(std::memory_order_relaxed)) return false;
    ItemMark mark{};
    float lagCm = -1.f;
    __try {
        if (!weaponPart || !readable(weaponPart, field::bodyPart::meshNode + 8)) return false;
        mark.owner = *reinterpret_cast<const uintptr_t*>(weaponPart + field::bodyPart::meshNode);
        // The point is where the blade is now, in this physics step. So it goes into the item's frame with the
        // weapon part's pose of this step. (The mesh node's pose is the one of the last frame that was drawn: in a
        // fast swing the blade is 20 cm and more from there, and the mark landed far from the cut or off the blade.)
        float pose[12], drawn[12];
        if (!mark.owner || !readable(weaponPart + field::bodyPart::pose, 48)) return false;
        std::memcpy(pose, reinterpret_cast<const void*>(weaponPart + field::bodyPart::pose), 48);
        if (!intoPose(pose, pointWorld, true, mark.local) || !intoPose(pose, alongWorld, false, mark.along)) return false;
        if (meshPose(mark.owner, drawn)) // how far the drawn pose is behind, for the log
            lagCm = std::sqrt((drawn[9] - pose[9]) * (drawn[9] - pose[9]) + (drawn[10] - pose[10]) * (drawn[10] - pose[10]) +
                              (drawn[11] - pose[11]) * (drawn[11] - pose[11]));
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    const float al = std::sqrt(mark.along[0] * mark.along[0] + mark.along[1] * mark.along[1] + mark.along[2] * mark.along[2]);
    if (!(al > 1e-4f) || !std::isfinite(mark.local[0] + mark.local[1] + mark.local[2])) return false;
    for (float& v : mark.along) v /= al;
    mark.halfLength = halfLength;
    mark.halfWidth = halfWidth;
    mark.severity = severity;
    mark.born = GetTickCount64();
    mark.seed = float((uint32_t(mark.born) * 2654435761u) >> 8) / float(1u << 24);
    mark.target = fp::mark::Target::item;
    mark.itemId = itemIdOfNode(mark.owner);
    // A hit near an old mark on the same item makes that mark wet again and larger (mark_record.h: the one rule).
    const fp::mark::Place place = fp::mark::placeFor(itemMarks, itemMarkLimit, mark, 5.f, itemMarksPerNode);
    if (place.join) {
        fp::mark::joinBlood(itemMarks[place.slot], mark);
        ++itemMarkVersion;
        wd::hit(wd::item_mark_merged);
        wd::event("item_mark_join node=%llx local=%.1f,%.1f,%.1f lag_cm=%.1f sev=%.2f", (unsigned long long)mark.owner, double(mark.local[0]),
                  double(mark.local[1]), double(mark.local[2]), double(lagCm), double(itemMarks[place.slot].severity));
        return true;
    }
    const unsigned pick = place.slot;
    if (itemMarks[pick].live())
        wd::event("item_mark_gone node=%llx reason=%s", (unsigned long long)itemMarks[pick].owner,
                  itemMarks[pick].owner == mark.owner ? "item_limit" : "store_full");
    itemMarks[pick] = mark;
    ++itemMarkVersion;
    unsigned live = 0;
    for (const ItemMark& e : itemMarks) live += e.live() ? 1u : 0u;
    itemMarkCount.store(live, std::memory_order_relaxed);
    wd::hit(wd::item_mark_added);
    wd::event("item_mark node=%llx id=%d id180=%d lag_cm=%.1f local=%.1f,%.1f,%.1f along=%.2f,%.2f,%.2f half_len=%.1f half_w=%.2f sev=%.2f",
              (unsigned long long)mark.owner, mark.itemId, itemIdOfNode(mark.owner, 0x180), double(lagCm), double(mark.local[0]), double(mark.local[1]), double(mark.local[2]), double(mark.along[0]),
              double(mark.along[1]), double(mark.along[2]), double(halfLength), double(halfWidth), double(severity));
    return true;
}

// The item's own triangles drawn into its texture: each vertex at its UV, carrying its place in the mesh's frame.
static const char* const itemBakeVertex = R"glsl(#version 130
in vec2 uvIn;
in vec3 posIn;
out vec2 texUv;
out vec3 localPos;
void main() {
    texUv = uvIn;
    localPos = posIn;
    gl_Position = vec4(uvIn * 2.0 - 1.0, 0.0, 1.0);
}
)glsl";
// Blood as a film over the item's own colour, from the item's liquid: the depth at this texel's place on the mesh,
// by the sampler and the colour rule that the picture gym also uses (wound_glsl.h floorBloodAt, itemBloodTint).
static const char* const itemBakeFragment = R"glsl(
uniform sampler2D baseTex;
uniform sampler2D liquidTex; // the item's liquid, one texel for each cell (blood_item_field.h texel)
uniform vec4 liquidGrid;     // x, y: the mesh coordinate of cell 0 along the long and the wide axis (cm); z: a cell's size (cm)
uniform vec4 liquidSize;     // x, y: cells along and across; z, w: 1 / the texture's size
uniform vec4 liquidLong;     // xyz: the long axis in the mesh's frame, unit
uniform vec4 liquidWide;     // xyz: the wide axis
in vec2 texUv;
in vec3 localPos;
out vec4 fragColor;
void main() {
    vec4 base = textureLod(baseTex, texUv, 0.0);
    // The cell of this texel's place on the mesh. The two faces of a blade share one layer of liquid.
    vec2 cell = vec2(dot(localPos, liquidLong.xyz) - liquidGrid.x, dot(localPos, liquidWide.xyz) - liquidGrid.y) / liquidGrid.z;
    vec3 tint = vec3(1.0);
    if (cell.x > 0.0 && cell.y > 0.0 && cell.x < liquidSize.x && cell.y < liquidSize.y) {
        float height;
        vec4 blood = floorBloodAt(liquidTex, cell, liquidSize.zw, height);
        tint = itemBloodTint(blood.x, blood.y);
    }
    fragColor = vec4(base.rgb * tint, base.a);
}
)glsl";

constexpr int itemLiquidTexW = fp::itemfield::maxAlong, itemLiquidTexH = fp::itemfield::maxAcross;
struct ItemBakeProgram {
    const fp::CueResources* owner = nullptr;
    GLuint program = 0, vao = 0, vbo = 0; // its own vertex array: two attributes, where the skin bake's has one
    GLuint liquidTex = 0; // the liquid of the item that is painted now: itemLiquidTexW x itemLiquidTexH texels
    GLint baseTex = -1, liquid = -1, grid = -1, size = -1, alongAxis = -1, wideAxis = -1;
    GLuint shine = 0; // the paint of the shine map (item_shine.inl); 0: it did not build, and only the colour is painted
    GLint shineBase = -1, shineLiquid = -1, shineGrid = -1, shineSize = -1, shineLong = -1, shineWide = -1, shineOn = -1;
    bool failed = false;
};
static ItemBakeProgram itemBakePrograms[4]; // render thread: one for each GL context that bakes

static const char* itemShineSource(); // item_shine.inl
static ItemBakeProgram* itemBakeProgramFor(gl::Api& g, const fp::CueResources& r) {
    ItemBakeProgram* slot = nullptr;
    for (ItemBakeProgram& p : itemBakePrograms)
        if (p.owner == &r) slot = &p;
    if (!slot) {
        static unsigned next = 0;
        slot = &itemBakePrograms[next++ % std::size(itemBakePrograms)];
        *slot = {};
        slot->owner = &r;
    }
    if (slot->program || slot->failed) return slot->program ? slot : nullptr;
    auto compile = [&](GLenum type, const char* head, const char* text) -> GLuint {
        const GLuint shader = g.createShader(type);
        if (!shader) return 0;
        const char* parts[2] = {head, text};
        if (head) g.shaderSource(shader, 2, parts, nullptr);
        else g.shaderSource(shader, 1, &text, nullptr);
        g.compileShader(shader);
        GLint ok = 0;
        g.getShaderiv(shader, glc::compileStatus, &ok);
        if (!ok) { g.deleteShader(shader); return 0; }
        return shader;
    };
    const GLuint vertex = compile(glc::vertexShader, nullptr, itemBakeVertex);
    auto link = [&](const char* fragmentBody) -> GLuint { // the item's vertex shader with one fragment shader
        const GLuint fragment = vertex ? compile(glc::fragmentShader, woundSkinFragmentHead, fragmentBody) : 0;
        GLuint linked = fragment ? g.createProgram() : 0;
        if (linked) {
            g.attachShader(linked, vertex);
            g.attachShader(linked, fragment);
            g.bindAttribLocation(linked, 0, "uvIn");
            g.bindAttribLocation(linked, 1, "posIn");
            g.linkProgram(linked);
            GLint ok = 0;
            g.getProgramiv(linked, glc::linkStatus, &ok);
            g.detachShader(linked, vertex);
            g.detachShader(linked, fragment);
            if (!ok) { g.deleteProgram(linked); linked = 0; }
        }
        if (fragment) g.deleteShader(fragment);
        return linked;
    };
    const GLuint program = link(itemBakeFragment);
    const GLuint shine = program ? link(itemShineSource()) : 0;
    if (vertex) g.deleteShader(vertex);
    if (!program) { slot->failed = true; wd::hit(wd::item_bake_failed); return nullptr; }
    g.genVertexArrays(1, &slot->vao);
    g.genBuffers(1, &slot->vbo);
    if (!slot->vao || !slot->vbo) { g.deleteProgram(program); slot->failed = true; wd::hit(wd::item_bake_failed); return nullptr; }
    slot->program = program;
    slot->baseTex = g.getUniformLocation(program, "baseTex");
    slot->liquid = g.getUniformLocation(program, "liquidTex");
    slot->grid = g.getUniformLocation(program, "liquidGrid");
    slot->size = g.getUniformLocation(program, "liquidSize");
    slot->alongAxis = g.getUniformLocation(program, "liquidLong");
    slot->wideAxis = g.getUniformLocation(program, "liquidWide");
    slot->shine = shine;
    if (shine) {
        slot->shineBase = g.getUniformLocation(shine, "baseTex"); slot->shineLiquid = g.getUniformLocation(shine, "liquidTex");
        slot->shineGrid = g.getUniformLocation(shine, "liquidGrid"); slot->shineSize = g.getUniformLocation(shine, "liquidSize");
        slot->shineLong = g.getUniformLocation(shine, "liquidLong"); slot->shineWide = g.getUniformLocation(shine, "liquidWide");
        slot->shineOn = g.getUniformLocation(shine, "shineOn");
    }
    return slot;
}

// The material of `node` (index `index`) as an item texture: its colour texture's GL name, when the texture is
// this item's own. 0 when it is not, or cannot be read.
static GLuint itemOwnColourTexture(uintptr_t node, uintptr_t material) {
    if (!readable(material, 0x108)) return 0;
    const uintptr_t set = *reinterpret_cast<const uintptr_t*>(material + 0x100);
    if (!readable(set, 0x28) || *reinterpret_cast<const uintptr_t*>(set + 8) != node) return 0; // not this item's own set
    const uintptr_t texture = *reinterpret_cast<const uintptr_t*>(set + 0x10);
    if (!readable(texture, 0x5c) || *reinterpret_cast<const GLenum*>(texture + 0x40) != 0x0DE1 /* TEXTURE_2D */) return 0;
    return *reinterpret_cast<const GLuint*>(texture + field::texture::glName);
}

// u, v, x, y, z for each corner of each face that `material` draws. False when the mesh cannot be read.
static bool itemMeshVertices(uintptr_t node, uintptr_t material, std::vector<float>& out) {
    out.clear();
    if (!readable(node, 0x300) || !readable(material, 0xb8)) return false;
    const int lastFace = *reinterpret_cast<const int*>(node + 0x268), lastVertex = *reinterpret_cast<const int*>(node + 0x288);
    if (lastFace < 0 || lastFace >= int(fp::wear::maxFaces) || lastVertex < 0 || lastVertex >= int(fp::wear::maxVertices)) return false;
    WearAttribute positions{}, uvs{};
    uintptr_t posIndices = 0, uvIndices = 0;
    const unsigned vertices = unsigned(lastVertex + 1);
    if (!wearAttribute(node, 1, positions) || (positions.format & 0xffffff) != 0xf30001 || !positions.count ||
        !readable(positions.data, size_t(positions.count) * 12) || !wearStream(node, positions, vertices, posIndices))
        return false;
    if (!wearAttribute(node, 0x10, uvs) || (uvs.format & 0xffffff) != 0xf20010 || !uvs.count ||
        !readable(uvs.data, size_t(uvs.count) * 8) || !wearStream(node, uvs, vertices, uvIndices))
        return false;
    const uintptr_t triangles = *reinterpret_cast<const uintptr_t*>(node + 0x290);
    if (!readable(triangles, size_t(lastFace + 1) * 12)) return false;
    const int first = (std::max)(*reinterpret_cast<const int*>(material + 0xb0), 0);
    const int last = (std::min)(*reinterpret_cast<const int*>(material + 0xb4), lastFace);
    if (last < first) return false;
    out.reserve(size_t(last - first + 1) * 15);
    for (int f = first; f <= last; ++f) {
        const unsigned* tri = reinterpret_cast<const unsigned*>(triangles + size_t(f) * 12);
        float corner[15];
        bool valid = true;
        for (int c = 0; c < 3 && valid; ++c) {
            if (tri[c] > unsigned(lastVertex)) { valid = false; break; }
            const unsigned p = *reinterpret_cast<const unsigned*>(posIndices + size_t(tri[c]) * 4);
            const unsigned t = *reinterpret_cast<const unsigned*>(uvIndices + size_t(tri[c]) * 4);
            if (p >= positions.count || t >= uvs.count) { valid = false; break; }
            std::memcpy(corner + c * 5, reinterpret_cast<const void*>(uvs.data + size_t(t) * 8), 8);
            std::memcpy(corner + c * 5 + 2, reinterpret_cast<const void*>(positions.data + size_t(p) * 12), 12);
        }
        if (valid) out.insert(out.end(), corner, corner + 15);
    }
    return !out.empty();
}

// The read above with a fault guard: the mesh's memory belongs to the game, and a node can go while it is read.
static bool itemMeshVerticesGuarded(uintptr_t node, uintptr_t material, std::vector<float>& out) { // SEH-only frame
    __try { return itemMeshVertices(node, material, out); }
    __except (EXCEPTION_EXECUTE_HANDLER) { woundFaults.fetch_add(1, std::memory_order_relaxed); return false; }
}

#include "item_shine.inl"
// Render thread, from the view-effects pass inside its state snapshot. At most one item texture a frame.
static void bakeItemBlood(gl::Api& g, fp::CueResources& r) {
    markRecordGauges(GetTickCount64());
    if (woundSkinBroken || woundMarks.load(std::memory_order_relaxed) <= 0.f) return;
    if (!itemMarkCount.load(std::memory_order_relaxed) && !itemCleanPending.load(std::memory_order_relaxed) &&
        !itemPaintedTextures.load(std::memory_order_relaxed))
        return;
    WoundBakeGlSnapshot glSnapshot{};
    const ULONGLONG now = GetTickCount64();
    const unsigned generation = fp::woundSkinRetirements.load(std::memory_order_relaxed);
    AcquireSRWLockExclusive(&woundLock);
    __try {
        itemApplyCleansLocked(g);
        // Textures the game composed again: their clean copy is old, and our paint is gone from them.
        for (auto& slot : itemComposed) {
            const unsigned name = slot.exchange(0, std::memory_order_relaxed);
            if (!name) continue;
            for (ItemTexture& t : itemTextures)
                if (t.gameName == name) { t.stale = true; wd::hit(wd::item_texture_recomposed); }
        }
        // Marks whose node went: drop them. The nodes with marks, each with its item-owned materials.
        ItemTexture* work = nullptr;
        for (unsigned i = 0; i < itemMarkLimit && !work; ++i) {
            ItemMark& mark = itemMarks[i];
            if (!mark.live()) continue;
            float pose[12];
            if (!meshPose(mark.owner, pose) || !readable(mark.owner, 0x300)) {
                wd::event("item_mark_gone node=%llx reason=node_gone", (unsigned long long)mark.owner);
                mark = {};
                ++itemMarkVersion;
                continue;
            }
            const int lastMaterial = *reinterpret_cast<const int*>(mark.owner + 0x1c8);
            const uintptr_t materials = *reinterpret_cast<const uintptr_t*>(mark.owner + 0x1d0);
            if (lastMaterial < 0 || lastMaterial >= 16 || !readable(materials, size_t(lastMaterial + 1) * 8)) continue;
            for (int m = 0; m <= lastMaterial && !work; ++m) {
                const uintptr_t material = *reinterpret_cast<const uintptr_t*>(materials + size_t(m) * 8);
                const GLuint name = itemOwnColourTexture(mark.owner, material);
                if (!name) continue;
                ItemTexture* entry = nullptr;
                for (ItemTexture& t : itemTextures)
                    if (t.node == mark.owner && t.material == material) entry = &t;
                if (!entry) {
                    for (ItemTexture& t : itemTextures)
                        if (!t.node) { entry = &t; break; }
                    if (!entry) { // all in use: the one baked longest ago gives way (its texture keeps its last paint)
                        entry = &itemTextures[0];
                        for (ItemTexture& t : itemTextures)
                            if (t.bakedAt < entry->bakedAt) entry = &t;
                        if (entry->pristine && entry->generation == generation) glDeleteTextures(1, &entry->pristine);
                        if (entry->shinePristine && entry->generation == generation) glDeleteTextures(1, &entry->shinePristine);
                        delete entry->vertices;
                        itemLiquidFree(*entry);
                    }
                    *entry = {};
                    entry->node = mark.owner;
                    entry->material = material;
                }
                if (entry->gameName != name || entry->generation != generation) { // a new texture object, or a new GL context
                    if (entry->pristine && entry->generation == generation) glDeleteTextures(1, &entry->pristine);
                    itemShineForget(*entry, entry->generation == generation);
                    entry->pristine = 0;
                    entry->gameName = name;
                    entry->generation = generation;
                    entry->failed = false;
                    entry->bakedVersion = 0;
                }
                if (entry->failed) continue;
                work = entry; // a hit waits for this item: the paint step pours it into the item's liquid
            }
        }
        unsigned live = 0, painted = 0;
        for (const ItemMark& e : itemMarks) live += e.live() ? 1u : 0u;
        itemMarkCount.store(live, std::memory_order_relaxed);
        // A liquid that changed after its last paint (it ran, dried, or was cleaned) is painted again, 10 times a
        // second at most. An entry whose node went is given back.
        for (ItemTexture& t : itemTextures) {
            if (!t.node) continue;
            float pose[12];
            if (!meshPose(t.node, pose)) {
                // Its blood is still in the game's texture: one paint with no blood puts the clean texture back
                // (the texture can go to another item, and then a "clean copy" of it would hold this blood).
                if (t.painted && t.liquid && !t.failed && t.generation == generation && t.vertices && glIsTexture(t.gameName)) {
                    if (!t.gone) { t.liquid->clear(); t.gone = true; }
                    if (!work) work = &t;
                    continue;
                }
                if (t.pristine && t.generation == generation) glDeleteTextures(1, &t.pristine);
                if (t.shinePristine && t.generation == generation) glDeleteTextures(1, &t.shinePristine);
                delete t.vertices;
                itemLiquidFree(t);
                t = {};
                continue;
            }
            if (t.painted || (t.liquid && t.liquid->inMl() > 0.0)) ++painted;
            // The game can give the item a new texture object, and a new GL context makes all of them new: then
            // the clean copy and the paint are of the old one. (This check was only made when a hit waited.)
            const GLuint name = itemOwnColourTexture(t.node, t.material);
            if (name && (name != t.gameName || t.generation != generation)) {
                if (t.pristine && t.generation == generation) glDeleteTextures(1, &t.pristine);
                itemShineForget(t, t.generation == generation);
                t.pristine = 0;
                t.gameName = name;
                t.generation = generation;
                t.failed = false;
                t.paintedLiquid = ~0u;
                wd::event("item_texture_new node=%llx tex=%u", (unsigned long long)t.node, name);
            }
            if (work || t.failed || t.generation != generation || !t.liquid) continue;
            const bool shineNow = fp::blood::tune(fp::blood::Tune::weaponBloodShine) > 0.5f;
            // While the game's shader draws the liquid, a change of the liquid needs no paint (a play session had 2,606
            // paints of clean maps).
            const bool shaderDraws = surfaceDrawsItem(t, now);
            if ((t.stale || (t.liquid->version() != t.paintedLiquid && !shaderDraws) || shineNow != t.shineWas || shaderDraws != t.paintedForShader) &&
                now - t.bakedAt >= 100) work = &t;
        }
        itemPaintedTextures.store(painted, std::memory_order_relaxed);
        if (work) {
            ItemTexture& t = *work;
            WoundSkinGl s{};
            saveWoundBakeGlSnapshot(g, glSnapshot);
            ItemBakeProgram* program = nullptr;
            bool ok = initWoundBakeResources(g, r) && r.woundBakeFbo && loadWoundSkinGl(s) && (program = itemBakeProgramFor(g, r)) != nullptr &&
                      glIsTexture(t.gameName);
            if (ok && !t.vertices) {
                t.vertices = new std::vector<float>();
                if (!itemMeshVerticesGuarded(t.node, t.material, *t.vertices)) ok = false;
            }
            ok = ok && t.vertices && !t.vertices->empty();
            if (ok) itemLiquidPour(t);
            ok = ok && t.liquid && t.liquid->built();
            if (ok && (!t.pristine || t.stale)) {
                // The clean copy: the game's texture as it is now (before our first paint, or just composed again).
                GLint width = 0, height = 0, format = 0;
                s.level(t.gameName, 0, 0x1000 /* WIDTH */, &width);
                s.level(t.gameName, 0, 0x1001 /* HEIGHT */, &height);
                s.level(t.gameName, 0, 0x1003 /* INTERNAL_FORMAT */, &format);
                const bool plain = format == 0x8058 /* RGBA8 */ || format == 0x8C43 /* SRGB8_ALPHA8 */ || format == 0x8051 /* RGB8 */ ||
                                   format == 0x8C41 /* SRGB8 */;
                if (width < 16 || height < 16 || width > 4096 || height > 4096 || !plain) {
                    ok = false;
                    wd::event("item_bake_refused node=%llx width=%d height=%d format=0x%X", (unsigned long long)t.node, width, height, format);
                } else {
                    if (t.pristine && (t.width != width || t.height != height || t.format != GLenum(format))) {
                        glDeleteTextures(1, &t.pristine);
                        t.pristine = 0;
                    }
                    if (!t.pristine) {
                        s.stone.create(GL_TEXTURE_2D, 1, &t.pristine);
                        if (t.pristine) {
                            s.stone.storage(t.pristine, 1, GLenum(format), width, height);
                            s.stone.parameter(t.pristine, 0x2801, 0x2601); // LINEAR: one level
                            s.stone.parameter(t.pristine, 0x2800, 0x2601);
                        }
                    }
                    t.width = width; t.height = height; t.format = GLenum(format);
                    if (!t.pristine) ok = false;
                    else {
                        s.copy(t.gameName, GL_TEXTURE_2D, 0, 0, 0, 0, t.pristine, GL_TEXTURE_2D, 0, 0, 0, 0, width, height, 1);
                        if (glGetError() != GL_NO_ERROR) { ok = false; while (glGetError() != GL_NO_ERROR) {} }
                    }
                    t.stale = false;
                }
            }
            if (ok) {
                g.bindFramebuffer(glc::framebuffer, r.woundBakeFbo);
                g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, t.gameName, 0);
                ok = g.checkFramebufferStatus(glc::framebuffer) == glc::framebufferComplete;
            }
            if (ok) {
                setViewport(g, 0, 0, t.width, t.height);
                glDisable(GL_BLEND);
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_CULL_FACE);
                glDisable(GL_SCISSOR_TEST);
                glDisable(GL_STENCIL_TEST);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                const bool srgb = t.format == 0x8C43 || t.format == 0x8C41;
                (srgb ? glEnable : glDisable)(glc::framebufferSrgb);
                g.bindVertexArray(program->vao);
                g.bindBuffer(glc::arrayBuffer, program->vbo);
                g.bufferData(glc::arrayBuffer, ptrdiff_t(t.vertices->size() * sizeof(float)), t.vertices->data(), glc::dynamicDraw);
                g.vertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 20, nullptr);
                g.vertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<const void*>(size_t(8)));
                g.enableVertexAttribArray(0);
                g.enableVertexAttribArray(1);
                g.useProgram(program->program);
                g.activeTexture(glc::texture0);
                g.bindTexture(GL_TEXTURE_2D, t.pristine);
                if (g.bindSampler) g.bindSampler(0, 0);
                if (program->baseTex >= 0) g.uniform1i(program->baseTex, 0);
                // The liquid's cells as texels on unit 1 (the whole texture each time, so no old texel of another
                // item is beside this one's). Unit 1's texture and sampler are put back after the draw.
                const fp::itemfield::Field& liquid = *t.liquid;
                static uint16_t texels[itemLiquidTexW * itemLiquidTexH * 4]; // render thread only
                std::memset(texels, 0, sizeof texels);
                const bool shaderDraws = surfaceDrawsItem(t, now); // then the maps get no blood: the game's shader draws it
                for (int j = 0; j < liquid.across() && !shaderDraws; ++j)
                    for (int i = 0; i < liquid.along(); ++i) liquid.texel(i, j, &texels[(size_t(j) * itemLiquidTexW + size_t(i)) * 4]);
                GLint unit1Texture = 0, unit1Sampler = 0, unpack = 0, alignment = 4, rowLength = 0, skipRows = 0, skipPixels = 0;
                g.activeTexture(glc::texture0 + 1);
                glGetIntegerv(glc::textureBinding2D, &unit1Texture);
                glGetIntegerv(0x8919 /* SAMPLER_BINDING */, &unit1Sampler);
                glGetIntegerv(glc::pixelUnpackBufferBinding, &unpack);
                glGetIntegerv(0x0CF5, &alignment); glGetIntegerv(0x0CF2, &rowLength);
                glGetIntegerv(0x0CF3, &skipRows); glGetIntegerv(0x0CF4, &skipPixels);
                if (unpack && g.bindBuffer) g.bindBuffer(glc::pixelUnpackBuffer, 0);
                glPixelStorei(0x0CF5, 2); glPixelStorei(0x0CF2, 0); glPixelStorei(0x0CF3, 0); glPixelStorei(0x0CF4, 0);
                const bool newTexture = !program->liquidTex;
                if (newTexture) g.genTextures(1, &program->liquidTex);
                g.bindTexture(GL_TEXTURE_2D, program->liquidTex);
                if (newTexture) {
                    glTexImage2D(GL_TEXTURE_2D, 0, 0x805B /* RGBA16 */, itemLiquidTexW, itemLiquidTexH, 0, GL_RGBA, GL_UNSIGNED_SHORT, texels);
                    glTexParameteri(GL_TEXTURE_2D, 0x2801, 0x2601); glTexParameteri(GL_TEXTURE_2D, 0x2800, 0x2601); // LINEAR
                    glTexParameteri(GL_TEXTURE_2D, 0x2802, 0x812F); glTexParameteri(GL_TEXTURE_2D, 0x2803, 0x812F); // CLAMP_TO_EDGE
                } else {
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, itemLiquidTexW, itemLiquidTexH, GL_RGBA, GL_UNSIGNED_SHORT, texels);
                }
                if (g.bindSampler) g.bindSampler(1, 0);
                float axes[2][3]{};
                axes[0][liquid.longAxis()] = 1.f;
                axes[1][liquid.wideAxis()] = 1.f;
                if (program->liquid >= 0) g.uniform1i(program->liquid, 1);
                if (program->grid >= 0) g.uniform4f(program->grid, liquid.originAlong(), liquid.originAcross(), liquid.cellCm(), 0.f);
                if (program->size >= 0) g.uniform4f(program->size, float(liquid.along()), float(liquid.across()), 1.f / float(itemLiquidTexW), 1.f / float(itemLiquidTexH));
                if (program->alongAxis >= 0) g.uniform4f(program->alongAxis, axes[0][0], axes[0][1], axes[0][2], 0.f);
                if (program->wideAxis >= 0) g.uniform4f(program->wideAxis, axes[1][0], axes[1][1], axes[1][2], 0.f);
                glDrawArrays(GL_TRIANGLES, 0, GLsizei(t.vertices->size() / 5));
                {   // The shine map from the same liquid (item_shine.inl), while the liquid is on unit 1.
                    const float gridValues[4] = {liquid.originAlong(), liquid.originAcross(), liquid.cellCm(), 0.f};
                    const float sizeValues[4] = {float(liquid.along()), float(liquid.across()), 1.f / float(itemLiquidTexW), 1.f / float(itemLiquidTexH)};
                    itemShinePaint(g, s, *program, t, gridValues, sizeValues, axes);
                }
                g.bindTexture(GL_TEXTURE_2D, GLuint(unit1Texture));
                if (g.bindSampler) g.bindSampler(1, GLuint(unit1Sampler));
                glPixelStorei(0x0CF5, alignment); glPixelStorei(0x0CF2, rowLength); glPixelStorei(0x0CF3, skipRows); glPixelStorei(0x0CF4, skipPixels);
                if (unpack && g.bindBuffer) g.bindBuffer(glc::pixelUnpackBuffer, GLuint(unpack));
                g.activeTexture(glc::texture0);
                s.mipmap(t.gameName);
                const bool first = t.paintedLiquid == ~0u;
                t.bakedVersion = itemMarkVersion;
                t.bakedAt = now;
                t.paintedLiquid = liquid.version();
                t.shineWas = fp::blood::tune(fp::blood::Tune::weaponBloodShine) > 0.5f;
                t.painted = !shaderDraws && liquid.wetMl() + liquid.dryMl() > 0.0;
                t.paintedForShader = shaderDraws;
                wd::hit(wd::item_bakes);
                if (first) // one line for each texture; the status file counts the paints (item_bakes)
                    wd::event("item_bake node=%llx tex=%u size=%dx%d format=0x%X faces=%u in_ml=%.2f", (unsigned long long)t.node, t.gameName,
                              t.width, t.height, unsigned(t.format), unsigned(t.vertices->size() / 15), liquid.inMl());
            } else {
                t.failed = true;
                wd::hit(wd::item_bake_failed);
            }
        }
    } __finally {
        ReleaseSRWLockExclusive(&woundLock);
        restoreWoundBakeGlSnapshot(g, r, glSnapshot);
    }
}
