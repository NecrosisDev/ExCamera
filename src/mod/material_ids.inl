// Per-texel material ids for the item textures the game composes, from its own data (docs/render-assumptions.md,
// "Step 1 findings"). Part of first_person.cpp (one translation unit): included there, in order.
//
// The game builds an item's colour texture in its composer (0x1EBC60, queued by the factory 0x20FB80 in job+0x24):
// per entry a base quad, then each layer alpha-blended over it (SRC_ALPHA, ONE_MINUS_SRC_ALPHA), the alpha being
// what the layer's own material shader computes from its mask (textures.flb: alpha = Tex1.r, times a pattern in
// the {?Mat.TexOpc?} variants, the blade's v scaled by UVScale). Each layer holds the procedural material of its
// id (layer+0x50 = 0x1EAEE0(id), 0x2103F0), so a texel's material is the layer with the largest share of its
// colour: a_l * prod(1 - a_k, k > l), the base keeping prod(1 - a_k).
//
// After the composer returns, the hook replays each layer through the game's own colour draws (so every variant
// computes its own alpha, nothing restated here) into a target of ours, and keeps per texel the largest share and
// its layer's id (best' = max(best * (1 - a), a)). The result is an R8 texture beside the game's colour texture
// (job+0xC = set+0x10, the texture the item's submit binds on unit 0): 255 outside every entry, 0 the base (no
// procedural material), else the id 1-25. The held-item replay looks it up by that texture object and draws the
// id at the mesh's own texcoords (view_effects.inl).
//
// The replay runs only while something reads the ids (matid::wanted: Held items, Armour or Objects detail above
// 0). With all three off a composition is only noted: ids kept for that texture from an earlier composition are
// marked stale, so they are never shown against its new contents (as they are whenever a composition gets no new
// ids: a skip or a fault). A texture composed while they were off has no
// ids, and its item gets no detail (never a wrong one) until the game composes it again.

namespace matid {
// The composer's job (0x20FB80 fills it): +0/+4 size, +0xC colour texture object, +0x24 the composer,
// +0x2C entry count, +0x30 entries of 0x1F0 bytes.
namespace job {
inline constexpr size_t width = 0x0, height = 0x4, colour = 0xC, composer = 0x24, entryCount = 0x2C, entries = 0x30;
}
// An entry: +0 origin, +8 size, +0x10 uv scale (floats, 0..1 of the target), +0x18 base texture, +0x28 pattern,
// +0x40 layer count, layers at +0x48 + 0x30 * i (+0 mask texture, +8 material, +0x28 overlay).
namespace entry {
inline constexpr size_t stride = 0x1F0, origin = 0x0, size = 0x8, scale = 0x10, base = 0x18, pattern = 0x28,
                        layerCount = 0x40, layers = 0x48, layerStride = 0x30;
inline constexpr unsigned layerLimit = 8; // 0x48 + 8 * 0x30 = 0x1C8 < 0x1CC, the entry's next field
}
namespace layer {
inline constexpr size_t mask = 0x0, material = 0x8, overlay = 0x28; // from the entry's +0x48 + 0x30 * i
}
inline constexpr unsigned idNone = 255, idCount = 26; // ids 1-25; DAT_10056B030[id]
inline constexpr unsigned overlayUnit = 8;            // the composer binds a layer's overlay there (0x1EC1FC)
inline constexpr unsigned ownUnitA = 14, ownUnitB = 15; // ours, restored with the unit cache afterwards
// What this file keeps on the GPU, under two separate bounds. The id textures (R8, one byte a texel): byteBudget,
// the oldest dropped first. Every context's three working targets (RGBA8, 12 bytes a texel): targetByteCap in
// all, never counted in byteBudget. The targets take what the job needs (sizeTargets) and are given back after a
// large one; a job whose targets would not fit the cap is skipped (no ids, never wrong ones: ids kept from an
// earlier composition of its texture are marked stale), so a job is limited by memory, not by its side length.
inline constexpr size_t byteBudget = size_t(96) << 20;
inline constexpr size_t targetByteCap = size_t(64) << 20;

struct Texture {
    HGLRC context;
    uintptr_t object; // the game's colour texture object (job+0xC)
    GLuint gameName;  // its GL name when composed (+0x58); a reused object with another name is stale
    GLint width, height;
    GLuint ids;
    ULONGLONG used;
};
static Texture textures[512];
// cueLock held for every change; atomics only so the status file (the worker) can read them.
static std::atomic<size_t> bytesKept{0};   // the id textures
static std::atomic<size_t> targetBytes{0}; // every context's working targets, under targetByteCap (not byteBudget)

struct Resources {
    HGLRC context = nullptr;
    bool attempted = false, failed = false;
    GLuint fillProgram = 0, combineProgram = 0, vao = 0, vbo = 0;
    GLint fillBaseId = -1, fillRect = -1, combineRect = -1, combineLayer = -1, combineState = -1, combineId = -1, combineSize = -1;
    GLuint fbo[3]{}, tex[3]{}; // 0 state, 1 next state, 2 one layer's colour and alpha
    GLint width = 0, height = 0;
    // The texel counts of the last jobs, for the targets' size (sizeTargets, targetsOversized).
    size_t recent[15]{};
    unsigned recentCount = 0, recentNext = 0;
};
// One per cue context (overlay.inl cueContexts), freed when the context retires (materialIdsRetireContext).
static Resources resources[8];

static std::atomic<unsigned> builds{0}, layersReplayed{0}, skipped{0}, faults{0}, otherContext{0}, dropped{0};
static std::atomic<unsigned> idle{0}; // compositions not replayed because nothing reads the ids
static std::atomic<unsigned> targetsReleased{0}, contextsRetired{0};
static std::atomic<unsigned> targetsCapped{0}; // jobs skipped: their working targets would exceed targetByteCap
static std::atomic<unsigned> contextsDeleted{0}; // contexts gone (materialIdsRetireContext without an API)
static std::atomic<unsigned> forgetsDeferred{0}; // compositions noted without the lock (forgetLater)
static std::atomic<const char*> lastSkip{""};

// Whether anything reads the ids: the same three settings silhouetteWanted (view_effects.inl) asks for the mask's
// id channel. Any thread.
static bool wanted() {
    return panel::heldMaterialDataDecoded &&
           (heldDetail.load(std::memory_order_relaxed) > 0.f ||
            woundMarks.load(std::memory_order_relaxed) > 0.f ||
            (panel::armourMaterialDataDecoded && armourDetail.load(std::memory_order_relaxed) > 0.f) ||
            (panel::objectMaterialDataDecoded && objectDetail.load(std::memory_order_relaxed) > 0.f));
}

// Entry points the shared API table does not carry.
using GetAttachedShaders = void(APIENTRY*)(GLuint, GLsizei, GLsizei*, GLuint*);
using GetActiveUniform = void(APIENTRY*)(GLuint, GLuint, GLsizei, GLsizei*, GLint*, GLenum*, char*);
using GetUniformfv = void(APIENTRY*)(GLuint, GLint, GLfloat*);
using GetUniformiv = void(APIENTRY*)(GLuint, GLint, GLint*);
using UniformFv = void(APIENTRY*)(GLint, GLsizei, const GLfloat*);
using UniformIv = void(APIENTRY*)(GLint, GLsizei, const GLint*);
using UniformMatrixFv = void(APIENTRY*)(GLint, GLsizei, GLboolean, const GLfloat*);
using GetUniformBlockIndex = GLuint(APIENTRY*)(GLuint, const char*);
using GetActiveUniformBlockiv = void(APIENTRY*)(GLuint, GLuint, GLenum, GLint*);
using GetActiveUniformBlockName = void(APIENTRY*)(GLuint, GLuint, GLsizei, GLsizei*, char*);
using UniformBlockBinding = void(APIENTRY*)(GLuint, GLuint, GLuint);
struct ExtraApi {
    bool loaded = false;
    GetAttachedShaders getAttachedShaders = nullptr;
    GetActiveUniform getActiveUniform = nullptr;
    GetUniformfv getUniformfv = nullptr;
    GetUniformiv getUniformiv = nullptr;
    UniformFv uniform1fv = nullptr, uniform2fv = nullptr, uniform3fv = nullptr, uniform4fv = nullptr;
    UniformIv uniform1iv = nullptr;
    UniformMatrixFv uniformMatrix3fv = nullptr, uniformMatrix4fv = nullptr;
    GetUniformBlockIndex getUniformBlockIndex = nullptr;
    GetActiveUniformBlockiv getActiveUniformBlockiv = nullptr;
    GetActiveUniformBlockName getActiveUniformBlockName = nullptr;
    UniformBlockBinding uniformBlockBinding = nullptr;
    void(APIENTRY* getShaderiv)(GLuint, GLenum, GLint*) = nullptr;
    void(APIENTRY* getShaderSource)(GLuint, GLsizei, GLsizei*, char*) = nullptr;
    void(APIENTRY* getShaderInfoLog)(GLuint, GLsizei, GLsizei*, char*) = nullptr;
    void(APIENTRY* getProgramInfoLog)(GLuint, GLsizei, GLsizei*, char*) = nullptr;
    GLboolean(APIENTRY* isShader)(GLuint) = nullptr;
    void(APIENTRY* getActiveAttrib)(GLuint, GLuint, GLsizei, GLsizei*, GLint*, GLenum*, char*) = nullptr;
    GLint(APIENTRY* getAttribLocation)(GLuint, const char*) = nullptr;
};
static ExtraApi extra;
static bool loadExtra() {
    if (extra.loaded) return true;
    extra.loaded = loadGl(extra.getAttachedShaders, "glGetAttachedShaders") &&
                   loadGl(extra.getActiveUniform, "glGetActiveUniform") && loadGl(extra.getUniformfv, "glGetUniformfv") &&
                   loadGl(extra.getUniformiv, "glGetUniformiv") && loadGl(extra.uniform1fv, "glUniform1fv") &&
                   loadGl(extra.uniform2fv, "glUniform2fv") && loadGl(extra.uniform3fv, "glUniform3fv") &&
                   loadGl(extra.uniform4fv, "glUniform4fv") && loadGl(extra.uniform1iv, "glUniform1iv") &&
                   loadGl(extra.uniformMatrix3fv, "glUniformMatrix3fv") &&
                   loadGl(extra.uniformMatrix4fv, "glUniformMatrix4fv") &&
                   loadGl(extra.getUniformBlockIndex, "glGetUniformBlockIndex") &&
                   loadGl(extra.getActiveUniformBlockiv, "glGetActiveUniformBlockiv") &&
                   loadGl(extra.getActiveUniformBlockName, "glGetActiveUniformBlockName") &&
                   loadGl(extra.uniformBlockBinding, "glUniformBlockBinding") &&
                   loadGl(extra.getShaderiv, "glGetShaderiv") && loadGl(extra.getShaderSource, "glGetShaderSource") &&
                   loadGl(extra.getShaderInfoLog, "glGetShaderInfoLog") &&
                   loadGl(extra.getProgramInfoLog, "glGetProgramInfoLog") && loadGl(extra.isShader, "glIsShader") &&
                   loadGl(extra.getActiveAttrib, "glGetActiveAttrib") &&
                   loadGl(extra.getAttribLocation, "glGetAttribLocation");
    return extra.loaded;
}

// Our two passes over one entry's rectangle, placed as the composer's quad is (0x1EB910: origin .. origin +
// size * scale, in 0..1 of the target; its MPrj, the matrix at 0x2ABC90, maps that onto the target).
static const char* const rectVertex = R"glsl(#version 130
in vec2 corner;
uniform vec4 rect; // origin, extent (size * scale), 0..1 of the target
void main() {
    gl_Position = vec4((rect.xy + corner * rect.zw) * 2.0 - 1.0, 0.0, 1.0);
}
)glsl";
static const char* const fillFragment = R"glsl(#version 130
out vec4 state;
uniform float baseId;
void main() { state = vec4(baseId / 255.0, 1.0, 0.0, 1.0); }
)glsl";
static const char* const combineFragment = R"glsl(#version 130
uniform sampler2D layerTex; // this layer as the game's own draw wrote it: its alpha is the layer's share now
uniform sampler2D stateTex; // r: id of 255, g: that id's share of the colour
uniform float layerId;
uniform vec2 size;
out vec4 state;
void main() {
    vec2 uv = gl_FragCoord.xy / size;
    float a = texture(layerTex, uv).a;
    vec4 s = texture(stateTex, uv);
    float kept = s.g * (1.0 - a);
    state = a > kept ? vec4(layerId / 255.0, a, 0.0, 1.0) : vec4(s.r, kept, 0.0, 1.0);
}
)glsl";

static GLuint link(gl::Api& g, const char* vertex, const char* fragment) {
    auto compile = [&](GLenum type, const char* text) {
        const GLuint shader = g.createShader(type);
        if (!shader) return GLuint(0);
        g.shaderSource(shader, 1, &text, nullptr);
        g.compileShader(shader);
        GLint ok = 0;
        g.getShaderiv(shader, 0x8B81 /*COMPILE_STATUS*/, &ok);
        if (!ok) {
            g.deleteShader(shader);
            return GLuint(0);
        }
        return shader;
    };
    const GLuint vs = compile(0x8B31 /*VERTEX_SHADER*/, vertex), fs = compile(0x8B30 /*FRAGMENT_SHADER*/, fragment);
    GLuint program = vs && fs ? g.createProgram() : 0;
    if (program) {
        g.attachShader(program, vs);
        g.attachShader(program, fs);
        g.bindAttribLocation(program, 0, "corner");
        g.linkProgram(program);
        GLint ok = 0;
        g.getProgramiv(program, 0x8B82 /*LINK_STATUS*/, &ok);
        if (!ok) {
            g.deleteProgram(program);
            program = 0;
        }
    }
    if (vs) g.deleteShader(vs);
    if (fs) g.deleteShader(fs);
    return program;
}

static Resources* resourcesFor(gl::Api& g, HGLRC context) {
    Resources* r = nullptr;
    for (auto& slot : resources)
        if (slot.context == context) r = &slot;
    if (!r)
        for (auto& slot : resources)
            if (!slot.context) {
                slot.context = context;
                r = &slot;
                break;
            }
    if (!r) return nullptr;
    if (!r->attempted) {
        r->attempted = true;
        // Errors the game left pending are not ours: the glGetError below would latch them as our failure for
        // the whole session.
        drainGl();
        r->fillProgram = link(g, rectVertex, fillFragment);
        r->combineProgram = link(g, rectVertex, combineFragment);
        r->failed = !r->fillProgram || !r->combineProgram || !g.genVertexArrays;
        if (!r->failed) {
            r->fillBaseId = g.getUniformLocation(r->fillProgram, "baseId");
            r->fillRect = g.getUniformLocation(r->fillProgram, "rect");
            r->combineRect = g.getUniformLocation(r->combineProgram, "rect");
            r->combineLayer = g.getUniformLocation(r->combineProgram, "layerTex");
            r->combineState = g.getUniformLocation(r->combineProgram, "stateTex");
            r->combineId = g.getUniformLocation(r->combineProgram, "layerId");
            r->combineSize = g.getUniformLocation(r->combineProgram, "size");
            static const float corners[8] = {0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 1.f, 1.f};
            // The game keeps its own vertex-array cache (0x6ABF0, DAT_10049B540): both bindings go back.
            GLint vao = 0, buffer = 0;
            glGetIntegerv(glc::vertexArrayBinding, &vao);
            glGetIntegerv(glc::arrayBufferBinding, &buffer);
            g.genVertexArrays(1, &r->vao);
            g.genBuffers(1, &r->vbo);
            g.bindVertexArray(r->vao);
            g.bindBuffer(glc::arrayBuffer, r->vbo);
            g.bufferData(glc::arrayBuffer, sizeof corners, corners, 0x88E4 /*STATIC_DRAW*/);
            g.enableVertexAttribArray(0);
            g.vertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
            g.bindVertexArray(GLuint(vao));
            g.bindBuffer(glc::arrayBuffer, GLuint(buffer));
            g.genFramebuffers(3, r->fbo);
            g.genTextures(3, r->tex);
            r->failed = !r->vao || !r->vbo || !r->fbo[0] || !r->tex[0] || glGetError() != GL_NO_ERROR;
        }
    }
    return r->failed ? nullptr : r;
}

// The working targets' bytes at a size (three RGBA8 targets).
static size_t workingBytes(GLint width, GLint height) { return size_t(width) * size_t(height) * 4 * 3; }
// The median texel count of the recent jobs, 0 before the first.
static size_t recentMedian(const Resources& r) {
    size_t sorted[sizeof r.recent / sizeof r.recent[0]];
    const unsigned n = r.recentCount;
    if (!n) return 0;
    memcpy(sorted, r.recent, n * sizeof sorted[0]);
    std::nth_element(sorted, sorted + n / 2, sorted + n);
    return sorted[n / 2];
}
static void noteJob(Resources& r, GLint width, GLint height) {
    r.recent[r.recentNext] = size_t(width) * size_t(height);
    r.recentNext = (r.recentNext + 1) % (sizeof r.recent / sizeof r.recent[0]);
    if (r.recentCount < sizeof r.recent / sizeof r.recent[0]) ++r.recentCount;
}
static void setTargetSize(Resources& r, GLint width, GLint height) {
    targetBytes.fetch_sub(workingBytes(r.width, r.height), std::memory_order_relaxed);
    r.width = width;
    r.height = height;
    targetBytes.fetch_add(workingBytes(width, height), std::memory_order_relaxed);
}

// The three working targets at least this size (RGBA8: the combine reads alpha and two channels). They grow to
// cover each job, but never past twice the larger of this job and the median recent job, nor past what
// targetByteCap leaves beside every other context's targets: an earlier large job's size is then given up and the
// targets take this job's (the median is noted before, by build). overCap: even this job's own size would not fit
// the cap; nothing is allocated or freed. When it allocates, it binds on our own unit and leaves GL's active unit
// there: the caller puts it back (activeUnitToGame) before any game call. The size is recorded only once every
// target has its storage; a failed resize records none, so the next composition allocates all three again. No
// pixel-unpack buffer is bound (build unbinds the game's around the replay): the null data pointers below are no
// offsets into one.
enum class Sized { ok, overCap, failed };
static Sized sizeTargets(gl::Api& g, Resources& r, GLint width, GLint height) {
    const size_t typical = (std::max)(size_t(width) * size_t(height), recentMedian(r));
    GLint w = (std::max)(width, r.width), h = (std::max)(height, r.height);
    // cueLock held for every change of targetBytes, so this context's share of it is exactly its current size.
    const size_t others = targetBytes.load(std::memory_order_relaxed) - workingBytes(r.width, r.height);
    if (size_t(w) * size_t(h) > 2 * typical || others + workingBytes(w, h) > targetByteCap) {
        w = width;
        h = height;
    }
    if (others + workingBytes(w, h) > targetByteCap) return Sized::overCap;
    if (w == r.width && h == r.height) return Sized::ok;
    setTargetSize(r, 0, 0);
    g.activeTexture(glc::texture0 + ownUnitA);
    for (unsigned i = 0; i < 3; ++i) {
        g.bindTexture(GL_TEXTURE_2D, r.tex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::rgba8), w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::nearest);
        g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::nearest);
        g.bindFramebuffer(glc::framebuffer, r.fbo[i]);
        g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, r.tex[i], 0);
        if (g.checkFramebufferStatus(glc::framebuffer) != glc::framebufferComplete) return Sized::failed;
    }
    if (glGetError() != GL_NO_ERROR) return Sized::failed;
    setTargetSize(r, w, h);
    return Sized::ok;
}
// Whether the targets, as this job left them, are more than twice the median recent job: the job just done was a
// large one, and the targets' storage is given back after it (releaseTargets) rather than kept for jobs that
// are not coming.
static bool targetsOversized(const Resources& r) {
    return workingBytes(r.width, r.height) > 2 * workingBytes(1, 1) * recentMedian(r);
}
// The targets' storage freed (each 0 x 0); the next job allocates its own size. Our unit, as sizeTargets.
static void releaseTargets(gl::Api& g, Resources& r) {
    g.activeTexture(glc::texture0 + ownUnitA);
    for (unsigned i = 0; i < 3; ++i) {
        g.bindTexture(GL_TEXTURE_2D, r.tex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::rgba8), 0, 0, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    }
    setTargetSize(r, 0, 0);
    targetsReleased.fetch_add(1, std::memory_order_relaxed);
}

// GL's active texture unit back to the one the game's cache holds (DAT_10049B5F0, a unit index). The game's bind
// (0x6FC30) skips glActiveTexture when its cached unit is the one asked for, so after any raw glActiveTexture of
// ours GL must be put back before the game runs again, or its next bind lands on our unit. A cached value that
// is not a unit (the cache has 16) can equal no unit the game asks for, so its next bind sets the unit itself.
static void activeUnitToGame(gl::Api& g, uintptr_t unitActiveAt) {
    const int unit = *(const int*)unitActiveAt;
    if (unit >= 0 && unit < 16) g.activeTexture(glc::texture0 + GLenum(unit));
}

// Our rectangle, with the game's vertex-array binding (its cache, 0x6ABF0) put back after.
static void drawRect(gl::Api& g, const Resources& r) {
    GLint vao = 0;
    glGetIntegerv(glc::vertexArrayBinding, &vao);
    g.bindVertexArray(r.vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    g.bindVertexArray(GLuint(vao));
}

static Texture* findTexture(HGLRC context, uintptr_t object) {
    for (auto& t : textures)
        if (t.ids && t.context == context && t.object == object) return &t;
    return nullptr;
}
// `g` null: the texture's context is gone and its name with it, so nothing is deleted.
static void dropTexture(gl::Api* g, Texture& t) {
    if (t.ids) {
        if (g) g->deleteTextures(1, &t.ids);
        bytesKept.fetch_sub(size_t(t.width) * size_t(t.height), std::memory_order_relaxed);
        dropped.fetch_add(1, std::memory_order_relaxed);
    }
    t = Texture{};
}
// A slot for a new id texture of this many bytes: a free one, else the oldest, dropping the oldest until the id
// textures' budget has room (the working targets are bounded on their own, targetByteCap).
static Texture* slotFor(gl::Api& g, HGLRC context, size_t bytes) {
    for (;;) {
        Texture *oldest = nullptr, *free = nullptr;
        for (auto& t : textures) {
            if (!t.ids) {
                if (!free) free = &t;
            } else if (t.context == context && (!oldest || t.used < oldest->used)) {
                oldest = &t;
            }
        }
        if (free && bytesKept.load(std::memory_order_relaxed) + bytes <= byteBudget) return free;
        if (!oldest) return free && bytes <= byteBudget ? free : nullptr;
        dropTexture(&g, *oldest);
    }
}

template <class T> static T at(uintptr_t address) {
    T value;
    memcpy(&value, (const void*)address, sizeof value);
    return value;
}

using Composer = void(__fastcall*)(uintptr_t);
using QuadSet = void(__fastcall*)(uintptr_t, uintptr_t, uintptr_t);
using QuadDraw = void(__fastcall*)();
using LayerDraw = void(__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
using UnitBind = void(__fastcall*)(int, uintptr_t, int);
using ModeSet = void(__fastcall*)(unsigned);
using Streams = void(__fastcall*)(unsigned);
static Composer originalComposer = nullptr;
static std::atomic<bool> hooked{false};
static bool admitted = false;

// The id of a layer's material: its index in the game's material cache (DAT_10056B030, filled by 0x1EAEE0),
// 0 when it is not there.
static unsigned idOf(uintptr_t material) {
    const auto* cache = (const uintptr_t*)gameAt(fp::sig::proceduralMaterials);
    for (unsigned id = 1; id < idCount; ++id)
        if (material && cache[id] == material) return id;
    return 0;
}

// cueLock held, on the composer's thread, its context current, right after it returned. Every GL change goes
// through the game's own caches (units 0-8, blend, program, vertex streams) or is put back raw from a read
// taken first; our two units are restored with their cache entries. After each raw glActiveTexture of ours GL's
// active unit goes back to the game's cached one (activeUnitToGame) before a game call or a return.
static bool build(uintptr_t jobAt) {
    const GLint width = at<GLint>(jobAt + job::width), height = at<GLint>(jobAt + job::height);
    const uintptr_t colour = at<uintptr_t>(jobAt + job::colour), entries = at<uintptr_t>(jobAt + job::entries);
    const int count = at<int>(jobAt + job::entryCount);
    auto skip = [](const char* why) {
        lastSkip.store(why, std::memory_order_relaxed);
        skipped.fetch_add(1, std::memory_order_relaxed);
        return false;
    };
    if (at<uintptr_t>(jobAt + job::composer) != gameAt(fp::sig::itemComposer)) return skip("the job is not the composer's");
    if (width < 1 || height < 1 || width > 8192 || height > 8192 || !colour || count < 1 || count > 64 || !entries)
        return skip("the job's size, texture or entries are out of range");
    if (!readable(colour, field::texture::glName + 4) || !readable(entries, size_t(count) * entry::stride))
        return skip("the job's texture or entries are not readable");
    auto* owner = prepareCue();
    if (!owner) return skip("no GL context of ours here");
    auto& g = owner->api;
    if (!owner->viewApiAttempted) {
        owner->viewApiAttempted = true;
        owner->viewApiFailed = !loadViewEffectsApi(g);
    }
    if (owner->viewApiFailed || !loadExtra()) return skip("OpenGL 3 entry points missing");
    Resources* const r = resourcesFor(g, owner->context);
    if (!r) return skip("our id programs or targets failed");

    const uintptr_t unitActiveAt = gameAt(fp::sig::textureUnitActive), unitCacheAt = gameAt(fp::sig::textureUnitCache);
    const auto bindUnit = (UnitBind)gameAt(fp::sig::textureUnitBind);
    const auto setQuad = (QuadSet)gameAt(fp::sig::composerQuad);
    const auto drawQuad = (QuadDraw)gameAt(fp::sig::composerQuadDraw);
    const auto setMode = (ModeSet)gameAt(fp::sig::blendModeSet);
    const auto setStreams = (Streams)gameAt(fp::sig::composerStreams);
    const auto colourDraw = (LayerDraw)gameAt(fp::sig::layerColourDraw);
    const auto patternDraw = (LayerDraw)gameAt(fp::sig::layerPatternDraw);
    const auto overlayDraw = (LayerDraw)gameAt(fp::sig::layerOverlayDraw);
    auto* const programCache = (GLuint*)gameAt(fp::sig::programCache);
    const unsigned priorMode = *(const unsigned*)gameAt(fp::sig::blendModeCache);

    constexpr unsigned cachedUnits = 16;
    const int priorUnit = *(const int*)unitActiveAt;
    unsigned char priorCache[cachedUnits * 16];
    memcpy(priorCache, (const void*)unitCacheAt, sizeof priorCache);
    drainGl();
    GLint framebuffer = 0, readFramebuffer = 0, viewport[4]{}, activeTexture = 0, unpack = 0, priorVao = 0, priorArray = 0;
    GLint ownPrior[2]{};
    GLboolean colorMask[4]{}, scissor = 0, depthTest = 0;
    GLfloat clear[4]{};
    glGetIntegerv(glc::drawFramebufferBinding, &framebuffer);
    glGetIntegerv(glc::readFramebufferBinding, &readFramebuffer);
    // The game's pixel-unpack buffer, if it left one bound: our glTexImage2D(..., nullptr) calls would read the
    // null as an offset into it. Unbound for the replay and put back after.
    glGetIntegerv(glc::pixelUnpackBufferBinding, &unpack);
    glGetIntegerv(glc::vertexArrayBinding, &priorVao);
    glGetIntegerv(glc::arrayBufferBinding, &priorArray);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(glc::activeTexture, &activeTexture);
    glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
    glGetFloatv(glc::colorClearValue, clear);
    scissor = glIsEnabled(GL_SCISSOR_TEST);
    depthTest = glIsEnabled(GL_DEPTH_TEST);
    for (unsigned i = 0; i < 2; ++i) {
        g.activeTexture(glc::texture0 + (i ? ownUnitB : ownUnitA));
        glGetIntegerv(glc::textureBinding2D, &ownPrior[i]);
    }
    const auto gameUnit = [&] { activeUnitToGame(g, unitActiveAt); };
    gameUnit();
    if (glGetError() != GL_NO_ERROR) { g.activeTexture(GLenum(activeTexture)); return skip("a GL error before the replay"); }

    const GLuint gameName = *(const GLuint*)(colour + field::texture::glName);
    bool ok = false;
    unsigned layersDone = 0;
    GLuint ids = 0;
    __try {
        if (unpack) g.bindBuffer(glc::pixelUnpackBuffer, 0);
        noteJob(*r, width, height);
        const Sized sized = sizeTargets(g, *r, width, height);
        gameUnit();
        if (sized == Sized::overCap) {
            targetsCapped.fetch_add(1, std::memory_order_relaxed);
            skip("the job's working targets would exceed their 64 MB cap");
            __leave;
        }
        if (sized != Sized::ok) {
            skip("our working targets could not be sized");
            __leave;
        }
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glColorMask(1, 1, 1, 1);
        setViewport(g, 0, 0, width, height);
        // Outside every entry: no id.
        g.bindFramebuffer(glc::framebuffer, r->fbo[0]);
        glClearColor(1.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        setMode(0x100); // no blending: the game's cache knows it
        setStreams(0x11); // the composer's position and texcoord streams (0x1EBCA0)
        for (int e = 0; e < count; ++e) {
            const uintptr_t en = entries + size_t(e) * entry::stride;
            if (!at<uintptr_t>(en + entry::base)) continue; // the composer skips these too (0x1EC0F3)
            const float* origin = (const float*)(en + entry::origin);
            const float* size = (const float*)(en + entry::size);
            const float* scale = (const float*)(en + entry::scale);
            const float rect[4] = {origin[0], origin[1], size[0] * scale[0], size[1] * scale[1]};
            const int layers = (std::min)(at<int>(en + entry::layerCount), int(entry::layerLimit));
            // A blade-only atlas entry includes its bare bevel outside the procedural layer mask.
            const bool bladeEntry = layers == 1 && idOf(at<uintptr_t>(en + entry::layers + layer::material)) == 16;
            // The base owns the entry's rectangle until a layer takes a texel.
            g.useProgram(r->fillProgram);
            g.uniform1f(r->fillBaseId, bladeEntry ? 16.f : 0.f);
            g.uniform4f(r->fillRect, rect[0], rect[1], rect[2], rect[3]);
            drawRect(g, *r);
            if (layers < 1) continue;
            setQuad(en, en + entry::size, en + entry::scale);
            const bool patterned = at<uintptr_t>(en + entry::pattern) != 0;
            for (int l = 0; l < layers; ++l) {
                const uintptr_t ly = en + entry::layers + size_t(l) * entry::layerStride;
                const uintptr_t material = at<uintptr_t>(ly + layer::material);
                const uintptr_t overlay = at<uintptr_t>(ly + layer::overlay);
                const unsigned id = idOf(material);
                // Every class draws its colour through 0x1E6CE0 (vmt+0xD8); anything else is not reviewed.
                if (!material || !readable(material, 0x10) ||
                    !readable(*(const uintptr_t*)material + 0xD8, 8) ||
                    *(const uintptr_t*)(*(const uintptr_t*)material + 0xD8) != uintptr_t(colourDraw))
                    continue;
                // This layer alone, as the game draws it: its share of the colour is the alpha it writes.
                g.bindFramebuffer(glc::framebuffer, r->fbo[2]);
                g.useProgram(*programCache); // GL back in step with the game's program cache
                bindUnit(1, at<uintptr_t>(ly + layer::mask), 0);
                if (patterned) {
                    patternDraw(material, en, ly, jobAt);
                } else if (overlay) {
                    bindUnit(int(overlayUnit), overlay, 0);
                    overlayDraw(material, en, ly, jobAt);
                } else {
                    colourDraw(material, en, ly, jobAt);
                }
                drawQuad();
                if (overlay && !patterned) bindUnit(int(overlayUnit), 0, 0);
                // Then the running owner: state (0) and this layer (2) into the next state (1), copied back.
                g.bindFramebuffer(glc::framebuffer, r->fbo[1]);
                g.useProgram(r->combineProgram);
                g.activeTexture(glc::texture0 + ownUnitA);
                g.bindTexture(GL_TEXTURE_2D, r->tex[2]);
                g.activeTexture(glc::texture0 + ownUnitB);
                g.bindTexture(GL_TEXTURE_2D, r->tex[0]);
                gameUnit(); // before the next layer's bindUnit: it skips glActiveTexture on its cached unit
                g.uniform1i(r->combineLayer, int(ownUnitA));
                g.uniform1i(r->combineState, int(ownUnitB));
                g.uniform1f(r->combineId, float(id));
                g.uniform2f(r->combineSize, float(r->width), float(r->height));
                g.uniform4f(r->combineRect, rect[0], rect[1], rect[2], rect[3]);
                drawRect(g, *r);
                const int x0 = (std::max)(0, int(std::floor(rect[0] * width))),
                          y0 = (std::max)(0, int(std::floor(rect[1] * height))),
                          x1 = (std::min)(int(width), int(std::ceil((rect[0] + rect[2]) * width))),
                          y1 = (std::min)(int(height), int(std::ceil((rect[1] + rect[3]) * height)));
                g.bindFramebuffer(glc::readFramebuffer, r->fbo[1]);
                g.bindFramebuffer(glc::drawFramebuffer, r->fbo[0]);
                if (x1 > x0 && y1 > y0)
                    g.blitFramebuffer(x0, y0, x1, y1, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, glc::nearest);
                g.bindFramebuffer(glc::framebuffer, r->fbo[0]);
                ++layersDone;
            }
        }
        // The ids, one byte a texel, beside the game's texture, in the id textures' own budget.
        const size_t bytes = size_t(width) * size_t(height);
        const bool release = targetsOversized(*r);
        Texture* slot = findTexture(owner->context, colour);
        if (slot) dropTexture(&g, *slot);
        slot = slotFor(g, owner->context, bytes);
        if (!slot) {
            skip("the id texture would not fit the budget");
            __leave;
        }
        g.genTextures(1, &ids);
        g.activeTexture(glc::texture0 + ownUnitA);
        g.bindTexture(GL_TEXTURE_2D, ids);
        glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::r8), width, height, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
        g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::nearest);
        g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::nearest);
        g.bindFramebuffer(glc::readFramebuffer, r->fbo[0]);
        g.copyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, width, height);
        if (release) releaseTargets(g, *r);
        gameUnit();
        if (glGetError() != GL_NO_ERROR) {
            g.deleteTextures(1, &ids);
            ids = 0;
            skip("a GL error while replaying the layers");
            __leave;
        }
        *slot = Texture{owner->context, colour, gameName, width, height, ids, GetTickCount64()};
        bytesKept.fetch_add(bytes, std::memory_order_relaxed);
        ok = true;
    } __finally {
        // Units: ours raw, then every cache entry the replay changed back with its own binding.
        for (unsigned i = 0; i < 2; ++i) {
            g.activeTexture(glc::texture0 + (i ? ownUnitB : ownUnitA));
            g.bindTexture(GL_TEXTURE_2D, GLuint(ownPrior[i]));
        }
        auto* const unitCache = (unsigned char*)unitCacheAt;
        for (unsigned u = 0; u < cachedUnits; ++u) {
            const unsigned char* const was = priorCache + u * 16;
            if (!memcmp(unitCache + u * 16, was, 16)) continue;
            const uintptr_t object = *(const uintptr_t*)was;
            const GLenum target = *(const GLenum*)(was + 8);
            g.activeTexture(glc::texture0 + u);
            if (object && target && readable(object, field::texture::glName + 4))
                g.bindTexture(target, *(const GLuint*)(object + field::texture::glName));
            else
                g.bindTexture(GL_TEXTURE_2D, 0);
        }
        memcpy(unitCache, priorCache, sizeof priorCache);
        *(int*)unitActiveAt = priorUnit;
        g.activeTexture(GLenum(activeTexture));
        setMode(priorMode);
        g.useProgram(*programCache);
        g.bindVertexArray(GLuint(priorVao));
        g.bindBuffer(glc::arrayBuffer, GLuint(priorArray));
        g.bindFramebuffer(glc::drawFramebuffer, GLuint(framebuffer));
        g.bindFramebuffer(glc::readFramebuffer, GLuint(readFramebuffer));
        setViewport(g, viewport[0], viewport[1], viewport[2], viewport[3]);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        glClearColor(clear[0], clear[1], clear[2], clear[3]);
        (scissor ? glEnable : glDisable)(GL_SCISSOR_TEST);
        (depthTest ? glEnable : glDisable)(GL_DEPTH_TEST);
        if (unpack) g.bindBuffer(glc::pixelUnpackBuffer, GLuint(unpack));
        drainGl();
    }
    if (ok) {
        builds.fetch_add(1, std::memory_order_relaxed);
        layersReplayed.fetch_add(layersDone, std::memory_order_relaxed);
    }
    return ok;
}

// cueLock held. The composer just rewrote this job's colour texture and no ids are built for it (the composer hook
// calls it whenever build was not run or returned false): ids kept from an earlier composition of the same texture
// object no longer describe it. No GL: the entry only stops matching
// (lookup compares gameName, never 0 for a live texture) and is dropped when a rebuild or the budget reaches it.
static void forget(uintptr_t jobAt) {
    const uintptr_t colour = at<uintptr_t>(jobAt + job::colour);
    if (!colour) return;
    for (auto& t : textures)
        if (t.ids && t.object == colour) t.gameName = 0;
}

// A composition whose hook could not take cueLock: its texture's ids are stale all the same. The texture object is
// noted here without the lock (any thread) and applyForgets, under the lock, marks its ids stale before the next
// lookup or build. More at once than the list holds: every kept id texture is marked stale instead.
static std::atomic<uintptr_t> forgetList[16];
static std::atomic<bool> forgetAll{false}, forgetWaiting{false};
static void forgetLater(uintptr_t colour) {
    if (!colour) return;
    bool noted = false;
    for (auto& slot : forgetList) {
        uintptr_t held = slot.load(std::memory_order_acquire);
        if (held == colour || (!held && (slot.compare_exchange_strong(held, colour) || held == colour))) {
            noted = true;
            break;
        }
    }
    if (!noted) forgetAll.store(true, std::memory_order_release);
    forgetWaiting.store(true, std::memory_order_release); // after the entry: applyForgets clears it before reading
    forgetsDeferred.fetch_add(1, std::memory_order_relaxed);
}
// cueLock held. No GL, as forget.
static void applyForgets() {
    if (!forgetWaiting.exchange(false, std::memory_order_acq_rel)) return;
    const bool all = forgetAll.exchange(false, std::memory_order_acq_rel);
    for (auto& slot : forgetList) {
        const uintptr_t colour = slot.exchange(0, std::memory_order_acq_rel);
        if (!colour || all) continue;
        for (auto& t : textures)
            if (t.ids && t.object == colour) t.gameName = 0;
    }
    if (all)
        for (auto& t : textures)
            if (t.ids) t.gameName = 0;
}

static void composer(uintptr_t jobAt) {
    originalComposer(jobAt);
    itemBakeComposedJob(jobAt); // the game made this texture again: blood painted into it must be painted again
    const bool replay = wanted();
    if (!replay) idle.fetch_add(1, std::memory_order_relaxed);
    // Try only: a composition started from inside one of our own passes (cueLock held on this thread) is left
    // without ids rather than waiting on ourselves. Ids kept for its texture are marked stale without the lock.
    if (!TryAcquireSRWLockExclusive(&cueLock)) {
        lastSkip.store("the composer ran while our lock was held", std::memory_order_relaxed);
        skipped.fetch_add(1, std::memory_order_relaxed);
        __try {
            forgetLater(at<uintptr_t>(jobAt + job::colour));
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            faults.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    }
    ++cueGlDepth;
    bool built = false;
    __try {
        __try {
            applyForgets(); // first: an earlier composition's note must not mark this one's new ids stale
            if (replay && !cueDeletesInFlight && !cueRetiring.load() && !cueBindingFailed.load() && !stopping)
                built = build(jobAt);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            faults.fetch_add(1, std::memory_order_relaxed);
        }
        // No ids built for this composition (nothing reads them, a pass not allowed now, any false return from
        // build, a fault): ids kept from an earlier composition of the same texture object no longer describe it.
        if (!built) {
            __try {
                forget(jobAt);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                faults.fetch_add(1, std::memory_order_relaxed);
            }
        }
    } __finally {
        --cueGlDepth;
        ReleaseSRWLockExclusive(&cueLock);
    }
}

// The id texture beside a game colour texture object, on this context; 0 when there is none or it is stale
// (the object now names another GL texture). cueLock held.
static GLuint lookup(uintptr_t object) {
    if (!object || !readable(object, field::texture::glName + 4)) return 0;
    applyForgets();
    const HGLRC context = cueCurrentContext();
    Texture* t = findTexture(context, object);
    if (!t) {
        for (const auto& any : textures)
            if (any.ids && any.object == object && any.context != context) {
                otherContext.fetch_add(1, std::memory_order_relaxed);
                break;
            }
        return 0;
    }
    if (*(const GLuint*)(object + field::texture::glName) != t->gameName) return 0;
    t->used = GetTickCount64();
    return t->ids;
}

// The held-item replay's program: the game's own vertex shader text, compiled again by us, so the mesh lands
// exactly where the game drew it, with a fragment shader that writes the id at the mesh's texcoord. The game's
// linker 0x1FA120 detaches its shaders right after glLinkProgram (glDetachShader at 0x1FA246/0x1FA251/0x1FA260),
// so a game program has no shader to reuse (glGetAttachedShaders finds none: every id program had failed on
// that); the hook on 0x1FA120 reads the vertex shader's source while it is still attached and keeps it by the
// program returned. Attribute locations as the game binds them there (vPos 0, vTex 1, vNrm 2, vCol 3, vTx2 4,
// vTng 6); shading_v passes vrTex = vTex, or vriTex with Mat.TexDsp, so both are tried.
using ProgramLink = GLuint(__fastcall*)(GLuint vertex, GLuint fragment, GLuint geometry);
static ProgramLink originalLink = nullptr;
static std::atomic<bool> linkHooked{false};
// Every program the hook saw linked, by context and name: the vertex text it was linked with (null when it could
// not be read) and a generation, new at each link, so a mirror built for an earlier program under the same name
// (the game deleted it and linked another) is known to be stale. linkedLock is a leaf (taken alone by the linker
// hook, and under cueLock by the readers below).
struct LinkedSource { HGLRC context; GLuint program; char* text; unsigned generation; };
static LinkedSource linkedSources[1024];
static unsigned linkedSourceNext = 0, linkedGenerationNext = 0;
static SRWLOCK linkedLock = SRWLOCK_INIT;
static std::atomic<unsigned> sourcesKept{0};
// Bumped after every link the hook sees: a mirror checked against linkedSources at this epoch needs no new look.
static std::atomic<unsigned> linkEpoch{0};
// The first program the hook saw linked: an id program missing its source with a lower name was linked earlier
// (before the mod was injected, or before the hook went in).
static std::atomic<unsigned> firstLinkedSeen{0};

static GLuint programLink(GLuint vertex, GLuint fragment, GLuint geometry) {
    char* text = nullptr;
    __try {
        GLint length = 0;
        if (vertex && loadExtra()) extra.getShaderiv(vertex, 0x8B88 /*SHADER_SOURCE_LENGTH*/, &length);
        if (length > 0 && length < (4 << 20) && (text = (char*)malloc(size_t(length))) != nullptr) {
            GLsizei got = 0;
            extra.getShaderSource(vertex, length, &got, text);
            if (got <= 0) {
                free(text);
                text = nullptr;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        free(text);
        text = nullptr;
    }
    const GLuint program = surfaceLink(vertex, fragment, geometry); // the game's link, with the mod's surface term (item_surface.inl)
    if (!program) {
        free(text);
        return program;
    }
    // Noted even without its text: the generation tells idProgramFor the name now holds another program.
    const HGLRC context = cueCurrentContext();
    AcquireSRWLockExclusive(&linkedLock);
    LinkedSource* slot = nullptr;
    for (auto& e : linkedSources)
        if (e.generation && e.context == context && e.program == program) slot = &e; // a reused name: the newer link
    if (!slot) slot = &linkedSources[linkedSourceNext++ % (sizeof linkedSources / sizeof linkedSources[0])];
    free(slot->text);
    if (!++linkedGenerationNext) ++linkedGenerationNext; // 0 stays "never seen linked"
    *slot = LinkedSource{context, program, text, linkedGenerationNext};
    ReleaseSRWLockExclusive(&linkedLock);
    linkEpoch.fetch_add(1, std::memory_order_release);
    if (text) sourcesKept.fetch_add(1, std::memory_order_relaxed);
    unsigned expected = 0;
    firstLinkedSeen.compare_exchange_strong(expected, program, std::memory_order_relaxed);
    return program;
}
// The generation of the program the hook last saw linked under this name (0: none seen, or the entry was
// evicted), and with `text` a copy of its vertex source (empty when none was kept).
static unsigned linkedRecord(HGLRC context, GLuint program, std::string* text = nullptr) {
    unsigned generation = 0;
    AcquireSRWLockShared(&linkedLock);
    for (const auto& e : linkedSources)
        if (e.generation && e.context == context && e.program == program) {
            generation = e.generation;
            if (text) *text = e.text ? e.text : "";
        }
    ReleaseSRWLockShared(&linkedLock);
    return generation;
}

// An id program that does not build is counted (material_id_program_failures in the status file) with the last
// reason beside it. Dev builds also keep the driver's own words: the first few go to material-id-shader.log beside
// first-person.ini, whole. A player's build writes no file. Never on the game's console.
static std::atomic<const char*> lastIdFailure{""};
#if FP_DEV_TOOLS
static unsigned idFailuresLogged = 0;
#endif
static void logIdFailure(const char* what, GLuint game, const char* log) {
    lastIdFailure.store(what, std::memory_order_relaxed); // every caller passes a literal
#if !FP_DEV_TOOLS
    (void)game, (void)log;
#else
    if (idFailuresLogged >= 8) return;
    ++idFailuresLogged; // the log file only: nothing on the game's console
    const std::wstring path = settingsFolderFile(L"material-id-shader.log");
    if (path.empty()) return;
    const HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    char head[200];
    const int n = snprintf(head, sizeof head, "== %s (game program %u)\r\n", what, game);
    DWORD written = 0;
    WriteFile(file, head, DWORD(n), &written, nullptr);
    if (log) WriteFile(file, log, DWORD(strlen(log)), &written, nullptr);
    WriteFile(file, "\r\n", 2, &written, nullptr);
    CloseHandle(file);
#endif
}
// A program linked before the hook (the launcher attaches to a running game, after its first links) has no kept
// source. The game deletes only fragment shaders after linking (glDeleteShader, DAT_100498D10, e.g. 0x1FA5E0 and
// 0x201E09); its vertex shaders stay alive in its caches (e.g. DAT_1005B1DC0 from 0x1F9F70). So the source is
// recovered from the live vertex shaders: a candidate is accepted only when the program built from it has exactly
// the game program's active attributes (name, type, location: attributes belong to the vertex stage alone) and
// every uniform it shares with the game program has the same type and size; candidates that pass with
// different text make it ambiguous, and nothing is used.
static std::atomic<unsigned> sourcesRecovered{0}, sourcesAmbiguous{0};
struct Attribute {
    std::string name;
    GLenum type;
    GLint size, location;
    bool operator==(const Attribute& o) const { return name == o.name && type == o.type && size == o.size && location == o.location; }
};
static std::vector<Attribute> attributesOf(gl::Api& g, GLuint program) {
    std::vector<Attribute> out;
    GLint total = 0;
    g.getProgramiv(program, 0x8B89 /*ACTIVE_ATTRIBUTES*/, &total);
    for (GLint i = 0; i < total && i < 32; ++i) {
        char name[64];
        GLsizei length = 0;
        GLint size = 0;
        GLenum type = 0;
        extra.getActiveAttrib(program, GLuint(i), sizeof name, &length, &size, &type, name);
        out.push_back({name, type, size, extra.getAttribLocation(program, name)});
    }
    std::sort(out.begin(), out.end(), [](const Attribute& a, const Attribute& b) { return a.name < b.name; });
    return out;
}
static bool idFragmentUniform(const char* name); // below, with the id fragment
// Every active uniform of `ours` that `game` also has: the same type and size there.
static bool uniformsWithin(GLuint ours, GLuint game) {
    GLint total = 0, gameTotal = 0;
    using ProgramIv = void(APIENTRY*)(GLuint, GLenum, GLint*);
    static const ProgramIv programiv = (ProgramIv)wglGetProcAddress("glGetProgramiv");
    if (!programiv) return false;
    programiv(ours, 0x8B86 /*ACTIVE_UNIFORMS*/, &total);
    programiv(game, 0x8B86, &gameTotal);
    for (GLint i = 0; i < total; ++i) {
        char name[64];
        GLsizei length = 0;
        GLint size = 0;
        GLenum type = 0;
        extra.getActiveUniform(ours, GLuint(i), sizeof name, &length, &size, &type, name);
        if (idFragmentUniform(name)) continue;
        // One the game's program also has must agree in type and size; one it lacks is unused by it (see below).
        for (GLint k = 0; k < gameTotal; ++k) {
            char other[64];
            GLint otherSize = 0;
            GLenum otherType = 0;
            extra.getActiveUniform(game, GLuint(k), sizeof other, &length, &otherSize, &otherType, other);
            if (!strcmp(other, name) && (otherType != type || otherSize != size)) return false;
        }
    }
    return true;
}
static GLuint linkWithIdFragment(gl::Api& g, const char* vertexText, char* log, size_t logSize);
// Whether a vertex source declares an input of this name ("in <type> <name>;").
static bool declaresInput(const std::string& text, const std::string& name) {
    for (size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1)) {
        const size_t end = at + name.size();
        if (end >= text.size() || (text[end] != ';' && text[end] != ' ' && text[end] != '[')) continue;
        const size_t line = text.rfind('\n', at);
        const size_t start = line == std::string::npos ? 0 : line + 1;
        const std::string head = text.substr(start, at - start);
        if (head.rfind("in ", 0) == 0) return true;
    }
    return false;
}
// Every candidate's outcome is counted, so the log says in one line why a program found no source.
struct RecoveryTally { unsigned vertex = 0, noPosition = 0, noLink = 0, attributes = 0, uniforms = 0, fits = 0; };
static std::string recoverVertexSource(gl::Api& g, GLuint game, RecoveryTally& tally) {
    const std::vector<Attribute> wanted = attributesOf(g, game);
    std::string match;
    bool ambiguous = false;
    for (GLuint name = 1; name < 8192; ++name) {
        if (!extra.isShader(name)) continue;
        GLint type = 0, length = 0;
        extra.getShaderiv(name, 0x8B4F /*SHADER_TYPE*/, &type);
        if (type != 0x8B31) continue;
        extra.getShaderiv(name, 0x8B88 /*SHADER_SOURCE_LENGTH*/, &length);
        if (length <= 1 || length > (1 << 20)) continue;
        std::string text(size_t(length), '\0');
        GLsizei got = 0;
        extra.getShaderSource(name, length, &got, text.data());
        text.resize(size_t(got));
        ++tally.vertex;
        if (text == match) continue;
        if (text.find("gl_Position") == std::string::npos) {
            ++tally.noPosition;
            continue;
        }
        char log[64];
        const GLuint program = linkWithIdFragment(g, text.c_str(), log, sizeof log);
        if (!program) {
            ++tally.noLink; // no vrTex/vriTex output, or it does not compile on its own
            continue;
        }
        // Ours may lose attributes the id fragment does not need (the driver drops unused ones), so: each of ours
        // active in the game's with the same type and location, and each of the game's declared by this text.
        bool attributes = true;
        for (const Attribute& a : attributesOf(g, program))
            attributes = attributes && std::find(wanted.begin(), wanted.end(), a) != wanted.end();
        for (const Attribute& a : wanted)
            attributes = attributes && declaresInput(text, a.name);
        const bool uniforms = uniformsWithin(program, game);
        g.deleteProgram(program);
        if (!attributes) ++tally.attributes;
        else if (!uniforms) ++tally.uniforms;
        if (!attributes || !uniforms) continue;
        ++tally.fits;
        if (!match.empty()) ambiguous = true;
        else match = std::move(text);
    }
    drainGl();
    if (ambiguous) {
        sourcesAmbiguous.fetch_add(1, std::memory_order_relaxed);
        return {};
    }
    if (!match.empty()) sourcesRecovered.fetch_add(1, std::memory_order_relaxed);
    return match;
}

// How copyUniforms moves one element of a uniform of this GL type: the number of floats it holds (1-16), -1 for
// one int (int, bool and every sampler), 0 for a type it does not handle (the program is then not mirrored).
static int uniformShape(GLenum type) {
    switch (type) {
    case GL_FLOAT: return 1;
    case 0x8B50: return 2;  // vec2
    case 0x8B51: return 3;  // vec3
    case 0x8B52: return 4;  // vec4
    case 0x8B5B: return 9;  // mat3
    case 0x8B5C: return 16; // mat4
    case GL_INT: case 0x8B56 /*BOOL*/: return -1;
    default:
        // samplers: 1D..2DRectShadow, the array and shadow ones, the integer ones, the multisample ones
        return (type >= 0x8B5D && type <= 0x8B64) || (type >= 0x8DC0 && type <= 0x8DC5) ||
               (type >= 0x8DC9 && type <= 0x8DD8) || (type >= 0x9108 && type <= 0x910D) ? -1 : 0;
    }
}
struct IdProgram {
    HGLRC context;
    GLuint game, program;
    GLint idTexture, slotCode;
    unsigned generation;   // linkedRecord's for the game program when this was built (0: never seen linked)
    unsigned checkedEpoch; // linkEpoch when the generation was last compared
    unsigned long long used;
    // Every element of every vertex-stage uniform, each with its own location in both programs: an array's
    // elements (and a matrix array's) are not promised consecutive locations, so each is asked for by name.
    unsigned elementCount;
    struct Element { GLint from, to; int shape; } elements[256];
};
static IdProgram idPrograms[48];
static unsigned long long idProgramUses = 0;
// Programs that could not be mirrored, apart from the good ones, so a failure never takes (or is evicted by) a
// good program's slot. One is tried again only when the game links its name anew (another generation).
struct FailedProgram { HGLRC context; GLuint game; unsigned generation, checkedEpoch; };
static FailedProgram failedPrograms[128]; // an evicted failure is tried again, its source recovery never
static unsigned failedProgramNext = 0;
// The game programs whose source recovery (recoverVertexSource: every live shader name probed, every live vertex
// shader compiled) already ran this session: it runs at most once for each. Full, no more recoveries run.
struct RecoveryTried { HGLRC context; GLuint game; };
static RecoveryTried recoveriesTried[256];
static unsigned recoveryTriedCount = 0;
static std::atomic<unsigned> idProgramsBuilt{0}, idProgramsFailed{0}, idProgramsRelinked{0}, recoveriesSkipped{0};
static std::atomic<unsigned> missesNoIds{0}, missesProgram{0}; // why a held part drew no ids

// G: the slot's code (view_effects.inl heldMaskCodeBase + slot), A: the material id at the texel; one draw writes
// both (colour mask G and A, no blending), so where two parts overlap the mask holds one part's code and its ids.
static const char* const idFragment[2] = {R"glsl(#version 150
in vec2 vrTex;
uniform sampler2D materialIds;
uniform float maskSlotCode;
out vec4 FragColor;
void main() { FragColor = vec4(0.0, maskSlotCode, 0.0, texture(materialIds, vrTex).r); }
)glsl",
                                          R"glsl(#version 150
in vec2 vriTex;
uniform sampler2D materialIds;
uniform float maskSlotCode;
out vec4 FragColor;
void main() { FragColor = vec4(0.0, maskSlotCode, 0.0, texture(materialIds, vriTex).r); }
)glsl"};
// The id fragment's own uniforms: never copied from the game's program.
static bool idFragmentUniform(const char* name) { return !strcmp(name, "materialIds") || !strcmp(name, "maskSlotCode"); }

// The game's vertex source compiled again, linked with the id fragment for the texcoord it writes (vrTex, else
// vriTex) at the game's attribute locations; 0 with the driver's log when neither links.
static GLuint linkWithIdFragment(gl::Api& g, const char* vertexText, char* log, size_t logSize) {
    const GLuint vertex = g.createShader(0x8B31);
    g.shaderSource(vertex, 1, &vertexText, nullptr);
    g.compileShader(vertex);
    GLint compiled = 0;
    g.getShaderiv(vertex, 0x8B81, &compiled);
    if (!compiled) {
        extra.getShaderInfoLog(vertex, GLsizei(logSize), nullptr, log);
        g.deleteShader(vertex);
        return 0;
    }
    GLuint result = 0;
    for (const char* text : idFragment) {
        const GLuint fs = g.createShader(0x8B30);
        g.shaderSource(fs, 1, &text, nullptr);
        g.compileShader(fs);
        const GLuint program = g.createProgram();
        g.attachShader(program, vertex);
        g.attachShader(program, fs);
        static const char* const names[] = {"vPos", "vTex", "vNrm", "vCol", "vTx2", nullptr, "vTng"};
        for (GLuint i = 0; i < 7; ++i)
            if (names[i]) g.bindAttribLocation(program, i, names[i]);
        g.linkProgram(program);
        GLint linked = 0;
        g.getProgramiv(program, 0x8B82, &linked);
        if (!linked) extra.getProgramInfoLog(program, GLsizei(logSize), nullptr, log);
        g.detachShader(program, vertex);
        g.detachShader(program, fs);
        g.deleteShader(fs);
        if (linked) {
            result = program;
            break;
        }
        g.deleteProgram(program);
    }
    g.deleteShader(vertex);
    return result;
}

// The mirror of this game program on the current context, built on first use; null when it cannot be (counted,
// the reason in material_id_last_failure). cueLock held, the game program's context current.
static const IdProgram* idProgramFor(gl::Api& g, GLuint game) {
    if (!game || !loadExtra()) return nullptr;
    const HGLRC context = cueCurrentContext();
    const unsigned epoch = linkEpoch.load(std::memory_order_acquire);
    // Kept, and still of the program the game linked under this name: compared again only after a link.
    for (auto& p : idPrograms) {
        if (!p.program || p.context != context || p.game != game) continue;
        if (p.checkedEpoch != epoch) {
            p.checkedEpoch = epoch;
            const unsigned now = linkedRecord(context, game);
            if (now && now != p.generation) { // relinked: the game deleted that program and linked another
                g.deleteProgram(p.program);
                p = IdProgram{};
                idProgramsRelinked.fetch_add(1, std::memory_order_relaxed);
                break;
            }
        }
        p.used = ++idProgramUses;
        return &p;
    }
    // Failed before, under the same generation: still failed, without another try.
    for (auto& f : failedPrograms) {
        if (!f.context || f.context != context || f.game != game) continue;
        if (f.checkedEpoch == epoch) return nullptr;
        f.checkedEpoch = epoch;
        if (linkedRecord(context, game) == f.generation) return nullptr;
        f = FailedProgram{}; // linked anew: tried again below
        break;
    }
    // A slot: a free one, else the least recently used of this context (another context's program cannot be
    // deleted from here). None: nothing is built, and the part takes the blended fallback this frame.
    IdProgram* slot = nullptr;
    for (auto& p : idPrograms)
        if (!p.program) {
            slot = &p;
            break;
        }
    if (!slot)
        for (auto& p : idPrograms)
            if (p.context == context && (!slot || p.used < slot->used)) slot = &p;
    if (!slot) return nullptr;
    std::string source;
    const unsigned generation = linkedRecord(context, game, &source);
    auto failed = [&](const char* what, const char* detail) -> const IdProgram* {
        logIdFailure(what, game, detail);
        failedPrograms[failedProgramNext++ % (sizeof failedPrograms / sizeof failedPrograms[0])] =
            FailedProgram{context, game, generation, epoch};
        idProgramsFailed.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    };
    RecoveryTally tally;
    if (source.empty()) {
        bool tried = false;
        for (unsigned k = 0; k < recoveryTriedCount; ++k)
            tried = tried || (recoveriesTried[k].context == context && recoveriesTried[k].game == game);
        if (tried || recoveryTriedCount == sizeof recoveriesTried / sizeof recoveriesTried[0]) {
            recoveriesSkipped.fetch_add(1, std::memory_order_relaxed);
            return failed("no vertex source, and its recovery already ran (once a program a session)", nullptr);
        }
        recoveriesTried[recoveryTriedCount++] = RecoveryTried{context, game};
        source = recoverVertexSource(g, game, tally);
    }
    if (source.empty()) {
        // One line with every reason: how many live vertex shaders there were and why each was not taken.
        char why[320];
        snprintf(why, sizeof why,
                 "linked before the hook (first program it saw: %u). Live vertex shaders %u: without gl_Position %u, "
                 "no texcoord output or no compile %u, attributes differ %u, uniforms differ %u, fit %u%s. A game "
                 "builder that deletes both shaders after linking (0x1FACF0, 0x1FAD60, 0x1FA2B0, 0x1FA330) leaves none.",
                 firstLinkedSeen.load(), tally.vertex, tally.noPosition, tally.noLink, tally.attributes, tally.uniforms,
                 tally.fits, tally.fits > 1 ? " (ambiguous)" : "");
        return failed("no vertex source", why);
    }
    // Built aside and kept only whole; the slot's earlier program (this context's) goes when it is replaced.
    static IdProgram p; // cueLock held: one build at a time; too large for the game thread's stack
    p = IdProgram{context, game, 0, -1, -1, generation, epoch, 0, 0, {}};
    auto fail = [&](const char* what, const char* detail) -> const IdProgram* {
        g.deleteProgram(p.program);
        p.program = 0;
        return failed(what, detail);
    };
    char lastLog[4096] = "";
    p.program = linkWithIdFragment(g, source.c_str(), lastLog, sizeof lastLog);
    drainGl();
    if (!p.program) return failed("the id program did not build", lastLog);
    // The uniforms the vertex stage reads, copied from the game's program before each draw.
    GLint uniformTotal = 0;
    g.getProgramiv(p.program, 0x8B86 /*ACTIVE_UNIFORMS*/, &uniformTotal);
    for (GLint i = 0; i < uniformTotal; ++i) {
        char name[64];
        GLsizei length = 0;
        GLint count = 0;
        GLenum type = 0;
        extra.getActiveUniform(p.program, GLuint(i), sizeof name, &length, &count, &type, name);
        if (idFragmentUniform(name)) {
            (!strcmp(name, "materialIds") ? p.idTexture : p.slotCode) = g.getUniformLocation(p.program, name);
            continue;
        }
        // An array is listed once, as "name[0]", with its length in `count`; a member of a struct array keeps its
        // own full name ("name[2].member") and is a uniform of its own.
        const size_t nameLength = strlen(name);
        const bool array = nameLength > 3 && !strcmp(name + nameLength - 3, "[0]");
        if (array) name[nameLength - 3] = 0;
        // No location in ours: a uniform-block member, served by the block bindings below. No location in the game's
        // program (Hunter's run: Ambient in programs 89, 90, 159, 160): the game's program, with the same vertex text
        // and its own fragment, does not use it, so it cannot reach gl_Position or vrTex, which the game's program
        // always uses; only a varying our id fragment never reads can depend on it. Left at its default.
        if (g.getUniformLocation(p.program, name) < 0 || g.getUniformLocation(game, name) < 0) continue;
        const int shape = uniformShape(type);
        if (!shape) return fail("a vertex uniform of a type the copy does not handle", name);
        for (GLint k = 0; k < (array ? count : 1); ++k) {
            char element[80];
            if (array) snprintf(element, sizeof element, "%s[%d]", name, k);
            const char* const asked = array ? element : name;
            // An element only one of the two programs keeps is left at its default, as a whole uniform is above.
            const GLint to = g.getUniformLocation(p.program, asked), from = g.getUniformLocation(game, asked);
            if (to < 0 || from < 0) continue;
            if (p.elementCount >= sizeof p.elements / sizeof p.elements[0]) return fail("too many vertex uniforms", name);
            p.elements[p.elementCount++] = {from, to, shape};
        }
    }
    // Uniform blocks bound where the game's program has the same block.
    GLint blocks = 0;
    g.getProgramiv(p.program, 0x8A36 /*ACTIVE_UNIFORM_BLOCKS*/, &blocks);
    for (GLint b = 0; b < blocks; ++b) {
        char name[64];
        GLsizei length = 0;
        extra.getActiveUniformBlockName(p.program, GLuint(b), sizeof name, &length, name);
        const GLuint theirs = extra.getUniformBlockIndex(game, name);
        GLint binding = 0;
        if (theirs != 0xFFFFFFFFu) extra.getActiveUniformBlockiv(game, theirs, 0x8A3F /*UNIFORM_BLOCK_BINDING*/, &binding);
        extra.uniformBlockBinding(p.program, GLuint(b), GLuint(binding));
    }
    if (glGetError() != GL_NO_ERROR) return fail("a GL error while reading the id program's uniforms", nullptr);
    if (p.idTexture < 0) return fail("the id program has no materialIds sampler", nullptr);
    if (p.slotCode < 0) return fail("the id program has no maskSlotCode", nullptr);
    if (slot->program) g.deleteProgram(slot->program); // this context's least recently used mirror
    p.used = ++idProgramUses;
    *slot = p;
    idProgramsBuilt.fetch_add(1, std::memory_order_relaxed);
    return slot;
}

// The game's current values into ours (the program in use is ours; values read from the game's): every element of
// every uniform, whole, one at a time at its own location. Each read is a query (a threaded driver waits), and
// they stay per part: the game's vertex-stage default-block uniforms are ObjMat[2] (both matrices of the part
// being drawn), PassIdx and, in some programs, MPrj or bFlipRendering (shader-dump.glsl; the Global block is
// bound, not copied), all set by the part's own submit right before; the mod observes none of the game's
// glUniform calls, so no value is known unchanged from one part to the next. The list itself is resolved once
// per program (idProgramFor).
static void copyUniforms(const IdProgram& p) {
    for (unsigned i = 0; i < p.elementCount; ++i) {
        const auto& e = p.elements[i];
        if (e.shape < 0) {
            GLint n[4]{};
            extra.getUniformiv(p.game, e.from, n);
            extra.uniform1iv(e.to, 1, n);
            continue;
        }
        GLfloat f[16]{};
        extra.getUniformfv(p.game, e.from, f);
        switch (e.shape) {
        case 1: extra.uniform1fv(e.to, 1, f); break;
        case 2: extra.uniform2fv(e.to, 1, f); break;
        case 3: extra.uniform3fv(e.to, 1, f); break;
        case 4: extra.uniform4fv(e.to, 1, f); break;
        case 9: extra.uniformMatrix3fv(e.to, 1, GL_FALSE, f); break;
        case 16: extra.uniformMatrix4fv(e.to, 1, GL_FALSE, f); break;
        }
    }
}
} // namespace matid

// Called by the held-item replay right after a part's submit, with that part's program and textures bound by the
// game: draws the part again with the id program, writing its slot code into the mask's G and the id into its A
// (colour mask G and A, no blending: one draw, so the two always come from the same part). False, drawing
// nothing, when the part's colour texture has no ids or its program could not be mirrored; the caller then
// writes G its own way and A stays 255 (no detail).
static bool drawMaterialIds(gl::Api& g, uintptr_t unitCacheAt, void (*draw)(uintptr_t), uintptr_t argument, float slotCode) {
    if (!matid::hooked.load(std::memory_order_relaxed)) return false;
    const uintptr_t colour = *(const uintptr_t*)unitCacheAt; // unit 0's object: the item submit binds set+0x10 there
    const GLuint ids = matid::lookup(colour);
    if (!ids) { // the part's colour texture was not composed with ids (not an item texture, or before the hook)
        matid::missesNoIds.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    const GLuint game = *(const GLuint*)gameAt(fp::sig::programCache);
    const matid::IdProgram* p = matid::idProgramFor(g, game);
    if (!p) { // ids exist but the part's program could not be mirrored (material_id_last_failure says why)
        matid::missesProgram.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    g.useProgram(p->program);
    matid::copyUniforms(*p);
    g.activeTexture(glc::texture0 + matid::ownUnitA);
    g.bindTexture(GL_TEXTURE_2D, ids);
    // Back on the game's cached unit before the draw and the caller's next material bind (matid::hooked: the
    // materialIds entries, textureUnitActive among them, are admitted).
    matid::activeUnitToGame(g, gameAt(fp::sig::textureUnitActive));
    g.uniform1i(p->idTexture, int(matid::ownUnitA));
    g.uniform1f(p->slotCode, slotCode);
    glDisable(GL_BLEND);
    glColorMask(0, 1, 0, 1);
    draw(argument);
    g.useProgram(game);
    return true;
}

// cueLock held. A cue context retires (overlay.inl retireCueContext: its context current, `g` its API, so our GL
// objects are deleted) or was deleted (cueDeleteContext: `g` null, its names went with it and nothing is deleted).
// Every entry of that context is dropped, its bytes leave the budget and its slots are free for another context:
// a later context that reuses the HGLRC value finds none of the old names. A deleted context's linked sources go
// too (its programs died with it); a retiring one keeps them, its game programs live on.
static void materialIdsRetireContext(HGLRC context, gl::Api* g) {
    if (!context) return;
    bool any = false;
    for (auto& t : matid::textures)
        if (t.ids && t.context == context) {
            matid::dropTexture(g, t);
            any = true;
        }
    for (auto& r : matid::resources) {
        if (r.context != context) continue;
        if (g) {
            if (r.fillProgram) g->deleteProgram(r.fillProgram);
            if (r.combineProgram) g->deleteProgram(r.combineProgram);
            if (r.vao && g->deleteVertexArrays) g->deleteVertexArrays(1, &r.vao);
            if (r.vbo) g->deleteBuffers(1, &r.vbo);
            if (r.fbo[0] && g->deleteFramebuffers) g->deleteFramebuffers(3, r.fbo);
            if (r.tex[0]) g->deleteTextures(3, r.tex);
        }
        matid::targetBytes.fetch_sub(matid::workingBytes(r.width, r.height), std::memory_order_relaxed);
        r = matid::Resources{};
        any = true;
    }
    for (auto& p : matid::idPrograms)
        if (p.program && p.context == context) {
            if (g) g->deleteProgram(p.program);
            p = matid::IdProgram{};
            any = true;
        }
    for (auto& f : matid::failedPrograms)
        if (f.context == context) f = matid::FailedProgram{};
    unsigned kept = 0;
    for (unsigned k = 0; k < matid::recoveryTriedCount; ++k)
        if (matid::recoveriesTried[k].context != context) matid::recoveriesTried[kept++] = matid::recoveriesTried[k];
    matid::recoveryTriedCount = kept;
    if (!g) {
        AcquireSRWLockExclusive(&matid::linkedLock);
        for (auto& e : matid::linkedSources)
            if (e.generation && e.context == context) {
                free(e.text);
                e = matid::LinkedSource{};
            }
        ReleaseSRWLockExclusive(&matid::linkedLock);
        matid::linkEpoch.fetch_add(1, std::memory_order_release);
        matid::contextsDeleted.fetch_add(1, std::memory_order_release);
    }
    if (any) matid::contextsRetired.fetch_add(1, std::memory_order_relaxed);
}

// The game links its first programs (menu, persistent shading) before its window exists, so the linker hook
// cannot wait for the other hooks (created after waitForGame): it goes in as soon as the game's layout is known,
// with the materialIds contracts checked against the running image first. Its patch is then the mod's own, so
// the later contract check and the foreign-hook scan take this early result instead of re-reading those bytes.
static bool materialIdsEarlyAdmitted = false;
static uint8_t programLinkEntry[16]{}; // the entry bytes before the patch, for the foreign-hook scan
static void installLinkHookEarly(const fp::ImageView& file) {
    __try {
        materialIdsEarlyAdmitted = layout.optionalGroupAvailable("materialIds") &&
                                   loadedOptionalContractsImpl(file, "materialIds");
    } __except (EXCEPTION_EXECUTE_HANDLER) { materialIdsEarlyAdmitted = false; }
    if (!materialIdsEarlyAdmitted) return;
    const MH_STATUS init = MH_Initialize();
    if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED) return;
    void* const target = (void*)gameAt(fp::sig::programLink);
    memcpy(programLinkEntry, target, sizeof programLinkEntry);
    if (MH_CreateHook(target, (void*)matid::programLink, (void**)&matid::originalLink) != MH_OK) return;
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        return;
    }
    matid::linkHooked = true;
}

static bool admitMaterialIdsEntries(const fp::ImageView& file) {
    bool admitted = false;
    __try {
        admitted = silhouetteAdmitted && layout.optionalGroupAvailable("materialIds") &&
                   (matid::linkHooked ? materialIdsEarlyAdmitted : loadedOptionalContractsImpl(file, "materialIds"));
    } __except (EXCEPTION_EXECUTE_HANDLER) { admitted = false; }
    if (!admitted && matid::hooked.load()) {
        snprintf(faultDetail, sizeof faultDetail, "material id contracts changed after hook creation; restart required");
        return false;
    }
    if (!admitted)
        for (unsigned t = 0; t < fp::sig::targetCount; ++t) {
            const char* group = fp::sig::targetOptionalGroups[t];
            if (group && !strcmp(group, "materialIds")) layout.rva[t] = 0;
        }
    matid::admitted = admitted;
    return true;
}

static void createMaterialIdsHook() {
    matid::hooked = matid::admitted && silhouetteHooked &&
                    MH_CreateHook((void*)gameAt(fp::sig::itemComposer), (void*)matid::composer,
                                  (void**)&matid::originalComposer) == MH_OK;
    // The linker hook keeps vertex sources for the id programs; it normally went in early (installLinkHookEarly).
    if (!matid::linkHooked)
        matid::linkHooked = matid::hooked &&
                            MH_CreateHook((void*)gameAt(fp::sig::programLink), (void*)matid::programLink,
                                          (void**)&matid::originalLink) == MH_OK;
}
static bool materialIdsReady() { return matid::hooked.load(std::memory_order_relaxed); }
