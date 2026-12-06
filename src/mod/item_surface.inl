// An item's surface, drawn by the game's own lit shader for each pixel: its blood, and the fine look of its steel.
// docs/RENDER-PROPER-SCOPE.md, milestone M1. Included after item_bake.inl.
//
// How:
//  1. At the game's link of a program (material_ids.inl programLink calls surfaceLink), the mod reads the text of
//     the fragment shader, puts its surface term in (surface_rewrite.h finds the places by name), and compiles it.
//     A text that does not fit, or does not compile, stays the game's own. The term's values start at 0: a program
//     with no data from the mod draws as the game's own.
//  2. At the game's draw of a part (headwear_render.inl wearDrawBody calls surfaceFeedDraw), the game has bound the
//     part's program and set its values. When the part is an item (a material with its own texture set), the mod
//     sets the rows that give the pixel's place in the mesh's own frame, from the program's own model matrix. With
//     a liquid on the item (item_liquid.inl) it also binds the liquid's texels on texture unit 16 (the game's own
//     cache holds units 0 to 15). Right after that draw the program gets "off" again.
//  3. Steel comes from the game's own data: the term acts where the game's shine map says "metal". Its strength is
//     the Held item detail setting.
//  4. While an item's liquid is fed, the paint of its maps paints no blood (item_bake.inl), and the game's own
//     weapon stain is not drawn (owner, 2026-12-04: the mod's liquid is the only blood on a weapon).
// [BloodTuning] WeaponBloodInShader=0 turns the liquid of 2 off: the paint of the maps and the game's stain are back.
//
// Measured in a play session of 2026-12-04: 91 of 99 lit shader texts took the term and compiled; 63,504 draws were
// fed with no fault; 536 draws of an item with a liquid had a program with no term (the paint shows its blood).

#include "body_surface.inl"

static constexpr const char* const itemSurfaceDeclarations = R"glsl(
uniform sampler2D cuLiquid; // the item's liquid: g the dried share, a the depth / 0.64 cm (blood_item_field.h texel)
uniform vec4 cuRowX;        // xyz . the pixel's world place + w = its place in the mesh's own frame (cm), x
uniform vec4 cuRowY;
uniform vec4 cuRowZ;
uniform vec4 cuAxes;        // x, y: which mesh axis is the item's length and which its width; z, w: 1 / the liquid's size in cells
uniform vec4 cuGrid;        // x, y: the mesh place of the liquid's cell 0 (along, across); z: a cell's size (cm); w: 1 with a liquid
uniform vec4 cuItem;        // x: 1 for a draw that the mod feeds, 0: the game's own; y: the strength of the steel detail
uniform vec4 cuCond;        // the item's own wear (x), dirt (y), and quality (z), 0 to 1, as the game composed its texture
float cuHash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float cuNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(cuHash(i), cuHash(i + vec2(1.0, 0.0)), f.x), mix(cuHash(i + vec2(0.0, 1.0)), cuHash(i + vec2(1.0, 1.0)), f.x), f.y);
}
// Steel, from the place on the item in cm (x across it, y along it). The game's texture has one texel for each
// 0.2 cm, so at arm's length the game alone shows soft blotches. What a blade has below that size is made here:
//  - brush lines from the grind, about 0.07 cm wide, that run along the item. They tip the normal across the item,
//    so the highlight breaks into fine streaks (`tip`, a slope);
//  - wear: patches of about 1 cm that are duller and a little darker;
//  - pits: a few small dark, dull spots.
//  - scratches from use: thin bright lines, 2 to 6 cm long, at a small angle to the item's length, in two sets;
//  - tarnish: soft patches of some centimetres with a warm, darker tint;
//  - a micro grain that shows only from very near.
// Each part is fixed to the surface and fades out where one pixel spans more than its own size, so nothing is
// finer than a pixel and nothing shimmers when the item moves.
// Each part follows the item's own condition (cuCond). Wear: more and deeper scratches, larger dull patches, more
// pits. Dirt: more tarnish. Quality: a good blade has fine, even brush lines and a clean polish; a poor one has
// coarse, uneven lines, an uneven surface, and pits from the forge. A new, clean, good blade is almost bare.
// One set of scratches. `q` is turned by a small angle first; rows are `apart` cm apart, and some places of a row
// have a scratch of 1 to 3 cm. x: how much of a scratch is here (0 to 1); y: its slope across the scratch.
vec2 cuScratches(vec2 q, float angle, float apart, float seed, float wear, float pixelCm) {
    vec2 p = vec2(q.x * cos(angle) - q.y * sin(angle), q.x * sin(angle) + q.y * cos(angle));
    float row = floor(p.x / apart), across = p.x / apart - row - 0.5;
    float h = cuHash(vec2(row, seed));
    float along = p.y / 3.5 + h * 7.0, piece = floor(along), f = fract(along);
    float pick = cuHash(vec2(row * 1.7 + seed, piece));
    float there = step(1.0 - 0.4 * wear, pick); // no wear: none; full wear: 2 of 5 places
    float from = 0.1 + 0.3 * cuHash(vec2(piece, row + seed)), to = from + 0.25 + 0.4 * h;
    float ends = smoothstep(from, from + 0.06, f) * (1.0 - smoothstep(to - 0.06, to, f));
    float offset = (cuHash(vec2(row + piece, seed + 2.0)) - 0.5) * 0.7;
    // A scratch is about 0.05 cm wide. It is never drawn thinner than a pixel and a half (a thinner line breaks into
    // dots); it is drawn fainter in place of that.
    float halfWide = max(0.025, 1.25 * pixelCm); // never thinner than 2.5 pixels: a thinner slanted line shows as dots
    float d = (across - offset) * apart / halfWide;
    float line = there * ends * (1.0 - smoothstep(0.15, 1.0, abs(d))) * (0.5 + 0.5 * pick) * (0.025 / halfWide);
    return vec2(line, line * clamp(-d, -1.0, 1.0));
}
// Round pits in cells of 0.5 cm: x how much of a pit is here. `amount`: the share of cells that have one.
float cuPits(vec2 q, float amount) {
    vec2 g = q / 0.5, id = floor(g), f = fract(g) - 0.5;
    vec2 at = (vec2(cuHash(id + 21.0), cuHash(id + 37.0)) - 0.5) * 0.7;
    float size = 0.05 + 0.10 * cuHash(id + 5.0); // of a cell: 0.025 to 0.075 cm
    return step(1.0 - amount, cuHash(id + 13.0)) * (1.0 - smoothstep(0.6, 1.0, length(f - at) / size));
}
void cuSteelLook(vec2 q, float pixelCm, out vec3 tint, out float gloss, out float tip) {
    float wearing = cuCond.x, dirt = cuCond.y, poor = 1.0 - cuCond.z;
    float fine = 1.0 - smoothstep(0.035, 0.09, pixelCm);
    float mid = 1.0 - smoothstep(0.12, 0.6, pixelCm);
    float nearest = 1.0 - smoothstep(0.012, 0.035, pixelCm);
    // Brush lines: 0.07 cm wide on a good blade, to 0.14 cm and less straight on a poor one.
    // Two sizes of line, each many centimetres long: a grind runs the length of the blade, it does not make dashes.
    vec2 brush = vec2(q.x * mix(14.0, 7.0, poor), q.y * mix(0.16, 0.45, poor));
    float lines = 0.65 * cuNoise(brush) + 0.35 * cuNoise(brush * vec2(2.7, 1.6) + 19.0);
    float linesNext = 0.65 * cuNoise(brush + vec2(0.35, 0.0)) + 0.35 * cuNoise((brush + vec2(0.35, 0.0)) * vec2(2.7, 1.6) + 19.0);
    // Wear from use runs along the item: long soft patches, not round blots.
    vec2 along = vec2(q.x, q.y * 0.3);
    float patches = 0.6 * cuNoise(along * 1.1) + 0.4 * cuNoise(along * 3.1 + 11.0);
    float wear = smoothstep(0.75 - 0.55 * wearing, 1.05 - 0.25 * wearing, patches) * (0.3 + 0.7 * wearing); // dull, darker patches
    float uneven = poor * (cuNoise(q * 0.45 + 17.0) - 0.5);                                               // a forge that was not even
    float pits = cuPits(q, 0.30 * max(wearing, 0.8 * poor));
    vec2 scratch = cuScratches(q, 0.05, 0.37, 1.0, wearing, pixelCm) + cuScratches(q, -0.12, 0.53, 5.0, wearing, pixelCm) +
                   cuScratches(q, 0.24, 0.91, 9.0, wearing, pixelCm);
    float tarnish = smoothstep(0.75 - 0.55 * dirt, 1.0 - 0.3 * dirt, 0.7 * cuNoise(q * vec2(0.3, 0.12) + 31.0) + 0.3 * cuNoise(q * 1.3 + 9.0)) * dirt;
    float grain = cuNoise(q * 55.0) - 0.5;
    float k = cuItem.y;
    tip = k * fine * ((linesNext - lines) * mix(0.35, 0.9, poor) + scratch.y * (0.3 + 0.5 * wearing));
    float albedo = 1.0 + k * (fine * mix(0.07, 0.14, poor) * (lines - 0.5) - mid * 0.20 * wear + mid * 0.22 * uneven - mid * 0.18 * pits +
                              fine * 0.35 * scratch.x + nearest * mix(0.04, 0.12, poor) * grain);
    tint = albedo * mix(vec3(1.0), vec3(0.72, 0.60, 0.46), k * mid * 0.8 * tarnish);
    gloss = 1.0 - k * mid * (0.45 * wear + 0.4 * pits + 0.5 * tarnish + 0.15 * poor) + k * fine * 0.25 * scratch.x;
}
// The blood at a liquid cell: x its height (cm), y its dried share. The liquid gives the depth for each cell (about
// 0.3 cm). What is smaller than a cell is made here, for the pixel: thin wet blood does not lie flat on steel, it
// stands as beads; deep blood is a film with a sharp, ragged edge and slow swells; dry blood is a stain.
vec2 cuBlood(vec2 cell) {
    vec2 uv = cell * cuAxes.zw;
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) return vec2(0.0);
    vec4 t = texture(cuLiquid, uv);
    float depth = t.a * 0.64, dry = t.g;
    if (depth <= 0.0) return vec2(0.0);
    vec2 q = cell * cuGrid.z; // cm on the item
    float ragged = depth * (0.55 + 0.9 * cuNoise(q * 7.0)) - 0.0012 * cuNoise(q * 23.0);
    float film = smoothstep(0.004, 0.009, ragged) * depth * (0.7 + 0.6 * cuNoise(q * 2.2 + 5.0));
    vec2 g = q / 0.19, id = floor(g), f = fract(g) - 0.5;
    vec2 at = (vec2(cuHash(id), cuHash(id + 7.3)) - 0.5) * 0.55;
    float size = 0.16 + 0.26 * cuHash(id + 3.1);
    float r = length(f - at) / size;
    float there = step(cuHash(id + 1.7), clamp(depth / 0.006, 0.0, 1.0)); // more beads where more blood is
    float bead = there * sqrt(max(1.0 - r * r, 0.0)) * size * 0.19 * 0.45;  // a cap of a sphere, cm high
    float wetHeight = max(film, bead * (1.0 - smoothstep(0.006, 0.014, depth)));
    float stain = depth * smoothstep(0.0, 0.0015, ragged);                  // dry blood stays where it dried
    return vec2(mix(wetHeight, stain, dry), dry);
}
)glsl";
// After the game's normal is complete. The blood's surface tips the normal: a bead is round, a film's edge is a step.
static const char* const itemSurfaceAtNormal = R"glsl(
vec2 cuB = vec2(0.0);
float cuCover = 0.0, cuBody = 0.0, cuWet = 0.0, cuGls = 1.0, cuSteelTip = 0.0;
vec3 cuTint = vec3(1.0);
vec3 cuAcross = vec3(0.0);
if (cuItem.x > 0.5) {
    vec3 cuL = vec3(dot(vrPos.xyz, cuRowX.xyz) + cuRowX.w, dot(vrPos.xyz, cuRowY.xyz) + cuRowY.w, dot(vrPos.xyz, cuRowZ.xyz) + cuRowZ.w);
    vec2 cuQ = vec2(cuL[int(cuAxes.y)], cuL[int(cuAxes.x)]);
    cuSteelLook(cuQ, max(length(dFdx(cuQ)), length(dFdy(cuQ))), cuTint, cuGls, cuSteelTip);
    // The world direction across the item: for a turn and a move, the row of an axis is that axis in the world.
    cuAcross = normalize(cuAxes.y < 0.5 ? cuRowX.xyz : cuAxes.y < 1.5 ? cuRowY.xyz : cuRowZ.xyz);
    if (cuGrid.w > 0.5) {
        cuB = cuBlood((cuQ.yx - cuGrid.xy) / cuGrid.z);
        cuCover = smoothstep(0.0, 0.0015, cuB.x);
        cuBody = smoothstep(0.0008, 0.004, cuB.x);
        cuWet = 1.0 - cuB.y;
        vec3 cuPx = dFdx(vrPos.xyz), cuPy = dFdy(vrPos.xyz);
        vec3 cuTip = cuPx * dFdx(cuB.x) / max(dot(cuPx, cuPx), 1e-8) + cuPy * dFdy(cuB.x) / max(dot(cuPy, cuPy), 1e-8);
        cuTip *= cuWet * cuBody * min(1.0, 0.5 / max(length(cuTip), 1e-4));
        nrm = normalize(nrm - cuTip);
    }
}
)glsl";
// After the game read the shine map (red strength, green gloss, blue metal). Steel detail acts where the game's own
// map says metal and no blood covers it. Wet blood is glossy and is not metal.
static const char* const itemSurfaceAtShine = R"glsl(
float cuBare = SpcRGM.b * (1.0 - cuCover); // metal, by the game's own map, with no blood on it
SpcRGM.g = clamp(SpcRGM.g * mix(1.0, cuGls, cuBare), 0.0, 1.0);
if (cuItem.x > 0.5) nrm = normalize(nrm + cuAcross * (cuSteelTip * cuBare));
if (cuCover > 0.0) {
    SpcRGM.r = mix(SpcRGM.r, mix(0.15, 0.75, cuWet), cuCover);
    SpcRGM.g = mix(SpcRGM.g, mix(0.30, 0.98, cuWet), cuCover);
    SpcRGM.b *= 1.0 - cuBody;
}
)glsl";
// After the game read the surface's colour. A thin film shows the surface through it; blood with a body has its own
// colour, darker where it is deep. No blood lets more of the surface through than the game's own blood on a body
// (wound_glsl.h gameBloodTint).
static const char* const itemSurfaceAtColour = R"glsl(
smp.rgb *= mix(vec3(1.0), cuTint, cuBare);
if (cuCover > 0.0) {
    vec3 cuThrough = min(exp(-cuB.x * mix(vec3(62.0, 504.0, 560.0), vec3(123.0, 252.0, 308.0), cuB.y)), vec3(0.42, 0.021, 0.004));
    vec3 cuOwn = mix(vec3(0.055, 0.003, 0.002), vec3(0.035, 0.016, 0.011), cuB.y) * mix(1.0, 0.55, smoothstep(0.008, 0.05, cuB.x));
    smp.rgb = mix(smp.rgb, mix(smp.rgb * cuThrough + (1.0 - cuThrough) * cuOwn, cuOwn, cuBody), cuCover);
}
)glsl";

struct SurfaceGl {
    bool loaded = false;
    void(APIENTRY* shaderSource)(GLuint, GLsizei, const char* const*, const GLint*) = nullptr;
    void(APIENTRY* compileShader)(GLuint) = nullptr;
    GLint(APIENTRY* getUniformLocation)(GLuint, const char*) = nullptr;
    void(APIENTRY* uniform4f)(GLint, GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
    void(APIENTRY* uniform4fv)(GLint, GLsizei, const GLfloat*) = nullptr;
    void(APIENTRY* uniform1i)(GLint, GLint) = nullptr;
    void(APIENTRY* useProgram)(GLuint) = nullptr;
    void(APIENTRY* activeTexture)(GLenum) = nullptr;
    void(APIENTRY* bindBuffer)(GLenum, GLuint) = nullptr;
};
static SurfaceGl surfaceGl;
static bool surfaceGlLoad() {
    if (surfaceGl.loaded) return true;
    SurfaceGl& s = surfaceGl;
    s.loaded = loadGl(s.shaderSource, "glShaderSource") && loadGl(s.compileShader, "glCompileShader") &&
               loadGl(s.getUniformLocation, "glGetUniformLocation") && loadGl(s.uniform4f, "glUniform4f") &&
               loadGl(s.uniform4fv, "glUniform4fv") &&
               loadGl(s.uniform1i, "glUniform1i") && loadGl(s.useProgram, "glUseProgram") &&
               loadGl(s.activeTexture, "glActiveTexture") && loadGl(s.bindBuffer, "glBindBuffer");
    return s.loaded;
}

constexpr GLenum surfaceUnit = 16; // above the 16 units of the game's own texture cache (Measured: the game uses 0 to 10)
struct SurfaceProgram {
    HGLRC context = nullptr;
    GLuint program = 0;
    GLint item = -1, rows[3] = {-1, -1, -1}, axes = -1, grid = -1, objMat = -1, condition = -1;
    GLint runs = -1, runA = -1, runB = -1, runOutA = -1, runOutB = -1, runBar = -1; // a body's runs (body_surface.inl); runs < 0: none
    bool skin = false; // its fragment shader is the skin form
};
static SurfaceProgram surfacePrograms[128]; // the thread that links and draws
static unsigned surfaceProgramCount = 0;
static std::atomic<ULONGLONG> surfaceFedAt{0}; // the last draw that got an item's liquid
static bool surfaceBloodOn() {
    return woundMarks.load(std::memory_order_relaxed) > 0.f && fp::blood::tune(fp::blood::Tune::weaponBloodInShader) > 0.5f;
}

// A text that has the term must have the word that surface_rewrite.h looks for, or the term goes in two times.
static_assert(std::string_view(itemSurfaceDeclarations).find(fp::surface::marker) != std::string_view::npos);

// The pieces of the term: the item's (this file) and the body's runs (body_surface.inl) at each place. The skin
// form keeps the surface's colour in another name, so it gets the body's colour piece with that name and no item
// colour piece (an item is never drawn with the skin form).
static const fp::surface::Pieces& surfacePieces() {
    auto named = [](const char* name) {
        std::string text = bodyRunAtColour;
        for (size_t at = text.find("CU_RGB"); at != std::string::npos; at = text.find("CU_RGB", at)) text.replace(at, 6, name);
        return text;
    };
    static const std::string declarations = std::string(itemSurfaceDeclarations) + bodyRunDeclarations,
                             normal = std::string(itemSurfaceAtNormal) + bodyRunAtNormal, shine = std::string(itemSurfaceAtShine) + bodyRunAtShine,
                             colour = std::string(itemSurfaceAtColour) + named("smp.rgb"), skin = named("difCol");
    static const fp::surface::Pieces pieces{declarations.c_str(), normal.c_str(), shine.c_str(), colour.c_str(), skin.c_str()};
    return pieces;
}

// The fragment shader of a program that the game links now: the term goes in when the text fits. True: the shader
// object holds a text with the term. `original` gets the game's text when this call changed it.
static bool surfaceRewriteSkin = false; // the text of the last surfaceRewriteShader call is the skin form
static bool surfaceRewriteShader(GLuint fragment, std::string& original) {
    if (!fragment || !surfaceGlLoad() || !matid::loadExtra()) return false;
    GLint length = 0;
    matid::extra.getShaderiv(fragment, 0x8B88 /* SHADER_SOURCE_LENGTH */, &length);
    if (length <= 0 || length > (1 << 20)) return false;
    std::string text(size_t(length), '\0');
    GLsizei got = 0;
    matid::extra.getShaderSource(fragment, length, &got, text.data());
    text.resize(got > 0 ? size_t(got) : 0);
    surfaceRewriteSkin = text.find("difCol = texture(DifTex") != std::string::npos;
    std::string out;
    const fp::surface::Result result = fp::surface::rewriteFragment(text, surfacePieces(), out);
    if (result == fp::surface::Result::already) return true;
    if (text.find("uniform vec4 Light") == std::string::npos) return false; // not a lit shader of the game: no line for it
    bool compiled = false;
    if (result == fp::surface::Result::rewritten) {
        const char* p = out.c_str();
        surfaceGl.shaderSource(fragment, 1, &p, nullptr);
        surfaceGl.compileShader(fragment);
        GLint ok = 0;
        matid::extra.getShaderiv(fragment, 0x8B81 /* COMPILE_STATUS */, &ok);
        compiled = ok != 0;
        if (!compiled) { // the game's own text goes back
            p = text.c_str();
            surfaceGl.shaderSource(fragment, 1, &p, nullptr);
            surfaceGl.compileShader(fragment);
        }
    }
    wd::hit(compiled ? wd::surface_rewrites : wd::surface_not_rewritten);
    auto has = [&](const char* word) { return text.find(word) != std::string::npos ? 1 : 0; };
    // What a text that stayed has: the next step for it is in these names.
    wd::event("surface_shader fragment=%u chars=%d places=%d compiled=%d shine3=%d shine_map=%d gloss_map=%d dirt_map=%d normal=%d colour=%d skin=%d",
              fragment, int(text.size()), result == fp::surface::Result::rewritten ? 1 : 0, compiled ? 1 : 0, has("SpcRGM"), has("SpcTex"),
              has("GlsTex"), has("DrtTex"), has("nrm.z = "), has("smp = texture(DifTex"), has("difCol = texture(DifTex"));
    if (compiled) original = std::move(text);
    return compiled;
}

// The program of a link: noted when its fragment shader has the term, forgotten when it has not (a name can be
// used again for another program).
static void surfaceRegister(GLuint program, bool rewritten) {
    const HGLRC context = wglGetCurrentContext();
    for (unsigned i = 0; i < surfaceProgramCount; ++i)
        if (surfacePrograms[i].context == context && surfacePrograms[i].program == program) {
            surfacePrograms[i] = surfacePrograms[--surfaceProgramCount];
            break;
        }
    if (!program || !rewritten || surfaceProgramCount == std::size(surfacePrograms)) return;
    SurfaceProgram entry{context, program};
    entry.skin = surfaceRewriteSkin;
    entry.item = surfaceGl.getUniformLocation(program, "cuItem");
    entry.rows[0] = surfaceGl.getUniformLocation(program, "cuRowX");
    entry.rows[1] = surfaceGl.getUniformLocation(program, "cuRowY");
    entry.rows[2] = surfaceGl.getUniformLocation(program, "cuRowZ");
    entry.axes = surfaceGl.getUniformLocation(program, "cuAxes");
    entry.grid = surfaceGl.getUniformLocation(program, "cuGrid");
    entry.condition = surfaceGl.getUniformLocation(program, "cuCond");
    entry.objMat = surfaceGl.getUniformLocation(program, "ObjMat[0]");
    entry.runs = surfaceGl.getUniformLocation(program, "cuRuns");
    entry.runA = surfaceGl.getUniformLocation(program, "cuRunA");
    entry.runB = surfaceGl.getUniformLocation(program, "cuRunB");
    entry.runOutA = surfaceGl.getUniformLocation(program, "cuRunOutA");
    entry.runOutB = surfaceGl.getUniformLocation(program, "cuRunOutB");
    entry.runBar = surfaceGl.getUniformLocation(program, "cuRunBar");
    if (entry.runA < 0 || entry.runB < 0 || entry.runOutA < 0 || entry.runOutB < 0 || entry.runBar < 0) entry.runs = -1;
    const GLint liquid = surfaceGl.getUniformLocation(program, "cuLiquid");
    wd::event("surface_program program=%u item=%d rows=%d,%d,%d axes=%d grid=%d obj_mat=%d liquid=%d", program, entry.item, entry.rows[0],
              entry.rows[1], entry.rows[2], entry.axes, entry.grid, entry.objMat, liquid);
    if (entry.item < 0 || entry.rows[0] < 0 || entry.rows[1] < 0 || entry.rows[2] < 0 || entry.axes < 0 || entry.grid < 0 || entry.objMat < 0 ||
        liquid < 0)
        return; // it draws as the game's own
    GLint current = 0;
    glGetIntegerv(0x8B8D /* CURRENT_PROGRAM */, &current);
    surfaceGl.useProgram(program);
    surfaceGl.uniform1i(liquid, GLint(surfaceUnit));
    surfaceGl.uniform4f(entry.item, 0.f, 0.f, 0.f, 0.f);
    if (entry.runs >= 0) surfaceGl.uniform4f(entry.runs, 0.f, 0.f, 0.f, 0.f);
    surfaceGl.useProgram(GLuint(current));
    surfacePrograms[surfaceProgramCount++] = entry;
    wd::hit(wd::surface_programs);
}

static GLuint surfaceLink(GLuint vertex, GLuint fragment, GLuint geometry) {
    std::string original;
    bool rewritten = false;
    try { rewritten = surfaceRewriteShader(fragment, original); } catch (...) { rewritten = false; }
    GLuint program = matid::originalLink(vertex, fragment, geometry);
    if (!program && rewritten && !original.empty()) { // the link failed with the term: the game's own text, and the link again
        const char* p = original.c_str();
        surfaceGl.shaderSource(fragment, 1, &p, nullptr);
        surfaceGl.compileShader(fragment);
        program = matid::originalLink(vertex, fragment, geometry);
        rewritten = false;
        wd::hit(wd::surface_not_rewritten);
        wd::event("surface_link_failed fragment=%u program_after=%u", fragment, program);
    }
    if (surfaceGl.loaded) surfaceRegister(program, rewritten);
    return program;
}

// The item's liquid as texels on the mod's unit, for the bound program. False: no texture.
static bool surfaceBindLiquid(ItemTexture& t, ULONGLONG now) {
    const fp::itemfield::Field& liquid = *t.liquid;
    SurfaceFeed& feed = t.feed;
    const HGLRC context = wglGetCurrentContext();
    GLint activeUnit = 0;
    glGetIntegerv(0x84E0 /* ACTIVE_TEXTURE */, &activeUnit);
    surfaceGl.activeTexture(0x84C0 + surfaceUnit);
    const bool fresh = !feed.tex || feed.context != context || feed.along != liquid.along() || feed.across != liquid.across();
    if (fresh) {
        if (feed.tex && feed.context == context) glDeleteTextures(1, &feed.tex);
        feed = SurfaceFeed{0, context, liquid.along(), liquid.across(), ~0u, 0, feed.fedAt};
        glGenTextures(1, &feed.tex);
    }
    if (feed.tex) glBindTexture(GL_TEXTURE_2D, feed.tex);
    if (feed.tex && (fresh || (feed.version != liquid.version() && now - feed.uploadedAt >= 50))) {
        static uint16_t texels[fp::itemfield::maxAlong * fp::itemfield::maxAcross * 4]; // the draw thread only
        for (int j = 0; j < liquid.across(); ++j)
            for (int i = 0; i < liquid.along(); ++i) liquid.texel(i, j, &texels[(size_t(j) * size_t(liquid.along()) + size_t(i)) * 4]);
        GLint unpack = 0, alignment = 4, rowLength = 0, skipRows = 0, skipPixels = 0;
        glGetIntegerv(0x88EF /* PIXEL_UNPACK_BUFFER_BINDING */, &unpack);
        glGetIntegerv(0x0CF5, &alignment); glGetIntegerv(0x0CF2, &rowLength);
        glGetIntegerv(0x0CF3, &skipRows); glGetIntegerv(0x0CF4, &skipPixels);
        if (unpack) surfaceGl.bindBuffer(0x88EC /* PIXEL_UNPACK_BUFFER */, 0);
        glPixelStorei(0x0CF5, 2); glPixelStorei(0x0CF2, 0); glPixelStorei(0x0CF3, 0); glPixelStorei(0x0CF4, 0);
        if (fresh) {
            glTexImage2D(GL_TEXTURE_2D, 0, 0x805B /* RGBA16 */, liquid.along(), liquid.across(), 0, GL_RGBA, GL_UNSIGNED_SHORT, texels);
            glTexParameteri(GL_TEXTURE_2D, 0x2801, 0x2601); glTexParameteri(GL_TEXTURE_2D, 0x2800, 0x2601); // LINEAR
            glTexParameteri(GL_TEXTURE_2D, 0x2802, 0x812F); glTexParameteri(GL_TEXTURE_2D, 0x2803, 0x812F); // CLAMP_TO_EDGE
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, liquid.along(), liquid.across(), GL_RGBA, GL_UNSIGNED_SHORT, texels);
        }
        glPixelStorei(0x0CF5, alignment); glPixelStorei(0x0CF2, rowLength); glPixelStorei(0x0CF3, skipRows); glPixelStorei(0x0CF4, skipPixels);
        if (unpack) surfaceGl.bindBuffer(0x88EC, GLuint(unpack));
        feed.version = liquid.version();
        feed.uploadedAt = now;
    }
    surfaceGl.activeTexture(GLenum(activeUnit));
    return feed.tex != 0;
}

static SurfaceProgram* surfaceLive = nullptr; // the program that the mod fed for the draw that runs now
static SurfaceProgram* surfaceRunLive = nullptr; // the program that has a body's runs for the draw that runs now

// The runs of blood on the body that `node` is a mesh of (its skin, or a worn piece), for the bound program.
static void surfaceFeedRuns(SurfaceProgram& entry, uintptr_t node, GLuint program) {
    if (entry.runs < 0 || !(woundMarks.load(std::memory_order_relaxed) > 0.f)) return;
    BodyBlood* const body = bodyBloodOfMesh(node);
    if (!body) return;
    const int count = bodyBloodPieces(*body);
    if (count <= 0) return;
    GLint current = 0;
    glGetIntegerv(0x8B8D /* CURRENT_PROGRAM */, &current);
    if (GLuint(current) != program) return;
    static float a[bodyRunPieces * 4], b[bodyRunPieces * 4], outA[bodyRunPieces * 4], outB[bodyRunPieces * 4], bar[bodyRunPieces * 4]; // render thread only
    const float half = 0.5f * fp::blood::tune(fp::blood::Tune::bodyRunWidthCm);
    for (int i = 0; i < count; ++i) {
        const fp::bodytrail::Piece& p = body->pieces[i];
        for (int k = 0; k < 3; ++k) {
            a[i * 4 + k] = p.barA[k]; b[i * 4 + k] = p.barB[k];
            outA[i * 4 + k] = p.outA[k]; outB[i * 4 + k] = p.outB[k];
            bar[i * 4 + k] = p.bar[k];
        }
        a[i * 4 + 3] = half;
        b[i * 4 + 3] = p.wet;
        outA[i * 4 + 3] = 2.2f * fp::blood::spatterSphereRadiusForPart(p.part); // the farthest surface from the bar that is of this part
        outB[i * 4 + 3] = bar[i * 4 + 3] = 0.f;
    }
    surfaceGl.uniform4fv(entry.runA, count, a);
    surfaceGl.uniform4fv(entry.runB, count, b);
    surfaceGl.uniform4fv(entry.runOutA, count, outA);
    surfaceGl.uniform4fv(entry.runOutB, count, outB);
    surfaceGl.uniform4fv(entry.runBar, count, bar);
    surfaceGl.uniform4f(entry.runs, float(count), 0.f, 0.f, 0.f);
    surfaceRunLive = &entry;
    if (entry.skin) body->fedAt = GetTickCount64(); // the old run mark of this body's wounds is off (bodyBloodOldRun)
    wd::hit(entry.skin ? wd::surface_run_skin_draws : wd::surface_run_draws);
}

static void surfaceFeedBody(uintptr_t material) {
    // The program that the game bound for this draw (its own record of the current program): one with the term?
    const GLuint program = *reinterpret_cast<const GLuint*>(gameAt(fp::sig::programCache));
    const HGLRC context = wglGetCurrentContext();
    SurfaceProgram* entry = nullptr;
    for (unsigned i = 0; i < surfaceProgramCount && !entry; ++i)
        if (surfacePrograms[i].program == program && surfacePrograms[i].context == context) entry = &surfacePrograms[i];
    // The thing that is drawn now: an item (this material has the item's own texture set)?
    const uintptr_t node = surfaceSubmittedNode;
    const int index = surfaceSubmittedIndex;
    if (InterlockedCompareExchange(&stopping, 0, 0) || GetCurrentThreadId() != floorFieldThread.load(std::memory_order_relaxed) || index < 0 ||
        index >= 256 || !readable(node, 0x1d8) || index > *reinterpret_cast<const int*>(node + 0x1c8))
        return;
    const uintptr_t table = *reinterpret_cast<const uintptr_t*>(node + 0x1d0);
    if (!readable(table, size_t(index + 1) * 8) || *reinterpret_cast<const uintptr_t*>(table + size_t(index) * 8) != material) return;
    if (entry) surfaceFeedRuns(*entry, node, program); // a character's skin or worn piece: the runs of blood on that body
    ItemTexture* t = surfaceBloodOn() ? itemLiquidEntry(node) : nullptr;
    if (t && (t->material != material || t->gone || !(t->liquid->inMl() > 0.0))) t = nullptr;
    if (!entry) {
        if (t) wd::hit(wd::surface_no_program); // the paint of the item's maps shows its blood
        return;
    }
    const float steel = heldDetail.load(std::memory_order_relaxed);
    const GLuint colour = steel > 0.f ? itemOwnColourTexture(node, material) : 0;
    if (!t && !colour) return; // not an item, or nothing to draw on it
    GLint current = 0;
    glGetIntegerv(0x8B8D /* CURRENT_PROGRAM */, &current);
    if (GLuint(current) != program) return; // the game's record and the driver do not agree: nothing is set
    float model[16], rows[3][4];
    matid::extra.getUniformfv(program, entry->objMat, model);
    if (!fp::surface::worldToLocalRows(model, rows)) return;
    const ULONGLONG now = GetTickCount64();
    const bool liquidOn = t && surfaceBindLiquid(*t, now);
    int longAxis = 1, wideAxis = 0;
    if (t) { longAxis = t->liquid->longAxis(); wideAxis = t->liquid->wideAxis(); }
    else { longAxis = readWeaponBox(node).longAxis; wideAxis = (longAxis + 1) % 3; }
    for (int k = 0; k < 3; ++k) surfaceGl.uniform4f(entry->rows[k], rows[k][0], rows[k][1], rows[k][2], rows[k][3]);
    if (liquidOn) {
        const fp::itemfield::Field& liquid = *t->liquid;
        surfaceGl.uniform4f(entry->axes, float(longAxis), float(wideAxis), 1.f / float(liquid.along()), 1.f / float(liquid.across()));
        surfaceGl.uniform4f(entry->grid, liquid.originAlong(), liquid.originAcross(), liquid.cellCm(), 1.f);
        t->feed.fedAt = now;
        surfaceFedAt.store(now, std::memory_order_relaxed);
        wd::hit(wd::surface_feeds);
    } else {
        surfaceGl.uniform4f(entry->axes, float(longAxis), float(wideAxis), 1.f, 1.f);
        surfaceGl.uniform4f(entry->grid, 0.f, 0.f, 1.f, 0.f);
        wd::hit(wd::surface_item_draws);
    }
    // The item's own condition; an item with no record of it (its texture was composed before the mod ran) gets a
    // used blade of middle quality.
    SurfaceCondition condition{0, 0.3f, 0.3f, 0.5f};
    if (surfaceConditionOf(colour, condition)) wd::hit(wd::surface_condition_known);
    if (entry->condition >= 0) surfaceGl.uniform4f(entry->condition, condition.wear, condition.dirt, condition.quality, 0.f);
    surfaceGl.uniform4f(entry->item, 1.f, steel, 0.f, 0.f);
    surfaceLive = entry;
}
static bool surfaceFeedDraw(uintptr_t material) {
    if (!surfaceProgramCount) return true;
    __try { surfaceFeedBody(material); } __except (EXCEPTION_EXECUTE_HANDLER) { wd::hit(wd::surface_faults); }
    return true;
}
// Right after the game's draw of a part: the program that the mod fed for that draw gets "off". So a program never
// holds an item's values for a draw of another thing (a hand, a floor, a draw that the mod does not see).
static void surfaceAfterDraw() {
    SurfaceProgram* const fed[2] = {surfaceLive, surfaceRunLive};
    if (!fed[0] && !fed[1]) return;
    surfaceLive = surfaceRunLive = nullptr;
    __try {
        GLint current = 0;
        glGetIntegerv(0x8B8D /* CURRENT_PROGRAM */, &current);
        for (int k = 0; k < 2; ++k) {
            if (!fed[k]) continue;
            if (GLuint(current) != fed[k]->program) surfaceGl.useProgram(fed[k]->program);
            if (k == 0) surfaceGl.uniform4f(fed[k]->item, 0.f, 0.f, 0.f, 0.f);
            else surfaceGl.uniform4f(fed[k]->runs, 0.f, 0.f, 0.f, 0.f);
            if (GLuint(current) != fed[k]->program) surfaceGl.useProgram(GLuint(current));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { wd::hit(wd::surface_faults); }
}
// The player's own body in first person is drawn by the mod (headwear_render.inl), with the program that the game
// bound for it: the runs of the player's own blood for that draw. surfaceAfterDraw puts the program back.
static void surfaceFeedOwnBodyGuarded() {
    if (!surfaceProgramCount || surfaceRunLive || InterlockedCompareExchange(&stopping, 0, 0) ||
        GetCurrentThreadId() != floorFieldThread.load(std::memory_order_relaxed))
        return;
    const GLuint program = *reinterpret_cast<const GLuint*>(gameAt(fp::sig::programCache));
    const HGLRC context = wglGetCurrentContext();
    for (unsigned i = 0; i < surfaceProgramCount; ++i)
        if (surfacePrograms[i].program == program && surfacePrograms[i].context == context) {
            surfaceFeedRuns(surfacePrograms[i], surfaceSubmittedNode, program);
            return;
        }
}
static void surfaceFeedOwnBody() {
    __try { surfaceFeedOwnBodyGuarded(); } __except (EXCEPTION_EXECUTE_HANDLER) { wd::hit(wd::surface_faults); }
}

// True while the mod drew some item's liquid in the last half second: the game's own weapon stain is not drawn.
static bool surfaceStainOff() {
    const ULONGLONG fedAt = surfaceFedAt.load(std::memory_order_relaxed);
    if (!fedAt || GetTickCount64() - fedAt > 500 || !surfaceBloodOn()) return false;
    wd::hit(wd::surface_stain_skipped);
    return true;
}
