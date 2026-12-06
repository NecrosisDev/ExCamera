// The floor field's tiles as texels of a floor map (blood_floor_feed.h encodeTile). Included inside
// view_effects.inl, before bloodLayerUpdate. Render thread only.
//
// Each GL context has its own floor map, so each map remembers which version of each tile it holds. A tile
// goes to a map when the map holds another version of it and the tile lies inside the map's window. One
// texel is one cell of the field (1 cm), and a tile is 64 by 64 texels, so a tile never crosses the map's edge.

static std::atomic<unsigned> floorMapResets{0}; // counts full clears of any map: its texels are gone

struct FloorMapState {
    const fp::CueResources* owner = nullptr;
    unsigned resets = ~0u, clears = ~0u;
    uint32_t version[fp::floorfield::tileLimit]{}; // the tile version that the map holds + 1; 0: none
};
static FloorMapState floorMapStates[4];
constexpr unsigned floorUploadsPerFrame = 24; // 24 tiles of 32 KB: the most that one frame sends to one map

static FloorMapState& floorMapStateFor(const fp::CueResources& r) noexcept {
    for (FloorMapState& s : floorMapStates)
        if (s.owner == &r) return s;
    static unsigned next = 0;
    FloorMapState& s = floorMapStates[next++ % std::size(floorMapStates)];
    s = {};
    s.owner = &r;
    return s;
}

// True when the field was cleared after this map last took its tiles (Wounds off, a stop of the mod, a new
// scene): the map still holds the old blood, and no tile will come to write over it. The caller clears the map.
static bool floorMapHoldsClearedBlood(const fp::CueResources& r) noexcept {
    const FloorMapState& state = floorMapStateFor(r);
    return state.clears != ~0u && state.clears != floorFieldClears.load(std::memory_order_relaxed);
}

// Sends the changed tiles to this map and sets the box of all floor blood (r.bloodBox, r.bloodAny), which
// the wound pass uses for its screen box. The map's texture and window exist (bloodLayerUpdate made them).
static void floorFieldUpload(gl::Api& g, fp::CueResources& r) {
    using namespace fp::floorfield;
    if (!r.bloodMapTex || !floorFieldMine()) return;
    static_assert(bloodMapSize % tileCells == 0, "a tile must not cross the map's edge");
    FloorMapState& state = floorMapStateFor(r);
    const unsigned resets = floorMapResets.load(std::memory_order_relaxed), clears = floorFieldClears.load(std::memory_order_relaxed);
    if (state.resets != resets || state.clears != clears) { // the map was cleared, or the field was: the map holds nothing
        std::memset(state.version, 0, sizeof state.version);
        state.resets = resets;
        state.clears = clears;
    }
    static uint16_t texels[tileCells * tileCells * texelWords], empty[tileCells * tileCells * texelWords]; // empty: all 0
    const int reach = bloodMapSize / 2 - tileCells; // a tile is in the window when its middle is this near the centre
    auto inWindow = [&](int tx, int tz) {
        return std::abs(tx * tileCells + tileCells / 2 - r.bloodMapCentre[0]) < reach &&
               std::abs(tz * tileCells + tileCells / 2 - r.bloodMapCentre[1]) < reach;
    };
    bool bound = false;
    GLint savedTexture = 0, unpack = 0, alignment = 4, rowLength = 0, skipRows = 0, skipPixels = 0;
    auto send = [&](int tx, int tz, const uint16_t* data) {
        if (!bound) {
            bound = true;
            g.activeTexture(glc::texture0);
            glGetIntegerv(glc::textureBinding2D, &savedTexture);
            glGetIntegerv(glc::pixelUnpackBufferBinding, &unpack);
            glGetIntegerv(0x0CF5, &alignment); glGetIntegerv(0x0CF2, &rowLength);
            glGetIntegerv(0x0CF3, &skipRows); glGetIntegerv(0x0CF4, &skipPixels);
            if (unpack && g.bindBuffer) g.bindBuffer(glc::pixelUnpackBuffer, 0);
            glPixelStorei(0x0CF5, 2); glPixelStorei(0x0CF2, 0); glPixelStorei(0x0CF3, 0); glPixelStorei(0x0CF4, 0);
            g.bindTexture(GL_TEXTURE_2D, r.bloodMapTex);
        }
        Tile place;
        place.tx = tx; place.tz = tz;
        int x = 0, z = 0;
        tileTexel(place, bloodMapSize, x, z);
        glTexSubImage2D(GL_TEXTURE_2D, 0, x, z, tileCells, tileCells, GL_RGBA, GL_UNSIGNED_SHORT, data);
        wd::hit(wd::floor_uploads);
    };
    // The places of recycled tiles: the map forgets them. (Each map must see them, so they are kept for one
    // frame in a small list here.)
    static Vacated gone[vacatedLimit];
    static unsigned goneCount = 0;
    static const fp::CueResources* goneFirst = nullptr;
    if (goneFirst == &r || !goneFirst) { // the first map of a frame takes the new list
        goneFirst = &r;
        goneCount = 0;
        floorField.takeVacated([&](const Vacated& v) { if (goneCount < vacatedLimit) gone[goneCount++] = v; });
    }
    for (unsigned i = 0; i < goneCount; ++i)
        if (inWindow(gone[i].tx, gone[i].tz)) send(gone[i].tx, gone[i].tz, empty);
    unsigned sent = 0;
    bool any = false;
    float lo[3]{}, hi[3]{};
    const TileStore& tiles = floorField.tiles();
    for (size_t i = 0; i < tiles.size(); ++i) {
        const Tile& t = tiles[i];
        if (!t.used || !inWindow(t.tx, t.tz)) { state.version[i] = 0; continue; } // out of the window: the map lost it
        const float tileLo[3] = {float(t.tx * tileCells), t.y - 235.f, float(t.tz * tileCells)};
        const float tileHi[3] = {tileLo[0] + float(tileCells), t.y + 8.f, tileLo[2] + float(tileCells)};
        for (int k = 0; k < 3; ++k) {
            lo[k] = any ? (std::min)(lo[k], tileLo[k]) : tileLo[k];
            hi[k] = any ? (std::max)(hi[k], tileHi[k]) : tileHi[k];
        }
        any = true;
        if (state.version[i] == t.version + 1u || sent == floorUploadsPerFrame) continue;
        encodeTile(t, r.bloodMapBaseY, bloodHeightScale, texels);
        send(t.tx, t.tz, texels);
        state.version[i] = t.version + 1u;
        ++sent;
    }
    if (bound) {
        g.bindTexture(GL_TEXTURE_2D, GLuint(savedTexture));
        glPixelStorei(0x0CF5, alignment); glPixelStorei(0x0CF2, rowLength); glPixelStorei(0x0CF3, skipRows); glPixelStorei(0x0CF4, skipPixels);
        if (unpack && g.bindBuffer) g.bindBuffer(glc::pixelUnpackBuffer, GLuint(unpack));
    }
    r.bloodAny = any;
    if (any) { memcpy(r.bloodBox, lo, sizeof lo); memcpy(r.bloodBox + 3, hi, sizeof hi); }
}
