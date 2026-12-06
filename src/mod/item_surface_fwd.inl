// What the earlier files need of item_surface.inl (the mod's surface term inside the game's own lit shaders,
// docs/RENDER-PROPER-SCOPE.md milestone M1). Included before material_ids.inl.

// An item's liquid as a texture for the game's own draw of the item.
struct SurfaceFeed {
    GLuint tex = 0;
    HGLRC context = nullptr; // the GL context that owns `tex`: a name of another context is never deleted
    int along = 0, across = 0;
    uint32_t version = ~0u;  // the liquid's version that `tex` holds
    ULONGLONG uploadedAt = 0, fedAt = 0; // fedAt: the last draw of the item that the mod gave its liquid to
};

// The node and the part index of the game's last submit (headwear_render.inl wearSubmitBody notes each one). The
// game's draw of that part comes inside the submit or right after it, so at the draw this is the node that is drawn.
static uintptr_t surfaceSubmittedNode = 0;
static int surfaceSubmittedIndex = -1;
inline void surfaceNoteSubmit(uintptr_t node, int index) noexcept {
    surfaceSubmittedNode = node;
    surfaceSubmittedIndex = index;
}

// An item's condition, as the game gave it to its composer for that item's texture. The item factory (0x20FB80)
// copies three floats from itself into each entry of the composer's job: entry +0x30, +0x34, +0x38 (Measured in the
// game file, 0x20FEE0 to 0x20FF30). The factory got them from the item's record: the bytes +0xD, +0xE, +0xC of
// chunk 0x4000, each divided by 255 (0x20AE70 to 0x20AEBE). By the game's item editor those bytes are wear, dirt,
// and quality (render-assumptions.md; that link is Inferred). Kept for each colour texture that the game composed.
struct SurfaceCondition { unsigned texture = 0; float wear = 0.f, dirt = 0.f, quality = 0.f; };
static SurfaceCondition surfaceConditions[512];
static unsigned surfaceConditionNext = 0;
static SRWLOCK surfaceConditionLock = SRWLOCK_INIT;
// The composer's hook (any thread): `job` is the composer's job, `texture` the GL name of its colour texture.
inline void surfaceNoteCondition(uintptr_t job, unsigned texture) {
    if (!readable(job, 0x38) || *reinterpret_cast<const int*>(job + 0x2C) <= 0) return;
    const uintptr_t entry = *reinterpret_cast<const uintptr_t*>(job + 0x30);
    if (!readable(entry, 0x3C)) return;
    const float* v = reinterpret_cast<const float*>(entry + 0x30);
    if (!(v[0] >= 0.f && v[0] <= 1.f && v[1] >= 0.f && v[1] <= 1.f && v[2] >= 0.f && v[2] <= 1.f)) return; // not the three shares
    AcquireSRWLockExclusive(&surfaceConditionLock);
    SurfaceCondition* slot = nullptr;
    for (SurfaceCondition& c : surfaceConditions)
        if (c.texture == texture) slot = &c;
    if (!slot) slot = &surfaceConditions[surfaceConditionNext++ % std::size(surfaceConditions)];
    *slot = {texture, v[0], v[1], v[2]};
    ReleaseSRWLockExclusive(&surfaceConditionLock);
}
// False: the game composed no texture of this name while the mod ran.
inline bool surfaceConditionOf(unsigned texture, SurfaceCondition& out) {
    bool found = false;
    AcquireSRWLockShared(&surfaceConditionLock);
    for (const SurfaceCondition& c : surfaceConditions)
        if (c.texture == texture && texture) { out = c; found = true; break; }
    ReleaseSRWLockShared(&surfaceConditionLock);
    return found;
}

static GLuint surfaceLink(GLuint vertex, GLuint fragment, GLuint geometry); // the game's link, with the rewrite before it
static bool surfaceFeedDraw(uintptr_t material);                            // at the game's draw of a part; always true
static void surfaceAfterDraw();                                             // right after that draw
static void surfaceFeedOwnBody();                                           // at a draw that the mod makes of the player's own body
static bool surfaceStainOff();                                              // the game's own weapon stain is not drawn now
