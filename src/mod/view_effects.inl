// Optional screen-space view effects: ambient occlusion, depth of
// field, edge smoothing, and the helmet, ghost and hurt finishing pass.
// They run inside the native renderer, straight after the main view's world
// pass and before the game's bloom and UI (see renderSampledViews below), on
// the completed colour and depth of the default framebuffer. No game light,
// material, camera or depth state is owned or written. Part of
// first_person.cpp's single translation unit; included after overlay.inl,
// whose exact-context GL owner and retirement path it reuses.
// Each effect's strength, 0..1; 0 skips its passes. The look the settings used to call Subtle
// (and an on/off effect's on) is 0.5, Strong is 1 (see effectStrength, settings.inl).
// The initial values are the settings model's defaults (settings_model.h ModSettings), so an effect the model
// has off stays off should a load ever be missed.
static std::atomic<float> ambientOcclusion{0.f}, depthOfField{0.f};
static std::atomic<float> edgeSmoothing{0.f}, helmetVisor{0.f}, playerGhost{0.f}, conditionEffects{0.f};
static std::atomic<float> heldDetail{0.5f}; // procedural surface detail on held items; Subtle by default
static std::atomic<float> armourDetail{0.35f}; // the same on worn armour and clothing; 35% by default (frame cost)
static std::atomic<float> objectDetail{0.f}; // the same on loose items and placed objects near the player; off by default
static std::atomic<bool> lightSmoothing{true}; // tricubic reads of the game's GI voxel volume (shader rewrite)

// A setting's stored value as a strength. The old choices 0, 1, 2 (Off, Subtle,
// Strong) stay as they are, so saved files and the current choice rows keep working; any other
// strength is stored as percent, 3..99 (a slider's 1 and 2 percent round to 3).
static GLint defaultDepthFormat(); // the window depth buffer's own format, for depth copies
inline float effectStrength(int stored) {
    return stored <= 0 ? 0.f : stored <= 2 ? 0.5f * float(stored) : float((std::min)(stored, 100)) / 100.f;
}
// Between an effect's old Subtle (0.5) and Strong (1) look; below Subtle it fades to nothing at 0.
inline float effectScale(float strength, float subtle, float strong) {
    return strength < 0.5f ? subtle * strength * 2.f : subtle + (strong - subtle) * (strength - 0.5f) * 2.f;
}

namespace glc {
constexpr GLenum fragmentShader = 0x8B30, vertexShader = 0x8B31, compileStatus = 0x8B81, linkStatus = 0x8B82;
constexpr GLenum texture0 = 0x84C0, texture1 = 0x84C1, texture2 = 0x84C2, texture3 = 0x84C3;
constexpr GLenum activeTexture = 0x84E0, textureBinding2D = 0x8069;
constexpr GLenum samplerBinding = 0x8919, currentProgram = 0x8B8D, vertexArrayBinding = 0x85B5;
constexpr GLenum arrayBuffer = 0x8892, arrayBufferBinding = 0x8894, staticDraw = 0x88E4, streamRead = 0x88E1;
constexpr GLenum elementArrayBuffer = 0x8893, elementArrayBufferBinding = 0x8895, dynamicDraw = 0x88E8; // the VR hand stream
constexpr GLenum pixelPackBuffer = 0x88EB, pixelPackBufferBinding = 0x88ED;
constexpr GLenum pixelUnpackBuffer = 0x88EC, pixelUnpackBufferBinding = 0x88EF, scissorBox = 0x0C10;
constexpr GLenum packRowLength = 0x0D02, packSkipRows = 0x0D03, packSkipPixels = 0x0D04;
constexpr GLenum drawFramebufferBinding = 0x8CA6, readFramebufferBinding = 0x8CAA, readBuffer = 0x0C02, back = 0x0405;
constexpr GLenum sampleBuffers = 0x80A8, maxTextureImageUnits = 0x8872, depthRange = 0x0B70;
constexpr GLenum polygonMode = 0x0B40, frontAndBack = 0x0408, front = 0x0404, backFace = 0x0405, fill = 0x1B02;
constexpr GLenum framebufferSrgb = 0x8DB9, rasterizerDiscard = 0x8C89, alphaTest = 0x0BC0, colorLogicOp = 0x0BF2;
constexpr GLenum rgba8 = 0x8058, depthComponent24 = 0x81A6, depthComponent = 0x1902;
constexpr GLenum framebuffer = 0x8D40, backLeft = 0x0402, colorEncoding = 0x8210, srgb = 0x8C40;
constexpr GLenum colorAttachment0 = 0x8CE0, framebufferComplete = 0x8CD5, r8 = 0x8229, red = 0x1903;
constexpr GLenum r32f = 0x822E;
constexpr GLenum r16f = 0x822D, rgba16f = 0x881A, rgba32f = 0x8814, readFramebuffer = 0x8CA8, drawFramebuffer = 0x8CA9;
constexpr GLenum depthAttachment = 0x8D00, depthFunc = 0x0B74, depthWritemask = 0x0B72, colorClearValue = 0x0C22;
constexpr GLenum blendSrcRgb = 0x80C9, blendDstRgb = 0x80C8, blendSrcAlpha = 0x80CB, blendDstAlpha = 0x80CA;
constexpr GLenum blendEquationRgb = 0x8009, blendEquationAlpha = 0x883D, funcAdd = 0x8006, funcMax = 0x8008;
constexpr GLenum rgba16 = 0x805B, repeat = 0x2901;
constexpr GLenum minFilter = 0x2801, magFilter = 0x2800, wrapS = 0x2802, wrapT = 0x2803;
constexpr GLenum linear = 0x2601, nearest = 0x2600, clampToEdge = 0x812F;
constexpr GLenum syncGpuCommandsComplete = 0x9117, alreadySignaled = 0x911A, timeoutExpired = 0x911B,
                 conditionSatisfied = 0x911C;
} // namespace glc

#include "wound_glsl.h"

// Shaders are GLSL 1.20 so they compile on the game's compatibility context.
// Every fragment program is viewPrelude followed by its own body.
static const char* const viewVertexShader = R"glsl(#version 120
attribute vec2 position;
varying vec2 uv;
void main() {
    uv = position * 0.5 + 0.5;
    gl_Position = vec4(position, 0.0, 1.0);
}
)glsl";

static const char* const viewPrelude = R"glsl(#version 120
uniform sampler2D sceneTex;
uniform sampler2D depthTex;
uniform vec2 texel;        // 1 / viewport size
uniform vec4 projection;   // p0, p5, p8, p9 of the native perspective matrix
uniform vec4 depthLinear;  // view distance = z / (window depth * x + y); w unused
uniform float pixelScale;  // viewport height / 1080, so pixel limits look the same at any resolution
uniform float encoded;     // 1: the stored image is sRGB-encoded (the game renders with sRGB writes)
uniform float frameOffset; // turns the noise each frame where the result is blended over frames, else 0
varying vec2 uv;

const float skyDepth = 0.99999;

// The held item, worn piece or object slot a mask texel holds (its G, written by the held-item replay,
// drawSilhouetteMaskOwned): 166 + slot, of 255, for slots 0-39 (heldMaskCodeBase, heldSlotLimit); -1 for anything
// else. 255 is the cleared mask; 108-165 is two codes multiplied, where a draw that could only write its code by
// blending (the fallback for a program the replay cannot mirror) landed on a pixel another draw had coded: no
// slot there rather than a wrong one.
float maskSlot(float g) {
    float s = floor(g * 255.0 + 0.5) - 166.0;
    return s >= 0.0 && s < 40.0 ? s : -1.0;
}

float viewDepth(float raw) {
    float d = raw * depthLinear.x + depthLinear.y;
    return abs(d) < 1e-6 ? 1e6 : abs(depthLinear.z / d);
}

vec3 viewPosition(vec2 p, float raw) {
    float d = viewDepth(raw);
    return vec3(d * (p * 2.0 - 1.0 + projection.zw) / projection.xy, -d);
}

// View distance at a texel, with clear depth (sky) treated as very far.
float distanceAt(vec2 p) {
    float raw = texture2D(depthTex, p).r;
    return raw >= skyDepth ? 1e5 : viewDepth(raw);
}

vec3 positionFrom(vec2 p, float d) {
    return vec3(d * (p * 2.0 - 1.0 + projection.zw) / projection.xy, -d);
}

vec3 positionAt(vec2 p) {
    return viewPosition(p, texture2D(depthTex, p).r);
}

vec2 project(vec3 p) {
    return (projection.xy * p.xy / -p.z - projection.zw) * 0.5 + 0.5;
}

// Of the two neighbours on each axis, the one nearer in depth lies on the same
// surface, so silhouettes do not bend the normal. Faces the camera.
vec3 viewNormal(vec2 p, vec3 center) {
    vec2 dx = vec2(texel.x, 0.0), dy = vec2(0.0, texel.y);
    vec3 l = positionAt(p - dx), r = positionAt(p + dx);
    vec3 d = positionAt(p - dy), u = positionAt(p + dy);
    vec3 h = abs(l.z - center.z) < abs(r.z - center.z) ? center - l : r - center;
    vec3 v = abs(d.z - center.z) < abs(u.z - center.z) ? center - d : u - center;
    vec3 n = cross(h, v);
    float lengthSq = dot(n, n);
    if (lengthSq < 1e-12) return vec3(0.0, 0.0, 1.0);
    n *= inversesqrt(lengthSq);
    return dot(n, center) > 0.0 ? -n : n;
}

// Light adds only in linear values. With sRGB writes the game stores its image
// encoded, and averaging encoded values dims blurred torches and highlights.
vec3 toLight(vec3 c) {
    return encoded > 0.5 ? pow(c, vec3(2.2)) : c;
}

vec3 toStored(vec3 c) {
    return encoded > 0.5 ? pow(c, vec3(1.0 / 2.2)) : c;
}

// Interleaved gradient noise (Jimenez 2014): a per-pixel rotation that turns
// sample banding into fine, even grain without a noise texture.
float noise() {
    return fract(52.9829189 * fract(dot(gl_FragCoord.xy + frameOffset, vec2(0.06711056, 0.00583715))));
}

// Successive samples on a golden-angle spiral cover a disc evenly at any count.
const mat2 goldenTurn = mat2(-0.7373688, 0.6754903, -0.6754903, -0.7373688);

// A value with every NaN or infinite component replaced by 0: written to a half-float
// history, one bad texel would stay there and spread, a block on screen once upsampled.
float finite(float x) { return x >= -1e20 && x <= 1e20 ? x : 0.0; }
vec4 finite(vec4 v) { return vec4(finite(v.x), finite(v.y), finite(v.z), finite(v.w)); }
)glsl" R"glsl(// The game's own per-light lighting: shading_f's lights loop and Lighting function (docs/render-assumptions.md,
// "Per-light uniform layout"), over the lights it drew the nearby meshes with. gameLight holds, per light, A, B, C
// as the game packed them, with A turned into view space and A.w 1 for a Direct light (the game's A.w, a shadow
// term, is not used: no shadows are sampled here, so every light counts as unshadowed). gameLightUp: world +Y in
// view space (xyz), and the light count (w). Out: dif = sum of colour x w x N.L, spc = sum of colour x the GGX term
// x w, and reach = sum of the colour's luma x w, so a caller can take the lights' direction, colour and falloff
// without the game's absolute units. gloss is the game's Gloss (1 - MatSpc.w: 0 mirror-smooth, 1 rough).
uniform vec4 gameLight[18];
uniform vec4 gameLightUp;
void gameLighting(vec3 p, vec3 N, vec3 V, float gloss, out vec3 dif, out vec3 spc, out float reach) {
    dif = vec3(0.0);
    spc = vec3(0.0);
    reach = 0.0;
    float NdV = abs(dot(V, N));
    float k = (gloss + 1.0) * (gloss + 1.0) * 0.125;
    float gv = NdV / (NdV * (1.0 - k) + k);
    float a2 = gloss * gloss;
    a2 = a2 * a2;
    float d = gv / max(NdV * 4.0, 0.001);
    for (int i = 0; i < 6; ++i) {
        if (float(i) >= gameLightUp.w) break;
        vec4 A = gameLight[i * 3], B = gameLight[i * 3 + 1], C = gameLight[i * 3 + 2];
        vec3 L = A.xyz; // a Direct light: A as given, w the shadow only (1 here)
        float w = 1.0;
        if (A.w < 0.5) {
            // A point light: range falloff (1 - d B.w)^4, then the shader's factor on the direction's world y
            // from C.y, C.z, C.w, exactly as written there.
            vec3 t = A.xyz - p;
            float dist = length(t);
            L = t / max(dist, 1e-4);
            float atn = max(1.0 - dist * B.w, 0.0);
            atn = atn * atn;
            w = atn * atn;
            float y = dot(L, gameLightUp.xyz);
            float a = (y + (1.0 - y) * C.y) * C.z;
            w *= max((exp2(a) - 1.0) * C.w, 0.0);
        }
        float NdL = max(dot(N, L), 0.0);
        float NdH = max(dot(N, normalize(L + V)), 0.0);
        float b = NdH * NdH * (a2 - 1.0) + 1.0;
        b = a2 / (b * b);
        float gh = NdL / (NdL * (1.0 - k) + k);
        spc += B.rgb * b * gh * d * w;
        dif += B.rgb * w * NdL;
        reach += dot(B.rgb, vec3(0.2126, 0.7152, 0.0722)) * w;
    }
}
)glsl";

// Writes the occlusion in r (see compositeShader).
static const char* const aoShader = R"glsl(
uniform int taps;
uniform vec2 halfSize;  // this pass's (and the depth copy's) size in texels
const float radius = 50.0; // cm: wide enough to reach into corners and along wall bases

// The texel of the depth copy a point reads, at its centre. A tap's distance and the screen point it is
// placed at must be the same texel's: the distance of the nearest texel put at the tap's own point lifts it
// off a flat surface by up to half a texel's depth change, which on floors and walls seen at an angle, and
// more with distance, read as occlusion: a dark, noisy patch over the middle distance of the view.
vec2 distanceCell(vec2 p) {
    return (floor(p * halfSize) + 0.5) / halfSize;
}

// A nearby surface facing this one blocks ambient light.
float occlusion(vec3 origin, vec3 normal, vec2 p) {
    if (any(lessThan(p, vec2(0.0))) || any(greaterThan(p, vec2(1.0)))) return 0.0; // past the screen edge
    p = distanceCell(p);
    float d = distanceAt(p);
    if (d >= 5e4 || d < -origin.z - 15.0) return 0.0; // sky or foreground occluder edge
    vec3 delta = positionFrom(p, d) - origin;
    float distanceSq = dot(delta, delta);
    if (distanceSq >= radius * radius || distanceSq < 1e-4) return 0.0;
    // The bias keeps flat, tessellated floors from shading themselves.
    float facing = max(dot(normal, delta) * inversesqrt(distanceSq) - 0.2, 0.0);
    return facing * (1.0 - distanceSq / (radius * radius));
}

void main() {
    gl_FragColor = vec4(0.0);
    float raw = texture2D(depthTex, uv).r;
    if (raw >= skyDepth) return;
    vec3 p = viewPosition(uv, raw);
    vec3 n = viewNormal(uv, p);
    float footprint = min(max(radius * projection.y * 0.5 / (texel.y * -p.z), 2.0), max(2.0, 32.0 * pixelScale));
    float jitter = noise();
    float turn = jitter * 6.2831853;
    vec2 direction = vec2(cos(turn), sin(turn));
    float sum = 0.0;
    for (int i = 0; i < 16; ++i) {
        if (i >= taps) break;
        float reach = sqrt((float(i) + fract(jitter * 7.0)) / float(taps)) * footprint;
        sum += occlusion(p, n, uv + direction * reach * texel);
        direction = goldenTurn * direction;
    }
    sum *= 1.0 - smoothstep(1500.0, 3000.0, -p.z);
    gl_FragColor = vec4(clamp(2.0 * sum / float(taps), 0.0, 1.0), 0.0, 0.0, 0.0);
}
)glsl";

// At the occlusion target's size (the view's), after the occlusion pass: blends this frame's
// result with the earlier frames' at the same surface, found through the
// previous frame's camera. The noise turns every frame, so the blend averages
// away the grain of a few taps.
static const char* const resolveShader = R"glsl(
uniform sampler2D current;       // this frame's effect result
uniform sampler2D history;       // the blend up to the previous frame, filtered
uniform mat4 toPrevious;         // this frame's view space to the previous frame's
uniform vec4 previousProjection; // p0, p5, p8, p9 of the previous frame
uniform vec2 halfSize;           // effect target size in texels
uniform float historyWeight;     // share of the earlier frames; 0 without a usable history
uniform sampler2D previousDepth; // the previous frame's depth, where its history was shaded
uniform sampler2D silhouette;    // 0 where the player's body lies behind something, else 1
uniform float silhouetteOn;      // 1: the mask holds this frame's body; it replaces the capsule shape

void main() {
    vec4 now = finite(texture2D(current, uv));
    // A texel outside the range of all four edge neighbours is a stray hit on something
    // thinner than a texel (the bars of a grate): it is held to their range, or upsampled it
    // shows as a solid square. Lines (a wall base, a crease) keep their neighbours along them.
    vec4 low = vec4(1e20), high = vec4(-1e20);
    for (int i = 0; i < 4; ++i) {
        vec2 away = vec2(i < 2 ? (i == 0 ? 1.0 : -1.0) : 0.0, i < 2 ? 0.0 : (i == 2 ? 1.0 : -1.0));
        vec4 s = finite(texture2D(current, uv + away / halfSize));
        low = min(low, s);
        high = max(high, s);
    }
    now = clamp(now, low, high);
    gl_FragColor = now;
    // Held items, worn gear and objects in the mask take no occlusion from these passes. They
    // were kept out of the blend over frames (they move with the camera, so their history trails), which left
    // them this frame's raw result: a few taps whose noise turns every frame (frameOffset), so the item's
    // surface and the blood on it flickered. The held-item detail shades them itself.
    if (silhouetteOn > 0.5 && maskSlot(texture2D(silhouette, uv).g) >= 0.0) {
        gl_FragColor = vec4(0.0);
        return;
    }
    float raw = texture2D(depthTex, uv).r;
    if (raw >= skyDepth || historyWeight <= 0.0) return;
    vec4 q = toPrevious * vec4(viewPosition(uv, raw), 1.0);
    if (q.z > -1.0) return;
    vec2 before = (previousProjection.xy * q.xy / -q.z - previousProjection.zw) * 0.5 + 0.5;
    if (any(lessThan(before, vec2(0.0))) || any(greaterThan(before, vec2(1.0)))) return;
    // The camera moving explains where this surface was; something that moved
    // itself (a walking figure, a swung door) was elsewhere, so the previous
    // frame shows another distance there and its history would trail.
    float previous = viewDepth(texture2D(previousDepth, before).r);
    if (abs(previous + q.z) > 0.03 * -q.z + 3.0) return;
    // The earlier frames can hold what this one no longer shows (a wall the
    // camera moved past, something that moved): keep them within the range of
    // this frame's neighbourhood (above), so they smooth the grain and nothing else.
    // The four edge neighbours: as tight as the full 3 x 3 for this grain, at half the reads.
    gl_FragColor = clamp(mix(now, clamp(finite(texture2D(history, before)), low, high), historyWeight), 0.0, 1.0);
}
)glsl";

// Applies the occlusion. Shared by the composite and, when nothing between them reads neighbouring pixels,
// the finish pass. Contact shadows are this mod's own visual addition on top of the game's voxel-GI occlusion
// (its ambient shader); they make no claim about the game's data and darken every pixel evenly.
static const char* const surfaceShading = R"glsl(
uniform sampler2D aoHalf;   // the occlusion target (the view's size): occlusion in r
uniform vec2 halfSize;      // effect target size in texels
uniform float aoStrength;   // largest darkening, 0 when ambient occlusion is off

vec4 shadeSurfaces(vec4 c) {
    float occlusion = 0.0;
    bool needAo = aoStrength > 0.0;
    bool aoFull = abs(halfSize.x * texel.x - 1.0) < 1e-3 && abs(halfSize.y * texel.y - 1.0) < 1e-3;
    float d = needAo && !aoFull ? distanceAt(uv) : 0.0;
    if (needAo) {
        if (aoFull) {
            vec4 ao = finite(texture2D(aoHalf, uv));
            occlusion = ao.r;
        } else {
            // Edge-aware reconstruction: of the four nearest effect texels, those at this
            // pixel's depth count; across a silhouette the other side is ignored.
            vec2 at = uv * halfSize - 0.5;
            vec2 cell = floor(at), f = at - cell;
            float weights = 0.0;
            for (int i = 0; i < 4; ++i) {
                vec2 corner = vec2(mod(float(i), 2.0), floor(0.5 * float(i)));
                vec2 p = (cell + corner + 0.5) / halfSize;
                vec2 bilinear = mix(1.0 - f, f, corner);
                float depthDiff = abs(distanceAt(p) - d);
                float depthTol = 0.03 * d + 2.0;
                float w = depthDiff < depthTol * 3.0 ? bilinear.x * bilinear.y * exp(-depthDiff / depthTol) : 0.0;
                vec4 ao = texture2D(aoHalf, p);
                occlusion += ao.r * w;
                weights += w;
            }
            occlusion = weights > 1e-4 ? finite(occlusion / weights) : 0.0;
        }
    }
    if (aoStrength > 0.0) c.rgb *= 1.0 - aoStrength * occlusion; // evenly: no guess at which light is direct
    return c;
}
)glsl";

static const char* const compositeShader = R"glsl(
void main() {
    gl_FragColor = shadeSurfaces(texture2D(sceneTex, uv));
}
)glsl";

// Depth of field: the lens both of its passes share.
static const char* const dofLens = R"glsl(
uniform float maxBlur; // circle of confusion at its largest, full-resolution pixels
uniform float lens;    // view distance, cm, where the blur begins; everything nearer stays sharp

// Only real distance softens: nothing short of lens blurs, so the focused subject,
// the hands and anything in front of them stay sharp. Past it the circle grows
// gently and reaches maxBlur only far away.
float blurAt(float d) {
    float away = max(d - lens, 0.0) / max(d, 1.0);
    return maxBlur * away * away;
}
)glsl";

// Gathers the input image (see dofCompositeShader).
static const char* const dofShader = R"glsl(
uniform int taps;
uniform sampler2D silhouette;
uniform float maskOn;

// Writes the blurred colour and, in alpha, how much of it the composite takes.
void main() {
    vec4 center = texture2D(sceneTex, uv);
    float d = distanceAt(uv);
    float blur = blurAt(d);
    float turn = noise() * 6.2831853;
    vec2 direction = vec2(cos(turn), sin(turn));
    // Blur only grows with distance, so nothing in front of a sharp pixel is blurred
    // over it: a sharp pixel stays the image.
    float radius = blur;
    if (blur < 0.5 || (maskOn > 0.5 && maskSlot(texture2D(silhouette, uv).g) >= 0.0)) {
        gl_FragColor = vec4(center.rgb, 0.0);
        return;
    }
    // Gather in one pass (Gustafsson 2018): each sample counts when its own
    // blur circle covers this pixel, and a sharper surface behind this pixel
    // cannot bleed forward over it.
    vec3 sum = toLight(center.rgb);
    float count = 1.0, front = 0.0;
    // Keep sample density per blurred area: a small circle needs few samples.
    int samples = int(clamp(radius * radius * 0.5, 12.0, float(taps)));
    for (int i = 1; i < 32; ++i) {
        if (i >= samples) break;
        direction = goldenTurn * direction;
        float r = sqrt(float(i) / float(samples)) * radius;
        vec2 p = uv + direction * r * texel;
        if (maskOn > 0.5 && maskSlot(texture2D(silhouette, p).g) >= 0.0) continue;
        float sampleDistance = distanceAt(p);
        float sampleBlur = blurAt(sampleDistance);
        if (sampleDistance > d) sampleBlur = min(sampleBlur, blur * 2.0);
        float weight = smoothstep(r - 0.5, r + 0.5, sampleBlur);
        if (sampleDistance < d) front += weight;
        sum += mix(sum / count, toLight(texture2D(sceneTex, p).rgb), weight);
        count += 1.0;
    }
    float cover = max(smoothstep(0.5, 1.5, blur), clamp(2.0 * front / max(count - 1.0, 1.0), 0.0, 1.0));
    cover *= 1.0 - smoothstep(0.6, 0.9, dot(center.rgb, vec3(0.2126, 0.7152, 0.0722)));
    gl_FragColor = clamp(finite(vec4(toStored(sum / count), cover)), 0.0, 1.0);
}
)glsl";

// Full resolution: what is in focus stays the sharp image; the rest, and the soft
// edge of a blurred object in front of it, takes the filtered blur result.
static const char* const dofCompositeShader = R"glsl(
uniform sampler2D dofHalf; // the blur result (the view's size), filtered

void main() {
    vec4 c = texture2D(sceneTex, uv);
    float d = distanceAt(uv);
    if (blurAt(d) <= 0.2) {
        gl_FragColor = c;
        return;
    }
    vec4 blurred = texture2D(dofHalf, uv); // alpha: how much of the blur this pixel takes
    gl_FragColor = blurred.a <= 0.0 ? c : vec4(mix(c.rgb, blurred.rgb, blurred.a), c.a);
}
)glsl";

// Eye adaptation meter: 32 x 18 cells, each the mean log brightness of 16
// samples across its part of the native image (see collectMeter).
static const char* const meterShader = R"glsl(
uniform vec2 cells; // meter size in cells

void main() {
    float sum = 0.0;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            vec3 c = toLight(texture2D(sceneTex, uv + (vec2(float(x), float(y)) - 1.5) / (4.0 * cells)).rgb);
            sum += log2(clamp(dot(c, vec3(0.2126, 0.7152, 0.0722)), 1e-4, 0.5));
        }
    gl_FragColor = vec4(sum / 16.0);
}
)glsl";

// The last pass: eye adaptation, edge smoothing, the third-person ghost and
// the helmet rim, each switched by its own uniform.
static const char* const finishShader = R"glsl(
uniform float smoothEdges; // 0..1: how far to smooth jagged edges
uniform float sharpen;     // 0..1: restore the detail Supersample's averaging softens
uniform float surfacesOn;  // 1: the composite folded in here (shadeSurfaces) instead of its own pass
uniform float dofOn;       // 1: depth of field mixed in here (dofHalf alpha: how much blur) instead of its own pass
uniform sampler2D dofHalf;
uniform float visor;       // darkening at the helmet rim, 0..1; below 0, the helmet itself is hidden
uniform vec4 ghostA;       // view-space capsule end at the eye; w: radius, 0 when off
uniform vec4 ghostB;       // view-space capsule end at the feet; w: the ghost's strength, 1 for the old on
uniform sampler2D silhouette; // 0 where the player's body lies behind something, else 1
uniform float silhouetteOn;   // 1: the mask holds this frame's body; it replaces the capsule shape
uniform float maskOn;         // 1: the mask is bound this frame; 0: its unit holds some other texture, never read as a mask
uniform vec4 condition;    // x: how hurt, y: off balance (already pulsing, fp::windedPulse), z: damage flash, 0..1
uniform float exposure;    // eye adaptation: 1 as the game drew it, below 1 just after darkness falls
uniform vec4 heldDetail;   // x: strength, 0 when off; y: 1 when woundProgram encoded touch in sceneTex.a inside woundRect
uniform vec4 woundRect;    // screen box (uv min xy, max zw) written by woundProgram this frame
// Per held item or body part (a row each, 40 rows of 16 texels): texels 0-2 the rows taking view
// space to its own space (cm); 3 the view-space direction to the game lights near it, w how sure;
// 4 their colour (rgb, brightest 1) and the item's strength (a, 0 off); 5-8 blood spots in its
// own space, w the amount (fraction) plus wetness in hundredths; 9 its wear and dirt (0..1), how many
// blood spots it carries (z), and whether wear and dirt were read (w); 10 what it is (x: 0 held,
// 1 worn, 2 a loose item or placed object).
uniform sampler2D heldData;
// levelRow0..2: view space to world space (world = rows . (p, 1)).
uniform vec4 levelRow0;
uniform vec4 levelRow1;
uniform vec4 levelRow2;
uniform float woundDebug;
uniform sampler3D heldNoise; // tiling smooth noise, 16 units a tile (held-item surfaces)
uniform vec4 worldUp;      // world +Y in view space; w unused

float lumaAt(vec2 p) {
    return dot(texture2D(sceneTex, p).rgb, vec3(0.299, 0.587, 0.114));
}

// Luma contrast finds an edge; a short walk along it finds where the stair
// step ends, and the pixel blends toward its neighbour across the edge by how
// far it sits along that step. The scene copy is linearly filtered, so a
// fractional offset blends.
vec3 smoothed(vec3 c) {
    float m = dot(c, vec3(0.299, 0.587, 0.114));
    float n = lumaAt(uv + vec2(0.0, texel.y)), s = lumaAt(uv - vec2(0.0, texel.y));
    float e = lumaAt(uv + vec2(texel.x, 0.0)), w = lumaAt(uv - vec2(texel.x, 0.0));
    float lo = min(m, min(min(n, s), min(e, w))), hi = max(m, max(max(n, s), max(e, w)));
    float range = hi - lo;
    // Dark dungeons need a low floor; relative contrast keeps bright areas calm.
    if (range < max(0.03, hi * 0.125)) return c;
    float ne = lumaAt(uv + texel), sw = lumaAt(uv - texel);
    float nw = lumaAt(uv + vec2(-texel.x, texel.y)), se = lumaAt(uv + vec2(texel.x, -texel.y));
    float vertical = abs(n + s - 2.0 * m) * 2.0 + abs(ne + se - 2.0 * e) + abs(nw + sw - 2.0 * w);
    float horizontal = abs(e + w - 2.0 * m) * 2.0 + abs(ne + nw - 2.0 * n) + abs(se + sw - 2.0 * s);
    bool edgeIsHorizontal = vertical >= horizontal;
    float side1 = edgeIsHorizontal ? s : w, side2 = edgeIsHorizontal ? n : e;
    float gradient1 = abs(side1 - m), gradient2 = abs(side2 - m);
    vec2 across = edgeIsHorizontal ? vec2(0.0, texel.y) : vec2(texel.x, 0.0);
    vec2 along = edgeIsHorizontal ? vec2(texel.x, 0.0) : vec2(0.0, texel.y);
    float other = gradient1 >= gradient2 ? side1 : side2;
    if (gradient1 >= gradient2) across = -across;
    float edgeLuma = 0.5 * (m + other);
    float scale = 0.25 * max(gradient1, gradient2);
    vec2 start = uv + 0.5 * across;
    vec2 p1 = start - along, p2 = start + along;
    float d1 = 0.0, d2 = 0.0;
    bool done1 = false, done2 = false;
    const float steps[8] = float[8](1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 4.0, 8.0);
    for (int i = 0; i < 8; ++i) {
        if (!done1) d1 = lumaAt(p1) - edgeLuma;
        if (!done2) d2 = lumaAt(p2) - edgeLuma;
        done1 = done1 || abs(d1) >= scale;
        done2 = done2 || abs(d2) >= scale;
        if (done1 && done2) break;
        if (!done1) p1 -= along * steps[i];
        if (!done2) p2 += along * steps[i];
    }
    float to1 = edgeIsHorizontal ? uv.x - p1.x : uv.y - p1.y;
    float to2 = edgeIsHorizontal ? p2.x - uv.x : p2.y - uv.y;
    bool nearer1 = to1 < to2;
    // Only the end whose luma moves the same way as this pixel bounds its step.
    bool correct = ((nearer1 ? d1 : d2) < 0.0) != (m < edgeLuma);
    float offset = correct ? 0.5 - min(to1, to2) / (to1 + to2) : 0.0;
    // Sub-pixel aliasing (thin lines, specks) by the local average contrast.
    float average = (2.0 * (n + s + e + w) + ne + nw + se + sw) / 12.0;
    float sub = clamp(abs(average - m) / range, 0.0, 1.0);
    sub = (-2.0 * sub + 3.0) * sub * sub;
    offset = max(offset, sub * sub * 0.75);
    return texture2D(sceneTex, uv + offset * across).rgb;
}

// Contrast-adaptive sharpening (after AMD's FidelityFX CAS): each pixel moves
// away from its four neighbours by less where they already span a wide range,
// so edges do not ring and flat areas gain no noise.
vec3 sharpened(vec3 c) {
    vec3 n = texture2D(sceneTex, uv + vec2(0.0, texel.y)).rgb, s = texture2D(sceneTex, uv - vec2(0.0, texel.y)).rgb;
    vec3 e = texture2D(sceneTex, uv + vec2(texel.x, 0.0)).rgb, w = texture2D(sceneTex, uv - vec2(texel.x, 0.0)).rgb;
    vec3 lo = min(c, min(min(n, s), min(e, w))), hi = max(c, max(max(n, s), max(e, w)));
    vec3 amount = sqrt(clamp(min(lo, 1.0 - hi) / max(hi, vec3(1e-4)), 0.0, 1.0));
    vec3 weight = amount * (-1.0 / mix(8.0, 5.0, sharpen));
    vec3 res = (c + (n + s + e + w) * weight) / (1.0 + 4.0 * weight);
    return clamp(res, lo, hi);
}

// Distance along a camera ray (from the view origin) to a capsule, or -1.
float capsuleHit(vec3 ray, vec3 a, vec3 b, float r) {
    vec3 ba = b - a, oa = -a;
    float baba = dot(ba, ba), bard = dot(ba, ray), baoa = dot(ba, oa);
    float rdoa = dot(ray, oa), oaoa = dot(oa, oa);
    float qa = baba - bard * bard, qb = baba * rdoa - baoa * bard, qc = baba * oaoa - baoa * baoa - r * r * baba;
    float h = qb * qb - qa * qc;
    if (h < 0.0) return -1.0;
    float t = (-qb - sqrt(h)) / qa;
    float y = baoa + t * bard;
    if (y > 0.0 && y < baba) return t;
    vec3 oc = y <= 0.0 ? oa : -b;
    qb = dot(ray, oc);
    qc = dot(oc, oc) - r * r;
    h = qb * qb - qc;
    return h > 0.0 ? -qb - sqrt(h) : -1.0;
}

)glsl" R"glsl(// Held items, re-surfaced by material. The mask replay tags each held part with
// the material its own game texture shows (steel, wood, leather, other); the
// texture itself is smoothed down to a tint and the light on it, and the surface
// is painted again from noise in the item's own space (z along its length), so
// the pattern stays on the item. It only ever scales the light already there:
// an unlit blade stays dark.
// Smooth noise with one feature per unit, from a tiling 3D texture (16 units a tile)
// baked once: one filtered fetch instead of eight hashes, and its mip levels fade
// detail finer than a pixel to its average, so nothing shimmers at a distance.
float solidNoise(vec3 p) {
    return texture3D(heldNoise, p * 0.0625).r;
}

// A drawn (not noise) feature of this wavelength (cm) shows once a pixel is well
// below it, so distant items do not shimmer.
float resolved(float wavelength, float footprint) {
    return clamp(wavelength / footprint * 0.5 - 0.5, 0.0, 1.0);
}

vec4 heldDatum(float slot, float i) {
    return texture2D(heldData, vec2((i + 0.5) / 16.0, (slot + 0.5) / 40.0));
}

// The held item or body part at p, from the mask's G (maskSlot); -1 for none.
float heldSlotAt(vec2 p) {
    return maskSlot(texture2D(silhouette, p).g);
}

float sameItem(vec2 p, float slot) {
    return abs(heldSlotAt(p) - slot) < 0.5 ? 1.0 : 0.0;
}

float saturationOf(vec3 c) {
    float hi = max(c.r, max(c.g, c.b));
    return hi > 1e-4 ? (hi - min(c.r, min(c.g, c.b))) / hi : 0.0;
}

float woundTouchAt(vec2 p, float a) {
    if (heldDetail.y < 0.5) return 0.0;
    if (p.x < woundRect.x || p.y < woundRect.y || p.x > woundRect.z || p.y > woundRect.w) return 0.0;
    return clamp((1.0 - a) / 0.90, 0.0, 1.0);
}

// The item's smoothed colour around uv, from same-item taps only: the texture's
// tint and the light on it, without its blurry detail. Linear values.
vec3 itemAverage(vec2 radius, float slot, float taps) {
    vec4 c0 = texture2D(sceneTex, uv);
    float clean0 = 1.0 - 0.92 * woundTouchAt(uv, c0.a);
    vec3 sum = toLight(c0.rgb) * clean0;
    float weight = clean0;
    vec2 direction = vec2(0.0, 1.0);
    for (int i = 0; i < 6; ++i) {
        if (float(i) >= taps) break;
        vec2 p = uv + direction * radius * sqrt((float(i) + 0.5) / taps);
        vec4 cp = texture2D(sceneTex, p);
        float w = sameItem(p, slot) * (1.0 - 0.92 * woundTouchAt(p, cp.a));
        sum += w * toLight(cp.rgb);
        weight += w;
        direction = goldenTurn * direction;
    }
    return weight > 1e-3 ? sum / weight : toLight(c0.rgb);
}

// Steel: 40:1 lengthwise satin grind along q.z (the weapon's +Y blade axis), subtle 3 cm hand-forged fuller
// waves, and rare combat scratches—clearly visible brushed metallic grain with zero isotropic gravel pebbles.
float steelHeight(vec3 q, float footprint, float pitNoise, out float brush) {
    // The noise has one feature a unit, so its lines are 2/13 cm (1.5 mm) and 2/26 cm (0.8 mm) apart across the blade.
    // They are drawn only when a pixel is smaller than that. They were let in at 4.8 mm and 2.4 mm a pixel, three times
    // too soon, and lines finer than a pixel made a moire weave across a blade held at arm's length.
    float grainW = resolved(0.15, footprint);
    float fineW = resolved(0.075, footprint);
    float satin = (solidNoise(vec3(q.x * 13.0, q.y * 13.0, q.z * 0.30)) - 0.5) * 2.8 * grainW;
    float fineSatin = (solidNoise(vec3(q.x * 26.0, q.y * 26.0, q.z * 0.55) + 7.0) - 0.5) * 2.2 * fineW;
    float fullerWave = (solidNoise(vec3(q.x * 0.65, q.y * 0.65, q.z * 0.22) + 3.1) - 0.5) * 1.4 * resolved(1.2, footprint);
    brush = clamp(0.62 * satin + 0.38 * fineSatin, -0.65, 0.65);
    float scratch = smoothstep(0.76, 0.90, solidNoise(vec3((q.x + q.z * 0.14) * 5.2, q.y * 5.2, q.z * 0.20) + 19.0)) * grainW;
    float pit = smoothstep(0.82, 0.93, pitNoise) * resolved(0.8, footprint);
    return 0.58 * brush + 0.35 * fullerWave - 0.58 * scratch - 0.28 * pit;
}

// Wood: growth rings round the length, fibres along it.
float woodHeight(vec3 q, float footprint, out float grain) {
    float warp = solidNoise(vec3(q.x * 0.8, q.y * 0.8, q.z * 0.12)) * 2.5;
    float rings = 0.5 + 0.5 * sin((length(q.xy) * 9.0 + warp) * 3.1415927);
    float fibre = solidNoise(vec3(q.x * 12.0, q.y * 12.0, q.z * 0.5));
    grain = mix(0.5, rings, resolved(0.35, footprint)) * 0.7 + fibre * 0.3;
    return grain - 0.5;
}

// Leather: a wrap in spiral bands with grooves between, a pebbled grain on top.
float leatherHeight(vec3 q, float footprint, out float groove) {
    float turn = atan(q.y, q.x) / 6.2831853 + q.z / 1.4;
    groove = smoothstep(0.42, 0.5, abs(fract(turn) - 0.5)) * resolved(0.5, footprint);
    float pebble = solidNoise(q * 6.0);
    return 0.5 * pebble - groove;
}

// Cloth: organic 3D woven fibres from trilinear solidNoise (no Cartesian sin(x)*sin(z) checkerboard);
// diamond quilting seams apply only to padded gambeson (padded == true, material ids 5-6).
float clothHeight(vec3 q, bool padded, float footprint, out float seam) {
    seam = 0.0;
    float puff = 0.0;
    if (padded) {
        vec2 d = vec2(q.x + q.y + q.z * 0.7, q.x - q.y + q.z * 0.7) / 6.0;
        vec2 cell = abs(fract(d) - 0.5);
        seam = (1.0 - smoothstep(0.0, 0.06, min(cell.x, cell.y))) * resolved(1.0, footprint);
        puff = (1.0 - 4.0 * cell.x * cell.x) * (1.0 - 4.0 * cell.y * cell.y) * 0.6 * resolved(1.5, footprint);
    }
    float warp = (solidNoise(vec3(q.x * 8.5, q.y * 2.4, q.z * 8.5)) - 0.5) * 0.45;
    float weft = (solidNoise(vec3(q.x * 2.4, q.y * 8.5, q.z * 2.4) + 11.0) - 0.5) * 0.45;
    return (warp + weft) * resolved(0.35, footprint) + (solidNoise(q * 3.2 + 5.0) - 0.5) * 0.35 + puff - seam;
}

// Mail: rows of rings 9 mm apart, each row offset by half a ring, laid on the face
// the surface turns toward most (in its own space); gaps between rings are dark.
float mailHeight(vec3 q, vec3 facing, float footprint, out float ring) {
    vec3 a = abs(facing);
    vec2 s = a.x > a.y && a.x > a.z ? q.yz : a.y > a.z ? q.xz : q.xy;
    s /= 0.9;
    s.x += 0.5 * mod(floor(s.y), 2.0);
    float r = length(fract(s) - 0.5);
    ring = mix(0.55, 1.0 - smoothstep(0.07, 0.13, abs(r - 0.33)), resolved(0.9, footprint));
    return ring - 0.5;
}

)glsl" R"glsl(// code: the part's material from its texture, 0 unknown, 1 steel, 2 wood, 3 leather, 4 other, 5 mail.
// rowX..rowZ: the rows taking view space to the item's own space.
// The game's procedural material id at a held pixel (the mask's A, material_ids.inl; ids from 0x1EAEE0's jump
// table, docs/render-assumptions.md) as one of our looks: 0 steel, 1 wood, 2 leather, 3 cloth, 4 mail, 5 paint;
// -1 for none (255), the base (0) and the two with no look of ours (23 gemstone, 24 resin).
float lookOf(float id) {
    if (id < 0.5 || id > 25.5) return -1.0;
    if (id < 4.5) return 3.0;   // 1-4 cloth: basic, fine, silk, velvet (unquilted weave)
    if (id < 6.5) return 3.5;   // 5-6 padded cloth (quilted diamonds)
    if (id < 10.5) return 2.0;  // 7-10 leather, suede
    if (id < 11.5) return 4.0;  // 11 steel chain
    if (id < 13.5) return 0.0;  // 12 steel, 13 plate
    if (id < 14.5) return 5.0;  // 14 painted steel
    if (id < 16.5) return 0.0;  // 15 plate, 16 blade
    if (id < 18.5) return 1.0;  // 17-18 wood
    if (id < 22.5) return 0.0;  // 19 iron, 20-21 copper, 22 wired grip
    if (id < 24.5) return -1.0; // 23 gemstone, 24 resin
    return 5.0;                 // 25 painted planks
}

vec3 heldSurface(vec3 color, vec4 rowX, vec4 rowY, vec4 rowZ, float slot, float kind, float strength, vec4 lightInfo, vec3 lightTint,
                 float maskEdge, float woundTouch) {
    float raw = texture2D(depthTex, uv).r;
    if (raw >= skyDepth) return color;
    vec3 p = viewPosition(uv, raw);
    float range = -p.z;
    float itemDepth = heldDatum(slot, 10.0).y;
    // Within the item's own reach of its origin's depth (as q below): long polearms, greatswords and doors run up to ~2.6 m.
    if (itemDepth > 0.0 && abs(range - itemDepth) > 260.0) return color;
    vec3 q = vec3(dot(rowX, vec4(p, 1.0)), dot(rowY, vec4(p, 1.0)), dot(rowZ, vec4(p, 1.0)));
    if (dot(q, q) > 260.0 * 260.0) return color;
    float footprint = 2.0 * range * texel.y / projection.y; // cm a pixel spans here
    // Distance tiers, by how much surface one pixel covers: the detail fades out between 0.6 and
    // 1 cm a pixel (about 4 to 7 m at 1080p), where its finest features were already gone.
    float reach = 1.0 - smoothstep(0.6, 1.0, footprint);
    if (reach <= 0.0) return color;
    strength *= reach;
    bool closeUp = footprint < 0.25; // within about 2 m: the full treatment
    // Up close the normal from four depth taps (no bending at outlines); further out the
    // quad's own derivatives, which cost nothing.
    vec3 n = closeUp ? viewNormal(uv, p) : normalize(cross(dFdx(p), dFdy(p)));
    if (dot(n, p) > 0.0) n = -n;
    float pixelsPerCm = 1.0 / max(footprint, 1e-3);
    // One fetch, four independent noises at a 6 mm grain, shared by the pits, wear, dirt, paint
    // chips, grind lines and blood rims below instead of a fetch each.
    vec4 shared = texture3D(heldNoise, (q * 1.6 + 31.0) * 0.0625);
    float slotKind = heldDatum(slot, 10.0).x;
    // Exanima held weapon meshes run their shaft/blade length along +Y (width X, flat face normal Z);
    // remap held-weapon local coordinates so itemQ.z is always the lengthwise weapon axis.
    vec3 itemQ = slotKind < 0.5 ? vec3(q.x, q.z, q.y) : q;
    // The tint and light: 0.6 cm around, at least 2 pixels.
    vec3 light = toLight(color);
    vec3 base = slotKind < 0.5 ? light : itemAverage(texel * clamp(0.6 * pixelsPerCm, 2.0, 10.0), slot, closeUp ? 4.0 : 3.0);
    // kind: the look of the game's own material at this texel (lookOf), never this spot's colour.
    float albedo = 1.0, h = 0.0, shine = 0.0, sharpness = 8.0, metal = 0.0, painted = 0.0, paintGrain = 0.5;
    if (kind < 0.5) {
        float brush;
        h = steelHeight(itemQ, footprint, shared.r, brush);
        albedo = 0.95 + 0.28 * brush;
        shine = 1.55;
        sharpness = 52.0;
        metal = 1.0;
    } else if (kind < 1.5) {
        float grain;
        vec3 wq = itemQ;
        if (slotKind > 1.5) {
            // A door's, chest's or table's planks: the grain runs along whichever of its own axes
            // lies in the surface and points most nearly up, else across its width.
            vec3 nl = normalize(vec3(dot(rowX.xyz, n), dot(rowY.xyz, n), dot(rowZ.xyz, n)));
            vec3 ul = normalize(vec3(dot(rowX.xyz, worldUp.xyz), dot(rowY.xyz, worldUp.xyz), dot(rowZ.xyz, worldUp.xyz)));
            vec3 score = abs(ul) * (1.0 - abs(nl)) + vec3(0.01, 0.0, 0.0);
            wq = score.x > score.y && score.x > score.z ? q.yzx : score.y > score.z ? q.zxy : q;
        }
        h = woodHeight(wq, footprint, grain);
        albedo = 0.7 + 0.6 * grain;
        shine = 0.25;
        sharpness = 12.0;
    } else if (kind < 2.5) {
        float groove;
        h = leatherHeight(itemQ, footprint, groove);
        albedo = (0.95 + 0.25 * h) * (1.0 - 0.45 * groove);
        shine = 0.35;
        sharpness = 16.0;
    } else if (kind > 3.5 && kind < 4.5) {
        float ring;
        h = mailHeight(q, vec3(dot(rowX.xyz, n), dot(rowY.xyz, n), dot(rowZ.xyz, n)), footprint, ring);
        albedo = 0.35 + 0.75 * ring;
        shine = 1.2;
        sharpness = 30.0;
        metal = 1.0;
    } else if (kind > 4.5) {
        // The game's painted materials (painted steel, painted planks): paint brushed on.
        float strokes = solidNoise(vec3(itemQ.x * 1.5, itemQ.y * 6.0, itemQ.z * 1.5) + 53.0);
        h = 0.3 * woodHeight(itemQ, footprint, paintGrain) + 0.2 * (strokes - 0.5);
        albedo = 0.92 + 0.16 * strokes;
        shine = 0.3;
        sharpness = 20.0;
        painted = 1.0;
    } else {
        float seam;
        h = clothHeight(q, kind > 3.25, footprint, seam);
        albedo = (0.92 + 0.18 * h) * (1.0 - 0.35 * seam);
        shine = 0.08;
    }
    // Detect crimson blood stain or sharp wound/splinter/burr contrast already in `color` (from native weapon blood
    // or woundProgram) so heldSurface never blurs or washes out wounds, wood splinters, steel burrs, or blood smears.
    float nativeBlood = clamp((light.r - 0.53 * (light.g + light.b)) / max(light.r, 6e-3), 0.0, 1.0);
    float bloodCoat = smoothstep(0.16, 0.56, nativeBlood);
    float lightLuma = dot(light, vec3(0.2126, 0.7152, 0.0722));
    float baseLuma = max(dot(base, vec3(0.2126, 0.7152, 0.0722)), 1e-4);
    float dmgRatio = lightLuma / baseLuma;
    float woundKeep = slotKind >= 0.5 ? max(smoothstep(0.32, 0.62, 1.0 - dmgRatio), smoothstep(1.22, 1.48, dmgRatio))
                                      : 0.0;
    float markKeep = max(woundTouch, bloodCoat * 0.65);
    albedo = mix(albedo, 1.0, 0.72 * markKeep);
    h *= (metal > 0.5 ? mix(0.21, 0.08, bloodCoat) : 0.22) * (1.0 - 0.85 * woundTouch);
    vec3 dpx = dFdx(p), dpy = dFdy(p);
    vec3 r1 = cross(dpy, n), r2 = cross(n, dpx);
    float det = dot(dpx, r1);
    vec3 slope = sign(det) * (dFdx(h) * r1 + dFdy(h) * r2);
    vec3 bumped = abs(det) > 1e-6 && maskEdge < 0.25 ? normalize(abs(det) * n - slope) : n;
    if (dot(bumped, n) < 0.3) bumped = n; // a quad straddling the item's outline
    // Crisp directional + viewer-headlamp key with wrap floor so steel brushing pops clearly at every camera pitch/yaw.
    vec3 view = normalize(-p);
    vec3 defaultKey = normalize(worldUp.xyz * 0.65 + view * 0.72);
    vec3 lightDir = normalize(mix(defaultKey, lightInfo.xyz, lightInfo.w));
    vec3 halfway = normalize(lightDir + view);
    float before = 0.36 + 0.64 * (0.28 + 0.72 * max(dot(n, lightDir), 0.0));
    float after = 0.36 + 0.64 * (0.28 + 0.72 * max(dot(bumped, lightDir), 0.0));
    float shade = clamp(after / max(before, 0.2), 0.62, 1.48);
    // Where the normal turns within a pixel a tight highlight would flicker between
    // pixels; widen it there (the variance the pixel's footprint covers).
    vec3 turnRate = fwidth(bumped);
    sharpness /= 1.0 + sharpness * 0.5 * dot(turnRate, turnRate);
    float spec;
    if (metal > 0.5) {
        // Brushed steel: anisotropic highlight across the lengthwise brushing, sustained on both blade flats.
        vec3 along = normalize(slotKind < 0.5 ? rowY.xyz : rowZ.xyz);
        float th = dot(along, halfway);
        float keyFacing = 0.32 + 0.68 * max(dot(bumped, lightDir), 0.0);
        spec = 0.52 * pow(sqrt(max(1.0 - th * th, 0.0)), sharpness * 0.75) * keyFacing +
               0.42 * pow(max(dot(bumped, halfway), 0.0), sharpness * 2.5);
        shine *= 1.0 - 0.45 * bloodCoat;
    } else {
        spec = pow(max(dot(bumped, halfway), 0.0), sharpness);
    }
    // Steel mirrors its surroundings softly without harsh pitch darkening.
    float mirror = metal > 0.5 ? mix(0.80, 1.24, smoothstep(-0.45, 0.7, dot(reflect(-view, bumped), worldUp.xyz))) : 1.0;
    mirror = mix(mirror, 1.0, 0.6 * bloodCoat);
    // Worn bevels: smooth distance fade instead of a boolean closeUp pop.
    float closeFade = resolved(0.32, footprint);
    float convex = dot(dFdx(n), dFdx(p)) + dot(dFdy(n), dFdy(p)) > 0.0 ? 1.0 : 0.0;
    float edge = maskEdge < 0.25 ? smoothstep(0.12, 0.5, length(fwidth(n))) * convex * closeFade * (1.0 - 0.7 * bloodCoat) : 0.0;
    // The texture's own darker blotches stay as grime and wear, faintly.
    float grime = clamp(1.0 + 0.6 * (dot(light, vec3(0.2126, 0.7152, 0.0722)) / max(dot(base, vec3(0.2126, 0.7152, 0.0722)), 1e-4) - 1.0), 0.6, 1.2);
    float luma = dot(base, vec3(0.2126, 0.7152, 0.0722));
    vec3 tint = metal > 0.5 ? mix(vec3(luma), base, mix(0.62, 1.0, smoothstep(0.04, 0.28, nativeBlood))) : base;
    if (painted > 0.5) {
        // Chipped paint: bare wood shows in patches and along worn edges.
        float chip = clamp(smoothstep(0.66, 0.78, shared.r) + 0.8 * edge, 0.0, 1.0);
        tint = mix(tint, luma * vec3(1.3, 0.85, 0.5) * (0.7 + 0.6 * paintGrain), chip);
        edge *= 0.3; // the wood under worn paint does not shine
    }
)glsl" R"glsl(    // Condition: a worn item is scratched, pitted and dull (steel rusts in its pits, leather
    // and wood scuff pale); a dirty one is darker in its hollows and duller. Unread: a little of both.
    vec4 condition = heldDatum(slot, 9.0);
    // Unread: a little of both, more for world objects (old doors and chests, iron fittings rusting).
    float wear = condition.w > 0.5 ? condition.x : slotKind > 1.5 ? 0.55 : 0.2;
    float dirt = condition.w > 0.5 ? condition.y : slotKind > 1.5 ? 0.4 : 0.2;
    float blotch = shared.g;
    if (metal > 0.5) {
        float rust = smoothstep(0.75 - 0.35 * wear, 0.95 - 0.3 * wear, blotch) * smoothstep(0.35, 0.8, wear);
        tint = mix(tint, luma * vec3(1.35, 0.7, 0.4), rust * 0.75);
        albedo *= 1.0 - 0.25 * wear * smoothstep(0.55, 0.8, shared.a);
        shine *= 1.0 - 0.55 * wear - 0.4 * rust;
        mirror = mix(mirror, 1.0, 0.5 * wear);
        edge *= 1.0 + wear;
    } else {
        float scuff = smoothstep(0.7 - 0.3 * wear, 0.9, blotch) * wear;
        tint = mix(tint, mix(tint, vec3(luma) * 1.4, 0.6), scuff);
    }
    float hollow = 1.0 - smoothstep(0.35, 0.65, shared.b);
    tint *= 1.0 - 0.4 * dirt * hollow;
    shine *= 1.0 - 0.5 * dirt;
    float honed = 0.0;
    if (metal > 0.5 && slotKind < 0.5) { // held blades only: worn plate and fittings have no cutting edge
        // A sharpened edge: a thin strip along the item's outline, 3.5 mm (at least a pixel
        // and a half) wide, ground bright, with fine grind lines running across the blade's length.
        float honedW = resolved(0.30, footprint);
        if (honedW > 0.001) {
            float reach = clamp(0.35 * pixelsPerCm, 1.5, 6.0);
            float outside = 0.0;
            vec2 direction = vec2(1.0, 0.0);
            for (int i = 0; i < 6; ++i) {
                outside += 1.0 - sameItem(uv + direction * texel * reach, slot);
                direction = goldenTurn * direction;
            }
            honed = smoothstep(0.5, 2.0, outside) * honedW;
            honed *= 1.0 - wear * smoothstep(0.6, 0.75, shared.g);
            float grind = 0.5 + 0.5 * sin(itemQ.z * 55.0 + itemQ.x * 18.0 + shared.a * 4.0);
            tint = mix(tint, tint * (1.14 + 0.10 * mix(1.0, grind, resolved(0.12, footprint))), honed);
        }
    }
)glsl" R"glsl(    // (Off: no spots are uploaded, the game draws its own weapon blood; see heldMaskPoses' blood rows.)
    // Blood from its hits, laid where a blade carries it: a thin film along the cutting edge that drew it,
    // dragged across the flat in streaks by the cut, beaded on the edge itself while wet, and run along the
    // steel towards the grip. All of it in the blade's own frame, so none of it moves with the view. It is a liquid layer over the metal (see the end of this
    // function), so it is shaped here and coloured, lit and made glossy there.
    float cover = 0.0, wet = 0.0, thick = 0.0;
    if (condition.z > 0.5) {
        // Blade or not from the game's own material at this texel: the id the held-item replay writes into the mask's
        // alpha (material_ids.inl, the factory's ids 1-25; 255 none). Steel, iron and copper (11-16, 19-21) take the
        // edge film, beads and runs; anything else (wood, leather, the wired grip 22, unknown) the soaked blot.
        float texelId = floor(texture2D(silhouette, uv).a * 255.0 + 0.5);
        bool blade = (texelId > 10.5 && texelId < 16.5) || (texelId > 18.5 && texelId < 21.5);
        for (int k = 0; k < 4; ++k) {
            if (float(k) >= condition.z) break; // condition.z: how many spots this item carries
            vec4 spot = heldDatum(slot, 5.0 + float(k));
            if (spot.w <= 0.0) continue;
            float amount = fract(spot.w), wetness = floor(spot.w) * 0.01;
            float seed = fract(dot(spot.xyz, vec3(0.131, 0.217, 0.073))) * 40.0;
            vec3 d = q - spot.xyz;
            float here, bead = 0.0, run = 0.0;
            if (blade) {
                // The edge that bit, in the blade's own frame (z along its length, the centre line at x = y = 0):
                // the side the hit lay off the centre line, about as far out as it lay. All in item space, so
                // it stays put however the blade is seen; a hit on the centre line films the whole width.
                float off = length(spot.xy);
                vec2 e = off > 0.4 ? spot.xy / off : vec2(1.0, 0.0);
                float edgeAt = clamp(off, 1.2, 4.0);
                float u = dot(q.xy, e);
                float edgeNear = off > 0.4 ? smoothstep(edgeAt - 2.2, edgeAt - 0.6, u) : 0.8;
                // Along the length: a ragged span either side of where it bit, longer for a heavier wound.
                float span = 2.5 + 8.0 * amount;
                float ragged = (solidNoise(vec3(u * 0.7, q.z * 0.9, seed)) - 0.5) * 3.0;
                float along = 1.0 - smoothstep(span * 0.55, span, abs(d.z) + ragged);
                // Streaks the cut dragged from the edge across the flat, leaning along the blade.
                float streak = solidNoise(vec3((q.z - 0.55 * u) * 2.4, (u + 0.55 * q.z) * 0.3, seed + 7.0));
                float tail = smoothstep(0.42, 0.72, streak) * (0.4 + 0.6 * amount);
                here = along * max(edgeNear, tail) * (0.55 + 0.45 * amount);
                // Beads strung along the edge while wet: round drops a few mm across.
                float cell = q.z * 1.3 + seed;
                float bf = fract(cell) - 0.5;
                bead = (1.0 - smoothstep(0.12, 0.3, abs(bf))) * step(0.45, fract(sin(floor(cell) * 12.9898 + seed) * 43758.5453)) *
                       smoothstep(0.7, 0.95, edgeNear) * along * wetness;
                // Runs: two thin rivulets leaving the smear along the blade towards the grip, where blood on a
                // raised blade goes, each ending in a fatter bead. Laid in the blade's own frame, so they stay put
                // as it swings; they reach their length in the first seconds and dry where they stopped.
                float grow = 1.0 - smoothstep(0.9, 1.0, wetness);
                float t = -d.z;
                for (int r = 0; r < 2; ++r) {
                    float fr = float(r);
                    float from = edgeAt - 0.5 - 1.6 * fract(sin(seed * 3.1 + fr * 7.7) * 43758.5453);
                    float len = (1.5 + 7.0 * amount) * grow * (0.6 + 0.4 * fract(sin(seed + fr * 3.3) * 9631.17));
                    float tip = smoothstep(len * 0.75, len, t);
                    float width = 0.12 + 0.1 * tip;
                    float line = 1.0 - smoothstep(width * 0.5, width, abs(u - from - 0.15 * sin(t * 0.8 + fr)));
                    run = max(run, line * step(0.0, t) * (1.0 - smoothstep(len * 0.9, len, t)) * (1.0 + 0.6 * tip));
                }
            } else {
                // A haft, a grip, a shield: a blot soaked into the surface, ragged at the rim.
                float spread = length(vec3(d.x, d.y, d.z * 0.35)) + (shared.b - 0.5) * 1.6;
                float radius = 1.2 + 3.0 * amount;
                here = (1.0 - smoothstep(radius * 0.4, radius, spread)) * (0.55 + 0.45 * amount);
            }
            cover = max(cover, max(here, max(bead, min(run, 1.0))));
            wet = max(wet, max(here, max(bead, run)) * wetness);
            thick = max(thick, here * (0.3 + 0.5 * amount) + 0.9 * bead + 0.7 * run);
        }
        // Drying, the film shrinks and cracks into a flaking crust.
        float dry = 1.0 - clamp(wet / max(cover, 1e-3), 0.0, 1.0);
        thick *= mix(1.0, 0.55 + 0.9 * smoothstep(0.3, 0.7, shared.a), dry);
        // Under it the steel's own fine shine and its honed strip are hidden.
        shine *= 1.0 - 0.85 * smoothstep(0.1, 0.5, cover);
        honed *= 1.0 - smoothstep(0.05, 0.4, cover);
    }
    if (slotKind > 1.5 && metal < 0.5) {
        // Where hands go: an object's edges and tops are worn smooth, a little lighter, softly polished.
        float handled = max(edge, smoothstep(0.75, 0.95, dot(n, worldUp.xyz)) * 0.5);
        tint = mix(tint, tint * 1.18, handled * 0.6);
        shine += 0.5 * handled;
    }
    vec3 surface = tint * albedo * shade * mirror * grime;
    // Highlights take the lights' colour (a torch's warmth); bevel wear takes the surface's.
    vec3 sheen = mix(vec3(luma), base, 0.5 * metal);
    surface += sheen * mix(vec3(1.0), lightTint, lightInfo.w) * shine * spec + sheen * (metal > 0.5 ? 1.2 : 0.4) * edge;
    // The honed strip catches the light in a thin, sharp line.
    surface += sheen * mix(vec3(1.0), lightTint, lightInfo.w) * 1.5 * honed * pow(max(dot(bumped, halfway), 0.0), 120.0);
)glsl" R"glsl(    float keepOrig = max(woundTouch * 0.95, max(woundKeep * 0.92, bloodCoat * (slotKind >= 0.5 ? 0.88 : 0.55)));
    // The steel of a held weapon is not this pass's: the game's own shader draws its detail and its blood for each
    // pixel (item_surface.inl). This pass's steel was grainy in motion and painted over blood that it can only guess at.
    if (metal > 0.5 && slotKind < 0.5) keepOrig = 1.0;
    vec3 result = mix(light, surface, strength * (1.0 - keepOrig));
    // The film's slope, taken where every pixel of the quad runs (a derivative inside a branch is undefined).
    float film = thick * 0.35;
    vec2 filmSlope = vec2(dFdx(film), dFdy(film));
    if (cover > 0.0) {
        // The blood over what was drawn, at full strength whatever the detail setting: light passes through
        // it twice (green and blue absorbed far faster than red, so a thin film is the steel through red and
        // a thick bead nearly black-red, browner once dry), and thick blood scatters a little back itself.
        float dry = 1.0 - clamp(wet / max(cover, 1e-3), 0.0, 1.0);
        float through = cover * (0.12 + 0.88 * smoothstep(0.0, 0.9, thick));
        vec3 transmit = exp(-2.0 * through * mix(vec3(1.1, 9.0, 10.0), vec3(2.2, 4.5, 5.5), dry));
        vec3 own = mix(vec3(0.12, 0.004, 0.003), vec3(0.07, 0.033, 0.024), dry);
        float level = dot(light, vec3(0.2126, 0.7152, 0.0722));
        vec3 filmed = result * transmit + max(level, luma) * 2.0 * (1.0 - transmit) * own;
        result = mix(result, filmed, smoothstep(0.0, 0.12, cover));
        if (abs(woundDebug - 1.0) < 0.5) result = mix(result, vec3(0.0, 1.0, 0.95) * 2.5, cover * 0.95);
        if (wet > 0.0 && abs(woundDebug - 1.0) > 0.5) {
            // Wet, it is a smooth clear coat over the blade's real shape (it fills the grind and scratches),
            // swelling over beads and runs: the normal tips with the film's thickness.
            vec3 tip = sign(det) * (filmSlope.x * r1 + filmSlope.y * r2);
            vec3 N = abs(det) > 1e-6 && maskEdge < 0.5 ? normalize(abs(det) * n - tip) : n;
            if (dot(N, n) < 0.3) N = n;
            // A sharp highlight (wet, Gloss 0.08) and a mirror of the room at grazing angles; Fresnel for a
            // ~1.35 index liquid. The light arriving is told from the lit brightness here over a dark steel
            // albedo, so a torch makes it glint and darkness does not. With the game's lights for this frame,
            // the highlight is the game's own GGX over each of them (gameLighting); else the item's light.
            float NV = max(dot(N, view), 1e-3);
            float fresnel = 0.02 + 0.98 * pow(1.0 - NV, 5.0);
            float incident = clamp(max(level, luma) / 0.2, 0.0, 2.5) * mix(0.7, 1.3, lightInfo.w);
            vec3 gloss;
            if (gameLightUp.w > 0.5) {
                vec3 gDif, gSpc;
                float gReach;
                gameLighting(p, N, view, 0.08, gDif, gSpc, gReach);
                gloss = gSpc / max(gReach, 1e-4) * fresnel * incident;
            } else {
                vec3 lightColour = mix(vec3(1.0), lightTint, lightInfo.w);
                float NL = max(dot(N, lightDir), 0.0), NH = max(dot(N, halfway), 0.0);
                float alpha2 = 0.08 * 0.08 * 0.08 * 0.08;
                float dn = NH * NH * (alpha2 - 1.0) + 1.0;
                float D = min(alpha2 / (3.14159 * dn * dn), 60.0);
                gloss = lightColour * D * NL / max(4.0 * NV * max(NL, 0.05), 1.0) * NL * fresnel * incident;
            }
            gloss = min(gloss, vec3(1.5)) + vec3(level) * min(fresnel - 0.02, 0.25) * 0.12;
            result += gloss * wet;
        }
    }
    return toStored(clamp(result, 0.0, 1.0));
}

void main() {
    vec4 c = texture2D(sceneTex, uv);
    float woundTouch = woundTouchAt(uv, c.a);
    float effSmooth = smoothEdges * (1.0 - smoothstep(0.03, 0.25, woundTouch));
    vec3 color = effSmooth > 0.001 ? mix(c.rgb, smoothed(c.rgb), effSmooth) : sharpen > 0.0 ? sharpened(c.rgb) : c.rgb;
    // Held items first, re-surfaced from the image as the game drew it: wound marks,
    // depth of field and occlusion below then fall on the new surface.
    // The mask's code here and whether it changes within this pixel quad, taken where every pixel
    // runs (a derivative inside a branch is undefined).
    // Decoded as everywhere else (maskSlot): the slot of a held item or body part, -1 none. With no mask bound
    // this frame (maskOn 0) the pixel has no item.
    float maskRead = maskSlot(texture2D(silhouette, uv).g);
    float maskCode = maskOn > 0.5 ? maskRead : -1.0;
    float maskEdge = fwidth(maskCode);
    if (heldDetail.x > 0.0) {
        // G: the slot (maskSlot); A: the game's material id at this texel (255 none), from the same draw as G.
        vec4 held = texture2D(silhouette, uv);
        float slot = maskSlot(held.g);
        float heldId = floor(held.a * 255.0 + 0.5);
        float kind = lookOf(heldId);
        // 254: heavy opaque weapon-blood clots (>38% darkening in gameBloodKeepShader) stay untouched;
        // lighter/medium blood stains keep their true material id (steel/leather/wood) and preserve crimson in heldSurface.
        float edgeFeather = 1.0 - smoothstep(0.10, 0.90, maskEdge);
        if (slot >= 0.0 && kind > -0.5 && abs(heldId - 254.0) > 0.5 && edgeFeather > 0.01) {
            vec4 tint = heldDatum(slot, 4.0);
            if (tint.a > 0.0)
                color = heldSurface(color, heldDatum(slot, 0.0), heldDatum(slot, 1.0), heldDatum(slot, 2.0), slot,
                                    kind, tint.a * edgeFeather, heldDatum(slot, 3.0), tint.rgb, maskEdge, woundTouch);
        }
    }
    // Occlusion is low-frequency: applied after the edge passes they look
    // the same as before them, and this pass then needs no neighbouring shaded pixels.
    // Sharpened or smoothed first, then blurred where out of focus: blurred areas need neither.
    if (dofOn > 0.5 && maskCode < 0.0) {
        vec4 blurred = texture2D(dofHalf, uv);
        if (blurred.a > 0.0) color = mix(color, blurred.rgb, blurred.a);
    }
    if (surfacesOn > 0.5) color = shadeSurfaces(vec4(color, c.a)).rgb;
    if (exposure != 1.0) color = toStored(min(toLight(color) * exposure, vec3(1.0)));
    vec4 marks = texture2D(silhouette, uv);
    if (silhouetteOn > 0.5 && marks.r < 0.5 && marks.g > 0.995) {
        // The body's own limbs also hide each other: only where the nearest surface is not the body itself
        // (B, drawn from the body's own geometry), and not a held item showing here (G).
        if (marks.b > 0.5) {
            // A faint body, brighter at its outline so the shape reads against any wall.
            vec2 away = 2.0 * texel;
            float edge = max(max(texture2D(silhouette, uv + vec2(away.x, 0.0)).r, texture2D(silhouette, uv - vec2(away.x, 0.0)).r),
                             max(texture2D(silhouette, uv + vec2(0.0, away.y)).r, texture2D(silhouette, uv - vec2(0.0, away.y)).r));
            color = mix(color, vec3(0.62, 0.72, 0.9), min((0.12 + 0.38 * edge) * ghostB.w, 0.9));
        }
    } else if (silhouetteOn < 0.5 && ghostA.w > 0.0) {
        float raw = texture2D(depthTex, uv).r;
        vec3 scene = viewPosition(uv, min(raw, skyDepth));
        vec3 ray = normalize(scene);
        float t = capsuleHit(ray, ghostA.xyz, ghostB.xyz, ghostA.w);
        // Only where something stands in front of the player: a faint body,
        // brighter at its outline so the shape reads against any wall.
        if (t > 0.0 && length(scene) < t - 15.0) {
            vec3 hit = ray * t;
            vec3 axis = ghostB.xyz - ghostA.xyz;
            vec3 nearest = ghostA.xyz + axis * clamp(dot(hit - ghostA.xyz, axis) / dot(axis, axis), 0.0, 1.0);
            float rim = 1.0 - abs(dot(normalize(hit - nearest), ray));
            color = mix(color, vec3(0.62, 0.72, 0.9), min((0.12 + 0.38 * rim * rim) * ghostB.w, 0.9));
        }
    }
    if (condition.x > 0.0 || condition.y > 0.0 || condition.z > 0.0) {
        // Wounds drain colour and close in the edges; off balance darkens the edges only, with no colour change.
        float grey = dot(color, vec3(0.299, 0.587, 0.114));
        color = mix(color, vec3(grey), 0.6 * condition.x);
        vec2 q = (uv - 0.5) * vec2(texel.y / texel.x, 1.0);
        float edge = smoothstep(0.25, 0.9, length(q));
        color *= 1.0 - edge * (0.35 * condition.x + 0.30 * condition.y);
        if (condition.z > 0.0) {
            float flashEdge = smoothstep(0.28, 0.95, length(q));
            vec3 crimson = vec3(0.68, 0.03, 0.02);
            color = mix(color, crimson, flashEdge * condition.z * 0.75);
        }
    }
    if (visor < 0.0) {
        // The helmet is hidden, so there is no rim to take the shape of: a soft opening instead.
        vec2 q = (uv - 0.5) * vec2(texel.y / texel.x, 1.0);
        color *= 1.0 + visor * smoothstep(0.42, 0.75, length(q * vec2(0.8, 1.15)));
    }
    if (visor > 0.0) {
        // The helmet the game draws around the eyes shades the view next to it:
        // darken by how much of a disc around this pixel is helmet (anything
        // within helmetReach of the eye), so the shadow takes the real helmet's
        // shape: an open face, a nasal guard, a great helm's slit.
        const float helmetReach = 18.0; // cm
        const float radius = 0.09; // of the view height
        vec2 direction = vec2(0.0, 1.0), aspect = vec2(texel.x / texel.y, 1.0);
        float helmet = 0.0;
        for (int i = 0; i < 8; ++i) { // the shade is soft; eight taps resolve its shape
            vec2 p = uv + direction * sqrt((float(i) + 0.5) / 8.0) * radius * aspect;
            helmet += distanceAt(p) < helmetReach ? 1.0 : 0.0;
            direction = goldenTurn * direction;
        }
        float inside = distanceAt(uv) < helmetReach ? 1.0 : 0.0;
        color *= 1.0 - visor * max(smoothstep(0.0, 0.6, helmet / 8.0), 0.6 * inside);
    }
    gl_FragColor = vec4(color, heldDetail.y > 0.5 ? 1.0 : c.a);
}
)glsl";

// Wound marks (wounds.inl), their own pass before the finishing pass: drawn only over the wounds'
// screen box onto the image the finishing pass will read, each pixel reading and rewriting itself.
// Kept out of the finishing program, which every frame runs.
static const char* const woundShader = R"glsl(
uniform vec4 worldUp;      // world +Y in view space; w: non-object replay slot bits 20..39
uniform vec4 woundA[96];   // a wound's view-space centre; w: half length, cm (a bruise's radius)
uniform vec4 woundB[96];   // the blade's path, view space; w: kind (1 cut, 2 crush, 3 thrust, 4 spatter) + 0.98 x wetness/age
uniform sampler2D woundMask; // the held, gear and object mask (G slot code, alpha the game's material id), unit 3
uniform float woundMaskOn;    // <0 when off; >=0 holds non-object replay slot bits 0..19
uniform vec4 woundM[96];   // x: the struck surface's material id (the game's factory 0x1EAEE0, 1..25), 0 unknown
uniform vec4 woundC[96];   // severity 0..1, seed (negative: the skin part is baked into the skin texture), half width (cm),
                           // length of the blood runs (cm)
uniform float woundCount;
uniform vec4 woundRect;    // screen box (uv min xy, max zw) that holds every wound's reach; outside it nothing to do
uniform vec4 dripA[48];    // a drop of blood: view-space point it fell from; w: 256 x radius (tenths of a cm) + dryness (0..255)
uniform float dripCount;
uniform vec4 capA[8];      // a flesh cap on a severed limb: view-space centre; w: radius (cm)
uniform vec4 capB[8];      // its facing (view space); w: 0 the stump, 1 the severed end
uniform float capCount;
uniform float woundDebug;         // 0 natural, 1 neon marks, 2 diagnostics (what the tests decided, as colours)
uniform vec4 fallA[16];           // a drop in the air: view-space position; w: radius (cm)
uniform vec4 fallB[16];           // its velocity (cm/s), for its streak
uniform float fallCount;
uniform sampler2D bloodMap;       // the floor blood layer (bloodLayerUpdate): r source height, g time (both encoded,
                                  // the newest), a thickness, over a wrapping window of texels around the player
uniform vec4 bloodMapInfo;        // x: size in texels, y: cm per texel, zw: the window's centre texel (x, z)
uniform vec4 bloodMapTime;        // x: the layer's clock now (s; below 0: no layer), y: height base (cm), z: height scale, w: time scale
uniform vec4 levelRow0;           // view space to the layer's world: world = rows . (p, 1)
uniform vec4 levelRow1;
uniform vec4 levelRow2;

// Wounds (wounds.inl) on the surface where they landed. They multiply the light already there, so a
// wound in shadow stays in shadow. Blood is a liquid layer, not a dye: it absorbs (green and blue far
// faster than red, so a thin film is the surface seen through red and a thick pool nearly black-red),
// it has a rounded edge (the meniscus) that tips the surface normal, and while wet it is a smooth
// dielectric (refractive index ~1.35, about 2% reflectance head-on, rising to a mirror at grazing angles)
// that reflects the game's own lights as a sharp white highlight; dry, it is a matte brown-black crust.
// Light arriving at a surface is estimated from its lit brightness over a typical albedo.
const vec3 bloodAbsorb = vec3(1.1, 9.0, 10.0);     // fresh (oxyhaemoglobin), per unit thickness
const vec3 driedAbsorb = vec3(2.2, 4.5, 5.5);      // dried (methaemoglobin): absorbs red more, so browner
// What a film of blood leaves of the surface under it: the light through it twice (in and back out),
// plus what the blood itself scatters back where it is thick (dark red fresh, dark brown dry).
vec3 bloodFilm(float thickness, float dryness) {
    vec3 through = exp(-2.0 * thickness * mix(bloodAbsorb, driedAbsorb, dryness));
    return through + (1.0 - through) * mix(vec3(0.12, 0.004, 0.003), vec3(0.07, 0.033, 0.024), dryness);
}
// The floor layer under a view-space point: x depth of blood in cm (0 none), y dried share, zw the depth's slope along
// the layer's world x and z (per cm). Only a surface within 230 cm below the blood's source counts (the
// layer is top-down: a floor under a balcony, or a foot passing over a pool, is told apart by height only).
// why: 0 nothing stored here, 1 outside the layer's window, 2 the surface is not within the height band
// below the blood's source, 3 blood (for the diagnostics view).
vec4 bloodLayerAt(vec3 p, out float why) {
    why = 0.0;
    vec4 ph = vec4(p, 1.0);
    vec3 w = vec3(dot(levelRow0, ph), dot(levelRow1, ph), dot(levelRow2, ph));
    float size = bloodMapInfo.x, cm = bloodMapInfo.y;
    vec2 texel = w.xz / cm;
    vec2 off = texel - bloodMapInfo.zw;
    float halfSpan = size * 0.5 - 3.0;
    float maxOff = max(abs(off.x), abs(off.y));
    if (maxOff > halfSpan) { why = 1.0; return vec4(0.0); }
    float windowFade = 1.0 - smoothstep(halfSpan - 155.0 / cm, halfSpan, maxOff);
    // No tile of the floor field here (.b): one read, on most of a clean floor.
    if (texture2D(bloodMap, texel / size).b < 0.001) return vec4(0.0);
    // The field at this place, by the sampler that the picture gym also uses (wound_glsl.h): x depth (cm),
    // y dried share, zw the slope of the depth.
    float storedHeight;
    vec4 blood = floorBloodAt(bloodMap, texel, vec2(1.0 / size), storedHeight);
    if (blood.x <= 0.0) return vec4(0.0);
    float srcY = (storedHeight - 0.5) * bloodMapTime.z + bloodMapTime.y;
    float below = srcY - w.y;
    // All splats record floor landing height (`floorY + 1.5..2 cm`), so boots/shins/corpses/weapons > 6.5 cm above
    // the floor or lower floors > 75 cm below an upper walkway reject cleanly without silhouette halos.
    if (below < -4.5 || below > 75.0) { why = 2.0; return vec4(0.0); }
    why = 3.0;
    // The field owns the drying: the dried share comes with the texel.
    return vec4(blood.x * windowFade, blood.y, blood.zw * windowFade);
}
)glsl" R"glsl(// Whether the surface at p is a floor the layer may paint, with ZERO silhouette outline/halo around corpses,
// sandals, boots, hands, or held weapons:
// 1. Rebuilds local normal choosing whichever 1-px neighbour on X and Y is closer in WORLD height `Y` (so foreground
//    silhouettes and steep overhead views beside 2 cm sandals never bend the floor normal).
// 2. Rejects elevated/curved objects lying ON the floor (sandals, feet, hands, arms, weapons, corpses) via a 4-axis
//    (0, 45, 90, 135 deg) bilateral downward-drop convexity check: an elevated object has the lower floor on BOTH
//    opposite sides (`here.y - yPos > 1.75 && here.y - yNeg > 1.75`), whereas a true floor pixel right beside an
//    object has `here.y <= yObject`, so 0.0 pixels of floor blood are ever culled around any silhouette!
bool layerFloorAt(vec3 p, vec3 n) {
    vec3 uUp = normalize(worldUp.xyz);
    vec3 here = vec3(dot(levelRow0, vec4(p, 1.0)), dot(levelRow1, vec4(p, 1.0)), dot(levelRow2, vec4(p, 1.0)));

    vec3 pL = positionAt(uv - vec2(texel.x, 0.0)), pR = positionAt(uv + vec2(texel.x, 0.0));
    vec3 pD = positionAt(uv - vec2(0.0, texel.y)), pU = positionAt(uv + vec2(0.0, texel.y));
    float yL = dot(levelRow1, vec4(pL, 1.0)), yR = dot(levelRow1, vec4(pR, 1.0));
    float yD = dot(levelRow1, vec4(pD, 1.0)), yU = dot(levelRow1, vec4(pU, 1.0));
    bool pinchedHigher = (yL > here.y + 1.6 && yR > here.y + 1.6) || (yD > here.y + 1.6 && yU > here.y + 1.6);
    vec3 hClean = abs(yL - here.y) < abs(yR - here.y) ? (p - pL) : (pR - p);
    vec3 vClean = abs(yD - here.y) < abs(yU - here.y) ? (p - pD) : (pU - p);
    vec3 nClean = cross(hClean, vClean);
    float nSq = dot(nClean, nClean);
    if (nSq > 1e-12) {
        nClean *= inversesqrt(nSq);
        if (dot(nClean, p) > 0.0) nClean = -nClean;
    } else {
        nClean = n;
    }
    if (!pinchedHigher && dot(nClean, uUp) < 0.72) return false;

    float footprint = 2.0 * -p.z * texel.y / projection.y; // cm a pixel spans across the view here
    float reach = clamp(7.5 / max(footprint, 1e-3), 2.0, 110.0);
    float wideReach = clamp(24.0 / max(footprint, 1e-3), 4.0, 320.0);
    for (int a = 0; a < 4; ++a) {
        vec2 dir2 = a == 0 ? vec2(1.0, 0.0)
                  : a == 1 ? vec2(0.0, 1.0)
                  : a == 2 ? vec2(0.70710678, 0.70710678)
                           : vec2(0.70710678, -0.70710678);
        vec2 o1 = texel * dir2 * reach;
        vec2 o2 = texel * dir2 * wideReach;
        float r1p = texture2D(depthTex, uv + o1).r, r1n = texture2D(depthTex, uv - o1).r;
        float r2p = texture2D(depthTex, uv + o2).r, r2n = texture2D(depthTex, uv - o2).r;
        float y1p = dot(levelRow1, vec4(viewPosition(uv + o1, r1p), 1.0));
        float y1n = dot(levelRow1, vec4(viewPosition(uv - o1, r1n), 1.0));
        float y2p = dot(levelRow1, vec4(viewPosition(uv + o2, r2p), 1.0));
        float y2n = dot(levelRow1, vec4(viewPosition(uv - o2, r2n), 1.0));
        bool dropPos = (r1p < skyDepth && here.y - y1p > 1.75 && here.y - y1p < 220.0) ||
                       (r2p < skyDepth && here.y - y2p > 1.75 && here.y - y2p < 220.0);
        bool dropNeg = (r1n < skyDepth && here.y - y1n > 1.75 && here.y - y1n < 220.0) ||
                       (r2n < skyDepth && here.y - y2n > 1.75 && here.y - y2n < 220.0);
        if (dropPos && dropNeg) return false;
    }
    return true;
}
// Airborne droplet along the view ray: picks the strongest/nearest bead so overlapping drops never clip each other.
vec4 fallAt(vec3 ray, float sceneT, float level) {
    float bestCover = 0.0, bestT = 1e9;
    vec3 bestQ = vec3(0.0);
    for (int k = 0; k < 16; ++k) {
        if (float(k) >= fallCount) break;
        vec4 A = fallA[k];
        vec3 streak = fallB[k].xyz * 0.012;
        vec3 a = A.xyz - streak, ab = streak;
        float abab = max(dot(ab, ab), 1e-6);
        float rab = dot(ray, ab), ra = dot(ray, a), aab = dot(a, ab);
        float det = abab - rab * rab;
        float u = det < 1e-6 ? 0.0 : clamp((ra * rab - aab) / det, 0.0, 1.0);
        vec3 q = a + ab * u;
        float t = dot(ray, q);
        if (t <= 14.0 || t > sceneT + A.w) continue;
        float cover = (1.0 - smoothstep(A.w * 0.7, A.w, length(ray * t - q))) * smoothstep(14.0, 26.0, t);
        if (cover <= 0.001) continue;
        if (cover > bestCover + 0.05 || (cover > bestCover - 0.05 && t < bestT)) {
            bestCover = cover; bestT = t; bestQ = q;
        }
    }
    if (bestCover <= 0.001) return vec4(0.0);
    vec3 nrm = normalize(ray * bestT - bestQ + vec3(0.0, 0.0, 1e-3));
    vec3 lit = vec3(0.3 + 0.7 * max(dot(nrm, normalize(worldUp.xyz * 0.8 + vec3(0.0, 0.0, 0.6))), 0.0));
    vec3 glint = vec3(pow(max(dot(nrm, normalize(normalize(worldUp.xyz + vec3(0.0, 0.0, 1.5)) - ray)), 0.0), 40.0));
    if (gameLightUp.w > 0.5) {
        vec3 gDif, gSpc; float gReach;
        gameLighting(ray * bestT, nrm, -ray, 0.07, gDif, gSpc, gReach);
        lit = 0.3 + 0.7 * gDif / max(gReach, 1e-4);
        glint = min(gSpc / max(gReach, 1e-4), vec3(40.0)) * 0.05;
    }
    vec3 c = bloodFilm(1.3, 0.0) * level * 2.5 * lit + vec3(level) * (0.9 * glint + 0.08);
    if (abs(woundDebug - 1.0) < 0.5) c = vec3(1.0, 0.2, 1.0) * 2.0;
    return vec4(c, bestCover);
}
// A severed limb's cap where the view ray meets it in front of the scene, as a real cross-section: a thin
// rim of skin over a lobed yellow layer of fat, muscle cut across its bundles (dark red, parted by pale
// fascia), the cut vessels oozing, and an ivory ring of bone, a little off centre, round dark red marrow.
// Fresh blood wells over it and gathers at its lowest side; all of it is wet, so the game's lights near
// the player glint off it. Opaque; 0 coverage elsewhere.
vec4 capAt(vec3 p) {
    vec3 ray = normalize(p);
    for (int k = 0; k < 8; ++k) {
        if (float(k) >= capCount) break;
        vec4 A = capA[k], B = capB[k];
        float facing = dot(ray, B.xyz);
        if (abs(facing) < 1e-3) continue;
        float t = dot(A.xyz, B.xyz) / facing;
        if (t <= 0.0 || t > length(p) + 2.0) continue; // behind the camera, or the scene stands in front
        vec3 hit = ray * t - A.xyz;
        // The cut's own frame on its plane: one axis level, the other running down it.
        vec3 side = cross(B.xyz, worldUp.xyz);
        side = dot(side, side) > 1e-4 ? normalize(side) : normalize(cross(B.xyz, vec3(1.0, 0.0, 0.0)));
        vec3 downhill = cross(B.xyz, side); // along the plane, towards the ground where the cut is not level
        if (dot(downhill, worldUp.xyz) > 0.0) downhill = -downhill;
        vec2 c2 = vec2(dot(hit, side), dot(hit, downhill)) / A.w; // 1 at the rim
        float seed = fract(dot(A.xyz, vec3(0.0123, 0.0217, 0.0311))) * 50.0 + B.w * 17.0;
        float angle = atan(c2.y, c2.x);
        // A ragged rim: the skin retracts unevenly from the cut.
        float rimAt = 1.0 + 0.05 * sin(angle * 7.0 + seed) + 0.03 * sin(angle * 13.0 - seed);
        float r = length(c2) / rimAt;
        if (r > 1.0) continue;
        vec3 n = facing < 0.0 ? B.xyz : -B.xyz;
        vec2 cm = c2 * A.w; // cm on the cut
        // Muscle: bundles a centimetre or so across, each finely stippled, parted by thin pale fascia.
        float bundles = woundValueNoise(cm * 0.9 + seed);
        float fascia = (1.0 - smoothstep(0.0, 0.06, abs(bundles - 0.5))) * 0.7 +
                       (1.0 - smoothstep(0.0, 0.04, abs(woundValueNoise(cm * 2.1 + seed * 1.7) - 0.5))) * 0.35;
        float stipple = woundValueNoise(cm * 7.0 + seed * 3.1);
        vec3 muscle = mix(vec3(0.36, 0.035, 0.03), vec3(0.5, 0.075, 0.06), stipple * 0.7 + bundles * 0.3);
        vec3 c = mix(muscle, vec3(0.62, 0.42, 0.36), clamp(fascia, 0.0, 1.0) * 0.6);
        // Fat under the skin: yellow lobules, wider where the limb is fleshier.
        float lobes = woundValueNoise(cm * 1.6 + seed * 0.7);
        float fatInner = 0.74 + 0.06 * sin(angle * 5.0 + seed * 2.0);
        vec3 fat = mix(vec3(0.82, 0.66, 0.36), vec3(0.93, 0.8, 0.52), lobes) * (0.85 + 0.15 * stipple);
        c = mix(c, fat, smoothstep(fatInner - 0.03, fatInner + 0.02, r));
        // Skin: a thin pale-pink band, rolled outward.
        c = mix(c, vec3(0.8, 0.58, 0.5), smoothstep(0.93, 0.97, r));
        // Bone, a little off centre: ivory cortex with a fine grain, round dark spongy marrow.
        vec2 boneAt = vec2(woundHash(seed) - 0.5, woundHash(seed + 1.0) - 0.5) * 0.16;
        float rb = length(c2 - boneAt);
        vec3 cortex = vec3(0.86, 0.8, 0.68) * (0.92 + 0.08 * woundValueNoise(cm * 9.0 + seed));
        vec3 marrow = mix(vec3(0.42, 0.1, 0.07), vec3(0.62, 0.36, 0.18), woundValueNoise(cm * 5.0 + seed * 2.3));
        float bone = 1.0 - smoothstep(0.25, 0.28, rb);
        float inMarrow = 1.0 - smoothstep(0.14, 0.17, rb);
        c = mix(c, mix(cortex, marrow, inMarrow), bone);
        // Cut vessels round the bone: dark, with blood welling out of each.
        float vessel = 0.0;
        for (int v = 0; v < 3; ++v) {
            float fv = float(v);
            float va = woundHash(seed + fv * 3.7) * 6.2831853;
            vec2 at = boneAt + vec2(cos(va), sin(va)) * (0.38 + 0.15 * woundHash(seed + fv * 5.1));
            vessel = max(vessel, 1.0 - smoothstep(0.035, 0.06, length(c2 - at)));
        }
        // Fresh blood: welling from the vessels and the marrow, sheeting over the muscle, pooled along
        // the lowest part of the rim; little on the bone's cortex, none on the skin.
        float well = woundValueNoise(cm * 0.6 + seed * 1.3);
        float pool = smoothstep(0.1, 0.9, c2.y * 0.7 + r * 0.5) * smoothstep(0.35, 1.0, r);
        float film = clamp(0.25 + 0.6 * smoothstep(0.45, 0.75, well) + 0.7 * pool, 0.0, 1.0);
        film = max(film * (1.0 - 0.7 * bone * (1.0 - inMarrow)) * (1.0 - smoothstep(0.95, 1.0, r)), vessel);
        c *= mix(vec3(1.0), bloodFilm(0.15 + 0.6 * film + 0.5 * vessel, 0.0), film);
        // Light: the skin's light around the cut sets the level; a soft key from the light's side.
        float around = dot(toLight(texture2D(sceneTex, project(A.xyz + side * A.w * 1.4)).rgb), vec3(0.2126, 0.7152, 0.0722));
        vec3 lightDir = normalize(worldUp.xyz * 0.8 + vec3(0.0, 0.0, 0.6));
        // The surface undulates with the bundles and the fat's lobes; bone stands proud and smooth.
        vec3 bump = (side * (woundValueNoise(cm * 0.9 + seed + vec2(0.3, 0.0)) - bundles) +
                     downhill * (woundValueNoise(cm * 0.9 + seed + vec2(0.0, 0.3)) - bundles)) * 2.5 * (1.0 - bone);
        vec3 N = normalize(n + bump * (1.0 - 0.6 * film));
        float level = min(around * 2.5 + 0.02, 1.2);
        // Wet: a GGX highlight (Gloss 0.14, 0.07 where blood lies) and Fresnel for a ~1.35 liquid; with the
        // game's lights for this frame, their diffuse share and the game's own GGX (gameLighting), else the
        // fixed light. The 0.3 floor stands for the ambient (the game's VoxelGI is not read).
        vec3 V = -ray;
        float NV = clamp(dot(N, V), 1e-3, 1.0);
        float rough = mix(0.14, 0.07, film);
        float fresnel = 0.02 + 0.98 * pow(1.0 - NV, 5.0);
        vec3 lit;
        if (gameLightUp.w > 0.5) {
            vec3 gDif, gSpc;
            float gReach;
            gameLighting(A.xyz + hit, N, V, rough, gDif, gSpc, gReach);
            lit = c * (0.3 + 0.7 * gDif / max(gReach, 1e-4)) * level;
            lit += min(gSpc / max(gReach, 1e-4) * fresnel * level * 1.5, vec3(1.5));
        } else {
            lit = c * (0.3 + 0.7 * max(dot(N, lightDir), 0.0)) * level;
            vec3 H = normalize(lightDir + V);
            float NL = max(dot(N, lightDir), 0.0), NH = max(dot(N, H), 0.0);
            float a2 = rough * rough * rough * rough;
            float dn = NH * NH * (a2 - 1.0) + 1.0;
            float D = min(a2 / (3.14159 * dn * dn), 60.0);
            lit += vec3(min(D * NL / max(4.0 * NV * max(NL, 0.05), 1.0) * NL * fresnel * level * 1.5, 1.5));
        }
        if (abs(woundDebug - 1.0) < 0.5) lit = mix(lit, vec3(1.0, 0.3, 0.0) * 2.0, 0.6);
        return vec4(toStored(clamp(lit, 0.0, 1.0)), 1.0);
    }
    return vec4(0.0);
}

)glsl" R"glsl(// Blood sheeting from a severed limb's cut down the limb beside it: streaks leave the rim and run along the
// skin, all round when the cut faces up, along the low side when it lies level, none when it faces down
// (it drips off). On the scene's surface at p; tint and wetness for woundMarks' lighting.
void capSheets(vec3 p, inout vec3 tint, inout float wet, inout bool near, inout vec3 n, inout float touch) {
    for (int k = 0; k < 8; ++k) {
        if (float(k) >= capCount) break;
        vec4 A = capA[k], B = capB[k];
        vec3 rel = p - A.xyz;
        float behind = -dot(rel, B.xyz); // cm back from the cut along the limb
        if (behind < -0.5 || behind > A.w * 6.0) continue;
        vec3 radial = rel + B.xyz * behind;
        float rad = length(radial);
        if (rad < A.w * 0.6 || rad > A.w * 1.6) continue; // the limb's own surface, about its radius out
        radial /= rad;
        float up = dot(B.xyz, worldUp.xyz);
        vec3 low = -worldUp.xyz + B.xyz * up;
        low = dot(low, low) > 1e-4 ? normalize(low) : radial;
        // How much runs here: everywhere round a cut facing up, the low side of a level one.
        float lowSide = smoothstep(0.2, 0.9, dot(radial, low));
        float flow = max(smoothstep(0.1, 0.6, up), lowSide * (1.0 - smoothstep(0.2, 0.6, -up)));
        if (flow <= 0.0) continue;
        float seed = fract(dot(A.xyz, vec3(0.0123, 0.0217, 0.0311))) * 50.0 + B.w * 17.0;
        vec3 side = cross(B.xyz, worldUp.xyz);
        side = dot(side, side) > 1e-4 ? normalize(side) : normalize(cross(B.xyz, vec3(1.0, 0.0, 0.0)));
        float around = atan(dot(radial, cross(B.xyz, side)), dot(radial, side)) * A.w; // cm round the limb
        float lane = floor(around / 0.9);
        float len = A.w * (0.6 + 3.2 * woundHash(lane + seed)) * flow;
        float x = fract(around / 0.9) - 0.5;
        float width = 0.18 + 0.12 * smoothstep(len * 0.7, len, behind);
        float streak = (1.0 - smoothstep(width, width + 0.12, abs(x + 0.15 * sin(behind * 0.7 + lane)))) *
                       step(0.35, woundHash(lane * 1.7 + seed)) * (1.0 - smoothstep(len * 0.85, len, behind));
        float sheet = max(streak, 1.0 - smoothstep(0.0, A.w * 0.35 * flow, behind)); // a band right at the rim
        if (sheet <= 0.0) continue;
        if (!near) {
            n = viewNormal(uv, p);
            near = true;
        }
        vec3 colour = abs(woundDebug - 1.0) < 0.5 ? vec3(1.0, 0.3, 0.0) * 2.0 : bloodFilm(0.3 + 0.5 * sheet, 0.0);
        tint *= mix(vec3(1.0), colour, sheet);
        wet += sheet;
        touch = max(touch, sheet);
    }
}

)glsl" R"glsl(// The game's material ids (the factory 0x1EAEE0's switch at 0x1EAF13, each case creating one class) into how
// blood behaves on them: 1 cloth soaks (1 TClothBasic, 2 TClothFine, 3 TClothSilk, 4 TClothVelvet, 5-6
// TClothPadded1/2), 2 leather (7 TLeatherA02, 8 TLeatherA01, 9-10 TSuedeA01), 3 metal beads (11 TSteelChain,
// 12 TSteelGen, 13 and 15 TSteelPlate2, 14 TSteelPainted, 16 TSteelBlade, 19 TIronGen, 20 TCopperAlloy,
// 21 TCopperSatin), 4 wood (17 TWoodFineA, 18 TWoodRoughA, 25 TPlanksPainted); 0 anything else or unknown
// (22 TWiredGripA01, 23 TGemstone, 24 TResin): a plain stain.
float woundMaterialFamily(float id) {
    if (id < 0.5) return 0.0;
    if (id < 6.5) return 1.0;                                // 1..6: cloth / linen / velvet / padded gambeson
    if (id < 10.5) return 2.0;                               // 7..10: leather / suede
    if (id < 16.5 || (id > 18.5 && id < 21.5)) return 3.0;   // 11..16, 19..21: steel / chainmail / iron / copper alloy
    if (id < 18.5 || (id > 24.5 && id < 25.5)) return 4.0;   // 17..18, 25: fine/rough/painted wood
    if (id > 25.5 && id < 26.5) return 5.0;                  // 26: stone / dungeon masonry
    return 2.0;                                              // 22..24: wired grip / resin -> matte gear scuff
}

bool nonObjectMaskSlot(float slot) {
    if (slot < 0.0 || slot >= 39.5) return false;
    float s = floor(slot + 0.5);
    float bits = s < 19.5 ? woundMaskOn : worldUp.w;
    float idx = s < 19.5 ? s : s - 20.0;
    return mod(floor(bits / exp2(idx)), 2.0) > 0.5;
}

vec3 woundMarks(vec3 color, out float touch) {
    touch = 0.0;
    if (uv.x < woundRect.x || uv.y < woundRect.y || uv.x > woundRect.z || uv.y > woundRect.w) return color;
    float raw = texture2D(depthTex, uv).r;
    if (capCount > 0.0) {
        vec4 cap = capAt(viewPosition(uv, min(raw, skyDepth)));
        if (cap.a > 0.0) { touch = 1.0; return cap.rgb; }
    }
    if (raw >= skyDepth) return color;
    vec3 p = viewPosition(uv, raw);
    vec3 n = vec3(0.0, 0.0, 1.0);
    bool near = false;
    vec3 tint = vec3(1.0);
    float wet = 0.0, metalDamage = 0.0, metalDentSpec = 0.0;
    vec3 tilt = vec3(0.0), dentTilt = vec3(0.0); // liquid meniscus slope & 3D armour/wood/stone dent normal, view space
    for (int i = 0; i < 96; ++i) {
        if (float(i) >= woundCount) break;
        vec4 A = woundA[i], B = woundB[i], C = woundC[i];
        vec3 d = p - A.xyz;
        float reach = A.w * 1.35 + C.z * 3.2 + C.w + 9.5;
        if (dot(d, d) > reach * reach) continue;
        if (!near) {
            n = viewNormal(uv, p);
            near = true;
        }
        float baked = C.y < 0.0 ? 1.0 : 0.0;
        vec3 nPart = woundM[i].yzw;
        bool hasPartN = dot(nPart, nPart) > 0.25;
        if (hasPartN && dot(n, nPart) <= -0.30) continue;
        float off = dot(d, n), offPart = hasPartN ? dot(d, nPart) : off;
        float rawMat = floor(woundM[i].x + 0.5);
        float bloodLoad = clamp(floor(rawMat / 64.0) * 0.01, 0.0, 1.0);
        float remMat = rawMat - floor(rawMat / 64.0) * 64.0;
        float bony = step(31.5, remMat);
        float matId = remMat - 32.0 * bony;
        // A static mark (matId 26) stays on its own kind of surface: a wall gouge is not drawn on the floor, and a floor gouge (its normal is up) is not drawn on a wall.
        if (matId > 25.5 && ((abs(dot(n, worldUp.xyz)) > 0.72) != (hasPartN && abs(dot(nPart, worldUp.xyz)) > 0.72))) continue;
        float family = woundMaterialFamily(matId);
        float rawKind = floor(B.w + 0.005);
        bool maskGear = false;
        if (woundMaskOn >= 0.0) {
            vec4 mask = texture2D(woundMask, uv);
            float slot = maskSlot(mask.g), id = floor(mask.a * 255.0 + 0.5);
            // Keep native weapon blood untouched against background flesh/spatter wounds, while allowing steel/wood weapon scratches!
            if (abs(id - 254.0) < 0.5 && !(matId > 10.5 && matId < 25.5 && (rawKind < 3.5 || !hasPartN))) continue;
            // Blood on a blade (a spatter with no normal) is drawn on held items only: never on the hand or on a body behind the blade.
            if (!hasPartN && rawKind > 3.5 && rawKind < 4.5 && slot < 0.0) continue;
            if (matId > 25.5) {
                // Static dungeon wall gouges never project onto close foreground fighters, shields, or weapons!
                if (slot >= 0.0 || mask.b < 0.95) continue;
            } else if (slot >= 0.0 && id < 25.5) {
                if (id > 0.5) family = woundMaterialFamily(id);
                else if (family < 0.5) family = 2.0;
                maskGear = true;
            }
        }
        float offLayer = hasPartN ? offPart : off;
        float layer = (baked > 0.5 && !maskGear && family < 0.5)
                          ? 0.0
                          : (maskGear || family > 0.5) ? 1.0
                          : smoothstep(baked > 0.5 ? 2.2 : 1.4, baked > 0.5 ? 3.8 : 2.8, offLayer);
        float cloth   = layer * (family == 1.0 ? 1.0 : 0.0);
        float leather = layer * (family == 2.0 ? 1.0 : 0.0);
        float metal   = layer * (family == 3.0 ? 1.0 : 0.0);
        float wood    = layer * (family == 4.0 ? 1.0 : 0.0);
        float stone   = layer * (family == 5.0 ? 1.0 : 0.0);
        leather += max(layer - cloth - leather - metal - wood - stone, 0.0);
        float stick = (1.0 - smoothstep(7.5 + 3.0 * layer, 13.5 + 3.5 * layer, abs(off))) *
                      (hasPartN ? smoothstep(-0.30, 0.12, dot(n, nPart)) : 1.0);
        if (stick <= 0.0) continue;
        vec3 refN = n;
        vec3 t = B.xyz - refN * dot(B.xyz, refN);
        if (dot(t, t) < 1e-4) t = cross(refN, abs(dot(refN, worldUp.xyz)) < 0.9 ? worldUp.xyz : levelRow0.xyz);
        t = normalize(t);
        vec3 s = cross(refN, t);
        vec2 q = vec2(dot(d, t), dot(d, s));
        float fracture = step(1.25, C.x);
        float severity = C.x - 1.5 * fracture, seed = abs(C.y);
        float kind = floor(B.w + 0.005), aux = clamp((B.w - kind) / 0.98, 0.0, 1.0), scar = 0.0;
        if (kind > 4.5) { kind -= 4.0; scar = aux; aux = 0.0; }
        float surfLinLuma = max(dot(toLight(color), vec3(0.2126, 0.7152, 0.0722)), 0.03);
        float surfLift = clamp(0.18 / surfLinLuma, 1.0, 2.8);

        if (kind > 3.5 && kind < 4.5) {
            // Character surface blood splatter: organic multi-droplet cluster on skin/plate/wood/leather, capillary soak on cloth!
            float hLen = max(A.w, 0.6), hWid = max(C.z, 0.35);
            vec3 downS = refN * dot(worldUp.xyz, refN) - worldUp.xyz;
            bool hasDownS = dot(downS, downS) > 0.04;
            if (hasDownS) downS = normalize(downS);
            float gravSag = (cloth > 0.5 && hasDownS) ? min(max(dot(d, downS), 0.0) * 0.22, 2.2) : 0.0;
            vec2 qSp = q - (hasDownS ? vec2(dot(t, downS), dot(s, downS)) * gravSag : vec2(0.0));
            float fadeOp = clamp(severity / 0.25, 0.0, 1.0);
            float parentCore;
            float sp = woundSpatterMask(qSp, hLen, hWid, cloth, seed, parentCore) * fadeOp;
            float spRun = 0.0;
            if (C.w > 0.05 && hasDownS) {
                vec3 sideS = cross(refN, downS);
                float bDown = dot(d, downS), bAcross = dot(d, sideS);
                float lineW = max(hWid * 0.16, 0.09) * (1.0 + 1.1 * cloth) * (1.0 - 0.35 * clamp(bDown / max(C.w, 0.5), 0.0, 1.0));
                float wave = 0.14 * (1.0 - 0.5 * cloth) * sin(bDown * 0.85 + seed * 15.0);
                spRun = (1.0 - smoothstep(lineW * (0.40 - 0.18 * cloth), lineW, abs(bAcross - wave))) *
                        smoothstep(0.15 * hWid, 0.55 * hWid, bDown) * (1.0 - smoothstep(C.w * 0.62, C.w, bDown)) * fadeOp;
            }
            float spUnbaked = sp * (1.0 - baked * (1.0 - layer));
            float cov = max(spUnbaked, spRun * 0.78) * stick;
            if (cov <= 0.002) continue;
            float foldPool = cloth * clamp((0.12 - surfLinLuma) * 2.2, 0.0, 0.36);
            float filmT = (0.30 + 0.54 * severity + foldPool) * (0.55 + 0.45 * sp);
            vec3 spCol = bloodFilm(filmT * (1.0 - 0.18 * cloth), 1.0 - aux);
            if (abs(woundDebug - 1.0) < 0.5) spCol = vec3(0.15, 1.0, 0.45) * 2.2;
            tint *= mix(vec3(1.0), spCol, cov);
            touch = max(touch, clamp(cov * 1.35, 0.0, 1.0));
            float spFresh = cov * aux * (1.0 - 0.72 * cloth);
            wet += spFresh;
            float rimDrop = parentCore * (1.0 - smoothstep(0.65, 0.98, parentCore));
            if (spUnbaked > 0.1 && rimDrop > 0.05)
                tilt += (t * q.x + s * q.y) / max(length(q), 0.1) * (1.3 * rimDrop * spFresh);
            continue;
        }
        if (kind == 2.0) {
            // Blunt impact: swollen skin contusion (+ split-skin head laceration), or 3D dents/craters/scuffs on metal/wood/stone/leather/cloth!
            float wBase;
            vec3 bruise = woundBruiseTint(q, A.w, severity, aux, seed, fracture, abs(woundDebug - 1.0) < 1.0 ? (abs(woundDebug - 1.0) < 0.5 ? 1.0 : 0.0) : 0.0, wBase);
            float skinMask = stick * (1.0 - layer) * (1.0 - baked);
            tint *= mix(vec3(1.0), bruise, wBase * skinMask);
            touch = max(touch, wBase * skinMask);
            if (C.w > 0.1 && (1.0 - layer) > 0.2) {
                float splitWet = clamp(1.0 - aux * 1.5, 0.0, 1.0);
                float splitAng = 0.28 * (woundHash(seed * 23.0) - 0.5);
                float ca = cos(splitAng), sna = sin(splitAng);
                vec2 qSplit = vec2(q.x * ca - q.y * sna, q.x * sna + q.y * ca + 0.18 * sin(q.x * 1.1 + seed * 9.0));
                float splitLen = max(A.w * 0.44, 1.15), splitWid = 0.18 + 0.15 * severity;
                float sa, staper, swob, sx, sIn, sLip, sSmear;
                woundCutShape(qSplit, splitLen, splitWid, severity * 0.82, seed + 0.31, sa, staper, swob, sx, sIn, sLip);
                vec3 splitTint = woundCutSkinTint(qSplit, sa, sx, sIn, sLip, severity, splitWet, seed + 0.31,
                                                  dot(worldUp.xyz, s) * sign(qSplit.y - swob), 0.0, sSmear);
                float splitSkin = stick * (1.0 - layer);
                tint *= mix(vec3(1.0), splitTint, max(sIn, sSmear * 0.72) * splitSkin);
                touch = max(touch, max(sIn, sSmear * 0.72) * splitSkin);
                wet += (sLip * 0.75 + sIn * 0.25) * splitSkin * splitWet;
                tilt += s * (sign(qSplit.y - swob) * sLip * (0.45 + 0.35 * severity) * splitSkin);
)glsl" R"glsl(                vec3 downB = refN * dot(worldUp.xyz, refN) - worldUp.xyz;
                if (dot(downB, downB) > 0.04) {
                    downB = normalize(downB);
                    vec3 sideB = cross(refN, downB);
                    float bD = dot(d, downB), bA = dot(d, sideB);
                    float tsB = dot(t, sideB), tdB = dot(t, downB);
                    float ssB = dot(s, sideB), sdB = dot(s, downB);
                    float trBest = 0.0, trCross = 0.0;
                    for (int tk = 0; tk < 2; ++tk) {
                        float ftk = float(tk);
                        float fracAlong = (tk == 0) ? (0.28 + 0.30 * woundHash(seed * 13.0)) * (tdB >= 0.0 ? 1.0 : -1.0)
                                                    : (-0.16 - 0.24 * woundHash(seed * 37.0)) * (tdB >= 0.0 ? 1.0 : -1.0);
                        float uSplit = fracAlong * splitLen;
                        // Map split-space point (uSplit, 0) back to (t, s) so trickle starts right inside the curved split!
                        float qx0 = uSplit * ca;
                        float qy0 = -uSplit * sna - 0.18 * sin(qx0 * 1.1 + seed * 9.0);
                        float startSide = qx0 * tsB + qy0 * ssB;
                        float startDown = qx0 * tdB + qy0 * sdB;
                        float lenT = C.w * (tk == 0 ? 1.0 : 0.54 + 0.20 * woundHash(seed * 41.0));
                        float dAlong = bD - startDown;
                        float rw = (tk == 0 ? 0.12 : 0.09) + 0.07 * severity;
                        float bead = 1.0 + 0.78 * smoothstep(lenT * 0.62, lenT * 0.84, dAlong) * (1.0 - smoothstep(lenT * 0.88, lenT, dAlong));
                        float rWave = 0.18 * sin(max(dAlong, 0.0) * 0.62 + seed * 19.0 + ftk * 2.4) +
                                      0.07 * sin(max(dAlong, 0.0) * 1.45 - ftk * 1.7);
                        float offA = bA - startSide - rWave;
                        float tr = (1.0 - smoothstep(rw * bead * 0.42, rw * bead, abs(offA))) *
                                   smoothstep(-0.18, 0.28, dAlong) * (1.0 - smoothstep(lenT * 0.84, lenT, dAlong)) * splitSkin;
                        if (tr > trBest) { trBest = tr; trCross = clamp(offA / max(rw * bead, 0.04), -1.0, 1.0); }
                    }
                    if (trBest > 0.002) {
                        tint *= mix(vec3(1.0), bloodFilm(0.36 + 0.40 * trBest, 1.0 - splitWet), trBest);
                        touch = max(touch, trBest);
                        wet += trBest * splitWet * 0.82;
                        tilt += sideB * (trCross * 0.68 * trBest * splitWet);
                    }
                }
            }
            if (layer > 0.05) {
                float dentRad = max(A.w * 0.82, 1.0);
                float dentWarp = 0.84 + 0.34 * woundFbm(q * (1.3 / max(dentRad * 0.4, 0.8)) + vec2(seed * 29.0, seed * 11.0));
                float rDent = length(q) / (dentRad * dentWarp);
                if (rDent < 1.08) {
                    float dentFall = (1.0 - smoothstep(0.18, 1.0, rDent)) * stick;
                    float dentRim = smoothstep(0.06, 0.56, rDent) * (1.0 - smoothstep(0.56, 1.04, rDent)) * stick;
                    float bowlWeight = 1.38 * metal + 0.85 * wood + 0.72 * stone + 0.38 * leather;
                    dentTilt -= (t * q.x + s * q.y) / dentRad * (severity * dentRim * bowlWeight);
                    metalDentSpec = max(metalDentSpec, dentRim * severity * metal);
                    float bluntTouch = dentRim * severity * 0.85 * (metal + wood + stone);
                    // Material-specific blunt surface abrasion:
                    float scrape = woundValueNoise(vec2(q.x * 1.6 + seed * 31.0, q.y * 7.5 - seed * 17.0));
                    float patchN = woundFbm(q * 1.9 + vec2(seed * 41.0, seed * 13.0));
                    if (metal > 0.01) {
                        float scuff = dentFall * smoothstep(0.48, 0.80, 0.62 * scrape + 0.38 * patchN) * severity;
                        metalDamage = max(metalDamage, scuff * metal * 0.90);
                        tint *= mix(vec3(1.0), vec3(0.74, 0.74, 0.75), dentFall * 0.24 * severity * metal);
                        bluntTouch = max(bluntTouch, max(scuff * 1.35, dentFall * 0.55 * severity) * metal);
                    }
                    if (wood > 0.01) {
                        float grainSplit = dentFall * smoothstep(0.56, 0.84, scrape) * severity;
                        vec3 woodCrush = mix(vec3(0.56, 0.48, 0.40), vec3(1.38, 1.12, 0.78) * surfLift, grainSplit * 0.75);
                        tint *= mix(vec3(1.0), woodCrush, dentFall * (0.45 + 0.35 * grainSplit) * severity * wood);
                        bluntTouch = max(bluntTouch, dentFall * (0.75 + 0.25 * grainSplit) * severity * wood);
                    }
                    if (stone > 0.01) {
                        float spall = smoothstep(0.30, 0.70, 0.55 * patchN + 0.45 * scrape) * severity;
                        float pitCore = (1.0 - smoothstep(0.12, 0.52, rDent)) * stick * severity;
                        vec3 stoneDust = vec3(1.64, 1.58, 1.48) * surfLift;
                        tint *= mix(vec3(1.0), stoneDust, dentRim * spall * 0.92 * stone);
                        tint *= mix(vec3(1.0), vec3(0.18, 0.17, 0.16), pitCore * 0.82 * stone);
                        bluntTouch = max(bluntTouch, max(dentRim * spall, pitCore) * stone);
                    }
                    if (leather + cloth > 0.01) {
                        float smudge = dentFall * smoothstep(0.32, 0.78, patchN) * severity;
                        vec3 tanScuff = mix(vec3(0.68, 0.64, 0.60), vec3(1.16, 0.90, 0.66) * surfLift, leather * smoothstep(0.55, 0.85, scrape) * 0.65);
                        tint *= mix(vec3(1.0), tanScuff, smudge * (0.44 * leather + 0.34 * cloth));
                        bluntTouch = max(bluntTouch, smudge * 0.85);
                    }
                    // Bloody mace / warhammer transfers crimson impact smudge onto any struck material:
                    if (bloodLoad > 0.02) {
                        float bSmudge = dentFall * smoothstep(0.30, 0.72, patchN) * bloodLoad;
                        tint *= mix(vec3(1.0), bloodFilm(0.28 + 0.32 * severity, 1.0 - aux), bSmudge * 0.82);
                        wet += bSmudge * aux * (1.0 - 0.70 * cloth) * 0.55;
                        bluntTouch = max(bluntTouch, bSmudge * 0.92);
                    }
                    touch = max(touch, clamp(bluntTouch, 0.0, 1.0));
                }
            }
            continue;
        }
        // Cuts & thrusts across all 6 materials (anatomical flesh on bare skin; frayed tear on cloth; raw-tan corium gouge on
        // leather; V-grooved steel scratch on metal; splintered notch on wood; chipped mortar gouge on dungeon stone!):
        float a, taper, wobble, x, inside, lip, smear;
        woundCutShape(q, A.w, C.z, severity, seed, a, taper, wobble, x, inside, lip);
        float sideSign = sign(q.y - wobble);
        float facing = dot(worldUp.xyz, s) * sideSign;
        vec3 cut = woundCutSkinTint(q, a, x, inside, lip, severity, aux, seed, facing, bony, smear);
        float effSmear = smear * bloodLoad;

        float cutLipSlope = sideSign * taper * (smoothstep(0.62, 0.98, x) * (1.0 - smoothstep(0.98, 1.68, x)) -
                                                0.40 * (1.0 - smoothstep(0.40, 0.85, x))) * severity * (1.0 - scar);
        tilt += s * (cutLipSlope * 0.78 * stick * (1.0 - metal - wood - stone) * (1.0 - baked * (1.0 - layer)));

        vec3 down = refN * dot(worldUp.xyz, refN) - worldUp.xyz;
        bool hasDown = dot(down, down) > 0.04;
        if (hasDown) down = normalize(down);
        float rag = 0.26 * (woundFbm(vec2(q.x * 2.6 + seed * 17.0, seed * 9.0)) - 0.5);
        float xs = abs(q.y - wobble) / max(C.z * (0.65 + 0.45 * severity) * taper, 0.05) + rag;
        float slit = taper > 0.0 ? 1.0 - smoothstep(0.52, 0.90, xs) : 0.0;
        float threadTex = woundValueNoise(vec2(q.x * 6.5 + seed * 23.0, q.y * 6.5 - seed * 11.0));
        float fray = taper * smoothstep(0.68, 0.94, xs) * (1.0 - smoothstep(1.00, 1.68, xs)) * smoothstep(0.32, 0.68, threadTex);

        // Bounded capillary shift (`<= 3.66 cm`) so heavy `C.w` never stretches cloth stains infinitely or clips `reach`!
        float downShift = hasDown ? min(max(dot(d, down), 0.0) * 0.22, 1.5 + 0.18 * min(C.w, 12.0)) : 0.0;
        vec2 qSoak = q - (hasDown ? vec2(dot(t, down), dot(s, down)) * downShift : vec2(0.0));
        float spread = A.w * 0.34 + C.z * 2.1 + min(C.w, 10.0) * 0.32 + 1.5 * severity;
        float soakNoise = 0.76 + 0.44 * woundFbm(qSoak * 0.65 + vec2(seed * 7.0, seed * 29.0));
        float fiberGrain = 0.92 + 0.14 * woundValueNoise(q * 2.8 + vec2(seed * 13.0, seed * 31.0));
        float e = length(vec2(qSoak.x / max(A.w * 1.12 + min(C.w, 10.0) * 0.15, 0.6), qSoak.y / max(spread, 0.6))) * soakNoise * fiberGrain;
        float soakCore = (1.0 - smoothstep(0.35, 0.88, e)) * (0.58 + 0.42 * severity) * bloodLoad;
        float soakHalo = (1.0 - smoothstep(0.65, 1.08, e)) * (0.35 + 0.35 * severity) * bloodLoad;
        float soak = max(soakCore, soakHalo * 0.65);
        float tide = smoothstep(0.72, 0.92, e) * (1.0 - smoothstep(0.92, 1.08, e)) * bloodLoad;
        float clothFold = clamp((0.12 - surfLinLuma) * 2.2, 0.0, 0.32);
        vec3 stain = bloodFilm((0.46 + 0.32 * soakCore + clothFold), 1.0 - aux);

        // 1. Cloth / gambeson: torn dark slit + pale frayed linen/padding fibers (+ capillary blood soak when `bloodLoad > 0`):
        vec3 fabric = mix(vec3(1.0), stain, soak * 0.90);
        fabric = mix(fabric, stain * 0.72, tide * 0.42);
        vec3 rawThread = mix(vec3(0.96, 0.88, 0.76) * surfLift, stain, (0.36 + 0.30 * aux) * bloodLoad);
        fabric = mix(fabric, rawThread, fray * 0.84);
        fabric = mix(fabric, vec3(0.06, 0.03, 0.03), slit * 0.92);

        // 2. Leather / suede: parted dark cut + warm raw-tan corium inner edge + matte scuff (+ blood smear when `bloodLoad > 0`):
        float scuffBand = taper * (1.0 - smoothstep(0.85, 2.2, xs)) * (0.5 + 0.5 * fiberGrain);
        vec3 leatherBase = mix(vec3(1.0), vec3(0.76, 0.68, 0.60), scuffBand * 0.32 * severity);
        leatherBase = mix(leatherBase, bloodFilm(0.24 + 0.36 * severity, 1.0 - aux), soak * 0.84);
        vec3 coriumRim = mix(vec3(1.24, 0.92, 0.64) * surfLift, stain, 0.55 * bloodLoad);
        vec3 leatherCut = mix(leatherBase, coriumRim, fray * 0.80);
        leatherCut = mix(leatherCut, vec3(0.07, 0.035, 0.025), slit * 0.90);

        // 3. Metal (plate/mail/iron/blade): shadowed V-groove nadir flanked by bright glinting raw-steel burrs!
        float groove = taper > 0.0 ? (1.0 - smoothstep(0.14, 0.62, x)) * (1.0 - scar) : 0.0;
        float grooveNadir = taper > 0.0 ? (1.0 - smoothstep(0.0, 0.28, x)) * (1.0 - scar) : 0.0;
        float burr = taper > 0.0 ? smoothstep(0.20, 0.58, x) * (1.0 - smoothstep(0.58, 1.18, x)) * (1.0 - scar) : 0.0;
        dentTilt += s * (sideSign * (1.28 * burr - 0.88 * groove) * severity * stick * metal);
        float steelBright = (burr + 0.32 * groove * (1.0 - grooveNadir)) * (0.50 + 0.50 * severity);
        metalDamage = max(metalDamage, steelBright * stick * metal);
        vec3 plate = mix(vec3(1.0), bloodFilm(0.16 + 0.38 * effSmear, 1.0 - aux), effSmear * (1.0 - 0.80 * groove) * 0.92);
        plate = mix(plate, vec3(0.14, 0.14, 0.15), grooveNadir * 0.68);

        // 4. Wood (shields, doors, crates, barrels, tables): chopped dark notch + jagged pale heartwood splinters!
        float splinterTex = woundValueNoise(vec2(q.x * 2.2 + seed * 19.0, q.y * 9.5 - seed * 7.0));
        float splinter = taper * smoothstep(0.48, 0.86, xs) * (1.0 - smoothstep(0.92, 1.95, xs)) * smoothstep(0.28, 0.66, splinterTex);
        dentTilt += s * (sideSign * (0.95 * burr - 0.92 * groove) * severity * stick * wood);
        vec3 woodCut = mix(vec3(1.0), bloodFilm(0.20 + 0.36 * effSmear, 1.0 - aux), effSmear * 0.88);
        vec3 rawWood = mix(vec3(1.46, 1.18, 0.80) * surfLift, stain, 0.48 * bloodLoad);
        woodCut = mix(woodCut, rawWood, splinter * 0.88);
        woodCut = mix(woodCut, vec3(0.09, 0.06, 0.035), slit * 0.92);

        // 5. Stone / dungeon masonry: chipped dark fracture cleft + bright pulverized limestone/mortar rim!
        float chipTex = woundFbm(q * 2.8 + vec2(seed * 37.0, seed * 13.0));
        float chip = taper * smoothstep(0.36, 0.80, xs) * (1.0 - smoothstep(0.92, 2.35, xs)) * smoothstep(0.24, 0.66, chipTex);
        dentTilt += s * (sideSign * (1.08 * burr - 1.02 * groove) * severity * stick * stone);
        vec3 stoneCut = mix(vec3(1.0), bloodFilm(0.18 + 0.34 * effSmear, 1.0 - aux), effSmear * 0.88);
        vec3 rawStone = mix(vec3(1.62, 1.56, 1.46) * surfLift, stain, 0.48 * bloodLoad);
        stoneCut = mix(stoneCut, rawStone, chip * 0.90);
        stoneCut = mix(stoneCut, vec3(0.08, 0.075, 0.07), max(slit * 0.88, groove * 0.80));
)glsl" R"glsl(        // Healing into a scar on living bare skin:
        cut = woundScarApply(cut, taper, x, scar);
        inside *= 1.0 - scar;
        cut = mix(cut, vec3(1.0), baked * (1.0 - layer));
        cut = mix(cut, fabric, cloth);
        cut = mix(cut, leatherCut, leather);
        cut = mix(cut, plate, metal);
        cut = mix(cut, woodCut, wood);
        cut = mix(cut, stoneCut, stone);
        inside = inside * (1.0 - layer) + slit * (cloth + leather * 0.5);

        // Gravity blood sheeting & branching rivulets (active when `bloodLoad > 0` and `C.w > 0`):
        float run = 0.0;
        float effRunLen = C.w * bloodLoad;
        if (effRunLen > 0.05 && hasDown) {
            vec3 side = cross(refN, down);
            float below = dot(d, down), across = dot(d, side);
            float ts = dot(t, side), td = dot(t, down);
            float spanW = abs(ts) * A.w * 0.78 + C.z * 0.85;
            float cutDownAt = abs(ts) > 0.18 ? clamp(across / ts, -A.w * 0.86, A.w * 0.86) * td : A.w * abs(td) * 0.52;
            float sheetLen = min(effRunLen * (0.38 + 0.28 * severity), 6.0 + 7.5 * severity);
            float sAlong = below - cutDownAt;
            if (severity > 0.44 && sAlong > -0.45 && sAlong < sheetLen * 1.15) {
                float sTaper = 1.0 - 0.52 * clamp(max(sAlong, 0.0) / max(sheetLen, 0.5), 0.0, 1.0);
                float sNoise = 0.78 + 0.44 * woundFbm(vec2(across * 0.9 + seed * 19.0, max(sAlong, 0.0) * 0.45));
                float sWid = max(spanW * sTaper * sNoise, 0.35);
                float sheet = (1.0 - smoothstep(sWid * 0.55, sWid, abs(across))) *
                              smoothstep(-0.35, 0.55, sAlong) *
                              (1.0 - smoothstep(sheetLen * 0.52, sheetLen * 1.08, sAlong)) *
                              smoothstep(0.44, 0.86, severity);
                run = max(run, sheet * 0.86);
            }
            float thick = (0.15 + 0.22 * severity) * (1.0 + 0.75 * cloth);
            float runCross = 0.0;
            float downSign = abs(td) > 0.12 ? sign(td * ts) : (woundHash(seed * 19.0) > 0.5 ? 1.0 : -1.0);
            float hardSurf = metal + wood + stone;
            float activeStreams = clamp(1.0 + floor(severity * 3.6 - 1.2 * hardSurf), 1.0, 4.0);
            for (int k = 0; k < 4; ++k) {
                float fk = float(k);
                if (fk >= activeStreams) break;
                float hPos = woundHash(seed * 7.3 + fk * 4.17);
                float biased = mix(-0.68 + 1.36 * hPos, downSign * (0.12 + 0.68 * hPos), 0.55 * abs(td));
                float at = biased * spanW;
                float start = abs(ts) > 0.18 ? clamp(at / ts, -A.w * 0.86, A.w * 0.86) * td
                                             : A.w * abs(td) * (0.35 + 0.48 * hPos);
                if (abs(ts) <= 0.18) at = 0.55 * (fk - 0.5 * (activeStreams - 1.0)) * max(C.z, 0.4);
                float lenScale = (k == 0) ? (0.82 + 0.18 * woundHash(seed * 5.1))
                                          : (0.34 + 0.54 * woundHash(seed * 3.0 + fk * 2.7 + 5.0));
                float len = effRunLen * lenScale * (1.0 - 0.28 * hardSurf);
                float streamW = thick * (k == 0 ? 1.08 : (0.68 + 0.36 * woundHash(seed * 13.0 + fk)));
                float along = below - start;
                float bead = 1.0 + (1.0 - cloth) * 0.80 * smoothstep(len * 0.62, len * 0.84, along) * (1.0 - smoothstep(len * 0.88, len, along));
                float meander = (0.24 * sin(max(along, 0.0) * 0.46 + fk * 2.3 + seed * 11.0) +
                                 0.11 * sin(max(along, 0.0) * 1.25 - fk * 2.7)) * (1.0 - 0.35 * cloth);
                float offset = across - at - meander;
                float line = 1.0 - smoothstep(streamW * bead * 0.42, streamW * bead, abs(offset));
                float here = line * smoothstep(-0.22, 0.32, along) * (1.0 - smoothstep(len * 0.82, len, along));
                if (here > run) { run = here; runCross = clamp(offset / max(streamW * bead, 0.05), -1.0, 1.0); }
            }
            float runOut = run * (1.0 - 0.88 * inside * (1.0 - layer));
            float depth = runOut * sqrt(max(1.0 - runCross * runCross, 0.0)) * (0.62 + 0.42 * severity);
            cut = mix(cut, bloodFilm(0.28 + 0.65 * depth, 1.0 - aux), runOut * (1.0 - 0.35 * cloth));
            tilt += side * (runCross * 0.82 * runOut * (1.0 - cloth) * aux);
            run = runOut;
        }
        if (abs(woundDebug - 1.0) < 0.5) {
            vec3 neonCut = vec3(0.0, 1.0, 0.95);
            cut = mix(cut, neonCut * 2.5, max(inside, slit));
            cut = mix(cut, neonCut * 2.0, run);
        }
        tint *= mix(vec3(1.0), cut, stick);
        float surfMark = (1.0 - layer) * max(inside, max(lip, smear * 0.85)) * (1.0 - baked * (1.0 - layer)) +
                         cloth * max(max(slit, fray), max(soak, tide * 0.6)) +
                         leather * max(max(slit, fray), max(soak, scuffBand * 0.55 * severity)) +
                         metal * max(max(groove, burr), effSmear * 0.95) +
                         wood * max(max(slit, splinter), max(groove * 0.75, effSmear * 0.92)) +
                         stone * max(max(slit, chip), max(groove * 0.85, effSmear * 0.92));
        touch = max(touch, clamp(max(surfMark, run) * stick, 0.0, 1.0));
        float cavitySpec = mix(0.14, 1.0, smoothstep(0.32, 0.88, x));
        float cutWet = ((inside * cavitySpec * (0.45 + 0.45 * severity) + lip * (1.0 - layer) * 0.62) * (1.0 - scar) + 0.68 * run) * bloodLoad;
        wet += cutWet * stick * aux * (1.0 - 0.68 * cloth);
    }
    // Flung spatters on walls, pillars, doors, crates, and non-floor props (projected in the surface's own tangent plane).
    vec3 uFloor = normalize(worldUp.xyz);
    vec3 tFloor1 = normalize(abs(uFloor.y) < 0.9 ? cross(uFloor, vec3(0.0, 1.0, 0.0)) : cross(uFloor, vec3(1.0, 0.0, 0.0)));
    bool skipDrips = false;
    if (woundMaskOn >= 0.0) {
        vec4 dm = texture2D(woundMask, uv);
        float dSlot = maskSlot(dm.g);
        // dm.b < 0.95 is the visible player body (dm.r is behind-wall occlusion!); nonObjectMaskSlot excludes
        // held weapons and character apparel while allowing static doors, crates, pillars, and rough walls.
        skipDrips = dm.b < 0.95 || nonObjectMaskSlot(dSlot);
    }
    for (int j = 0; j < 48; ++j) {
        if (skipDrips || float(j) >= dripCount) break;
        vec4 D = dripA[j];
        bool wallHit = D.w < 0.0;
        float packed = floor(abs(D.w) + 0.5);
        float dry = mod(packed, 128.0) / 127.0;
        float q1 = floor(packed / 128.0);
        float radius = max(mod(q1, 128.0) * 0.1, 0.2);
        float q2 = floor(q1 / 128.0);
        float dSeed = mod(q2, 64.0) / 63.0;
        float streakCls = floor(q2 / 64.0);
        vec3 d = p - D.xyz;
        float h = dot(d, uFloor);
        if (h > 30.0 || h < -95.0) continue;
        if (!near) { n = viewNormal(uv, p); near = true; }
        if (abs(dot(n, uFloor)) >= 0.78) continue;
        float normDist = abs(dot(d, n));
        float maxNorm = wallHit ? 18.0 : 6.0;
        if (normDist >= maxNorm) continue;
        float normFade = 1.0 - smoothstep(maxNorm * 0.55, maxNorm, normDist);
        vec3 tWall1 = cross(n, uFloor);
        tWall1 = dot(tWall1, tWall1) > 1e-4 ? normalize(tWall1) : tFloor1;
        vec3 tWall2 = cross(n, tWall1);
        if (dot(tWall2, uFloor) < 0.0) tWall2 = -tWall2;
        vec3 sWall = d - n * dot(d, n);
        float slashTilt = (woundHash(dSeed * 43.0 + 1.7) - 0.5) * (0.4 + 0.25 * streakCls);
        float cs = cos(slashTilt), sn = sin(slashTilt);
        float rawX = dot(sWall, tWall1), rawY = dot(sWall, tWall2);
        float wx = rawX * cs - rawY * sn, wy = rawX * sn + rawY * cs;
        float elong = 1.0 + 0.55 * streakCls;
        float runLen = radius * (1.4 + (2.4 + 0.55 * streakCls) * clamp(dry * 3.2 + 0.18, 0.0, 1.0));
        float runWave = 0.16 * radius * sin(rawY * 0.85 + dSeed * 29.0);
        float runW = radius * (0.14 + 0.08 * woundHash(dSeed * 17.0));
        float runStreak = rawY < 0.0 && rawY > -runLen
                              ? (1.0 - smoothstep(runW, runW * 2.1, abs(rawX + runWave))) *
                                    (1.0 - smoothstep(runLen * 0.72, runLen, -rawY))
                              : 0.0;
        float maxExtent = radius * (1.5 + elong * 1.15);
        if (length(vec2(rawX, rawY)) > maxExtent && runStreak <= 0.001) continue;
        float angle = atan(wy, wx);
        float fingers = 5.0 + floor(woundHash(dSeed * 61.0) * 8.0);
        float rimAmp = 0.14 + 0.20 * woundHash(dSeed * 31.0);
        float rim = 1.0 + rimAmp * sin(angle * fingers + dSeed * 37.0) + 0.09 * sin(angle * (fingers * 2.0 + 3.0) - dSeed * 83.0);
        float r;
        if (streakCls >= 2.5) {
            float uS = wy / (radius * elong);
            float pinch = uS > 0.0 ? pow(max(1.0 - clamp(uS, 0.0, 1.0), 1e-4), 0.52) * (0.78 + 0.30 * sin(uS * 8.0 + dSeed * 19.0)) : 1.0;
            r = uS > 0.0 ? (uS > 1.05 ? 2.0 : abs(wx) / max(radius * 0.78 * pinch * rim, 0.05))
                         : length(vec2(wx / (radius * 0.85), wy / radius)) / rim;
        } else {
            r = length(vec2(wx, wy > 0.0 ? wy / (0.85 + 0.25 * elong) : wy * 0.72)) / (radius * rim);
        }
        float mainDrop = 1.0 - smoothstep(0.65, 1.0, r);
        vec2 pWall = vec2(wx, wy);
        float sat = 0.0;
        int satN = 2 + int(floor(woundHash(dSeed * 71.0) * 3.9));
        for (int sk = 0; sk < 5; ++sk) {
            if (sk >= satN) break;
            float fsk = float(sk);
            float sa = dSeed * 6.28318 + fsk * 1.7 + 0.45 * sin(dSeed * 19.0 + fsk * 2.9);
            float sDist = radius * (1.35 + 1.25 * woundHash(dSeed * 13.0 + fsk * 5.3));
            vec2 sc = vec2(cos(sa) * sDist * 0.9, sin(sa) * sDist + (streakCls >= 2.5 ? radius * elong * 0.35 : 0.0));
            float sr = radius * (0.11 + 0.19 * woundHash(dSeed * 47.0 + fsk * 3.7));
            sat = max(sat, (1.0 - smoothstep(0.5, 1.0, length(pWall - sc) / max(sr, 0.06))) * 0.85);
        }
        float m = max(max(mainDrop, runStreak * 0.92), sat) * normFade;
        if (m <= 0.001) continue;
        float rimFrac = clamp(r, 0.0, 1.0);
        float localDry = clamp(dry + rimFrac * 0.35 * (1.0 - runStreak), 0.0, 1.0);
        float coffeeRing = 1.0 + 0.32 * smoothstep(0.65, 0.95, rimFrac);
        float body = max(1.0 - smoothstep(0.55, 1.0, rimFrac), runStreak * 0.82);
        float thickness = mix(0.35 + 0.65 * body, 0.25 + 0.5 * coffeeRing * smoothstep(0.6, 0.95, rimFrac), localDry) *
                          (0.45 + 0.55 * clamp(radius / 3.2, 0.0, 1.0));
        vec3 bloodColor = bloodFilm(thickness, localDry);
        if (abs(woundDebug - 1.0) < 0.5) bloodColor = vec3(0.1, 1.0, 0.35) * 2.2;
        tint *= mix(vec3(1.0), bloodColor, m);
        touch = max(touch, clamp(m * 1.25, 0.0, 1.0));
        float fresh = m * (1.0 - localDry);
        wet += fresh;
        float edgeFall = smoothstep(0.5, 0.8, rimFrac) * (1.0 - smoothstep(0.85, 1.05, rimFrac));
        if (dot(sWall, sWall) > 1e-4) tilt += normalize(sWall) * (1.6 * edgeFall * fresh * mainDrop);
    }
)glsl" R"glsl(    // The floor layer: pools, drops and flung streaks laid down where they landed and kept. Thickness is a
    // pool's depth; drying thins its middle and gathers its solids at the rim (the slope is steepest there).
    float layerWhy = 0.0, layerFloor = 1.0, floorWet = 0.0, floorRough = 0.07;
    if (bloodMapTime.x >= 0.0) { // not masked by the held item: its mask is wider than the item (a halo); the height test below keeps blood off it
        vec4 layer = bloodLayerAt(p, layerWhy);
        if (layer.x > 0.0 || (layerWhy > 2.5 && woundDebug > 1.5)) {
            if (!near) {
                n = viewNormal(uv, p);
                near = true;
            }
            layerFloor = layerFloorAt(p, n) ? 1.0 : dot(n, uFloor) < 0.72 ? 0.0 : -1.0; // -1: faces up but not flat
            if (layerFloor > 0.5 && layer.x > 0.0) {
                float t = layer.x, dry = layer.y;
                // Keep outer silhouette `m` 100% driven by world-space B-spline `t` so pool/drop edges stay silky-smooth
                // and camera-invariant; apply symmetric 4-tap plank-seam/mortar relief strictly to internal absorption/drying!
                float m = floorBloodCover(t); // t is a depth in cm now: the shared rule (wound_glsl.h)
                float floorLuma = dot(color, vec3(0.299, 0.587, 0.114));
                float pDist = -p.z, dTol = 2.5 + 0.015 * pDist;
                vec2 oX = vec2(texel.x * 1.5, 0.0), oY = vec2(0.0, texel.y * 1.5);
                float wXp = step(abs(distanceAt(uv + oX) - pDist), dTol);
                float wXn = step(abs(distanceAt(uv - oX) - pDist), dTol);
                float wYp = step(abs(distanceAt(uv + oY) - pDist), dTol);
                float wYn = step(abs(distanceAt(uv - oY) - pDist), dTol);
                float wSum = wXp + wXn + wYp + wYn;
                float neighLuma = wSum > 0.5 ? (
                    wXp * dot(texture2D(sceneTex, uv + oX).rgb, vec3(0.299, 0.587, 0.114)) +
                    wXn * dot(texture2D(sceneTex, uv - oX).rgb, vec3(0.299, 0.587, 0.114)) +
                    wYp * dot(texture2D(sceneTex, uv + oY).rgb, vec3(0.299, 0.587, 0.114)) +
                    wYn * dot(texture2D(sceneTex, uv - oY).rgb, vec3(0.299, 0.587, 0.114))) / wSum : floorLuma;
                float crevice = clamp((neighLuma - floorLuma) / max(neighLuma, 0.06), -0.35, 0.65);
                float tCrevice = max(t * (1.0 + 0.55 * crevice), 0.0);
                float localDry = clamp(dry * (1.0 - 0.28 * max(crevice, 0.0)), 0.0, 1.0);
                float thickness = floorFilmPerCm * tCrevice; // the film value of floorBloodTint, with the crevice's share
                float slope = length(layer.zw);
                float rim = smoothstep(0.005, 0.033, slope) * (1.0 - smoothstep(0.03, 0.17, t)); // in cm (was a third of this scale)
                // Dried blood is a dark crust, not a clear film. It kept 45% of its depth when dry, so an old pool
                // went pale in the middle. It keeps 90% now, with a thicker rim.
                thickness = mix(thickness, thickness * (0.90 + 0.5 * rim), localDry);
                vec3 c = min(bloodFilm(thickness, localDry), gameBloodTint); // never brighter than the game's own blood (wound_glsl.h)
                if (abs(woundDebug - 1.0) < 0.5) c = vec3(0.1, 1.0, 0.35) * 2.2;
                tint *= mix(vec3(1.0), c, m);
                touch = max(touch, m);
                float fresh = m * (1.0 - localDry) * mix(0.15, 1.0, smoothstep(0.01, 0.08, t)); // a film or a speck does not shine as a pool does
                wet += fresh;
                // A thin film on planks takes the wood's roughness; only a deep pool is smooth.
                floorWet = fresh;
                floorRough = mix(0.34, 0.10, clamp(t * 7.5, 0.0, 1.0));
                // The liquid's surface slopes down towards its thin edge: the normal tips that way. The
                // layer's world x and z axes in view space are the rows' first and third components.
                vec3 slopeView = levelRow0.xyz * layer.z + levelRow2.xyz * layer.w;
                float slopeLen = length(slopeView);
                if (slopeLen > 1e-5) tilt -= slopeView / slopeLen * min(slopeLen * 36.0, 1.2) * fresh;
            }
        }
    }
    if (capCount > 0.0) capSheets(p, tint, wet, near, n, touch);
    if (woundDebug > 1.5) {
        // Diagnostics: the box in faint blue; the layer's verdict here: yellow outside the window, magenta
        // the surface is not within the height band below the source, cyan not facing up, orange facing up
        // but not flat (a body, a foot), green blood.
        vec3 base = toLight(color);
        vec3 code = vec3(0.0, 0.0, 0.5);
        float weight = 0.25;
        if (layerWhy > 0.5 && layerWhy < 1.5) { code = vec3(1.0, 1.0, 0.0); weight = 0.6; }
        else if (layerWhy > 1.5 && layerWhy < 2.5) { code = vec3(1.0, 0.0, 1.0); weight = 0.6; }
        else if (layerWhy > 2.5) {
            code = layerFloor > 0.5 ? vec3(0.0, 1.0, 0.0) : layerFloor < -0.5 ? vec3(1.0, 0.5, 0.0) : vec3(0.0, 1.0, 1.0);
            weight = 0.7;
        }
        return toStored(mix(base, code, weight));
    }
    // Drops in the air, in front of everything else here.
    if (fallCount > 0.0) {
        vec3 lit0 = toLight(color);
        vec4 bead = fallAt(normalize(p), length(p), dot(lit0, vec3(0.2126, 0.7152, 0.0722)));
        if (bead.a > 0.0) {
            touch = max(touch, bead.a);
            vec3 under = near ? lit0 * tint : lit0;
            return toStored(clamp(mix(under, bead.rgb, bead.a), 0.0, 1.0));
        }
    }
    if (!near) return color;
    vec3 lit = toLight(color);
    float level = dot(lit, vec3(0.2126, 0.7152, 0.0722));
    lit *= tint;
    metalDamage = min(metalDamage, 1.0);
    metalDentSpec = min(metalDentSpec, 1.0);
    float dentMag = min(length(dentTilt), 1.0);
    if ((metalDamage > 0.002 || dentMag > 0.005) && abs(woundDebug - 1.0) > 0.5) {
        // 3D concave plate/wood/stone dents & exposed raw steel along sword gouges / warhammer scuffs:
        vec3 rawNMetal = n + dentTilt;
        vec3 nMetal = dot(rawNMetal, rawNMetal) > 1e-4 ? normalize(rawNMetal) : n;
        if (dot(nMetal, n) < 0.2) nMetal = n;
        vec3 vDir = normalize(-p);
        float nvM = clamp(dot(nMetal, vDir), 1e-3, 1.0);
        float fresnelM = 0.56 + 0.44 * pow(1.0 - nvM, 5.0);
        float incM = clamp(level / 0.26, 0.08, 2.2);
        vec3 specM;
        float dentDiffShift = 0.0;
        if (gameLightUp.w > 0.5) {
            vec3 mDif, mSpc, baseDif, baseSpc;
            float mReach, baseReach;
            gameLighting(p, nMetal, vDir, 0.19, mDif, mSpc, mReach);
            gameLighting(p, n, vDir, 0.32, baseDif, baseSpc, baseReach);
            specM = mSpc / max(mReach, 1e-4);
            float lumShift = dot(mDif - baseDif, vec3(0.2126, 0.7152, 0.0722)) / max(mReach, 1e-4);
            dentDiffShift = clamp(lumShift, -0.55, 0.55);
        } else {
            float a2 = 0.19 * 0.19 * 0.19 * 0.19;
            vec3 L = normalize(worldUp.xyz * 0.8 + vec3(0.0, 0.0, 0.6));
            vec3 H = normalize(L + vDir);
            float NH = max(dot(nMetal, H), 0.0), NL = max(dot(nMetal, L), 0.0);
            float dn = NH * NH * (a2 - 1.0) + 1.0;
            float D = a2 / (3.14159 * dn * dn);
            specM = vec3(min(D, 35.0) * NL / max(4.0 * nvM * max(NL, 0.05), 1.0) * NL);
            dentDiffShift = clamp(NL - max(dot(n, L), 0.0), -0.55, 0.55);
        }
        lit *= clamp(1.0 + dentDiffShift * 0.85, 0.42, 1.55);
        lit = mix(lit, max(lit * 1.45, vec3(level * 0.52)), metalDamage * 0.52);
        lit += min(specM * fresnelM * incM, vec3(1.35)) * max(metalDamage * 0.85, metalDentSpec * 0.38);
    }
    wet = min(wet, 1.0);
    if (wet > 0.0 && abs(woundDebug - 1.0) > 0.5) {
        // The liquid's surface: the scene's normal tipped by armour dents and its own meniscus. Smooth while fresh.
        // Floor blood: the highlight uses the floor's own normal and the film's roughness. The normal came from
        // the depth of each pixel, which is noisy on planks, with a mirror roughness for every film: single
        // pixels flashed white (the shimmer), and a far pool at a low angle went white all over.
        float floorShare = clamp(floorWet / max(wet, 1e-4), 0.0, 1.0);
        float wetRough = mix(0.07, floorRough, floorShare);
        vec3 rawNLiquid = mix(n, uFloor, floorShare) + dentTilt + tilt * (1.0 - 0.6 * floorShare);
        vec3 N = dot(rawNLiquid, rawNLiquid) > 1e-4 ? normalize(rawNLiquid) : n;
        if (dot(N, n) < 0.2) N = n;
        vec3 V = normalize(-p);
        float NV = clamp(dot(N, V), 1e-3, 1.0);
        float fresnel = 0.02 + 0.98 * pow(1.0 - NV, 5.0); // Schlick, F0 of a ~1.35 index liquid
        // Light reaching this spot, from its brightness before the blood over an albedo of about 0.3.
        float incident = clamp(level / 0.3, 0.0, 2.0);
        // The highlight (wet, Gloss 0.07): with the game's lights for this frame, the game's own GGX over each
        // of them in its colour, range and shaping (gameLighting), as a share of the light they bring; else the
        // fixed top/viewer light.
        vec3 spec;
        if (gameLightUp.w > 0.5) {
            vec3 gDif, gSpc;
            float gReach;
            gameLighting(p, N, V, wetRough, gDif, gSpc, gReach);
            spec = gSpc / max(gReach, 1e-4);
        } else {
            float alpha2 = wetRough * wetRough * wetRough * wetRough;
            vec3 L = normalize(worldUp.xyz * 0.8 + vec3(0.0, 0.0, 0.6));
            vec3 H = normalize(L + V);
            float NH = max(dot(N, H), 0.0), NL = max(dot(N, L), 0.0);
            float dn = NH * NH * (alpha2 - 1.0) + 1.0;
            float D = alpha2 / (3.14159 * dn * dn);
            // The geometry term's 1 / (4 NV NL) is held to at most 1: at grazing angles (NV near 0) it grew
            // without bound and turned whole pools white.
            spec = vec3(min(D, 60.0) * NL / max(4.0 * NV * max(NL, 0.05), 1.0) * NL);
        }
        // A highlight is at most 1.5 times the light's colour, and only where there is wet blood.
        lit += min(spec * fresnel * incident, vec3(mix(1.5, 0.45, floorShare))) * wet;
        // And the room it lies in: at grazing angles a wet surface mirrors the light around it. Kept faint
        // (at most 3% of the surface's light, below what thick blood itself returns), so the blood's colour
        // stays solid from every angle and only the sharp highlights come and go.
        lit += vec3(level) * min(fresnel - 0.02, 0.25) * 0.12 * wet;
    }
    return toStored(clamp(lit, 0.0, 1.0));
}

void main() {
    vec4 c = texture2D(sceneTex, uv);
    float touch = 0.0;
    vec3 marked = woundMarks(c.rgb, touch);
    float outA = woundMaskOn > -1.5 ? (1.0 - 0.90 * clamp(touch, 0.0, 1.0)) : c.a;
    gl_FragColor = vec4(marked, outA);
}
)glsl";

// Fire and smoke (fire.inl), their own pass before the finishing pass: drawn only inside the box that
// holds every volume. Each volume is marched front to back between the camera ray's entry into its
// bounding sphere and the scene's depth, so flames end where they meet a wall, the floor or a body.
// Flames emit (a black-body ramp from deep red at the edge to near white at the hot core) and smoke
// absorbs and scatters a little of the flames' light. The noise is a frame fixed to the world, rising
// over time, so the fire does not swim as the camera turns.
// The floor blood layer's marks (bloodLayerUpdate): each is drawn into the layer's texture over its own
// texel box (the quad's uv is the layer's), thickness adding in alpha, the source height and the time
// taking the maximum in red and green, so a wet mark re-wets whatever it lands on.
// Marks weapon stain texels (+1 px Supersample motion margin) as 254 in the held mask so bare steel detail spares them.
static const char* const gameBloodKeepShader = R"glsl(
void main() {
    vec3 w = vec3(0.2126, 0.7152, 0.0722);
    float d = 1.0 - min(min(dot(texture2D(sceneTex, uv).rgb, w),
                            min(dot(texture2D(sceneTex, uv + vec2(texel.x, 0.0)).rgb, w),
                                dot(texture2D(sceneTex, uv - vec2(texel.x, 0.0)).rgb, w))),
                        min(dot(texture2D(sceneTex, uv + vec2(0.0, texel.y)).rgb, w),
                            dot(texture2D(sceneTex, uv - vec2(0.0, texel.y)).rgb, w)));
    // Only mask heavy opaque blood clots (d >= 0.38) as 254; thin/residual stains (e.g. 0.018 passive trace)
    // keep the weapon's true steel/leather/wood material id so blade detail never vanishes after drawing blood!
    if (d < 0.38) discard;
    gl_FragColor = vec4(0.0, 0.0, 0.0, 254.0 / 255.0);
}
)glsl";

static const char* const fireShader = R"glsl(
uniform vec4 fireA[12];   // base centre, view space (cm); w: radius at the base (cm)
uniform vec4 fireB[12];   // base to the flame's top (cm); w: kind (0 fire, 1 a burning body, 2 a blade)
uniform vec4 fireC[12];   // intensity 0..1, seed, smoke 0..1, unused
uniform float fireCount;
uniform vec4 fireRect;    // screen box (uv min xy, max zw); outside it nothing to do
uniform vec4 fireLook;    // x seconds, y march steps, z 1 with smoke, w unused
uniform vec4 fireRight;   // world +x in view space (xyz)
uniform sampler3D fireNoise; // tiling smooth noise, 16 units a tile, four channels

float fireFbm(vec3 p) {
    vec4 a = texture3D(fireNoise, p * 0.0625);
    vec4 b = texture3D(fireNoise, p * 0.137 + 0.31);
    return a.r * 0.5 + b.g * 0.3 + a.b * 0.2;
}

// Deep red, orange, yellow, then white-hot: linear light, brighter than 1 at the core for the bloom.
vec3 fireRamp(float t) {
    t = clamp(t, 0.0, 1.4);
    return vec3(1.6, 0.42, 0.08) * smoothstep(0.02, 0.4, t) + vec3(0.0, 0.62, 0.16) * smoothstep(0.35, 0.8, t) +
           vec3(0.0, 0.18, 0.55) * smoothstep(0.8, 1.3, t);
}

void main() {
    if (uv.x < fireRect.x || uv.y < fireRect.y || uv.x > fireRect.z || uv.y > fireRect.w) {
        gl_FragColor = texture2D(sceneTex, uv);
        return;
    }
    float raw = texture2D(depthTex, uv).r;
    vec3 surface = viewPosition(uv, raw);
    vec3 ray = normalize(vec3((uv * 2.0 - 1.0 + projection.zw) / projection.xy, -1.0));
    float sceneT = raw >= skyDepth ? 1e6 : length(surface);
    vec3 light = vec3(0.0);
    float through = 1.0;   // how much of what lies behind still shows
    float jitter = noise();
    float time = fireLook.x;
    for (int i = 0; i < 12; ++i) {
        if (float(i) >= fireCount || through < 0.02) break;
        vec4 A = fireA[i], B = fireB[i], C = fireC[i];
        float height = length(B.xyz);
        if (height < 1.0) continue;
        vec3 axis = B.xyz / height;
        float kind = B.w, radius = A.w;
        float plume = kind < 0.5 && fireLook.z > 0.5 ? 3.2 : 1.0 + 0.6 * C.z * fireLook.z; // smoke rises above the flames
        float top = height * plume;
        // Bounding sphere of flames and plume.
        vec3 centre = A.xyz + axis * top * 0.5;
        float bound = top * 0.5 + radius * (1.0 + 0.9 * (plume - 1.0));
        float b = dot(ray, centre);
        float disc = b * b - dot(centre, centre) + bound * bound;
        if (disc <= 0.0) continue;
        float s = sqrt(disc);
        float t0 = max(b - s, 0.0), t1 = min(b + s, sceneT);
        if (t1 <= t0) continue;
        // Fewer steps for a far, small volume; the step count never drops below 4.
        float steps = clamp(fireLook.y * clamp(bound * 4.0 / max(t0, 1.0), 0.35, 1.0), 4.0, fireLook.y);
        float dt = (t1 - t0) / steps;
        vec3 side = normalize(fireRight.xyz - axis * dot(fireRight.xyz, axis));
        vec3 depthAxis = cross(axis, side);
        float scale = 1.0 / max(radius * 0.55, 2.0);   // noise features about half the base radius across
        for (int k = 0; k < 24; ++k) {
            if (float(k) >= steps || through < 0.02) break;
            vec3 p = ray * (t0 + (float(k) + jitter) * dt) - A.xyz;
            float h = dot(p, axis) / height;          // 0 at the base, 1 at the flame's top
            vec3 across = p - axis * (h * height);
            float r = length(across) / radius;          // 0 on the axis, 1 at the base's edge
            vec3 q = vec3(dot(across, side), h * height, dot(across, depthAxis)) * scale + C.y;
            // Flames: a teardrop narrowing to the top, licked by noise rising faster than the smoke.
            float lick = fireFbm(q - vec3(0.0, time * 2.6, 0.0));
            float width = pow(clamp(1.0 - h, 0.0, 1.0), kind > 1.5 ? 0.25 : 0.6) * (0.75 + 0.5 * lick);
            float flame = h > -0.05 && h < 1.1 ? smoothstep(0.0, 0.35, width - r) * (1.0 - smoothstep(0.7, 1.08, h + 0.3 * lick)) : 0.0;
            float density = flame * (0.6 + 0.8 * lick);
            if (density > 0.001) {
                float heat = density * (1.15 - h * 0.6) * (1.0 - r * 0.45);
                light += through * fireRamp(heat * 1.25) * density * C.x * dt * 0.045;
                through *= exp(-density * dt * 0.012);
            }
            // Smoke: above the flames, widening as it rises, drifting and thinning out.
            if (fireLook.z > 0.5 && C.z > 0.0 && h > 0.55) {
                float rise = h - 0.55;
                float wide = r / (0.55 + 0.45 * rise);
                float puff = fireFbm(q * 0.55 - vec3(0.4 * sin(time * 0.3 + C.y), time * 1.1, 0.0));
                float smoke = smoothstep(0.35, 0.75, puff + 0.45 - wide) * smoothstep(0.0, 0.5, rise) *
                              (1.0 - smoothstep(plume * 0.55, plume * 0.95, h)) * C.z;
                if (smoke > 0.001) {
                    // Lit from below by the flames, dark grey higher up.
                    vec3 tint = mix(vec3(0.5, 0.2, 0.06) * C.x, vec3(0.05, 0.048, 0.045), smoothstep(0.0, 0.8, rise));
                    float absorb = smoke * dt * 0.012;
                    light += through * tint * absorb;
                    through *= exp(-absorb * 1.6);
                }
            }
        }
    }
    vec4 scene = texture2D(sceneTex, uv);
    if (through >= 0.9999 && dot(light, light) <= 1e-10) {
        gl_FragColor = scene;
        return;
    }
    vec3 base = encoded > 0.5 ? pow(scene.rgb, vec3(2.2)) : scene.rgb;
    vec3 c = base * through + light;
    gl_FragColor = vec4(encoded > 0.5 ? pow(c, vec3(1.0 / 2.2)) : c, scene.a);
}
)glsl";

// Uniform names shared by all programs; a program that does not use one
// gets location -1, which glUniform ignores. Never treat -1 as a failure:
// drivers strip uniforms a shader does not read.
enum ViewUniform : unsigned {
    uScene, uDepth, uTexel, uProjection, uDepthLinear, uPixelScale, uEncoded,
    uStrength, uTaps, uWorldUp, uMaxBlur, uLens, uSmoothEdges, uVisor, uGhostA, uGhostB, uCondition,
    uAoHalf, uHalfSize, uAoStrength, uSharpen, uPreviousDepth, uSurfacesOn, uDofOn,
    uFrameOffset, uCurrent, uHistory, uToPrevious, uPreviousProjection, uHistoryWeight, uDofHalf, uCells, uExposure,
    uSilhouette, uSilhouetteOn, uMaskOn, uHeldDetail, uHeldNoise, uHeldData, uLevelRow0, uLevelRow1, uLevelRow2, uGameLight, uGameLightUp,
    uWoundA, uWoundB, uWoundC, uWoundM, uWoundMask, uWoundMaskOn, uWoundCount, uWoundRect, uDripA, uDripCount,
    uFireA, uFireB, uFireC, uFireCount, uFireRect, uFireLook, uFireRight, uFireNoise, uCapA, uCapB, uCapCount, uWoundDebug,
    uBloodMap, uBloodMapInfo, uBloodMapTime, uFallA, uFallB, uFallCount, viewUniformCount
};
static const char* const viewUniformNames[viewUniformCount] = {
    "sceneTex", "depthTex", "texel", "projection", "depthLinear", "pixelScale", "encoded",
    "strength", "taps", "worldUp", "maxBlur", "lens", "smoothEdges", "visor", "ghostA", "ghostB", "condition",
    "aoHalf", "halfSize", "aoStrength", "sharpen", "previousDepth", "surfacesOn", "dofOn",
    "frameOffset", "current", "history", "toPrevious", "previousProjection", "historyWeight", "dofHalf", "cells", "exposure",
    "silhouette", "silhouetteOn", "maskOn", "heldDetail", "heldNoise", "heldData", "levelRow0", "levelRow1", "levelRow2", "gameLight", "gameLightUp",
    "woundA", "woundB", "woundC", "woundM", "woundMask", "woundMaskOn", "woundCount", "woundRect", "dripA", "dripCount",
    "fireA", "fireB", "fireC", "fireCount", "fireRect", "fireLook", "fireRight", "fireNoise", "capA", "capB", "capCount", "woundDebug",
    "bloodMap", "bloodMapInfo", "bloodMapTime", "fallA", "fallB", "fallCount"};
struct ViewProgramUniforms { GLint at[viewUniformCount]; };
enum ViewProgram : unsigned {
    programAo, programDof, programFinish, programComposite, programResolve, programDofComposite,
    programMeter, programWounds, programFire, programGameBlood, programCount
};
static ViewProgramUniforms viewUniforms[8][programCount]; // [cue context][ViewProgram]; cueLock

// Why the effects are off, for first-person-status.json. Render thread writes
// under cueLock; the status writer reads after the flag publishes the text.
enum ViewEffectUnavailable : unsigned {
    viewHookMissing = 1, viewApiMissing = 2, viewTargetsFailed = 4, viewAoFailed = 8, // 16: the removed reflections
    viewDofFailed = 32, viewFaulted = 64, viewFinishFailed = 128, viewCompositeFailed = 256, viewResolveFailed = 512,
    viewDofCompositeFailed = 1024, viewMeterFailed = 2048, // 4096: the removed view-distance target
    viewWoundsFailed = 8192, viewFireFailed = 16384, viewBloodFailed = 32768,
    viewGameBloodFailed = 65536
};
static std::atomic<unsigned> viewEffectsUnavailable{0};
static char viewEffectsReason[256];
static std::atomic<bool> viewEffectsReasonSet{false};
static std::atomic<float> viewEffectsFocus{0.f};
static std::atomic<unsigned> viewEffectsDraws{0};

// Frames between full state audits of the view effects (about two seconds).
constexpr unsigned viewAuditFrames = 120;

// Why the last main-view frame drew no effects ("" when it drew), for first-person-status.json.
static std::atomic<const char*> viewEffectsSkip{""};
static void publishViewTargetSizes(int width, int height, int aoWidth, int aoHeight,
                                   int dofWidth, int dofHeight);
// Each reason a main-view frame drew no effects, counted (first-person-status.json view_effects_skip_counts).
struct ViewSkipCount { std::atomic<const char*> why{nullptr}; std::atomic<unsigned> count{0}; };
static ViewSkipCount viewSkipCounts[16], viewMissedReasons[16];
static std::atomic<unsigned> viewEffectsMissedSwaps{0};
static void countViewSkip(ViewSkipCount* table, const char* why) {
    if (!why || !*why) return;
    for (unsigned k = 0; k < 16; ++k) {
        const char* held = table[k].why.load(std::memory_order_relaxed);
        if (!held) {
            if (!table[k].why.compare_exchange_strong(held, why) && held != why) continue;
            held = why;
        }
        if (held == why) {
            table[k].count.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
}
static void skipViewEffects(const char* why) {
    countViewSkip(viewSkipCounts, why);
    viewEffectsSkip.store(why, std::memory_order_relaxed);
    if (why && *why)
        publishViewTargetSizes(0, 0, 0, 0, 0, 0);
}

static void noteViewEffectFailure(unsigned bit, const char* what, const char* detail = "") {
    viewEffectsUnavailable.fetch_or(bit, std::memory_order_relaxed);
    if (viewEffectsReasonSet.load(std::memory_order_acquire)) return;
    snprintf(viewEffectsReason, sizeof viewEffectsReason, "%s%s%s", what, *detail ? ": " : "", detail);
    for (char* c = viewEffectsReason; *c; ++c)
        if (*c == '\n' || *c == '\r') *c = ' ';
    viewEffectsReasonSet.store(true, std::memory_order_release);
}

static bool loadViewEffectsApi(gl::Api& g) {
    if (!loadGl(g.uniform1i, "glUniform1i") || !loadGl(g.uniform1f, "glUniform1f") ||
        !loadGl(g.uniform2f, "glUniform2f") || !loadGl(g.uniformMatrix4fv, "glUniformMatrix4fv") ||
        !loadGl(g.activeTexture, "glActiveTexture") ||
        !loadGl(g.getShaderInfoLog, "glGetShaderInfoLog") || !loadGl(g.getProgramInfoLog, "glGetProgramInfoLog") ||
        !loadGl(g.getBufferSubData, "glGetBufferSubData") || !loadGl(g.fenceSync, "glFenceSync") ||
        !loadGl(g.clientWaitSync, "glClientWaitSync") || !loadGl(g.deleteSync, "glDeleteSync") ||
        !loadGl(g.genFramebuffers, "glGenFramebuffers") || !loadGl(g.deleteFramebuffers, "glDeleteFramebuffers") ||
        !loadGl(g.bindFramebuffer, "glBindFramebuffer") ||
        !loadGl(g.framebufferTexture2D, "glFramebufferTexture2D") ||
        !loadGl(g.checkFramebufferStatus, "glCheckFramebufferStatus") ||
        !loadGl(g.blitFramebuffer, "glBlitFramebuffer"))
        return false;
    if (!loadGl(g.bindSampler, "glBindSampler")) g.bindSampler = nullptr;
    if (!loadGl(g.bindRenderbuffer, "glBindRenderbuffer") ||
        !loadGl(g.getRenderbufferParameteriv, "glGetRenderbufferParameteriv"))
        g.bindRenderbuffer = nullptr; // offscreen sampling stays off; the rest is unaffected
    if (!loadGl(g.framebufferRenderbuffer, "glFramebufferRenderbuffer"))
        g.framebufferRenderbuffer = nullptr; // the silhouette copies the sampling target's depth instead
    if (!loadGl(g.genQueries, "glGenQueries") || !loadGl(g.deleteQueries, "glDeleteQueries") ||
        !loadGl(g.queryCounter, "glQueryCounter") || !loadGl(g.getQueryObjectiv, "glGetQueryObjectiv") ||
        !loadGl(g.getQueryObjectui64v, "glGetQueryObjectui64v"))
        g.queryCounter = nullptr; // timings stay off; nothing else depends on them
    if (!loadGl(g.getInteger64v, "glGetInteger64v")) g.getInteger64v = nullptr; // no GPU lag reading
    if (!loadGl(g.getAttachmentParameter, "glGetFramebufferAttachmentParameteriv")) g.getAttachmentParameter = nullptr;
    if (!loadGl(g.uniform4fv, "glUniform4fv")) g.uniform4fv = nullptr; // the wounds stay undrawn
    // OpenGL 1.1 exports on Windows; wglGetProcAddress is not their loader on every ICD.
    g.genTextures = glGenTextures;
    g.deleteTextures = glDeleteTextures;
    g.bindTexture = glBindTexture;
    g.texParameteri = glTexParameteri;
    g.copyTexImage2D = glCopyTexImage2D;
    g.copyTexSubImage2D = glCopyTexSubImage2D;
    return true;
}

static GLuint compileViewShader(gl::Api& g, GLenum type, const char* const* parts, GLsizei count,
                                unsigned failure, const char* name) {
    const GLuint shader = g.createShader(type);
    if (!shader) {
        noteViewEffectFailure(failure, name, "glCreateShader failed");
        return 0;
    }
    g.shaderSource(shader, count, parts, nullptr);
    g.compileShader(shader);
    GLint ok = 0;
    g.getShaderiv(shader, glc::compileStatus, &ok);
    if (!ok) {
        char log[200]{};
        g.getShaderInfoLog(shader, sizeof log, nullptr, log);
        noteViewEffectFailure(failure, name, log);
        g.deleteShader(shader);
        return 0;
    }
    return shader;
}

// shared: an optional part between the prelude and the body (dofLens).
static GLuint buildViewProgram(gl::Api& g, const char* shared, const char* body, unsigned failure, const char* name,
                               ViewProgramUniforms& uniforms) {
    const char* const fragmentParts[] = {viewPrelude, shared ? shared : "", body};
    const GLuint vertex = compileViewShader(g, glc::vertexShader, &viewVertexShader, 1, failure, name);
    const GLuint fragment = vertex ? compileViewShader(g, glc::fragmentShader, fragmentParts, 3, failure, name) : 0;
    GLuint program = fragment ? g.createProgram() : 0;
    if (program) {
        g.attachShader(program, vertex);
        g.attachShader(program, fragment);
        g.bindAttribLocation(program, 0, "position");
        g.linkProgram(program);
        GLint ok = 0;
        g.getProgramiv(program, glc::linkStatus, &ok);
        g.detachShader(program, vertex);
        g.detachShader(program, fragment);
        if (!ok) {
            char log[200]{};
            g.getProgramInfoLog(program, sizeof log, nullptr, log);
            noteViewEffectFailure(failure, name, log);
            g.deleteProgram(program);
            program = 0;
        }
    }
    if (vertex) g.deleteShader(vertex);
    if (fragment) g.deleteShader(fragment);
    if (program)
        for (unsigned i = 0; i < viewUniformCount; ++i)
            uniforms.at[i] = g.getUniformLocation(program, viewUniformNames[i]);
    return program;
}

// Fullscreen quad plus the colour/depth copies, created once per context.
static bool prepareViewTargets(gl::Api& g, fp::CueResources& r) {
    if (r.viewVao && r.viewVbo && r.viewColor && r.viewDepth && r.viewDepthPrevious) return true;
    r.retireView(g);
    drainGl();
    g.genVertexArrays(1, &r.viewVao);
    g.genBuffers(1, &r.viewVbo);
    g.genTextures(1, &r.viewColor);
    g.genTextures(1, &r.viewDepth);
    g.genTextures(1, &r.viewDepthPrevious);
    GLint savedActive = 0, savedTexture = 0, savedVao = 0, savedBuffer = 0;
    g.getIntegerv(glc::activeTexture, &savedActive);
    g.getIntegerv(glc::textureBinding2D, &savedTexture);
    g.getIntegerv(glc::vertexArrayBinding, &savedVao);
    g.getIntegerv(glc::arrayBufferBinding, &savedBuffer);
    if (!r.viewVao || !r.viewVbo || !r.viewColor || !r.viewDepth || !r.viewDepthPrevious ||
        g.getError() != GL_NO_ERROR) {
        r.retireView(g);
        drainGl();
        return false;
    }
    // Sampler state belongs to the texture object; set it once here.
    g.bindTexture(GL_TEXTURE_2D, r.viewColor);
    g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::linear);
    g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::linear);
    g.texParameteri(GL_TEXTURE_2D, glc::wrapS, glc::clampToEdge);
    g.texParameteri(GL_TEXTURE_2D, glc::wrapT, glc::clampToEdge);
    for (GLuint depth : {r.viewDepth, r.viewDepthPrevious}) {
        g.bindTexture(GL_TEXTURE_2D, depth);
        g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::nearest); // depth must not blend across edges
        g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::nearest);
        g.texParameteri(GL_TEXTURE_2D, glc::wrapS, glc::clampToEdge);
        g.texParameteri(GL_TEXTURE_2D, glc::wrapT, glc::clampToEdge);
    }
    g.bindTexture(GL_TEXTURE_2D, GLuint(savedTexture));
    g.activeTexture(GLenum(savedActive));
    g.bindVertexArray(r.viewVao);
    g.bindBuffer(glc::arrayBuffer, r.viewVbo);
    const GLfloat quad[8] = {-1.f, -1.f, 1.f, -1.f, -1.f, 1.f, 1.f, 1.f};
    g.bufferData(glc::arrayBuffer, sizeof quad, quad, glc::staticDraw);
    g.vertexAttribPointer(0, 2, GL_FLOAT, 0, 0, nullptr);
    g.enableVertexAttribArray(0);
    g.bindVertexArray(GLuint(savedVao));
    g.bindBuffer(glc::arrayBuffer, GLuint(savedBuffer));
    if (g.getError() != GL_NO_ERROR) {
        r.retireView(g);
        drainGl();
        return false;
    }
    return true;
}

// Native-resolution occlusion and depth-of-field targets, plus half-float
// occlusion histories (8 bits would stall a slow blend on a step). Binds on
// unit 2 and leaves the entry framebuffer bound (0 for desktop, a VR eye target otherwise).
static bool prepareHalfTargets(gl::Api& g, fp::CueResources& r, int width, int height, GLuint entryFramebuffer,
                               bool needAo, bool needDof, bool temporal) {
    const int w = width, h = height, dw = w, dh = h;
    if (r.halfWidth != w || r.halfHeight != h) {
        r.retireHalf(g);
        r.halfWidth = w;
        r.halfHeight = h;
        r.dofWidth = dw;
        r.dofHeight = dh;
    }
    bool touchedGl = false;
    auto allocTarget = [&](unsigned& fbo, unsigned& tex, GLenum format, GLenum pixelFormat, GLenum type, GLenum filter,
                           int tw, int th) -> bool {
        if (fbo && tex) return true;
        if (!touchedGl) {
            g.activeTexture(glc::texture2);
            touchedGl = true;
        }
        if (!tex) g.genTextures(1, &tex);
        if (!fbo) g.genFramebuffers(1, &fbo);
        if (!tex || !fbo) return false;
        g.bindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GLint(format), tw, th, 0, pixelFormat, type, nullptr);
        g.texParameteri(GL_TEXTURE_2D, glc::minFilter, GLint(filter));
        g.texParameteri(GL_TEXTURE_2D, glc::magFilter, GLint(filter));
        g.texParameteri(GL_TEXTURE_2D, glc::wrapS, glc::clampToEdge);
        g.texParameteri(GL_TEXTURE_2D, glc::wrapT, glc::clampToEdge);
        g.bindFramebuffer(glc::framebuffer, fbo);
        g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, tex, 0);
        return g.checkFramebufferStatus(glc::framebuffer) == glc::framebufferComplete;
    };
    bool complete = true;
    // The composite filters the current results by depth itself; the resolve
    // reads a history between texels, where the camera saw it last frame. AO
    // uses only red, so its targets are single-channel.
    if (needAo) {
        complete = complete && allocTarget(r.halfFbo, r.halfTex, glc::r8, glc::red, GL_UNSIGNED_BYTE, glc::nearest, w, h);
        if (temporal) {
            const GLenum histFmt = glc::r16f;
            const GLenum histLayout = glc::red;
            complete = complete && allocTarget(r.historyFbo[0], r.historyTex[0], histFmt, histLayout, GL_FLOAT, glc::linear, w, h);
            complete = complete && allocTarget(r.historyFbo[1], r.historyTex[1], histFmt, histLayout, GL_FLOAT, glc::linear, w, h);
        }
    }
    if (needDof) {
        complete = complete && allocTarget(r.dofFbo, r.dofTex, glc::rgba8, GL_RGBA, GL_UNSIGNED_BYTE, glc::linear, dw, dh);
    }
    if (touchedGl) g.bindFramebuffer(glc::framebuffer, entryFramebuffer);
    if (!complete) {
        r.retireHalf(g);
        r.halfWidth = r.halfHeight = 0;
        return false;
    }
    publishViewTargetSizes(width, height, w, h, dw, dh);
    return true;
}

constexpr unsigned viewTextureUnits = 9; // scene, depth, masks, occlusion, blur, held noise, held data
constexpr unsigned heldNoiseUnit = 7;    // a 3D texture: its binding is saved and restored on its own
constexpr unsigned heldDataUnit = 8;     // the held items' and body parts' per-slot data

// The held-item noise: four independent channels of smooth value noise, 16 lattice
// cells a tile over 32 texels, with every mip level so the GPU fades detail finer
// than a pixel. Made once per context; false when 3D textures are unavailable.
constexpr GLenum texture3D = 0x806F, textureBinding3D = 0x806A, wrapR = 0x8072, linearMipmapLinear = 0x2703,
                 repeatWrap = 0x2901;
using TexImage3D = void(APIENTRY*)(GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
static TexImage3D heldTexImage3D = nullptr;
static bool prepareHeldNoise(gl::Api& g, fp::CueResources& r) {
    if (r.heldNoise) return true;
    if (!heldTexImage3D) heldTexImage3D = (TexImage3D)wglGetProcAddress("glTexImage3D");
    if (!heldTexImage3D) return false;
    // 64^3 16-bit C2 quintic value noise (4 texels per cell, 65535 levels): eliminates 8-bit
    // step facets and C1 cell-boundary creases when screen-space dFdx/dFdy differentiates height.
    constexpr int cells = 16, size = 64;
    static uint16_t lattice[4][cells * cells * cells];
    std::vector<uint16_t> texels(size_t(size) * size * size * 4);
    unsigned seed = 0x9E3779B9u;
    for (auto& channel : lattice)
        for (uint16_t& v : channel) {
            seed = seed * 1664525u + 1013904223u;
            v = uint16_t((seed >> 16) & 0xFFFFu);
        }
    auto smooth = [](float t) { return t * t * t * (t * (t * 6.f - 15.f) + 10.f); };
    for (int z = 0; z < size; ++z)
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                const float p[3] = {(x + 0.5f) * cells / size, (y + 0.5f) * cells / size, (z + 0.5f) * cells / size};
                int i[3];
                float f[3];
                for (int a = 0; a < 3; ++a) {
                    i[a] = int(std::floor(p[a]));
                    f[a] = smooth(p[a] - float(i[a]));
                }
                for (int c = 0; c < 4; ++c) {
                    float v = 0.f;
                    for (int corner = 0; corner < 8; ++corner) {
                        float w = 1.f;
                        int at[3];
                        for (int a = 0; a < 3; ++a) {
                            const int bit = (corner >> a) & 1;
                            w *= bit ? f[a] : 1.f - f[a];
                            at[a] = (i[a] + bit) & (cells - 1);
                        }
                        v += w * float(lattice[c][(at[2] * cells + at[1]) * cells + at[0]]);
                    }
                    texels[((z * size + y) * size + x) * 4 + c] = uint16_t(std::clamp(std::lround(v), 0l, 65535l));
                }
            }
    GLint previous = 0, prevUnpack = 0;
    glGetIntegerv(textureBinding3D, &previous);
    glGetIntegerv(glc::pixelUnpackBufferBinding, &prevUnpack);
    g.genTextures(1, &r.heldNoise);
    if (!r.heldNoise) return false;
    if (prevUnpack != 0) g.bindBuffer(glc::pixelUnpackBuffer, 0);
    g.bindTexture(texture3D, r.heldNoise);
    // Each level a 2 x 2 x 2 average of the one above, made in place.
    for (int level = 0, s = size;; ++level, s /= 2) {
        heldTexImage3D(texture3D, level, GLint(glc::rgba16), s, s, s, 0, GL_RGBA, GL_UNSIGNED_SHORT, texels.data());
        if (s == 1) break;
        const int h = s / 2;
        for (int z = 0; z < h; ++z)
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < h; ++x)
                    for (int c = 0; c < 4; ++c) {
                        uint32_t sum = 0;
                        for (int corner = 0; corner < 8; ++corner)
                            sum += texels[(((2 * z + (corner >> 2 & 1)) * s + 2 * y + (corner >> 1 & 1)) * s + 2 * x + (corner & 1)) * 4 + c];
                        texels[((z * h + y) * h + x) * 4 + c] = uint16_t((sum + 4u) / 8u);
                    }
    }
    if (prevUnpack != 0) g.bindBuffer(glc::pixelUnpackBuffer, GLuint(prevUnpack));
    g.texParameteri(texture3D, glc::minFilter, linearMipmapLinear);
    g.texParameteri(texture3D, glc::magFilter, glc::linear);
    g.texParameteri(texture3D, glc::wrapS, repeatWrap);
    g.texParameteri(texture3D, glc::wrapT, repeatWrap);
    g.texParameteri(texture3D, wrapR, repeatWrap);
    g.bindTexture(texture3D, GLuint(previous));
    if (glGetError() != GL_NO_ERROR) {
        g.deleteTextures(1, &r.heldNoise);
        r.heldNoise = 0;
        return false;
    }
    return true;
}

static void setViewport(gl::Api& g, int x, int y, int width, int height) {
    if (g.viewportArrays) g.viewportIndexed(0, float(x), float(y), float(width), float(height));
    else glViewport(x, y, width, height);
}

// Depth-of-field focus. A small patch at the screen centre is read back
// through a pixel buffer and consumed a frame later, so the GPU never stalls.
constexpr int focusPatch = 24;
constexpr float focusSelfCm = 20.f, focusHandsCm = 45.f, focusEaseSeconds = 0.6f, focusHoldLog = 0.25f;
static float focusLinear[8][2][3]; // depth constants of the frame each buffer was read in; cueLock

// The player's helmet sits inside focusSelfCm and is never a focus target. Arms
// and weapon fill part of the patch at hand distance; when the world shows
// around them, focus on the world.
static float focusFromPatch(const float* raw, const float* linear) {
    float close[focusPatch * focusPatch], distant[focusPatch * focusPatch];
    unsigned closeCount = 0, distantCount = 0;
    for (int i = 0; i < focusPatch * focusPatch; ++i) {
        if (!(raw[i] < 0.99999f)) continue;
        const float denominator = raw[i] * linear[0] + linear[1];
        const float d = std::abs(denominator) < 1e-6f ? 0.f : std::abs(linear[2] / denominator);
        if (!std::isfinite(d) || d < focusSelfCm) continue;
        if (d < focusHandsCm) close[closeCount++] = d;
        else distant[distantCount++] = d;
    }
    float* pick = distantCount * 10 >= closeCount + distantCount || !closeCount ? distant : close;
    const unsigned count = pick == distant ? distantCount : closeCount;
    if (!count) return 0.f;
    std::nth_element(pick, pick + count / 2, pick + count);
    return pick[count / 2];
}

static void requestFocus(gl::Api& g, CueContext& owner, unsigned contextIndex, const GLint* viewport,
                         const float* linear) {
    auto& r = owner.resources;
    if (!r.focusBuffers[0]) {
        g.genBuffers(2, r.focusBuffers);
        for (unsigned i = 0; i < 2; ++i) {
            g.bindBuffer(glc::pixelPackBuffer, r.focusBuffers[i]);
            g.bufferData(glc::pixelPackBuffer, sizeof(float) * focusPatch * focusPatch, nullptr, glc::streamRead);
        }
    }
    const unsigned slot = owner.focusSlot;
    if (r.focusFences[slot]) return; // still in flight; keep the earlier request
    g.bindBuffer(glc::pixelPackBuffer, r.focusBuffers[slot]);
    glReadPixels(viewport[0] + viewport[2] / 2 - focusPatch / 2, viewport[1] + viewport[3] / 2 - focusPatch / 2,
                 focusPatch, focusPatch, glc::depthComponent, GL_FLOAT, nullptr);
    r.focusFences[slot] = g.fenceSync(glc::syncGpuCommandsComplete, 0);
    memcpy(focusLinear[contextIndex][slot], linear, sizeof focusLinear[contextIndex][slot]);
    owner.focusIssued[slot] = GetTickCount64();
    owner.focusSlot = slot ^ 1;
}

// Depth of field at a strength (0.5 Subtle, 1 Strong): the blur circle far away,
// in 1080p pixels, and the view distance where it begins, past the focus (later when weaker).
static float dofMaxBlur(float strength) { return (std::max)(effectScale(strength, 5.f, 10.f), 0.5f); }
static float dofStart(float strength, float focus) {
    return focus + (std::max)(focus, 400.f) * (1.4f - 0.8f * std::clamp(strength, 0.f, 1.f));
}

// Returns the eased focus distance, or 0 while no readback has completed yet.
// Only the newest completed readback counts; one left over from before depth
// of field was switched off is dropped.
static float collectFocus(gl::Api& g, CueContext& owner, unsigned contextIndex) {
    auto& r = owner.resources;
    const ULONGLONG now = GetTickCount64();
    // After a pause (depth of field off, cursor released, third person) the old
    // focus belongs to another view; wait for a fresh readback instead.
    if (owner.focus > 0.f && now - owner.focusTick > 300) owner.focus = 0.f;
    int newest = -1;
    for (unsigned slot = 0; slot < 2; ++slot) {
        if (!r.focusFences[slot]) continue;
        const GLenum state = g.clientWaitSync(r.focusFences[slot], 0, 0);
        if (state == glc::timeoutExpired) continue;
        g.deleteSync(r.focusFences[slot]); // signalled, or failed and never will be
        r.focusFences[slot] = nullptr;
        if ((state != glc::alreadySignaled && state != glc::conditionSatisfied) ||
            now - owner.focusIssued[slot] > 1000)
            continue;
        if (newest < 0 || owner.focusIssued[slot] > owner.focusIssued[newest]) newest = int(slot);
    }
    if (newest >= 0) {
        float raw[focusPatch * focusPatch];
        g.bindBuffer(glc::pixelPackBuffer, r.focusBuffers[newest]);
        g.getBufferSubData(glc::pixelPackBuffer, 0, sizeof raw, raw);
        const float target = focusFromPatch(raw, focusLinear[contextIndex][newest]);
        if (target > 0.f) {
            if (!(owner.focus > 0.f)) owner.focus = target;
            else {
                // Ease in log distance: a jump from 1 m to 10 m takes as long as 10 m to 100 m.
                // Changes inside focusHoldLog (about 30 %) are ignored, so the focus does not hunt.
                const float seconds = float(now - owner.focusTick) * 0.001f;
                const float follow = 1.f - std::exp(-(std::min)(seconds, 1.f) / focusEaseSeconds);
                const float change = std::log(target) - std::log(owner.focus);
                const float beyond = change > focusHoldLog ? change - focusHoldLog
                                   : change < -focusHoldLog ? change + focusHoldLog : 0.f;
                owner.focus = std::exp(std::log(owner.focus) + beyond * follow);
            }
            owner.focusTick = now;
        }
    }
    viewEffectsFocus.store(owner.focus, std::memory_order_relaxed);
    return owner.focus;
}

// Eye adaptation. The meter is read back through pixel buffers a frame later,
// like the focus. The eye follows the scene slowly into darkness and quickly
// into light; the view shows the difference, so a scene the eye has adapted
// to looks exactly as the game drew it.
constexpr int meterWidth = 32, meterHeight = 18;
constexpr float darkAdaptSeconds = 3.f, lightAdaptSeconds = 0.5f;

// The meter reads a small filtered copy of the image, so a frame that needs no
// other effect copies 128 x 72 pixels instead of the whole view. The meter program
// is current; leaves its source bound on unit 0 and the meter framebuffer bound.
constexpr int meterSourceWidth = meterWidth * 4, meterSourceHeight = meterHeight * 4;
// The GPU stage timings and the oval check exist only to fill first-person-status.json, and each costs the
// frame something (timestamp queries and their readback; an extra meter blit and readback). They run only while
// someone is looking: a profile capture is recording (tools/profile.py), the Diagnostics key has a wound or
// blood view up, or this is a dev build. Otherwise nothing is issued and the status fields read 0
// (view_diagnostics_live false). Render thread and worker.
static bool viewDiagnosticsWatched() {
#if FP_DEV_TOOLS
    return true;
#else
    return fp::profile::engine.admitting() || woundDebug.load(std::memory_order_relaxed) ||
           bloodDiagnose.load(std::memory_order_relaxed);
#endif
}
// The oval check: the mean brightness (stops) of the view's middle less its rim, from the meter's 32 x 18
// log-luminance cells, for the native image and for the finished one. Their difference is what the
// effects themselves do to the middle against the edges: a dark middle the game draws shows in the first,
// one the effects add shows in the difference. Eased; in first-person-status.json.
static std::atomic<float> ovalNativeStops{0.f}, ovalFinishedStops{0.f};
static void noteMeterOval(const float* cells, bool finished) {
    float centre = 0.f, rim = 0.f;
    int centres = 0, rims = 0;
    for (int y = 0; y < meterHeight; ++y)
        for (int x = 0; x < meterWidth; ++x) {
            const float c = cells[y * meterWidth + x];
            if (!std::isfinite(c)) continue;
            const float u = (float(x) + .5f) / meterWidth * 2.f - 1.f, v = (float(y) + .5f) / meterHeight * 2.f - 1.f;
            const float r2 = u * u + v * v;
            const float stops = std::clamp(c, -14.f, 1.f);
            if (r2 < 0.16f) { centre += stops; ++centres; }
            else if (r2 > 0.64f) { rim += stops; ++rims; }
        }
    if (!centres || !rims) return;
    std::atomic<float>& eased = finished ? ovalFinishedStops : ovalNativeStops;
    const float now = centre / float(centres) - rim / float(rims), was = eased.load(std::memory_order_relaxed);
    eased.store(was + (now - was) * 0.2f, std::memory_order_relaxed);
}
static bool requestMeter(gl::Api& g, fp::CueResources& r, CueContext& owner, GLuint entryFramebuffer,
                         const GLint* viewport, bool finished = false) {
    if (!r.meterFbo) {
        g.genTextures(1, &r.meterTex);
        g.genFramebuffers(1, &r.meterFbo);
        g.genTextures(1, &r.meterSourceTex);
        g.genFramebuffers(1, &r.meterSourceFbo);
        g.genBuffers(2, r.meterBuffers);
        g.activeTexture(glc::texture2);
        g.bindTexture(GL_TEXTURE_2D, r.meterTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::r16f), meterWidth, meterHeight, 0, glc::red, GL_FLOAT, nullptr);
        g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::nearest);
        g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::nearest);
        g.bindFramebuffer(glc::framebuffer, r.meterFbo);
        g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, r.meterTex, 0);
        bool complete = g.checkFramebufferStatus(glc::framebuffer) == glc::framebufferComplete;
        g.bindTexture(GL_TEXTURE_2D, r.meterSourceTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::rgba8), meterSourceWidth, meterSourceHeight, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::linear);
        g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::linear);
        g.texParameteri(GL_TEXTURE_2D, glc::wrapS, glc::clampToEdge);
        g.texParameteri(GL_TEXTURE_2D, glc::wrapT, glc::clampToEdge);
        g.bindFramebuffer(glc::framebuffer, r.meterSourceFbo);
        g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, r.meterSourceTex, 0);
        complete = complete && g.checkFramebufferStatus(glc::framebuffer) == glc::framebufferComplete;
        for (unsigned i = 0; i < 2; ++i) {
            g.bindBuffer(glc::pixelPackBuffer, r.meterBuffers[i]);
            g.bufferData(glc::pixelPackBuffer, sizeof(float) * meterWidth * meterHeight, nullptr, glc::streamRead);
        }
        if (!r.meterTex || !r.meterSourceTex || !r.meterBuffers[1] || !complete) {
            r.retireMeter(g);
            return false;
        }
    }
    const unsigned slot = owner.meterSlot;
    if (r.meterFences[slot]) return true; // still in flight; keep the earlier reading
    g.bindFramebuffer(glc::readFramebuffer, entryFramebuffer);
    g.bindFramebuffer(glc::drawFramebuffer, r.meterSourceFbo);
    g.blitFramebuffer(viewport[0], viewport[1], viewport[0] + viewport[2], viewport[1] + viewport[3], 0, 0,
                      meterSourceWidth, meterSourceHeight, GL_COLOR_BUFFER_BIT, glc::linear);
    g.activeTexture(glc::texture0);
    g.bindTexture(GL_TEXTURE_2D, r.meterSourceTex);
    g.bindFramebuffer(glc::framebuffer, r.meterFbo);
    setViewport(g, 0, 0, meterWidth, meterHeight);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    g.bindBuffer(glc::pixelPackBuffer, r.meterBuffers[slot]);
    glReadPixels(0, 0, meterWidth, meterHeight, glc::red, GL_FLOAT, nullptr);
    r.meterFences[slot] = g.fenceSync(glc::syncGpuCommandsComplete, 0);
    owner.meterIssued[slot] = GetTickCount64();
    owner.meterFinal[slot] = finished;
    owner.meterSlot = slot ^ 1;
    return true;
}

// Returns the exposure for this frame; 1 until a reading has arrived.
static float collectMeter(gl::Api& g, fp::CueResources& r, CueContext& owner) {
    const ULONGLONG now = GetTickCount64();
    // After a pause (adaptation off, a menu) the eye starts adapted to whatever shows next.
    if (owner.adapted > 0.f && now - owner.meterTick > 1000) owner.adapted = 0.f;
    int newest = -1;
    for (unsigned slot = 0; slot < 2; ++slot) {
        if (!r.meterFences[slot]) continue;
        const GLenum state = g.clientWaitSync(r.meterFences[slot], 0, 0);
        if (state == glc::timeoutExpired) continue;
        g.deleteSync(r.meterFences[slot]);
        r.meterFences[slot] = nullptr;
        if ((state != glc::alreadySignaled && state != glc::conditionSatisfied) || now - owner.meterIssued[slot] > 1000)
            continue;
        if (newest < 0 || owner.meterIssued[slot] > owner.meterIssued[newest]) newest = int(slot);
    }
    if (newest >= 0) {
        float cells[meterWidth * meterHeight];
        g.bindBuffer(glc::pixelPackBuffer, r.meterBuffers[newest]);
        g.getBufferSubData(glc::pixelPackBuffer, 0, sizeof cells, cells);
        if (viewDiagnosticsWatched()) noteMeterOval(cells, owner.meterFinal[newest]);
        if (owner.meterFinal[newest]) return owner.adapted > 0.f ? owner.exposure : 1.f; // the oval check only
        float sum = 0.f;
        for (float c : cells) sum += std::isfinite(c) ? std::clamp(c, -14.f, 1.f) : -14.f;
        const float scene = std::exp2(sum / float(meterWidth * meterHeight));
        if (!(owner.adapted > 0.f)) owner.adapted = scene;
        else {
            const float seconds = (std::min)(float(now - owner.meterTick) * 0.001f, 1.f);
            const float follow = 1.f - std::exp(-seconds / (scene < owner.adapted ? darkAdaptSeconds : lightAdaptSeconds));
            owner.adapted = std::exp2(std::log2(owner.adapted) + (std::log2(scene) - std::log2(owner.adapted)) * follow);
        }
        owner.meterTick = now;
        // Half the difference in stops: a torch going out reads as darkness, not as black.
        owner.exposure = std::clamp(std::sqrt(scene / owner.adapted), 0.6f, 1.6f);
    }
    if (!(owner.adapted > 0.f)) owner.exposure = 1.f;
    return owner.exposure;
}

// GPU time of each view-effect stage, eased over about ten readings, for
// first-person-status.json. Timestamps are read back frames later, never waited for.
enum ViewTimer : unsigned { timerCopies, timerSurfaces, timerComposite, timerDof, timerFinish, viewTimerCount };
static std::atomic<float> viewEffectsGpuMs[viewTimerCount];
// The same stages on the CPU: how long issuing them took. A GPU stage time is the passes' own
// work only while the GPU was already busy when they began (viewGpuLagMs well above 0).
static std::atomic<float> viewEffectsCpuMs[viewTimerCount];
// How far the GPU ran behind the CPU when the effects began: near 0, the GPU had run out of
// work and was waiting on the CPU (its stage times then include that waiting); tens of ms,
// it was busy with queued work. And the whole-frame period as the CPU and the GPU each see it.
static std::atomic<float> viewGpuLagMs{0.f}, viewGpuFrameMs{0.f}, viewCpuFrameMs{0.f};
static std::atomic<int> viewEffectsInputWidth{0}, viewEffectsInputHeight{0};
static std::atomic<int> viewEffectsAoWidth{0}, viewEffectsAoHeight{0};
static std::atomic<int> viewEffectsDofWidth{0}, viewEffectsDofHeight{0};
static void publishViewTargetSizes(int width, int height, int aoWidth, int aoHeight,
                                   int dofWidth, int dofHeight) {
    viewEffectsInputWidth.store(width, std::memory_order_relaxed);
    viewEffectsInputHeight.store(height, std::memory_order_relaxed);
    viewEffectsAoWidth.store(aoWidth, std::memory_order_relaxed);
    viewEffectsAoHeight.store(aoHeight, std::memory_order_relaxed);
    viewEffectsDofWidth.store(dofWidth, std::memory_order_relaxed);
    viewEffectsDofHeight.store(dofHeight, std::memory_order_relaxed);
}

static unsigned long long cpuNowNs() {
    static LARGE_INTEGER ticksPerSecond{};
    if (!ticksPerSecond.QuadPart) QueryPerformanceFrequency(&ticksPerSecond);
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const unsigned long long f = static_cast<unsigned long long>(ticksPerSecond.QuadPart);
    const unsigned long long c = static_cast<unsigned long long>(now.QuadPart);
    return f ? c / f * 1000000000ull + c % f * 1000000000ull / f : 0;
}

static void easeMs(std::atomic<float>& value, float ms) {
    const float eased = value.load(std::memory_order_relaxed);
    value.store(eased + (ms - eased) * 0.1f, std::memory_order_relaxed);
}

static void collectViewTimings(gl::Api& g, fp::CueResources& r) {
    for (unsigned slot = 0; slot < 4; ++slot) {
        if (!r.timerIssued[slot]) continue;
        GLint ready = 0;
        g.getQueryObjectiv(r.timerQueries[slot][5], 0x8867 /*QUERY_RESULT_AVAILABLE*/, &ready);
        if (!ready) continue;
        unsigned long long stamps[6]{};
        for (unsigned k = 0; k < 6; ++k) g.getQueryObjectui64v(r.timerQueries[slot][k], 0x8866 /*QUERY_RESULT*/, &stamps[k]);
        r.timerIssued[slot] = false;
        const unsigned long long* cpu = r.timerCpu[slot];
        for (unsigned k = 0; k < viewTimerCount; ++k) {
            easeMs(viewEffectsGpuMs[k], stamps[k + 1] >= stamps[k] ? float(stamps[k + 1] - stamps[k]) * 1e-6f : 0.f);
            easeMs(viewEffectsCpuMs[k], cpu[k + 1] >= cpu[k] ? float(cpu[k + 1] - cpu[k]) * 1e-6f : 0.f);
        }
        if (r.gpuClockKnown) {
            const long long lag = static_cast<long long>(stamps[0]) - (static_cast<long long>(cpu[0]) + r.gpuMinusCpuNs);
            easeMs(viewGpuLagMs, float(double(lag) * 1e-6));
        }
        const unsigned calls = r.timerCall[slot] - r.lastGpuCall;
        if (r.lastGpuStamp && stamps[0] > r.lastGpuStamp && calls > 0 && calls < 64)
            easeMs(viewGpuFrameMs, float(double(stamps[0] - r.lastGpuStamp) * 1e-6 / calls));
        r.lastGpuStamp = stamps[0];
        r.lastGpuCall = r.timerCall[slot];
    }
}

// Nobody is looking (viewDiagnosticsWatched): nothing in flight is kept and the eased values go back to 0, so a
// later watch starts clean instead of from readings minutes old.
static void resetViewTimings(fp::CueResources& r) {
    for (bool& issued : r.timerIssued) issued = false;
    r.gpuClockKnown = false;
    r.lastGpuStamp = 0;
    r.lastGpuCall = 0;
    for (unsigned k = 0; k < viewTimerCount; ++k) {
        viewEffectsGpuMs[k].store(0.f, std::memory_order_relaxed);
        viewEffectsCpuMs[k].store(0.f, std::memory_order_relaxed);
    }
    viewGpuLagMs.store(0.f, std::memory_order_relaxed);
    viewGpuFrameMs.store(0.f, std::memory_order_relaxed);
    ovalNativeStops.store(0.f, std::memory_order_relaxed);
    ovalFinishedStops.store(0.f, std::memory_order_relaxed);
}

constexpr unsigned viewRetryLimit = 3;
constexpr ULONGLONG viewRetryDelayMs = 5000;
static void failViewTargets(CueContext& owner, const char* why) {
    owner.viewTargetsFailed = true;
    owner.viewRetryAt = GetTickCount64() + viewRetryDelayMs;
    ++owner.viewRetries;
    noteViewEffectFailure(viewTargetsFailed, why);
}

struct ViewFrame {
    GLint viewport[4];
    float texel[2], projection[4], depthLinear[3], pixelScale, worldUp[3];
    bool encoded;
};

static void setViewUniforms(gl::Api& g, const ViewProgramUniforms& u, const ViewFrame& f) {
    g.uniform1i(u.at[uScene], 0);
    g.uniform1i(u.at[uDepth], 1);
    g.uniform2f(u.at[uTexel], f.texel[0], f.texel[1]);
    g.uniform4f(u.at[uProjection], f.projection[0], f.projection[1], f.projection[2], f.projection[3]);
    g.uniform4f(u.at[uDepthLinear], f.depthLinear[0], f.depthLinear[1], f.depthLinear[2], 0.f);
    g.uniform1f(u.at[uPixelScale], f.pixelScale);
    g.uniform1f(u.at[uEncoded], f.encoded ? 1.f : 0.f);
}
static void markGameBloodKept(gl::Api& g, fp::CueResources& r, const ViewProgramUniforms& u, const ViewFrame& frame, bool maskFresh);

// The second colour target and the two framebuffers that hand the image between
// passes; viewColor already holds this frame's copy at the view's size. Binds on
// the active unit and leaves the entry framebuffer bound. False: fall back to copies.
static bool prepareChainTargets(gl::Api& g, fp::CueResources& r, int width, int height, GLuint entryFramebuffer) {
    if (r.chainFbo[0] && r.chainWidth == width && r.chainHeight == height) return true;
    r.retireChain(g);
    g.genTextures(1, &r.chainTex);
    g.genFramebuffers(2, r.chainFbo);
    if (!r.chainTex || !r.chainFbo[0] || !r.chainFbo[1]) {
        r.retireChain(g);
        return false;
    }
    g.bindTexture(GL_TEXTURE_2D, r.chainTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::rgba8), width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::linear);
    g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::linear);
    g.texParameteri(GL_TEXTURE_2D, glc::wrapS, glc::clampToEdge);
    g.texParameteri(GL_TEXTURE_2D, glc::wrapT, glc::clampToEdge);
    const GLuint textures[2] = {r.viewColor, r.chainTex};
    bool complete = true;
    for (unsigned i = 0; i < 2; ++i) {
        g.bindFramebuffer(glc::framebuffer, r.chainFbo[i]);
        g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, textures[i], 0);
        complete = complete && g.checkFramebufferStatus(glc::framebuffer) == glc::framebufferComplete;
    }
    g.bindFramebuffer(glc::framebuffer, entryFramebuffer);
    if (!complete || glGetError() != GL_NO_ERROR) {
        r.retireChain(g);
        drainGl();
        return false;
    }
    r.chainWidth = width;
    r.chainHeight = height;
    return true;
}

static void copyViewColor(gl::Api& g, fp::CueResources& r, const GLint* viewport) {
    g.activeTexture(glc::texture0);
    g.bindTexture(GL_TEXTURE_2D, r.viewColor);
    g.copyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, viewport[0], viewport[1], viewport[2], viewport[3]);
}

// The matrices the world pass just drew with. Both world passes leave them in
// the view (+60, +E0); the supersampled pass leaves its last sample's, which
// matches the depth it left in the framebuffer. Native row-major: elements
// 4..6 of the view matrix are world +Y in view space.
struct ViewEffectProjectionSnapshot {
    float p0 = 0.f, p5 = 0.f, p8 = 0.f, p9 = 0.f, p10 = 0.f, p14 = 0.f;
    float worldUpX = 0.f, worldUpY = 1.f, worldUpZ = 0.f;
    float view[16]{}; // places world points (the third-person ghost)
    bool worldUpValid = false;
};

static bool readViewMatrices(uintptr_t view, ViewEffectProjectionSnapshot& out) {
    float m[16], p[16];
    __try {
        memcpy(m, (const void*)(view + field::view::renderView), sizeof m);
        memcpy(p, (const void*)(view + field::view::renderProjection), sizeof p);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    for (float v : p)
        if (!std::isfinite(v)) return false;
    // A standard perspective: anything else (an orthographic or broken view) is not reconstructed.
    if (std::abs(p[0]) < 1e-6f || std::abs(p[5]) < 1e-6f || !(p[10] < 0.f) || !(p[14] < 0.f) ||
        std::abs(p[11] + 1.f) > 0.01f || std::abs(p[15]) > 0.01f)
        return false;
    memcpy(out.view, m, sizeof out.view);
    out.p0 = p[0]; out.p5 = p[5]; out.p8 = p[8]; out.p9 = p[9]; out.p10 = p[10]; out.p14 = p[14];
    const float upLengthSq = m[4] * m[4] + m[5] * m[5] + m[6] * m[6];
    out.worldUpValid = std::isfinite(upLengthSq) && upLengthSq >= 0.25f && upLengthSq <= 4.0f;
    if (out.worldUpValid) {
        const float inverse = 1.f / std::sqrt(upLengthSq);
        out.worldUpX = m[4] * inverse; out.worldUpY = m[5] * inverse; out.worldUpZ = m[6] * inverse;
    }
    return true;
}

// The player as a capsule from just below the eye to above the feet. Without this
// frame's silhouette mask the ghost is this soft body-sized form; with it, the
// capsule only tells the body's own limbs apart from walls.
constexpr float playerRadiusCm = 25.f, playerTopBelowEyeCm = 13.f, playerBottomBelowEyeCm = 135.f;

// A held item as the mask replay saw it: its mesh node's sampled pose (three
// axes then the origin, node +0xA0: the frame of view +0x60 as it is).
// Slots in the mask's G channel: held items first (the player's, then others' nearest), then body
// parts carrying armour or clothing, as the world pass draws them.
constexpr unsigned heldSlotLimit = 40, heldItemLimit = 8;
// light: world direction from the item to the game lights near it (unit) and how sure
// that is (w, 0 = none found); lightColour: their weighted colour, brightest channel 1.
// blood: the spots the wounds intake put on this mesh (none uploaded now: the game draws its own weapon blood), item space; w 0 for none.
// apparel: a body part's armour or clothing (the Armour row's strength), not a held item.
// condition: wear, dirt and quality (0..1) from the item's record, and 1 when they were read.
// object: a loose item or placed object (the World object row's strength).
struct HeldPose { float pose[12]; float light[4]; float lightColour[3]; float blood[4][4]; bool apparel;
                  float condition[4]; bool object; };

struct ViewRequest {
    float ao = 0.f, dof = 0.f, smooth = 0.f, sharpen = 0.f, visor = 0.f; // strengths, 0 off
    bool visorHidden = false, ghost = false;
    float ghostStrength = 0.f, conditionStrength = 0.f;
    // A VR eye: the passes run outside the sampled-views detour on the eye's own target, whose
    // matrices the replay left in the view; the desktop gates below give way to these.
    bool eye = false;
    GLint eyeFramebuffer = 0, eyeWidth = 0, eyeHeight = 0;
    // Offscreen sampling (Supersample with view+206): the world went to the game's sampling
    // target (sceneFramebuffer) and was resolved into the view texture at output size; the
    // passes read and write that texture and take the target's depth scaled to it.
    bool offscreen = false;
    GLuint viewTexture = 0, sceneFramebuffer = 0;
    int outputWidth = 0, outputHeight = 0, sceneWidth = 0, sceneHeight = 0;
    float ghostEye[3]{}, ghostFeet[3]{}; // world space, cm
    float hurt = 0.f, winded = 0.f, damageFlash = 0.f; // 0..1
    bool adapt = false;                  // eye adaptation (desktop view only): the finish pass only while adjusting
    bool silhouette = false;             // the ghost takes the mask the camera pass drew this frame
    float detail = 0.f;                  // held-item detail strength; only with a mask slot below
    uint64_t heldSlots = 0;              // bit k: the mask holds slot k this frame
    // The mask texture was drawn this frame for this view. False when a frame without a replay reuses the last
    // mask (up to two frames, so the held detail does not blink): its contents then lag what this frame shows.
    bool maskFresh = false;
    float armour = 0.f;                  // armour and clothing strength
    float objects = 0.f;                 // loose items' and placed objects' strength
    HeldPose held[heldSlotLimit]{};
    WoundUniforms wounds;                // wounds in view, already in this view's space
    FireUniforms fires;                  // fire and smoke volumes in view (fire.inl), this view's space
    bool finish() const {
        return smooth > 0.f || sharpen > 0.f || visor > 0.f || ghost || detail > 0.f || armour > 0.f || objects > 0.f ||
               hurt > 0.f || winded > 0.f || damageFlash > 0.f || wounds.any() || fires.any();
    }
    bool any() const { return ao > 0.f || dof > 0.f || adapt || finish(); }
};

// World point to the native view space (row-major, row vector times matrix).
static void toView(const float* m, const float* p, float* out) {
    for (int i = 0; i < 3; ++i) out[i] = p[0] * m[i] + p[1] * m[4 + i] + p[2] * m[8 + i] + m[12 + i];
}

// The lights the game drew the characters with (MeshLights, wounds.inl: every skinned mesh the submit packs in
// the colour pass, each kept meshLightsKeepMs after its last capture), into view space for gameLighting. One set
// for the frame: the union, each light once, ranked by the light it brings to the mesh it was packed for (colour
// luma x the game's range falloff there; a Direct light by its luma). The chosen six change only when a different
// ranking has held for gameLightsSettleFrames frames running, or when none of the chosen lights is captured any
// more, so the set does not flip frame to frame. Positions and colours are each frame's newest. Every wound and
// pool takes this one set (APPROXIMATION: the game lights each mesh with its own list). The mesh's drawn origin
// (node +0xA0 row 3) and the packed point-light positions (the light node's +0x40 row 3) are in the frame of view
// +0x60 as they are, with no sector term (PROVEN, render-assumptions.md "Coordinate space of render positions").
// Returns the count; up: world +Y in view.
constexpr unsigned gameLightsSettleFrames = 12;
#if FP_DEV_TOOLS
static bool renderAuditOn();
static void renderAuditLog(const char* format, ...);
#endif
static unsigned gameLightsInView(const float* view, float (&out)[18][4], float (&up)[4]) {
    memset(out, 0, sizeof out);
    for (int i = 0; i < 3; ++i) up[i] = view[4 + i];
    const float upLength = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    if (!(upLength > 1e-6f)) return 0;
    for (int i = 0; i < 3; ++i) up[i] /= upLength;
    struct Pick { uintptr_t source; float score; float light[3][4]; };
    Pick picks[6]{};
    unsigned count = 0;
    const ULONGLONG now = GetTickCount64();
    AcquireSRWLockShared(&meshLightsLock);
    for (const MeshLights& m : meshLights) {
        if (!m.node || now - m.tick > meshLightsKeepMs) continue;
        float nodeView[3]{};
        toView(view, m.origin, nodeView);
        const float nodeSq = nodeView[0] * nodeView[0] + nodeView[1] * nodeView[1] + nodeView[2] * nodeView[2];
        if (!std::isfinite(nodeSq) || !(nodeSq < 5000.f * 5000.f)) continue; // culling: a mesh 50 m off brings nothing
        for (unsigned j = 0; j < m.count && j < 6; ++j) {
            const float* A = m.light[j * 3];
            const float* B = m.light[j * 3 + 1];
            const float luma = 0.2126f * B[0] + 0.7152f * B[1] + 0.0722f * B[2];
            float a[4]{};
            float score = luma;
            if (m.direct[j]) { // a direction: turned only
                for (int i = 0; i < 3; ++i) a[i] = A[0] * view[i] + A[1] * view[4 + i] + A[2] * view[8 + i];
                a[3] = 1.f;
            } else {
                toView(view, A, a);
                const float d[3] = {a[0] - nodeView[0], a[1] - nodeView[1], a[2] - nodeView[2]};
                const float nearest = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (!std::isfinite(nearest)) continue;
                const float falloff = (std::max)(1.f - nearest * B[3], 0.f);
                score = luma * falloff * falloff * falloff * falloff;
                a[3] = 0.f;
            }
            if (!(score > 0.f) || !std::isfinite(score)) continue;
            unsigned at = count;
            for (unsigned k = 0; k < count; ++k) if (picks[k].source == m.source[j]) at = k;
            if (at < count) { // already taken from another mesh: keep the reading where it brings the most
                if (score <= picks[at].score) continue;
            } else if (count < 6) {
                ++count;
            } else { // full: replace the weakest if this brings more
                at = 0;
                for (unsigned k = 1; k < 6; ++k) if (picks[k].score < picks[at].score) at = k;
                if (picks[at].score >= score) continue;
            }
            picks[at].source = m.source[j];
            picks[at].score = score;
            memcpy(picks[at].light[0], a, sizeof a);
            memcpy(picks[at].light[1], B, 16);
            memcpy(picks[at].light[2], m.light[j * 3 + 2], 16);
        }
    }
    ReleaseSRWLockShared(&meshLightsLock);
    // Hysteresis: keep the chosen sources until another ranking holds for gameLightsSettleFrames frames, or none of
    // them is captured now.
    static uintptr_t chosen[6]{}, pending[6]{};
    static unsigned chosenCount = 0, pendingCount = 0, pendingFrames = 0;
    auto sameSet = [](const uintptr_t* a, unsigned an, const Pick* b, unsigned bn) {
        if (an != bn) return false;
        for (unsigned i = 0; i < an; ++i) {
            bool found = false;
            for (unsigned j = 0; j < bn && !found; ++j) found = a[i] == b[j].source;
            if (!found) return false;
        }
        return true;
    };
    unsigned present = 0;
    for (unsigned i = 0; i < chosenCount; ++i)
        for (unsigned j = 0; j < count; ++j) present += chosen[i] == picks[j].source ? 1 : 0;
    if (!sameSet(chosen, chosenCount, picks, count)) {
        if (sameSet(pending, pendingCount, picks, count)) ++pendingFrames;
        else {
            pendingCount = count;
            for (unsigned k = 0; k < count; ++k) pending[k] = picks[k].source;
            pendingFrames = 1;
        }
        if (pendingFrames >= gameLightsSettleFrames || (chosenCount && !present) || !chosenCount) {
            chosenCount = count;
            for (unsigned k = 0; k < count; ++k) chosen[k] = picks[k].source;
            pendingFrames = 0;
            gameLightsSetChanges.fetch_add(1, std::memory_order_relaxed);
        }
    } else {
        pendingFrames = 0;
    }
    // The chosen sources still captured, in their newest reading.
    unsigned shown = 0;
    for (unsigned i = 0; i < chosenCount; ++i)
        for (unsigned j = 0; j < count; ++j)
            if (chosen[i] == picks[j].source) memcpy(out[shown++ * 3], picks[j].light, sizeof picks[j].light);
    count = shown;
    if (!count) gameLightsFallbackFrames.fetch_add(1, std::memory_order_relaxed);
    gameLightsUsed.store(count, std::memory_order_relaxed);
#if FP_DEV_TOOLS
    static ULONGLONG logged = 0;
    if (renderAuditOn() && now - logged > 1000) {
        logged = now;
        renderAuditLog("blood lights: %u in use (captures %u, mismatches %u; set changes %u, "
                       "fixed-light frames %u); first: %s at %.1f %.1f %.1f, colour %.3f %.3f %.3f, 1/range %.5f",
                       count, meshLightsCaptured.load(), meshLightsMismatched.load(),
                       gameLightsSetChanges.load(), gameLightsFallbackFrames.load(),
                       count ? (out[0][3] > 0.5f ? "Direct" : "point") : "none", out[0][0], out[0][1], out[0][2],
                       out[1][0], out[1][1], out[1][2], out[1][3]);
    }
#endif
    return count;
}

// The game's lights for gameLighting, on the bound program (uGameLight, uGameLightUp; count 0: the fixed light).
static void uploadGameLights(gl::Api& g, const ViewProgramUniforms& u, const float* view) {
    float lights[18][4], up[4]{};
    const unsigned count = gameLightsInView(view, lights, up);
    up[3] = float(count);
    g.uniform4fv(u.at[uGameLight], 18, lights[0]);
    g.uniform4f(u.at[uGameLightUp], up[0], up[1], up[2], up[3]);
}

// View space to a held item's own space, for the shader (column-major, uploads
// untransposed). The held node's +0xA0 is in the frame of view +0x60 as it is (PROVEN,
// render-assumptions.md "Coordinate space of render positions"); an item out of the
// camera's reach is a bad read, and gets no detail that frame.
static std::atomic<unsigned> heldDetailFrames{0}, heldDetailUnanchored{0};
constexpr float heldReachCm = 1850.f;
static bool heldViewFrame(const float* view, const HeldPose& h, float* out, float* viewDepth = nullptr) {
    float best[3];
    toView(view, h.pose + 9, best);
    const float bestSq = best[0] * best[0] + best[1] * best[1] + best[2] * best[2];
    if (!std::isfinite(bestSq) || !(bestSq < heldReachCm * heldReachCm)) return false;
    if (viewDepth) *viewDepth = -best[2];
    memset(out, 0, 16 * sizeof(float));
    out[15] = 1.f;
    for (int a = 0; a < 3; ++a) {
        float axis[3];
        for (int i = 0; i < 3; ++i)
            axis[i] = h.pose[a * 3] * view[i] + h.pose[a * 3 + 1] * view[4 + i] + h.pose[a * 3 + 2] * view[8 + i];
        const float lengthSq = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2];
        if (!std::isfinite(lengthSq) || lengthSq < 1e-8f) return false;
        // Row a of the inverse: a point's coordinate along this axis, in the item's own units.
        for (int j = 0; j < 3; ++j) out[j * 4 + a] = axis[j] / lengthSq;
        out[12 + a] = -(axis[0] * best[0] + axis[1] * best[1] + axis[2] * best[2]) / lengthSq;
    }
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(out[i])) return false;
    return true;
}

// This frame's view space to the previous frame's: previous * inverse(current),
// both native OpenGL column-major view matrices (rotation in columns 0..2, translation in column 3).
// In GLSL: toPrevious * vec4(P_view_curr, 1.0) maps P_view_curr -> P_world -> P_view_prev.
static bool viewToPrevious(const float* m, const float* previous, float* out) {
    if (std::abs(m[3]) > 1e-4f || std::abs(m[7]) > 1e-4f || std::abs(m[11]) > 1e-4f || std::abs(m[15] - 1.f) > 1e-4f)
        return false;
    const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) +
                      m[8] * (m[1] * m[6] - m[2] * m[5]);
    if (!std::isfinite(det) || std::abs(det) < 1e-6f) return false;
    const float k = 1.f / det;
    float invM[16]{};
    invM[0] = (m[5] * m[10] - m[6] * m[9]) * k;
    invM[1] = (m[2] * m[9] - m[1] * m[10]) * k;
    invM[2] = (m[1] * m[6] - m[2] * m[5]) * k;
    invM[3] = 0.f;

    invM[4] = (m[6] * m[8] - m[4] * m[10]) * k;
    invM[5] = (m[0] * m[10] - m[2] * m[8]) * k;
    invM[6] = (m[2] * m[4] - m[0] * m[6]) * k;
    invM[7] = 0.f;

    invM[8] = (m[4] * m[9] - m[5] * m[8]) * k;
    invM[9] = (m[1] * m[8] - m[0] * m[9]) * k;
    invM[10] = (m[0] * m[5] - m[1] * m[4]) * k;
    invM[11] = 0.f;

    for (int r = 0; r < 3; ++r)
        invM[12 + r] = -(invM[r] * m[12] + invM[4 + r] * m[13] + invM[8 + r] * m[14]);
    invM[15] = 1.f;

    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row) {
            float sum = 0.f;
            for (int i = 0; i < 4; ++i) sum += previous[i * 4 + row] * invM[col * 4 + i];
            out[col * 4 + row] = sum;
        }
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(out[i])) return false;
    return true;
}

// Offscreen sampling (ViewRequest::offscreen): a framebuffer of ours drawing into the
// view texture, and a depth texture at the view texture's size in the sampling target's
// own depth format, which a depth blit requires. False with the reason it cannot.
// Leaves the read framebuffer 0 and the draw framebuffer ours; binds on the active unit.
// Its queries make the game's thread wait for the driver, so a target, texture and sizes
// already set up are reused without them until the next audit frame (audit: look again).
static bool prepareOffscreenTargets(gl::Api& g, fp::CueResources& r, const ViewRequest& request, const char*& why,
                                    bool audit) {
    constexpr GLenum renderbuffer = 0x8D41, attachmentType = 0x8CD0, attachmentName = 0x8CD1;
    const unsigned key[6] = {request.sceneFramebuffer, request.viewTexture, unsigned(request.sceneWidth),
                             unsigned(request.sceneHeight), unsigned(request.outputWidth), unsigned(request.outputHeight)};
    if (!audit && r.offscreenFbo && !memcmp(key, r.offscreenKey, sizeof key)) {
        g.bindFramebuffer(glc::framebuffer, r.offscreenFbo);
        return true;
    }
    memset(r.offscreenKey, 0, sizeof r.offscreenKey); // set again only once all is checked
    if (!g.bindRenderbuffer || !g.getRenderbufferParameteriv || !g.getAttachmentParameter) {
        why = "offscreen sampling needs renderbuffer queries (OpenGL 3.0)";
        return false;
    }
    GLint type = 0, name = 0, saved = 0, width = 0, height = 0, format = 0;
    drainGl();
    g.bindFramebuffer(glc::readFramebuffer, request.sceneFramebuffer);
    g.getAttachmentParameter(glc::readFramebuffer, glc::depthAttachment, attachmentType, &type);
    g.getAttachmentParameter(glc::readFramebuffer, glc::depthAttachment, attachmentName, &name);
    g.bindFramebuffer(glc::readFramebuffer, 0);
    if (glGetError() != GL_NO_ERROR || type != GLint(renderbuffer) || name <= 0) {
        why = "the offscreen sampling target has no depth renderbuffer";
        drainGl();
        return false;
    }
    glGetIntegerv(0x8CA7 /*RENDERBUFFER_BINDING*/, &saved);
    g.bindRenderbuffer(renderbuffer, GLuint(name));
    g.getRenderbufferParameteriv(renderbuffer, 0x8D42 /*WIDTH*/, &width);
    g.getRenderbufferParameteriv(renderbuffer, 0x8D43 /*HEIGHT*/, &height);
    g.getRenderbufferParameteriv(renderbuffer, 0x8D44 /*INTERNAL_FORMAT*/, &format);
    g.bindRenderbuffer(renderbuffer, GLuint(saved));
    const int outW = request.outputWidth, outH = request.outputHeight;
    // The samples cover the target's corner of the samples' viewport size: the same view as
    // the texture, at the same or a larger size.
    const int sceneW = request.sceneWidth, sceneH = request.sceneHeight;
    if (glGetError() != GL_NO_ERROR || width < sceneW || height < sceneH || sceneW < outW || sceneH < outH ||
        std::abs(double(sceneW) * outH - double(sceneH) * outW) > double((std::max)(sceneW, sceneH))) {
        why = "the offscreen sampling target does not match the view texture's shape";
        drainGl();
        return false;
    }
    GLenum texelFormat = glc::depthComponent, texelType = GL_UNSIGNED_INT, attachment = glc::depthAttachment;
    switch (format) {
    case 0x81A5: case 0x81A6: case 0x81A7: break;                    // DEPTH_COMPONENT16/24/32
    case 0x8CAC: texelType = GL_FLOAT; break;                         // DEPTH_COMPONENT32F
    case 0x88F0: texelFormat = 0x84F9; texelType = 0x84FA; attachment = 0x821A; break; // DEPTH24_STENCIL8
    default:
        why = "the offscreen sampling target's depth format is not one this copy handles";
        return false;
    }
    // The view's depth copies take the target's format here so the blit lands in them
    // directly (see the copies in drawViewEffectsOwned); the framebuffer only holds them.
    if (!r.offscreenDepthFbo) {
        g.genFramebuffers(1, &r.offscreenDepthFbo);
        g.genFramebuffers(1, &r.offscreenFbo);
        if (!r.offscreenDepthFbo || !r.offscreenFbo) {
            r.retireOffscreen(g);
            why = "could not create the offscreen framebuffers";
            return false;
        }
        g.bindFramebuffer(glc::framebuffer, r.offscreenDepthFbo);
        glDrawBuffer(GL_NONE); // depth only: framebuffer state, complete without a colour image
        glReadBuffer(GL_NONE);
        g.bindFramebuffer(glc::framebuffer, 0);
    }
    r.offscreenDepthFormat = format;
    r.offscreenDepthLayout = texelFormat;
    r.offscreenDepthType = texelType;
    r.offscreenDepthAttachment = attachment;
    r.offscreenSceneWidth = sceneW;
    r.offscreenSceneHeight = sceneH;
    // The view texture can be recreated by the game (a resize); attach it every frame.
    g.bindFramebuffer(glc::framebuffer, r.offscreenFbo);
    g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, request.viewTexture, 0);
    GLint encoding = 0;
    g.getAttachmentParameter(glc::framebuffer, glc::colorAttachment0, glc::colorEncoding, &encoding);
    const bool complete = g.checkFramebufferStatus(glc::framebuffer) == glc::framebufferComplete;
    if (!complete || glGetError() != GL_NO_ERROR) {
        g.bindFramebuffer(glc::framebuffer, 0);
        drainGl();
        why = "the view texture cannot be drawn into";
        return false;
    }
    r.offscreenEncoded = encoding == glc::srgb;
    memcpy(r.offscreenKey, key, sizeof key);
    return true;
}

// Grows a screen box (uv) by the projection of a sphere (view-space centre, radius cm). The cube around
// the sphere is projected corner by corner: centre +- radius scaled by the centre's depth alone
// underestimates a sphere away from the middle of the view, which clipped blood near the screen edges
// (it faded or cut off as the camera turned). False (box made full-screen) when it reaches the camera.
static bool growScreenBox(const ViewEffectProjectionSnapshot& projection, const float* c, float reach, float* box) {
    for (int corner = 0; corner < 8; ++corner) {
        const float x = c[0] + (corner & 1 ? reach : -reach), y = c[1] + (corner & 2 ? reach : -reach);
        const float depth = -(c[2] + (corner & 4 ? reach : -reach));
        if (!(depth > 1.f)) {
            box[0] = box[1] = 0.f;
            box[2] = box[3] = 1.f;
            return false;
        }
        const float sx = (projection.p0 * x / depth - projection.p8) * 0.5f + 0.5f;
        const float sy = (projection.p5 * y / depth - projection.p9) * 0.5f + 0.5f;
        box[0] = (std::min)(box[0], sx); box[1] = (std::min)(box[1], sy);
        box[2] = (std::max)(box[2], sx); box[3] = (std::max)(box[3], sy);
    }
    return true;
}

// The floor blood layer: a top-down texture (bloodMapSize texels of bloodMapCm, wrapping, a window around
// the player) of blood thickness (alpha, adding), the height it fell from (red, the highest) and when it
// landed (green, the newest), both encoded against a base taken when the layer starts. Marks (WoundUniforms
// splats: drops, flung teardrops, pool marks) are drawn into it once with the splat program under a scissor
// of their own texel box; the wound pass then reads it under every floor pixel in reach, so pools grow,
// merge and deepen, and stains stay until the window moves on past them. The layer's world is the view
// matrix's (its rotation transposed and translation taken back, as the world rows); a jump of the camera
// (a new level, a teleport) clears it. Returns true when the layer holds anything to draw.
constexpr int bloodMapSize = 4096;
constexpr float bloodMapCm = 1.0f /* one texel is one cell of the floor field */, bloodHeightScale = 8000.f, bloodTimeScale = 32768.f; // 9.1 hours at 0.5 s UNORM16 resolution
constexpr float bloodTeleportJumpCm = 2800.f; // 28 m player teleport / level transition (never camera orbit!)
static void bloodLayerClearColumns(int from, int to, bool rows) { // [from, to) in wrapped texel indices
    if (to - from >= bloodMapSize) { from = 0; to = bloodMapSize; }
    int a = ((from % bloodMapSize) + bloodMapSize) % bloodMapSize, n = to - from;
    while (n > 0) {
        const int run = (std::min)(n, bloodMapSize - a);
        if (rows) glScissor(0, a, bloodMapSize, run);
        else glScissor(a, 0, run, bloodMapSize);
        glClear(GL_COLOR_BUFFER_BIT);
        a = (a + run) % bloodMapSize;
        n -= run;
    }
}
#include "blood_field_upload.inl"
static bool bloodLayerUpdate(gl::Api& g, fp::CueResources& r, const ViewEffectProjectionSnapshot& projection, const WoundUniforms& wounds, ULONGLONG now) {
    if (r.bloodMapFailed || !g.genFramebuffers || !g.blendEquationSeparate || !g.blendFuncSeparate)
        return false;
    // The view's world rows and the player's (or camera's fallback) anchor in that world.
    const float* m = projection.view;
    float rows[3][4];
    for (int j = 0; j < 3; ++j) {
        rows[j][0] = m[j * 4 + 0];
        rows[j][1] = m[j * 4 + 1];
        rows[j][2] = m[j * 4 + 2];
        rows[j][3] = -(m[12] * m[j * 4 + 0] + m[13] * m[j * 4 + 1] + m[14] * m[j * 4 + 2]);
    }
    const float camera[3] = {rows[0][3], rows[1][3], rows[2][3]};
    if (!std::isfinite(camera[0] + camera[1] + camera[2])) return r.bloodAny;
    const float anchor[3] = {
        wounds.anchorValid && std::isfinite(wounds.anchorWorld[0]) ? wounds.anchorWorld[0] : camera[0],
        wounds.anchorValid && std::isfinite(wounds.anchorWorld[1]) ? wounds.anchorWorld[1] : camera[1],
        wounds.anchorValid && std::isfinite(wounds.anchorWorld[2]) ? wounds.anchorWorld[2] : camera[2]
    };
    // Everything touched here, taken back at the end.
    GLint drawFbo = 0, readFbo = 0, viewport[4]{}, scissorBox[4]{}, blend[6]{}, program = 0, vao = 0;
    GLboolean colorMaskWas[4]{1, 1, 1, 1};
    GLfloat clear[4]{};
    glGetIntegerv(glc::drawFramebufferBinding, &drawFbo);
    glGetIntegerv(glc::readFramebufferBinding, &readFbo);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(glc::scissorBox, scissorBox);
    glGetIntegerv(glc::currentProgram, &program);
    glGetIntegerv(glc::vertexArrayBinding, &vao);
    glGetBooleanv(GL_COLOR_WRITEMASK, colorMaskWas);
    glGetFloatv(glc::colorClearValue, clear);
    const GLenum blendNames[6] = {glc::blendSrcRgb, glc::blendDstRgb, glc::blendSrcAlpha, glc::blendDstAlpha,
                                  glc::blendEquationRgb, glc::blendEquationAlpha};
    for (int i = 0; i < 6; ++i) glGetIntegerv(blendNames[i], &blend[i]);
    const bool scissorWas = glIsEnabled(GL_SCISSOR_TEST) != 0, blendWas = glIsEnabled(GL_BLEND) != 0;
    bool touched = false, ok = true;
    auto bindLayer = [&]() {
        if (touched) return;
        touched = true;
        g.bindFramebuffer(glc::framebuffer, r.bloodMapFbo);
        setViewport(g, 0, 0, bloodMapSize, bloodMapSize);
        glClearColor(0.f, 0.f, 0.f, 0.f);
        glEnable(GL_SCISSOR_TEST);
        glDisable(GL_BLEND);
    };
    auto resetWindow = [&]() {
        r.bloodMapCentre[0] = int(std::floor(anchor[0] / bloodMapCm));
        r.bloodMapCentre[1] = int(std::floor(anchor[2] / bloodMapCm));
        r.bloodMapBaseY = anchor[1];
        r.bloodMapEpoch = now;
        r.bloodMapWorldGen = wounds.worldGen;
        r.bloodAny = false;
        floorMapResets.fetch_add(1, std::memory_order_relaxed); // the map is cleared with a new base height: each tile goes in again
    };
    if (!r.bloodMapTex) {
        g.genTextures(1, &r.bloodMapTex);
        g.genFramebuffers(1, &r.bloodMapFbo);
        GLint savedTexture = 0, unpack = 0;
        g.activeTexture(glc::texture0);
        glGetIntegerv(glc::textureBinding2D, &savedTexture);
        glGetIntegerv(glc::pixelUnpackBufferBinding, &unpack);
        if (unpack && g.bindBuffer) g.bindBuffer(glc::pixelUnpackBuffer, 0);
        if (r.bloodMapTex && r.bloodMapFbo) {
            drainGl();
            g.bindTexture(GL_TEXTURE_2D, r.bloodMapTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::rgba16), bloodMapSize, bloodMapSize, 0, GL_RGBA, GL_UNSIGNED_SHORT, nullptr);
            g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::linear);
            g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::linear);
            g.texParameteri(GL_TEXTURE_2D, glc::wrapS, glc::repeat);
            g.texParameteri(GL_TEXTURE_2D, glc::wrapT, glc::repeat);
            g.bindTexture(GL_TEXTURE_2D, GLuint(savedTexture));
            g.bindFramebuffer(glc::framebuffer, r.bloodMapFbo);
            g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, r.bloodMapTex, 0);
            ok = g.checkFramebufferStatus(glc::framebuffer) == glc::framebufferComplete && glGetError() == GL_NO_ERROR;
        } else {
            ok = false;
        }
        if (unpack && g.bindBuffer) g.bindBuffer(glc::pixelUnpackBuffer, GLuint(unpack));
        if (!ok) {
            if (r.bloodMapFbo) g.deleteFramebuffers(1, &r.bloodMapFbo);
            if (r.bloodMapTex) g.deleteTextures(1, &r.bloodMapTex);
            r.bloodMapFbo = r.bloodMapTex = 0;
            r.bloodMapFailed = true;
            drainGl();
            if (drawFbo == readFbo) g.bindFramebuffer(glc::framebuffer, GLuint(drawFbo));
            else { g.bindFramebuffer(glc::drawFramebuffer, GLuint(drawFbo)); g.bindFramebuffer(glc::readFramebuffer, GLuint(readFbo)); }
            return false;
        }
        bindLayer();
        resetWindow();
        bloodLayerClearColumns(0, bloodMapSize, false);
        r.bloodMapKnown = false;
    }
    // A new world/match reload (`worldGen`) or a 28m+ player teleport clears the floor layer; camera orbit/FP-toggle never does!
    if (r.bloodMapKnown) {
        const float dx = anchor[0] - r.bloodMapCamera[0], dy = anchor[1] - r.bloodMapCamera[1], dz = anchor[2] - r.bloodMapCamera[2];
        const bool worldChanged = wounds.worldGen != 0 && r.bloodMapWorldGen != 0 && wounds.worldGen != r.bloodMapWorldGen;
        if (worldChanged || dx * dx + dy * dy + dz * dz > bloodTeleportJumpCm * bloodTeleportJumpCm) {
            bindLayer();
            resetWindow();
            bloodLayerClearColumns(0, bloodMapSize, false);
        }
    }
    if (wounds.worldGen != 0) r.bloodMapWorldGen = wounds.worldGen;
    memcpy(r.bloodMapCamera, anchor, sizeof r.bloodMapCamera);
    r.bloodMapKnown = true;
    // The 36.86 m x 36.86 m window follows the player (never the orbiting overhead camera): inside Arena rooms it never scrolls!
    const int at[2] = {int(std::floor(anchor[0] / bloodMapCm)), int(std::floor(anchor[2] / bloodMapCm))};
    for (int axis = 0; axis < 2; ++axis) {
        const int shift = at[axis] - r.bloodMapCentre[axis];
        if (std::abs(shift) <= bloodMapSize / 8) continue;
        bindLayer();
        const int half = bloodMapSize / 2;
        if (shift > 0) bloodLayerClearColumns(r.bloodMapCentre[axis] + half, at[axis] + half, axis == 1);
        else bloodLayerClearColumns(at[axis] - half, r.bloodMapCentre[axis] - half, axis == 1);
        r.bloodMapCentre[axis] = at[axis];
    }
    // The floor field's changed tiles go into the map, and the box of all floor blood comes from the field.
    if (floorMapHoldsClearedBlood(r)) { bindLayer(); bloodLayerClearColumns(0, bloodMapSize, false); }
    floorFieldUpload(g, r);
    if (touched) {
        // The window's reach clips the box: what has scrolled out is gone.
        const float half = float(bloodMapSize / 2 - 3) * bloodMapCm;
        const float cx = (float(r.bloodMapCentre[0]) + 0.5f) * bloodMapCm, cz = (float(r.bloodMapCentre[1]) + 0.5f) * bloodMapCm;
        r.bloodBox[0] = (std::max)(r.bloodBox[0], cx - half); r.bloodBox[3] = (std::min)(r.bloodBox[3], cx + half);
        r.bloodBox[2] = (std::max)(r.bloodBox[2], cz - half); r.bloodBox[5] = (std::min)(r.bloodBox[5], cz + half);
        if (r.bloodBox[0] >= r.bloodBox[3] || r.bloodBox[2] >= r.bloodBox[5]) r.bloodAny = false;
        glColorMask(colorMaskWas[0], colorMaskWas[1], colorMaskWas[2], colorMaskWas[3]);
        glScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
        if (!scissorWas) glDisable(GL_SCISSOR_TEST);
        if (blendWas) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        g.blendFuncSeparate(GLenum(blend[0]), GLenum(blend[1]), GLenum(blend[2]), GLenum(blend[3]));
        g.blendEquationSeparate(GLenum(blend[4]), GLenum(blend[5]));
        glClearColor(clear[0], clear[1], clear[2], clear[3]);
        g.useProgram(GLuint(program));
        g.bindVertexArray(GLuint(vao));
        setViewport(g, viewport[0], viewport[1], viewport[2], viewport[3]);
        if (drawFbo == readFbo) g.bindFramebuffer(glc::framebuffer, GLuint(drawFbo));
        else { g.bindFramebuffer(glc::drawFramebuffer, GLuint(drawFbo)); g.bindFramebuffer(glc::readFramebuffer, GLuint(readFbo)); }
    }
    floorBloodLive.store(r.bloodAny, std::memory_order_relaxed);
    return r.bloodAny;
}

// Render audit (--dev builds; [Dev] RenderAudit=1 in first-person.ini, read every two seconds).
// Around each mod pass it compares the GL state and the game's texture-unit cache (0x6FC30: active
// unit DAT_10049B5F0, 16 entries of object/target at DAT_10049B600) before and after, checks that the
// cache agrees with GL (a disagreement makes the game skip a bind and draw with another texture), and
// that the effect inputs are our own copies at the view's size. Findings go to
// render-audit.log beside first-person.ini and the counts to the status file's render_audit.
static std::atomic<unsigned> renderAuditAnomalies{0}, renderAuditCacheDesyncs{0}, renderAuditInputMismatches{0},
    renderAuditStateLeaks{0}, renderAuditPasses{0};
static std::atomic<bool> renderAuditActive{false};
// Why this frame's world pass left no held-item mask (render audit only; nullptr once one was drawn).
static thread_local const char* heldMaskWhy = nullptr;
static thread_local unsigned heldMaskGlError = 0;
#if FP_DEV_TOOLS
#define FP_RENDER_AUDIT 1
constexpr unsigned renderAuditUnits = 16, renderAuditLineLimit = 4000;
static unsigned renderAuditLines = 0;
static ULONGLONG renderAuditReadAt = 0;
static bool renderAuditOn() { // render thread
    const ULONGLONG now = GetTickCount64();
    if (now - renderAuditReadAt > 2000) {
        renderAuditReadAt = now;
        renderAuditActive.store(settingsPath[0] && GetPrivateProfileIntW(L"Dev", L"RenderAudit", 0, settingsPath) != 0,
                                std::memory_order_relaxed);
    }
    return renderAuditActive.load(std::memory_order_relaxed);
}
static void renderAuditLog(const char* format, ...) {
    if (renderAuditLines >= renderAuditLineLimit) return;
    static std::wstring path;
    if (path.empty()) path = settingsFolderFile(L"render-audit.log"); // beside first-person.ini
    if (path.empty()) return;
    char line[512];
    const int head = snprintf(line, sizeof line, "%llu swap %ld: ", GetTickCount64(), InterlockedCompareExchange(&swapCalls, 0, 0));
    va_list args;
    va_start(args, format);
    vsnprintf(line + head, sizeof line - size_t(head) - 2, format, args);
    va_end(args);
    strcat_s(line, "\r\n");
    const HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, line, DWORD(strlen(line)), &written, nullptr);
    CloseHandle(file);
    ++renderAuditLines;
}
struct RenderAuditState {
    GLint active = 0, program = 0, drawFbo = 0, readFbo = 0, viewport[4]{}, scissorBox[4]{}, depthFunc = 0;
    GLint texture2D[renderAuditUnits]{};
    GLboolean scissor = 0, depthTest = 0, depthMask = 0, blend = 0, colorMask[4]{};
    GLint blendFunc[6]{};
    int cacheActive = -1;
    unsigned char cache[renderAuditUnits * 16]{};
    bool cacheRead = false;
};
static void renderAuditCapture(gl::Api& g, RenderAuditState& s) {
    drainGl();
    glGetIntegerv(glc::activeTexture, &s.active);
    glGetIntegerv(glc::currentProgram, &s.program);
    glGetIntegerv(glc::drawFramebufferBinding, &s.drawFbo);
    glGetIntegerv(glc::readFramebufferBinding, &s.readFbo);
    glGetIntegerv(GL_VIEWPORT, s.viewport);
    glGetIntegerv(glc::scissorBox, s.scissorBox);
    glGetIntegerv(glc::depthFunc, &s.depthFunc);
    s.scissor = glIsEnabled(GL_SCISSOR_TEST);
    s.depthTest = glIsEnabled(GL_DEPTH_TEST);
    s.blend = glIsEnabled(GL_BLEND);
    {
        const GLenum queries[6] = {glc::blendSrcRgb, glc::blendDstRgb, glc::blendSrcAlpha, glc::blendDstAlpha,
                                   glc::blendEquationRgb, glc::blendEquationAlpha};
        for (int i = 0; i < 6; ++i) glGetIntegerv(queries[i], &s.blendFunc[i]);
    }
    glGetBooleanv(glc::depthWritemask, &s.depthMask);
    glGetBooleanv(GL_COLOR_WRITEMASK, s.colorMask);
    for (unsigned u = 0; u < renderAuditUnits; ++u) {
        g.activeTexture(glc::texture0 + u);
        glGetIntegerv(glc::textureBinding2D, &s.texture2D[u]);
    }
    g.activeTexture(GLenum(s.active));
    const uintptr_t unitAt = optionalGameAt(fp::sig::textureUnitActive), cache = optionalGameAt(fp::sig::textureUnitCache);
    s.cacheRead = unitAt && cache;
    if (s.cacheRead) {
        s.cacheActive = *(const int*)unitAt;
        memcpy(s.cache, (const void*)cache, sizeof s.cache);
    }
    drainGl();
}
// The game's cache against GL: each 2D entry's object must be the texture GL has on that unit.
static unsigned renderAuditCacheCheck(const RenderAuditState& s, const char* where) {
    if (!s.cacheRead) return 0;
    unsigned desyncs = 0;
    if (s.cacheActive >= 0 && GLint(glc::texture0 + s.cacheActive) != s.active) {
        renderAuditLog("%s: game active unit %d, GL active unit %d", where, s.cacheActive, s.active - GLint(glc::texture0));
        ++desyncs;
    }
    for (unsigned u = 0; u < renderAuditUnits; ++u) {
        const uintptr_t object = *(const uintptr_t*)(s.cache + u * 16);
        const unsigned target = *(const unsigned*)(s.cache + u * 16 + 8);
        if (!object || target != GL_TEXTURE_2D || !readable(object, field::texture::glName + 4)) continue;
        const GLuint name = *(const GLuint*)(object + field::texture::glName);
        if (name && GLint(name) != s.texture2D[u]) { // name 0: the game released it; its next bind rebinds
            renderAuditLog("%s: unit %u game cache texture %u (object %p), GL has %d", where, u, name, (void*)object,
                           s.texture2D[u]);
            ++desyncs;
        }
    }
    if (desyncs) renderAuditCacheDesyncs.fetch_add(desyncs, std::memory_order_relaxed);
    return desyncs;
}
// Begin: the state the pass must leave; end: what it did leave.
static bool renderAuditBegin(gl::Api& g, RenderAuditState& before, const char* pass) {
    if (!g.activeTexture || !renderAuditOn()) return false;
    renderAuditCapture(g, before);
    char where[96];
    snprintf(where, sizeof where, "before %s", pass);
    renderAuditCacheCheck(before, where);
    return true;
}
static void renderAuditEnd(gl::Api& g, const RenderAuditState& before, const char* pass) {
    RenderAuditState after;
    renderAuditCapture(g, after);
    renderAuditPasses.fetch_add(1, std::memory_order_relaxed);
    unsigned leaks = 0;
    auto differs = [&](const char* what, long long was, long long now) {
        if (was == now) return;
        renderAuditLog("%s left %s %lld (was %lld)", pass, what, now, was);
        ++leaks;
    };
    differs("active unit", before.active, after.active);
    differs("program", before.program, after.program);
    differs("draw framebuffer", before.drawFbo, after.drawFbo);
    differs("read framebuffer", before.readFbo, after.readFbo);
    for (int i = 0; i < 4; ++i) differs("viewport", before.viewport[i], after.viewport[i]);
    for (int i = 0; i < 4; ++i) differs("scissor box", before.scissorBox[i], after.scissorBox[i]);
    differs("scissor test", before.scissor, after.scissor);
    differs("depth test", before.depthTest, after.depthTest);
    differs("depth mask", before.depthMask, after.depthMask);
    differs("depth func", before.depthFunc, after.depthFunc);
    differs("blend", before.blend, after.blend);
    for (int i = 0; i < 6; ++i) differs("blend function/equation", before.blendFunc[i], after.blendFunc[i]);
    for (int i = 0; i < 4; ++i) differs("colour mask", before.colorMask[i], after.colorMask[i]);
    for (unsigned u = 0; u < renderAuditUnits; ++u) {
        if (before.texture2D[u] == after.texture2D[u]) continue;
        renderAuditLog("%s left unit %u texture %d (was %d)", pass, u, after.texture2D[u], before.texture2D[u]);
        ++leaks;
    }
    if (before.cacheRead && after.cacheRead &&
        (before.cacheActive != after.cacheActive || memcmp(before.cache, after.cache, sizeof before.cache))) {
        renderAuditLog("%s changed the game's texture-unit cache", pass);
        ++leaks;
    }
    if (leaks) renderAuditStateLeaks.fetch_add(leaks, std::memory_order_relaxed);
    char where[96];
    snprintf(where, sizeof where, "after %s", pass);
    const unsigned desyncs = renderAuditCacheCheck(after, where);
    if (leaks || desyncs) renderAuditAnomalies.fetch_add(1, std::memory_order_relaxed);
}
// Each effect input must be our own texture at the view's size.
static void auditViewInputs(gl::Api& g, fp::CueResources& r, const char* stage, const GLint* viewport) {
    if (!renderAuditActive.load(std::memory_order_relaxed)) return;
    const GLuint expected[2] = {r.viewColor, r.viewDepth};
    GLint activeUnit = 0;
    glGetIntegerv(glc::activeTexture, &activeUnit);
    for (unsigned u = 0; u < 2; ++u) {
        GLint bound = 0, width = 0, height = 0;
        g.activeTexture(glc::texture0 + u);
        glGetIntegerv(glc::textureBinding2D, &bound);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
        if (GLuint(bound) != expected[u] || !glIsTexture(GLuint(bound)) || width != viewport[2] || height != viewport[3]) {
            renderAuditLog("%s: unit %u holds %d (%dx%d), expected %u (%dx%d)", stage, u, bound, width, height, expected[u],
                           viewport[2], viewport[3]);
            renderAuditInputMismatches.fetch_add(1, std::memory_order_relaxed);
            renderAuditAnomalies.fetch_add(1, std::memory_order_relaxed);
        }
    }
    g.activeTexture(GLenum(activeUnit));
    drainGl();
}
#else
#define FP_RENDER_AUDIT 0
static void renderAuditLog(const char*, ...) {}
struct RenderAuditState {};
static bool renderAuditBegin(gl::Api&, RenderAuditState&, const char*) { return false; }
static void renderAuditEnd(gl::Api&, const RenderAuditState&, const char*) {}
static void auditViewInputs(gl::Api&, fp::CueResources&, const char*, const GLint*) {}
#endif

// cueLock held. Unsupported routing or matrices skip this frame only.
static void drawViewEffectsOwned(uintptr_t view, const ViewRequest& request) {
    ViewEffectProjectionSnapshot projection;
    if (!readViewMatrices(view, projection)) return;
    // Strengths, 0..1 (0 skips the effect); used as on/off where only that matters.
    float aoMode = request.ao, dofMode = request.dof;
    bool finishMode = request.finish();
    if (!aoMode && !dofMode && !finishMode && !request.adapt) return;
    ViewFrame frame{};
    // Every GL query or error check makes the game's thread wait for the driver's
    // (a threaded driver answers only once it has caught up). The state that does not
    // change between frames is therefore checked in full on an audit frame (the first,
    // then every viewAuditFrames, and after anything failed) and reused in between;
    // only the bindings and the viewport, which do change, are read every frame.
    auto* owner = prepareCue();
    if (!owner) return;
    auto& g = owner->api;
    auto& r = owner->resources;
    const bool audit = owner->viewAuditCountdown == 0;
    owner->viewAuditCountdown = audit ? viewAuditFrames : owner->viewAuditCountdown - 1;
    GLint framebuffer = -1, readFramebuffer = -1;
    if (audit) {
        drainGl();
        glGetIntegerv(glc::readBuffer, &owner->viewReadBuffer);
        glGetIntegerv(glc::sampleBuffers, &owner->viewSampleBuffers);
        glGetIntegerv(glc::maxTextureImageUnits, &owner->viewTextureUnits);
        glGetFloatv(glc::depthRange, owner->viewDepthRange);
        owner->viewAuditFailed = glGetError() != GL_NO_ERROR;
    }
    glGetIntegerv(glc::drawFramebufferBinding, &framebuffer);
    glGetIntegerv(glc::readFramebufferBinding, &readFramebuffer);
    glGetIntegerv(GL_VIEWPORT, frame.viewport);
    // The viewport as the game had it on entry, for the restore: offscreen, frame.viewport (and so `viewport`)
    // becomes the view texture's size below.
    const GLint entryViewport[4] = {frame.viewport[0], frame.viewport[1], frame.viewport[2], frame.viewport[3]};
    const GLfloat* depthRange = owner->viewDepthRange;
    const GLint* viewport = frame.viewport;
    // VR eyes and offscreen views render into their own framebuffers, and a
    // per-object cropped viewport can be left set; all of those stay native.
    RECT client{};
    if (!request.eye && (!hookedWindow || !GetClientRect(hookedWindow, &client))) return;
    const GLint expectedFramebuffer = request.eye ? request.eyeFramebuffer : 0;
    const GLint expectedWidth = request.eye ? request.eyeWidth : client.right, expectedHeight = request.eye ? request.eyeHeight : client.bottom;
    if (owner->viewAuditFailed || framebuffer != expectedFramebuffer || readFramebuffer != expectedFramebuffer ||
        (!expectedFramebuffer && owner->viewReadBuffer != glc::back) || owner->viewSampleBuffers != 0 ||
        owner->viewTextureUnits < int(viewTextureUnits) || !std::isfinite(depthRange[0]) ||
        !std::isfinite(depthRange[1]) || std::abs(depthRange[1] - depthRange[0]) < 1e-6f) {
        owner->viewAuditCountdown = 0; // look again in full next frame
        // A multisampled framebuffer is its own case: nothing else about the routing need differ.
        const bool routed = !owner->viewAuditFailed && framebuffer == expectedFramebuffer && readFramebuffer == expectedFramebuffer &&
                            (expectedFramebuffer || owner->viewReadBuffer == glc::back);
        return skipViewEffects(routed && owner->viewSampleBuffers != 0
                                   ? "the view's framebuffer is multisampled (the effects need a single-sample target)"
                                   : "the framebuffer routing differs from the view's (an overlay or another target is bound)");
    }
    if (request.offscreen) {
        // The passes work on the view texture at its own size, not the window's.
        frame.viewport[0] = frame.viewport[1] = 0;
        frame.viewport[2] = request.outputWidth;
        frame.viewport[3] = request.outputHeight;
    } else if (viewport[0] != 0 || viewport[1] != 0 || viewport[2] != expectedWidth || viewport[3] != expectedHeight ||
               viewport[2] < 32 || viewport[3] < 32) {
        return skipViewEffects("the viewport does not cover the window (a cropped or resized view)");
    }
    const float rangeSpan = depthRange[1] - depthRange[0];
    frame.texel[0] = 1.f / float(viewport[2]);
    frame.texel[1] = 1.f / float(viewport[3]);
    frame.projection[0] = projection.p0;
    frame.projection[1] = projection.p5;
    frame.projection[2] = projection.p8;
    frame.projection[3] = projection.p9;
    frame.depthLinear[0] = 2.f / rangeSpan;
    frame.depthLinear[1] = projection.p10 - 1.f - 2.f * depthRange[0] / rangeSpan;
    frame.depthLinear[2] = projection.p14;
    frame.pixelScale = float(viewport[3]) / 1080.f;
    frame.worldUp[0] = projection.worldUpX;
    frame.worldUp[1] = projection.worldUpY;
    frame.worldUp[2] = projection.worldUpZ;
    if (!std::isfinite(frame.depthLinear[0]) || !std::isfinite(frame.depthLinear[1])) return;

    const unsigned contextIndex = unsigned(owner - cueContexts);

    if (!owner->viewApiAttempted) {
        owner->viewApiAttempted = true;
        owner->viewApiFailed = !loadViewEffectsApi(g);
        if (owner->viewApiFailed) noteViewEffectFailure(viewApiMissing, "OpenGL 3.2 entry points missing");
    }
    if (owner->viewApiFailed) return;
    if (owner->viewTargetsFailed) {
        // Out of memory after a resize, a lost surface: retry a few times, then stay off.
        if (owner->viewRetries >= viewRetryLimit || GetTickCount64() < owner->viewRetryAt) return;
        owner->viewTargetsFailed = false;
        owner->aoAttempted = owner->dofAttempted = owner->finishAttempted =
            owner->compositeAttempted = owner->resolveAttempted = owner->dofCompositeAttempted =
            owner->meterAttempted = owner->woundAttempted = owner->fireAttempted =
                owner->gameBloodAttempted = false;
    }
    // Multi-output routing is checked on audit frames (see above).
    if (audit) owner->viewOutputsReady = cueOutputReady(g);
    if (!owner->viewOutputsReady) {
        owner->viewAuditCountdown = 0;
        return;
    }
    if (!prepareViewTargets(g, r)) {
        failViewTargets(*owner, "could not create the colour/depth copies");
        return;
    }
    struct Effect {
        float mode; // the effect's strength; 0 leaves its program unbuilt
        unsigned* program;
        bool* attempted;
        const char* shared;
        const char* body;
        unsigned failure;
        const char* name;
    };
    Effect effects[programCount] = { // in ViewProgram order
        {aoMode, &r.aoProgram, &owner->aoAttempted, nullptr, aoShader, viewAoFailed, "ambient occlusion"},
        {dofMode, &r.dofProgram, &owner->dofAttempted, dofLens, dofShader, viewDofFailed, "depth of field"},
        {float(finishMode || request.adapt), &r.finishProgram, &owner->finishAttempted, surfaceShading, finishShader,
         viewFinishFailed, "finishing pass"},
        {aoMode, &r.compositeProgram, &owner->compositeAttempted, surfaceShading, compositeShader,
         viewCompositeFailed, "occlusion composite"},
        // VR eyes alternate on one context, so one history would mix both eyes; they stay per frame.
        {float(aoMode && !request.eye), &r.resolveProgram, &owner->resolveAttempted, nullptr, resolveShader,
         viewResolveFailed, "occlusion blending over frames"},
        {dofMode, &r.dofCompositeProgram, &owner->dofCompositeAttempted, dofLens, dofCompositeShader,
         viewDofCompositeFailed, "depth-of-field composite"},
        {float(request.adapt), &r.meterProgram, &owner->meterAttempted, nullptr, meterShader, viewMeterFailed,
         "eye adaptation meter"},
        {float(finishMode), &r.woundProgram, &owner->woundAttempted, FP_WOUND_GLSL_HELPERS, woundShader,
         viewWoundsFailed, "wound marks"},
        // Built on the first frame that has a fire volume: those come only from ScriptRuntime.dll's exports
        // (fire.inl), so a session without that runtime never compiles it.
        {float(finishMode && request.fires.count), &r.fireProgram, &owner->fireAttempted, nullptr, fireShader,
         viewFireFailed, "fire and smoke"},
        {float(finishMode), &r.gameBloodKeepProgram, &owner->gameBloodAttempted, nullptr, gameBloodKeepShader,
         viewGameBloodFailed, "game blood keep"}};
    for (unsigned i = 0; i < programCount; ++i) {
        if (!effects[i].mode || *effects[i].attempted) continue;
        *effects[i].attempted = true;
        *effects[i].program = buildViewProgram(g, effects[i].shared, effects[i].body, effects[i].failure, effects[i].name,
                                              viewUniforms[contextIndex][i]);
        drainGl(); // compile errors stay with the failed effect
    }
    if (finishMode && woundMarks.load(std::memory_order_relaxed) > 0.f) {
        initWoundBakeResources(g, r);
    }
    if (!r.aoProgram) aoMode = 0;
    if (!r.dofProgram || !r.dofCompositeProgram) dofMode = 0;
    if (!r.finishProgram) finishMode = false;
    if (!r.compositeProgram) aoMode = 0;
    const bool adaptMode = request.adapt && r.meterProgram && r.finishProgram;
    if (!aoMode && !dofMode && !finishMode && !adaptMode) return;
    // Blending over frames needs last frame's camera, from a frame drawn just before this one.
    const bool temporal = aoMode && !request.eye && r.resolveProgram;
    const unsigned frameIndex = owner->viewFrame;
    const ULONGLONG now = GetTickCount64();
    float toPrevious[16] = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
    const bool cameraContinues = temporal && owner->previousTick && now - owner->previousTick <= 250 &&
                                 viewToPrevious(projection.view, owner->previousView, toPrevious);

    // Snapshot every piece of state the passes change; nothing is written
    // until the snapshot is complete.
    GLint program = 0, vao = 0, buffer = 0, activeUnit = 0, prevUnpack = 0, pack = 0, packStore[3]{};
    GLint texture[viewTextureUnits]{}, sampler[viewTextureUnits]{};
    GLint noise3D = 0; // the held-noise unit's 3D binding, restored when touched
    bool noiseTouched = false;
    bool scissorTouched = false;
    GLint prevScissorBox[4]{};
    GLint polygon[2]{};
    GLboolean colorMask[4]{};
    const GLenum caps[] = {GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_SCISSOR_TEST, GL_STENCIL_TEST,
                           glc::framebufferSrgb, glc::rasterizerDiscard, glc::alphaTest, glc::colorLogicOp};
    constexpr unsigned capCount = sizeof caps / sizeof caps[0];
    GLboolean enabled[capCount]{};
    const bool packNeeded = adaptMode || dofMode > 0.f;
    glGetIntegerv(glc::currentProgram, &program);
    glGetIntegerv(glc::vertexArrayBinding, &vao);
    glGetIntegerv(glc::arrayBufferBinding, &buffer);
    glGetIntegerv(glc::pixelUnpackBufferBinding, &prevUnpack);
    glGetIntegerv(glc::activeTexture, &activeUnit);
    // Sampler objects: the game's GL loader has no glBindSampler or glGenSamplers (Exanima.exe's name table holds
    // neither, nor any other "Sampler" entry), so only this mod binds them, and every binding it makes it puts
    // back (here, wounds_bake.inl). Read on audit frames; while the last audit found none bound, the frames between
    // neither read nor bind them. Found bound, they are read, cleared and put back every frame as before.
    const bool samplers = g.bindSampler && (audit || owner->viewSamplersBound);
    for (unsigned unit = 0; unit < viewTextureUnits; ++unit) {
        g.activeTexture(glc::texture0 + unit);
        glGetIntegerv(glc::textureBinding2D, &texture[unit]);
        if (unit == heldNoiseUnit) glGetIntegerv(textureBinding3D, &noise3D);
        if (samplers) glGetIntegerv(glc::samplerBinding, &sampler[unit]);
    }
    if (samplers && audit) {
        owner->viewSamplersBound = false;
        for (unsigned unit = 0; unit < viewTextureUnits; ++unit) owner->viewSamplersBound |= sampler[unit] != 0;
    }
    glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
    for (unsigned i = 0; i < capCount; ++i) enabled[i] = glIsEnabled(caps[i]);
    if (packNeeded) {
        glGetIntegerv(glc::pixelPackBufferBinding, &pack);
        glGetIntegerv(glc::packRowLength, &packStore[0]);
        glGetIntegerv(glc::packSkipRows, &packStore[1]);
        glGetIntegerv(glc::packSkipPixels, &packStore[2]);
    }
    if (audit) {
        glGetIntegerv(glc::polygonMode, owner->viewPolygon);
        memcpy(polygon, owner->viewPolygon, sizeof polygon);
    }
    const bool polygonTouched = audit && (polygon[0] != GLint(glc::fill) || polygon[1] != GLint(glc::fill));
    if (audit && glGetError() != GL_NO_ERROR) {
        g.activeTexture(GLenum(activeUnit));
        drainGl();
        owner->viewAuditCountdown = 0;
        return;
    }
    if (owner->viewEncoding < 0) {
        GLint encoding = 0;
        if (g.getAttachmentParameter)
            g.getAttachmentParameter(glc::framebuffer, glc::backLeft, glc::colorEncoding, &encoding);
        owner->viewEncoding = glGetError() == GL_NO_ERROR && encoding == glc::srgb ? 1 : 0;
        drainGl();
    }
    frame.encoded = owner->viewEncoding == 1 && enabled[5]; // caps[5]: the game's sRGB writes

    // GPU timings: a timestamp at each stage boundary, in a ring slot not still in flight,
    // on one frame in eight (reading them back is a query too), and only while someone is looking.
    const bool watched = viewDiagnosticsWatched();
    const unsigned timerSlot = r.timerSlot;
    bool timed = false;
    unsigned stamped = 0;
    ++r.timerCalls;
    if (!request.eye) {
        const unsigned long long callCpu = cpuNowNs();
        if (r.lastCallCpu && callCpu > r.lastCallCpu && callCpu - r.lastCallCpu < 1000000000ull)
            easeMs(viewCpuFrameMs, float(double(callCpu - r.lastCallCpu) * 1e-6));
        r.lastCallCpu = callCpu;
    }
    if (watched && g.queryCounter && g.getInteger64v && audit) {
        // An audit frame already waits for the driver: place the GPU clock against the CPU's.
        long long gpuNow = 0;
        g.getInteger64v(0x8E28 /*TIMESTAMP*/, &gpuNow);
        const unsigned long long cpu = cpuNowNs();
        r.gpuClockKnown = gpuNow > 0 && cpu > 0;
        r.gpuMinusCpuNs = gpuNow - static_cast<long long>(cpu);
    }
    if (!watched && owner->viewAuditCountdown % 8 == 0) resetViewTimings(r);
    if (watched && g.queryCounter && owner->viewAuditCountdown % 8 == 0) {
        collectViewTimings(g, r);
        timed = !r.timerIssued[timerSlot];
        if (timed && !r.timerQueries[timerSlot][0]) g.genQueries(6, r.timerQueries[timerSlot]);
        timed = timed && r.timerQueries[timerSlot][0];
    }
    auto stampTo = [&](unsigned last) {
        while (timed && stamped <= last) {
            r.timerCpu[timerSlot][stamped] = cpuNowNs();
            g.queryCounter(r.timerQueries[timerSlot][stamped++], 0x8E28 /*TIMESTAMP*/);
        }
    };

    bool ok = false, halfFailed = false, skipped = false;
    float collectedExposure = 1.f, collectedFocus = 0.f;
    __try {
        if (prevUnpack != 0) g.bindBuffer(glc::pixelUnpackBuffer, 0);
        // Earlier frames' meter and focus readbacks are collected here, before any pass is
        // issued and beside the state snapshot: their fence checks and buffer reads wait for
        // the driver, and here that wait finds nothing of ours queued.
        if (adaptMode && owner->viewAuditCountdown % 4 == 0) collectedExposure = collectMeter(g, r, *owner);
        if (dofMode) collectedFocus = collectFocus(g, *owner, contextIndex);
        stampTo(0);
        // sRGB conversion off before the copies: they and the passes then all
        // see the same stored bytes, so the image round-trips unchanged.
        for (unsigned i = 0; i < capCount; ++i)
            if (enabled[i]) cueEnable(g, caps[i], false);
        if (polygonTouched) glPolygonMode(glc::frontAndBack, glc::fill);
        if (g.indexedMasks) g.colorMaskIndexed(0, 1, 1, 1, 1);
        else glColorMask(1, 1, 1, 1);
        if (samplers)
            for (unsigned unit = 0; unit < viewTextureUnits; ++unit)
                if (sampler[unit]) g.bindSampler(unit, 0);
        g.bindVertexArray(r.viewVao);
        if (packNeeded) {
            for (unsigned i = 0; i < 3; ++i) // the focus and meter readbacks need tightly packed rows
                if (packStore[i]) glPixelStorei(glc::packRowLength + i, 0);
        }
        // Offscreen sampling: the passes read and finally write the view texture through a
        // framebuffer of ours, and take the sampling target's depth copied to its size.
        GLuint target = GLuint(expectedFramebuffer), depthSource = GLuint(expectedFramebuffer);
        if (request.offscreen) {
            const char* why = "";
            if (!prepareOffscreenTargets(g, r, request, why, audit)) {
                skipViewEffects(why);
                skipped = true;
                ok = !audit || glGetError() == GL_NO_ERROR;
                __leave;
            }
            target = r.offscreenFbo;
            depthSource = r.offscreenDepthFbo;
            frame.encoded = r.offscreenEncoded;
            g.bindFramebuffer(glc::framebuffer, target);
            setViewport(g, viewport[0], viewport[1], viewport[2], viewport[3]);
        }

        // Eye adaptation reads the native image, before any effect changes it. Once
        // the eye has adjusted the exposure is 1 and, with nothing else on, the frame
        // needs no copy and no pass beyond the meter.
        // The eye adapts over seconds: the meter is read and redrawn on one frame in four.
        float exposure = 1.f;
        if (adaptMode && owner->viewAuditCountdown % 4 != 0) {
            exposure = owner->adapted > 0.f ? owner->exposure : 1.f;
        } else if (adaptMode) {
            exposure = collectedExposure;
            g.useProgram(r.meterProgram);
            const auto& u = viewUniforms[contextIndex][programMeter];
            setViewUniforms(g, u, frame);
            g.uniform2f(u.at[uCells], float(meterWidth), float(meterHeight));
            if (!requestMeter(g, r, *owner, target, viewport)) exposure = 1.f;
            g.bindFramebuffer(glc::framebuffer, target);
            setViewport(g, viewport[0], viewport[1], viewport[2], viewport[3]);
        }
        if (adaptMode) {
            // Below a third of one 8-bit step at mid grey, so ending the pass shows no step.
            if (std::abs(exposure - 1.f) > 0.003f) finishMode = true;
            else exposure = 1.f;
        }
        if (!aoMode && !dofMode && !finishMode) {
            stampTo(5);
            ok = !audit || glGetError() == GL_NO_ERROR;
            __leave;
        }
        const bool resize = r.viewWidth != viewport[2] || r.viewHeight != viewport[3];
        // Fast hardware framebuffer blit for both the default window (target == 0) and offscreen /
        // Super-sampling targets (target != 0). copyTexSubImage2D stalled the NVIDIA driver for ~9-14 ms.
        const bool blitWindow = !request.offscreen && target == 0 && g.blitFramebuffer != nullptr;
        const GLuint depthPair[2] = {r.viewDepthPrevious, r.viewDepth};
        if (temporal) std::swap(r.viewDepth, r.viewDepthPrevious); // blended frames keep last frame's depth
        if (blitWindow) {
            const GLint depthFormat = defaultDepthFormat();
            const bool packed = depthFormat == GLint(0x88F0);
            if (resize || r.viewDepthFormat != depthFormat || !r.viewCopyFbo) {
                g.activeTexture(glc::texture0);
                g.bindTexture(GL_TEXTURE_2D, r.viewColor);
                glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::rgba8), viewport[2], viewport[3], 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                g.activeTexture(glc::texture1);
                for (unsigned d = 0; d < 2; ++d) {
                    g.bindTexture(GL_TEXTURE_2D, depthPair[d]);
                    glTexImage2D(GL_TEXTURE_2D, 0, depthFormat, viewport[2], viewport[3], 0,
                                 packed ? 0x84F9 /* DEPTH_STENCIL */ : glc::depthComponent,
                                 packed ? 0x84FA /* UNSIGNED_INT_24_8 */ : GL_UNSIGNED_INT, nullptr);
                }
                r.viewDepthFormat = depthFormat;
                if (!r.viewCopyFbo) g.genFramebuffers(1, &r.viewCopyFbo);
            }
            g.bindFramebuffer(glc::framebuffer, r.viewCopyFbo);
            g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, r.viewColor, 0);
            g.framebufferTexture2D(glc::framebuffer, 0x821A /* DEPTH_STENCIL_ATTACHMENT */, GL_TEXTURE_2D, 0, 0);
            g.framebufferTexture2D(glc::framebuffer, packed ? 0x821A /* DEPTH_STENCIL_ATTACHMENT */ : glc::depthAttachment,
                                   GL_TEXTURE_2D, r.viewDepth, 0);
            g.bindFramebuffer(glc::readFramebuffer, 0);
            g.blitFramebuffer(viewport[0], viewport[1], viewport[0] + viewport[2], viewport[1] + viewport[3], 0, 0,
                              viewport[2], viewport[3], GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, glc::nearest);
        } else {
            if (g.blitFramebuffer) {
                if (resize || !r.viewCopyFbo) {
                    g.activeTexture(glc::texture0);
                    g.bindTexture(GL_TEXTURE_2D, r.viewColor);
                    glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::rgba8), viewport[2], viewport[3], 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                    if (!r.viewCopyFbo) g.genFramebuffers(1, &r.viewCopyFbo);
                }
                g.bindFramebuffer(glc::framebuffer, r.viewCopyFbo);
                g.framebufferTexture2D(glc::framebuffer, 0x821A /* DEPTH_STENCIL_ATTACHMENT */, GL_TEXTURE_2D, 0, 0);
                g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, r.viewColor, 0);
                g.bindFramebuffer(glc::readFramebuffer, target);
                GLint prevReadBuf = GLint(glc::colorAttachment0);
                if (!request.offscreen && target != 0) {
                    glGetIntegerv(glc::readBuffer, &prevReadBuf);
                    if (prevReadBuf != GLint(glc::colorAttachment0)) glReadBuffer(glc::colorAttachment0);
                }
                g.blitFramebuffer(viewport[0], viewport[1], viewport[0] + viewport[2], viewport[1] + viewport[3], 0, 0,
                                  viewport[2], viewport[3], GL_COLOR_BUFFER_BIT, glc::nearest);
                if (!request.offscreen && target != 0 && prevReadBuf != GLint(glc::colorAttachment0))
                    glReadBuffer(GLenum(prevReadBuf));
            } else {
                g.activeTexture(glc::texture0);
                g.bindTexture(GL_TEXTURE_2D, r.viewColor);
                if (resize)
                    g.copyTexImage2D(GL_TEXTURE_2D, 0, glc::rgba8, viewport[0], viewport[1], viewport[2], viewport[3], 0);
                else
                    g.copyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, viewport[0], viewport[1], viewport[2], viewport[3]);
            }
            g.activeTexture(glc::texture1);
            if (request.offscreen) {
                // The sampling target's depth, blitted straight into the view's depth copy, which
                // takes the target's format for it (a depth blit needs matching formats). Nearest:
                // depth must not blend; a larger target scales down to the view texture.
                if (resize || r.viewDepthFormat != r.offscreenDepthFormat) {
                    for (unsigned d = 0; d < 2; ++d) {
                        g.bindTexture(GL_TEXTURE_2D, depthPair[d]);
                        glTexImage2D(GL_TEXTURE_2D, 0, r.offscreenDepthFormat, viewport[2], viewport[3], 0,
                                     r.offscreenDepthLayout, r.offscreenDepthType, nullptr);
                    }
                    r.viewDepthFormat = r.offscreenDepthFormat;
                }
                g.bindFramebuffer(glc::framebuffer, r.offscreenDepthFbo);
                g.framebufferTexture2D(glc::framebuffer, r.offscreenDepthAttachment, GL_TEXTURE_2D, r.viewDepth, 0);
                g.bindFramebuffer(glc::readFramebuffer, request.sceneFramebuffer);
                g.blitFramebuffer(0, 0, r.offscreenSceneWidth, r.offscreenSceneHeight, 0, 0, viewport[2], viewport[3],
                                  GL_DEPTH_BUFFER_BIT, glc::nearest);
            } else if (resize || r.viewDepthFormat != defaultDepthFormat()) {
                for (unsigned d = 0; d < 2; ++d) {
                    g.bindTexture(GL_TEXTURE_2D, depthPair[d]);
                    g.copyTexImage2D(GL_TEXTURE_2D, 0, GLenum(defaultDepthFormat()), viewport[0], viewport[1], viewport[2],
                                     viewport[3], 0);
                }
                r.viewDepthFormat = defaultDepthFormat();
            } else {
                g.bindTexture(GL_TEXTURE_2D, r.viewDepth);
                g.copyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, viewport[0], viewport[1], viewport[2], viewport[3]);
            }
        }
        r.viewWidth = viewport[2];
        r.viewHeight = viewport[3];
        g.bindFramebuffer(glc::framebuffer, target);
        stampTo(1);

        // All screen-space effects start at native resolution; future performance
        // work must reduce shader or memory cost without silently lowering image size.
        if ((aoMode || dofMode) &&
            !prepareHalfTargets(g, r, viewport[2], viewport[3], target, aoMode > 0.f, dofMode > 0.f, temporal)) {
            publishViewTargetSizes(0, 0, 0, 0, 0, 0);
            halfFailed = true;
            aoMode = dofMode = 0;
        }
        // Depth of field needs a focus; decided now so every pass knows whether it is the last.
        float focus = 0.f;
        if (dofMode) {
            focus = collectedFocus;
            g.bindFramebuffer(glc::readFramebuffer, depthSource); // the focus patch reads depth
            requestFocus(g, *owner, contextIndex, viewport, frame.depthLinear);
            g.bindFramebuffer(glc::framebuffer, target);
            if (!(focus > 0.f)) dofMode = 0;
        }
        // Each full-resolution pass reads `source` on unit 0 and writes the other colour
        // target; the last writes the view's framebuffer. Without the targets each pass
        // writes the framebuffer and the next copies it back, as before.
        const bool chain = prepareChainTargets(g, r, viewport[2], viewport[3], target);
        GLuint source = r.viewColor;
        auto beginPass = [&](bool last) {
            g.activeTexture(glc::texture0);
            g.bindTexture(GL_TEXTURE_2D, source);
            g.bindFramebuffer(glc::framebuffer, last || !chain ? target
                                                              : source == r.viewColor ? r.chainFbo[1] : r.chainFbo[0]);
            setViewport(g, viewport[0], viewport[1], viewport[2], viewport[3]);
        };
        auto endPass = [&](bool last) {
            if (last) return;
            if (chain) source = source == r.viewColor ? r.chainTex : r.viewColor;
            else copyViewColor(g, r, viewport);
        };
        // The composite folds into the finish pass whenever there is one: one full-screen pass
        // fewer. With depth of field on, the occlusion then lands on the blurred
        // image; being low-frequency it reads the same.
        const bool fold = aoMode && finishMode;
        // The composite reads the occlusion's blend when it has one, else this frame's result.
        GLuint occlusionResult = r.halfTex;
        // The occlusion and blend passes read the scene copy on unit 0 and the depth copy on
        // unit 1 and bind neither themselves. The window copy above is a framebuffer blit, which binds no
        // texture, so those units would still hold what the game's last draw bound through its unit cache
        // (0x6FC30): a character's hair or skin maps, read as depth (a hair-atlas flash, black speckles).
        g.activeTexture(glc::texture0);
        g.bindTexture(GL_TEXTURE_2D, r.viewColor);
        g.activeTexture(glc::texture1);
        g.bindTexture(GL_TEXTURE_2D, r.viewDepth);
        auditViewInputs(g, r, "occlusion inputs", viewport);
        // The silhouette mask only when it was drawn for this view this frame, at this size. A reused mask (a frame
        // whose replay drew none keeps the last for the held detail) shows where the items were a frame or two ago:
        // read here it would hold texels out of the blend over frames where nothing is held now, leaving patches of
        // raw, un-denoised occlusion, and blend the item's own pixels where it moved to.
        const bool resolveMask = r.silhouetteMask && request.maskFresh && (request.silhouette || request.heldSlots) &&
            (request.offscreen ? r.silhouetteWidth == r.offscreenSceneWidth && r.silhouetteHeight == r.offscreenSceneHeight
                               : r.silhouetteWidth == viewport[2] && r.silhouetteHeight == viewport[3]);
        if (aoMode) {
            setViewport(g, 0, 0, r.halfWidth, r.halfHeight);
            const float offset = temporal ? 5.588238f * float(frameIndex % 64) : 0.f;
            // The taps read viewDepth (unit 1) directly.
            if (aoMode) {
                g.bindFramebuffer(glc::framebuffer, r.halfFbo);
                g.useProgram(r.aoProgram);
                const auto& u = viewUniforms[contextIndex][programAo];
                setViewUniforms(g, u, frame);
                g.uniform1f(u.at[uFrameOffset], offset);
                // Blended over frames, a third fewer taps per frame give the same still image.
                g.uniform1i(u.at[uTaps], int(std::lround(temporal ? std::clamp(4.f + 2.f * aoMode, 4.f, 6.f)
                                                                    : std::clamp(4.f + 6.f * aoMode, 4.f, 10.f))));
                g.uniform2f(u.at[uHalfSize], float(r.halfWidth), float(r.halfHeight));
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            }
            if (temporal) {
                const unsigned next = r.historySlot ^ 1;
                g.useProgram(r.resolveProgram);
                const auto& u = viewUniforms[contextIndex][programResolve];
                setViewUniforms(g, u, frame);
                g.uniform1i(u.at[uCurrent], 2);
                g.uniform1i(u.at[uHistory], 3);
                // Unit 0 is free here: the composite binds its source there afterwards.
                g.activeTexture(glc::texture0);
                g.bindTexture(GL_TEXTURE_2D, r.viewDepthPrevious);
                g.uniform1i(u.at[uPreviousDepth], 0);
                g.uniformMatrix4fv(u.at[uToPrevious], 1, 0, toPrevious);
                g.uniform4f(u.at[uPreviousProjection], owner->previousProjection[0], owner->previousProjection[1],
                            owner->previousProjection[2], owner->previousProjection[3]);
                if (resolveMask) {
                    g.activeTexture(glc::texture0 + 5);
                    g.bindTexture(GL_TEXTURE_2D, r.silhouetteMask);
                    g.uniform1i(u.at[uSilhouette], 5);
                    g.uniform1f(u.at[uSilhouetteOn], 1.f);
                } else {
                    g.uniform1f(u.at[uSilhouetteOn], 0.f);
                }
                // Responsive 0.65 history weight prevents smearing and ghosting during movement.
                const bool usable = cameraContinues && r.historyFrame == frameIndex;
                g.uniform1f(u.at[uHistoryWeight], usable ? 0.65f : 0.f);
                setViewport(g, 0, 0, r.halfWidth, r.halfHeight);
                g.uniform2f(u.at[uHalfSize], float(r.halfWidth), float(r.halfHeight));
                g.activeTexture(glc::texture2);
                g.bindTexture(GL_TEXTURE_2D, r.halfTex);
                g.activeTexture(glc::texture3);
                g.bindTexture(GL_TEXTURE_2D, r.historyTex[r.historySlot]);
                g.bindFramebuffer(glc::framebuffer, r.historyFbo[next]);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                occlusionResult = r.historyTex[next];
                r.historyFrame = frameIndex + 1;
                r.historySlot = next;
            }
            stampTo(2);
        }
        if (aoMode && !fold) {
            const bool last = !dofMode && !finishMode;
            beginPass(last);
            g.activeTexture(glc::texture2);
            g.bindTexture(GL_TEXTURE_2D, occlusionResult);
            g.useProgram(r.compositeProgram);
            const auto& u = viewUniforms[contextIndex][programComposite];
            setViewUniforms(g, u, frame);
            g.uniform1i(u.at[uAoHalf], 2);
            g.uniform2f(u.at[uHalfSize], float(r.halfWidth), float(r.halfHeight));
            g.uniform1f(u.at[uAoStrength], aoMode > 0.f ? (std::max)(effectScale(aoMode, 0.65f, 0.9f), 0.f) : 0.f);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            endPass(last);
        }
        stampTo(3);
        if (dofMode) {
            {
                // Blur the image the other effects produced, not the native copy.
                g.activeTexture(glc::texture0);
                g.bindTexture(GL_TEXTURE_2D, source);
                g.activeTexture(glc::texture1);
                g.bindTexture(GL_TEXTURE_2D, r.viewDepth);
                const float maxBlur = dofMaxBlur(dofMode) * frame.pixelScale;
                const float lens = dofStart(dofMode, focus);
                setViewport(g, 0, 0, r.dofWidth, r.dofHeight);
                g.bindFramebuffer(glc::framebuffer, r.dofFbo);
                g.useProgram(r.dofProgram);
                const auto& u = viewUniforms[contextIndex][programDof];
                setViewUniforms(g, u, frame);
                g.uniform1i(u.at[uTaps], int(std::lround(std::clamp(8.f + 8.f * dofMode, 8.f, 16.f))));
                g.activeTexture(glc::texture0 + 5);
                g.bindTexture(GL_TEXTURE_2D, resolveMask ? r.silhouetteMask : 0);
                g.uniform1i(u.at[uSilhouette], 5);
                g.uniform1f(u.at[uMaskOn], resolveMask ? 1.f : 0.f);
                g.uniform1f(u.at[uMaxBlur], maxBlur);
                g.uniform1f(u.at[uLens], lens);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            }
            // With a finish pass the blur is mixed in there (dofOn); otherwise its own pass.
            if (!finishMode) {
                const float maxBlur = dofMaxBlur(dofMode) * frame.pixelScale;
                const float lens = dofStart(dofMode, focus);
                const bool last = true;
                beginPass(last);
                g.activeTexture(glc::texture2);
                g.bindTexture(GL_TEXTURE_2D, r.dofTex);
                g.useProgram(r.dofCompositeProgram);
                const auto& c = viewUniforms[contextIndex][programDofComposite];
                setViewUniforms(g, c, frame);
                g.uniform1i(c.at[uDofHalf], 2);
                g.uniform1f(c.at[uMaxBlur], maxBlur);
                g.uniform1f(c.at[uLens], lens);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                endPass(last);
            }
        }
        stampTo(4);
        // The floor blood layer takes this frame's marks before the wound pass reads it.
        const bool bloodLayer = finishMode && r.woundProgram && g.uniform4fv && woundMarks.load(std::memory_order_relaxed) > 0.f &&
                                (source == r.viewColor || source == r.chainTex) &&
                                bloodLayerUpdate(g, r, projection, request.wounds, now);
        markGameBloodKept(g, r, viewUniforms[contextIndex][programGameBlood], frame, request.maskFresh); // the game's weapon stains: 254
        // Wound marks first, on the image the finishing pass reads, only inside their screen box.
        bool woundPassRan = false;
        float woundPassBox[4] = {0.f, 0.f, 0.f, 0.f};
        if (finishMode && (request.wounds.count || request.wounds.drips || request.wounds.caps || request.wounds.falls || bloodLayer ||
                           bloodDiagnose.load(std::memory_order_relaxed)) && r.woundProgram && g.uniform4fv &&
            (source == r.viewColor || source == r.chainTex)) {
            const WoundUniforms& wounds = request.wounds;
            const float upX = projection.worldUpValid ? projection.worldUpX : 0.f;
            const float upY = projection.worldUpValid ? projection.worldUpY : 1.f;
            const float upZ = projection.worldUpValid ? projection.worldUpZ : 0.f;
            // The screen box of every wound's reach (centre +- half length + runs + 6 cm, as the shader
            // tests); a wound the camera stands within covers the whole view.
            float box[4] = {1.f, 1.f, 0.f, 0.f};
            for (unsigned k = 0; k < wounds.count; ++k) {
                const float* c = wounds.a[k];
                const float reach = c[3] * 1.35f + wounds.c[k][2] * 3.2f + wounds.c[k][3] + 9.5f;
                if (!growScreenBox(projection, c, reach, box)) break;
            }
            // Each cap's disc, and the blood sheeting from it down the limb (capSheets: six radii back).
            for (unsigned k = 0; k < wounds.caps; ++k) {
                const float* c = wounds.capA[k];
                const float reach = c[3] * 6.3f;
                if (!growScreenBox(projection, c, reach, box)) break;
            }
            // Landed drips and airborne falling/cast-off droplets expand the wound pass scissor box.
            for (unsigned k = 0; k < wounds.drips; ++k) {
                const float* d = wounds.d[k];
                bool wallHit = false;
                float radius = 1.f, dry = 0.f;
                uint8_t s6 = 0, stCls = 0;
                fp::blood::unpackDripWord(d[3], wallHit, radius, dry, s6, stCls);
                const float c[3] = {d[0] - upX * 110.f, d[1] - upY * 110.f, d[2] - upZ * 110.f};
                if (!growScreenBox(projection, c, 145.f + radius * 6.f, box)) break;
            }
            for (unsigned k = 0; k < wounds.falls; ++k) {
                float c[3]{}, reach = 0.f;
                fp::blood::airDropBoundsSphere(wounds.fA[k], wounds.fB[k], c, reach);
                if (!growScreenBox(projection, c, reach, box)) break;
            }
            if (bloodDiagnose.load(std::memory_order_relaxed)) { box[0] = box[1] = 0.f; box[2] = box[3] = 1.f; }
            // The floor layer's box: the world box of everything laid down, by its eight corners.
            for (int corner = 0; bloodLayer && corner < 8; ++corner) {
                const float w[3] = {r.bloodBox[corner & 1 ? 3 : 0], r.bloodBox[corner & 2 ? 4 : 1], r.bloodBox[corner & 4 ? 5 : 2]};
                float c[3];
                toView(projection.view, w, c);
                if (!growScreenBox(projection, c, 4.f, box)) break;
            }
            box[0] = std::clamp(box[0], 0.f, 1.f); box[1] = std::clamp(box[1], 0.f, 1.f);
            box[2] = std::clamp(box[2], 0.f, 1.f); box[3] = std::clamp(box[3], 0.f, 1.f);
            if (box[2] > box[0] && box[3] > box[1]) {
                const auto& u = viewUniforms[contextIndex][programWounds];
                const int px0 = (std::max)(0, int(std::floor(box[0] * float(viewport[2]))) - 2);
                const int py0 = (std::max)(0, int(std::floor(box[1] * float(viewport[3]))) - 2);
                const int px1 = (std::min)(int(viewport[2]), int(std::ceil(box[2] * float(viewport[2]))) + 2);
                const int py1 = (std::min)(int(viewport[3]), int(std::ceil(box[3] * float(viewport[3]))) + 2);
                const bool scissored = chain && g.blitFramebuffer && viewport[0] == 0 && viewport[1] == 0 &&
                                       px1 > px0 && py1 > py0 &&
                                       (long long)(px1 - px0) * (py1 - py0) < (long long)viewport[2] * viewport[3] * 3 / 4;
                if (scissored) {
                    if (!scissorTouched) {
                        glGetIntegerv(glc::scissorBox, prevScissorBox);
                        scissorTouched = true;
                    }
                    const GLuint srcFbo = source == r.viewColor ? r.chainFbo[0] : r.chainFbo[1];
                    const GLuint scratchFbo = source == r.viewColor ? r.chainFbo[1] : r.chainFbo[0];
                    const GLuint scratchTex = source == r.viewColor ? r.chainTex : r.viewColor;
                    const int bx0 = (std::max)(0, px0 - 2), by0 = (std::max)(0, py0 - 2);
                    const int bx1 = (std::min)(int(viewport[2]), px1 + 2), by1 = (std::min)(int(viewport[3]), py1 + 2);
                    glDisable(GL_SCISSOR_TEST);
                    g.bindFramebuffer(glc::readFramebuffer, srcFbo);
                    g.bindFramebuffer(glc::drawFramebuffer, scratchFbo);
                    g.blitFramebuffer(bx0, by0, bx1, by1, bx0, by0, bx1, by1, GL_COLOR_BUFFER_BIT, glc::nearest);
                    g.activeTexture(glc::texture0);
                    g.bindTexture(GL_TEXTURE_2D, scratchTex);
                    g.bindFramebuffer(glc::framebuffer, srcFbo);
                    setViewport(g, 0, 0, viewport[2], viewport[3]);
                    glScissor(px0, py0, px1 - px0, py1 - py0);
                    glEnable(GL_SCISSOR_TEST);
                } else {
                    beginPass(false);
                }
                g.activeTexture(glc::texture1);
                g.bindTexture(GL_TEXTURE_2D, r.viewDepth);
                glDisable(GL_BLEND);
                g.useProgram(r.woundProgram);
                setViewUniforms(g, u, frame);
                g.uniform1f(u.at[uWoundCount], float(wounds.count));
                g.uniform4fv(u.at[uWoundA], GLsizei(wounds.count), &wounds.a[0][0]);
                g.uniform4fv(u.at[uWoundB], GLsizei(wounds.count), &wounds.b[0][0]);
                g.uniform4fv(u.at[uWoundC], GLsizei(wounds.count), &wounds.c[0][0]);
                g.uniform4fv(u.at[uWoundM], GLsizei(wounds.count), &wounds.m[0][0]);
                GLint woundMaskPrior = 0; // unit 3's texture, put back after the draw
                float maskLow20 = -1.f, maskHigh20 = 0.f;
                {   // The held/gear/object mask on unit 3 when it holds this frame's replay at this view's size. A
                    // reused mask (maskFresh false) shows where gear was a frame or two ago, as for the AO resolve.
                    const bool maskOk = r.silhouetteMask && request.maskFresh && (request.silhouette || request.heldSlots) &&
                        (request.offscreen ? r.silhouetteWidth == r.offscreenSceneWidth && r.silhouetteHeight == r.offscreenSceneHeight
                                           : r.silhouetteWidth == viewport[2] && r.silhouetteHeight == viewport[3]);
                    uint64_t nonObjSlots = 0;
                    if (maskOk) {
                        for (unsigned s = 0; s < heldSlotLimit; ++s)
                            if ((request.heldSlots & (uint64_t(1) << s)) && !request.held[s].object)
                                nonObjSlots |= (uint64_t(1) << s);
                    }
                    fp::blood::nonObjectSlotMaskPair(nonObjSlots, maskOk, maskLow20, maskHigh20); wd::hit(maskOk ? wd::frames_mask_ok : wd::frames_mask_off);
                    if (!chain) maskLow20 = -2.f; // write c.a unchanged when drawing directly to target without private chainTex
                    g.activeTexture(glc::texture3);
                    glGetIntegerv(glc::textureBinding2D, &woundMaskPrior);
                    g.bindTexture(GL_TEXTURE_2D, maskOk ? r.silhouetteMask : r.viewDepth);
                    g.uniform1i(u.at[uWoundMask], 3);
                    g.uniform1f(u.at[uWoundMaskOn], maskLow20);
                }
                g.uniform4f(u.at[uWoundRect], box[0], box[1], box[2], box[3]);
                g.uniform1f(u.at[uDripCount], float(wounds.drips));
                if (wounds.drips) g.uniform4fv(u.at[uDripA], GLsizei(wounds.drips), &wounds.d[0][0]);
                g.uniform1f(u.at[uCapCount], float(wounds.caps));
                if (wounds.caps) {
                    g.uniform4fv(u.at[uCapA], GLsizei(wounds.caps), &wounds.capA[0][0]);
                    g.uniform4fv(u.at[uCapB], GLsizei(wounds.caps), &wounds.capB[0][0]);
                }
                g.uniform1f(u.at[uFallCount], float(wounds.falls));
                if (wounds.falls) {
                    g.uniform4fv(u.at[uFallA], GLsizei(wounds.falls), &wounds.fA[0][0]);
                    g.uniform4fv(u.at[uFallB], GLsizei(wounds.falls), &wounds.fB[0][0]);
                }
                g.uniform4f(u.at[uWorldUp], upX, upY, upZ, maskHigh20);
                g.uniform1f(u.at[uWoundDebug], bloodDiagnose.load(std::memory_order_relaxed) ? 2.f
                                               : woundDebug.load(std::memory_order_relaxed) ? 1.f : 0.f);
#if FP_DEV_TOOLS // the render audit is in dev builds only
                if (renderAuditOn() && (owner->viewFrame % 60) == 0)
                    renderAuditLog("wound pass: box %.3f %.3f %.3f %.3f %s, wounds %u drips %u caps %u falls %u, layer %d (box %.0f..%.0f, %.0f..%.0f, %.0f..%.0f; centre %d %d; camera %.0f %.0f %.0f), up %.2f %.2f %.2f",
                                   box[0], box[1], box[2], box[3], scissored ? "scissored" : "full", wounds.count, wounds.drips,
                                   wounds.caps, wounds.falls, bloodLayer ? 1 : 0, r.bloodBox[0], r.bloodBox[3],
                                   r.bloodBox[1], r.bloodBox[4], r.bloodBox[2], r.bloodBox[5], r.bloodMapCentre[0],
                                   r.bloodMapCentre[1], r.bloodMapCamera[0], r.bloodMapCamera[1], r.bloodMapCamera[2], upX, upY, upZ);
#endif
                uploadGameLights(g, u, projection.view); // wet blood lit by the lights the game drew meshes with
                {   // The floor layer on unit 2, and the view's world rows to read it by.
                    g.activeTexture(glc::texture2);
                    g.bindTexture(GL_TEXTURE_2D, bloodLayer ? r.bloodMapTex : r.viewDepth);
                    g.uniform1i(u.at[uBloodMap], 2);
                    const float* m = projection.view;
                    float rows3[3][4];
                    for (int j = 0; j < 3; ++j) {
                        rows3[j][0] = m[j * 4 + 0];
                        rows3[j][1] = m[j * 4 + 1];
                        rows3[j][2] = m[j * 4 + 2];
                        rows3[j][3] = -(m[12] * m[j * 4 + 0] + m[13] * m[j * 4 + 1] + m[14] * m[j * 4 + 2]);
                    }
                    g.uniform4f(u.at[uLevelRow0], rows3[0][0], rows3[0][1], rows3[0][2], rows3[0][3]);
                    g.uniform4f(u.at[uLevelRow1], rows3[1][0], rows3[1][1], rows3[1][2], rows3[1][3]);
                    g.uniform4f(u.at[uLevelRow2], rows3[2][0], rows3[2][1], rows3[2][2], rows3[2][3]);
                    g.uniform4f(u.at[uBloodMapInfo], float(bloodMapSize), bloodMapCm, float(r.bloodMapCentre[0]), float(r.bloodMapCentre[1]));
                    const float bloodNowSec = (std::min)(float(now - r.bloodMapEpoch) / 1000.f, bloodTimeScale);
                    g.uniform4f(u.at[uBloodMapTime], bloodLayer ? bloodNowSec : -1.f, r.bloodMapBaseY,
                                bloodHeightScale, bloodTimeScale);
                }
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                if (chain) {
                    woundPassRan = true;
                    memcpy(woundPassBox, box, sizeof woundPassBox);
                }
                g.activeTexture(glc::texture3);
                g.bindTexture(GL_TEXTURE_2D, GLuint(woundMaskPrior));
                if (scissored) glDisable(GL_SCISSOR_TEST);
                else endPass(false);
            }
        }
        // Fire and smoke (fire.inl) next, on the same image, only inside the box that holds every volume.
        if (finishMode && request.fires.count && r.fireProgram && g.uniform4fv &&
            (source == r.viewColor || source == r.chainTex) && prepareHeldNoise(g, r)) {
            const FireUniforms& fires = request.fires;
            // Each volume's bounding sphere, as the shader builds it; a volume the camera stands in covers the view.
            float box[4] = {1.f, 1.f, 0.f, 0.f};
            for (unsigned k = 0; k < fires.count; ++k) {
                const float* a = fires.a[k];
                const float* b = fires.b[k];
                const float height = std::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
                if (!(height >= 1.f)) continue;
                const float plume = b[3] < 0.5f && fires.smoke > 0.5f ? 3.2f : 1.f + 0.6f * fires.c[k][2] * fires.smoke;
                const float top = height * plume, reach = top * 0.5f + a[3] * (1.f + 0.9f * (plume - 1.f));
                const float c[3] = {a[0] + b[0] / height * top * 0.5f, a[1] + b[1] / height * top * 0.5f, a[2] + b[2] / height * top * 0.5f};
                if (!growScreenBox(projection, c, reach, box)) break;
            }
            box[0] = std::clamp(box[0], 0.f, 1.f); box[1] = std::clamp(box[1], 0.f, 1.f);
            box[2] = std::clamp(box[2], 0.f, 1.f); box[3] = std::clamp(box[3], 0.f, 1.f);
            if (box[2] > box[0] && box[3] > box[1]) {
                const auto& u = viewUniforms[contextIndex][programFire];
                const int px0 = (std::max)(0, int(std::floor(box[0] * float(viewport[2]))) - 2);
                const int py0 = (std::max)(0, int(std::floor(box[1] * float(viewport[3]))) - 2);
                const int px1 = (std::min)(int(viewport[2]), int(std::ceil(box[2] * float(viewport[2]))) + 2);
                const int py1 = (std::min)(int(viewport[3]), int(std::ceil(box[3] * float(viewport[3]))) + 2);
                const bool scissored = chain && g.blitFramebuffer && viewport[0] == 0 && viewport[1] == 0 &&
                                       px1 > px0 && py1 > py0 &&
                                       (long long)(px1 - px0) * (py1 - py0) < (long long)viewport[2] * viewport[3] * 3 / 4;
                if (scissored) {
                    if (!scissorTouched) {
                        glGetIntegerv(glc::scissorBox, prevScissorBox);
                        scissorTouched = true;
                    }
                    const GLuint srcFbo = source == r.viewColor ? r.chainFbo[0] : r.chainFbo[1];
                    const GLuint scratchFbo = source == r.viewColor ? r.chainFbo[1] : r.chainFbo[0];
                    const GLuint scratchTex = source == r.viewColor ? r.chainTex : r.viewColor;
                    const int bx0 = (std::max)(0, px0 - 2), by0 = (std::max)(0, py0 - 2);
                    const int bx1 = (std::min)(int(viewport[2]), px1 + 2), by1 = (std::min)(int(viewport[3]), py1 + 2);
                    glDisable(GL_SCISSOR_TEST);
                    g.bindFramebuffer(glc::readFramebuffer, srcFbo);
                    g.bindFramebuffer(glc::drawFramebuffer, scratchFbo);
                    g.blitFramebuffer(bx0, by0, bx1, by1, bx0, by0, bx1, by1, GL_COLOR_BUFFER_BIT, glc::nearest);
                    g.activeTexture(glc::texture0);
                    g.bindTexture(GL_TEXTURE_2D, scratchTex);
                    g.bindFramebuffer(glc::framebuffer, srcFbo);
                    setViewport(g, 0, 0, viewport[2], viewport[3]);
                    glScissor(px0, py0, px1 - px0, py1 - py0);
                    glEnable(GL_SCISSOR_TEST);
                } else {
                    beginPass(false);
                }
                g.activeTexture(glc::texture0 + heldNoiseUnit);
                noiseTouched = true;
                g.bindTexture(texture3D, r.heldNoise);
                g.activeTexture(glc::texture1);
                g.bindTexture(GL_TEXTURE_2D, r.viewDepth);
                glDisable(GL_BLEND);
                g.useProgram(r.fireProgram);
                setViewUniforms(g, u, frame);
                g.uniform1i(u.at[uFireNoise], GLint(heldNoiseUnit));
                g.uniform1f(u.at[uFireCount], float(fires.count));
                g.uniform4fv(u.at[uFireA], GLsizei(fires.count), &fires.a[0][0]);
                g.uniform4fv(u.at[uFireB], GLsizei(fires.count), &fires.b[0][0]);
                g.uniform4fv(u.at[uFireC], GLsizei(fires.count), &fires.c[0][0]);
                g.uniform4f(u.at[uFireRect], box[0], box[1], box[2], box[3]);
                // Seconds, wrapped every 1000 s so the float keeps its precision.
                g.uniform4f(u.at[uFireLook], float(now % 1000000ull) / 1000.f, fires.steps, fires.smoke, 0.f);
                g.uniform4f(u.at[uFireRight], fires.right[0], fires.right[1], fires.right[2], 0.f);
                g.uniform1f(u.at[uFrameOffset], float(frameIndex % 64u));
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                if (scissored) glDisable(GL_SCISSOR_TEST);
                else endPass(false);
            }
        }
        if (finishMode) {
            beginPass(true);
            g.activeTexture(glc::texture1);
            g.bindTexture(GL_TEXTURE_2D, r.viewDepth);
            g.useProgram(r.finishProgram);
            const auto& u = viewUniforms[contextIndex][programFinish];
            setViewUniforms(g, u, frame);
            g.uniform1f(u.at[uSmoothEdges], (std::min)(request.smooth * 2.f, 1.f)); // full smoothing from the old on
            g.uniform1f(u.at[uSharpen], request.sharpen);
            g.uniform1f(u.at[uDofOn], dofMode ? 1.f : 0.f);
            if (dofMode) {
                g.activeTexture(glc::texture0 + 5);
                g.bindTexture(GL_TEXTURE_2D, r.dofTex);
                g.uniform1i(u.at[uDofHalf], 5);
            }
            g.uniform1f(u.at[uSurfacesOn], fold ? 1.f : 0.f);
            if (fold) {
                g.activeTexture(glc::texture3);
                g.bindTexture(GL_TEXTURE_2D, occlusionResult);
                g.uniform1i(u.at[uAoHalf], 3);
                g.uniform2f(u.at[uHalfSize], float(r.halfWidth), float(r.halfHeight));
                g.uniform1f(u.at[uAoStrength], aoMode > 0.f ? (std::max)(effectScale(aoMode, 0.65f, 0.9f), 0.f) : 0.f);
            }
            const float visor = (std::min)(request.visor * 1.2f, 0.9f); // the old on, 0.6, at 0.5
            g.uniform1f(u.at[uVisor], request.visorHidden ? -visor : visor);
            float eye[3], feet[3];
            toView(projection.view, request.ghostEye, eye);
            toView(projection.view, request.ghostFeet, feet);
            const bool ghost = request.ghost && std::isfinite(eye[0] + eye[1] + eye[2] + feet[0] + feet[1] + feet[2]);
            g.uniform4f(u.at[uGhostA], eye[0], eye[1], eye[2], ghost ? playerRadiusCm : 0.f);
            g.uniform4f(u.at[uGhostB], feet[0], feet[1], feet[2], request.ghostStrength * 2.f);
            g.uniform4f(u.at[uCondition], request.hurt, request.winded, request.damageFlash, 0.f);
            // The mask is at the scene's own size: the view's, or the sampling target's offscreen.
            const bool maskFits = r.silhouetteMask &&
                (request.offscreen ? r.silhouetteWidth == r.offscreenSceneWidth && r.silhouetteHeight == r.offscreenSceneHeight
                                   : r.silhouetteWidth == viewport[2] && r.silhouetteHeight == viewport[3]);
            const bool silhouette = ghost && request.silhouette && maskFits;
            // Held-item and armour detail share the mask: G holds each slot and its material.
            static float rows[heldSlotLimit][16][4];
            memset(rows, 0, sizeof rows);
            bool held = false;
            if ((request.detail > 0.f || request.armour > 0.f || request.objects > 0.f) && request.heldSlots && maskFits) {
                for (unsigned k = 0; k < heldSlotLimit; ++k) {
                    if (!(request.heldSlots & (uint64_t(1) << k))) continue;
                    const HeldPose& h = request.held[k];
                    const float strength = h.object ? request.objects : h.apparel ? request.armour : request.detail;
                    float itemFrame[16], itemDepth = 0.f;
                    if (!(strength > 0.f)) continue;
                    if (!heldViewFrame(projection.view, h, itemFrame, &itemDepth)) {
                        heldDetailUnanchored.fetch_add(1, std::memory_order_relaxed);
                        if (renderAuditActive.load(std::memory_order_relaxed))
                            renderAuditLog("held slot %u unanchored (%s): origin %.0f %.0f %.0f",
                                           k, h.object ? "object" : h.apparel ? "worn" : "held", h.pose[9], h.pose[10],
                                           h.pose[11]);
                        continue;
                    }
                    for (int a = 0; a < 3; ++a) {
                        rows[k][a][0] = itemFrame[a];
                        rows[k][a][1] = itemFrame[4 + a];
                        rows[k][a][2] = itemFrame[8 + a];
                        rows[k][a][3] = itemFrame[12 + a];
                    }
                    // The light direction, world to view (rotation only).
                    float v[3];
                    for (int i = 0; i < 3; ++i)
                        v[i] = h.light[0] * projection.view[i] + h.light[1] * projection.view[4 + i] + h.light[2] * projection.view[8 + i];
                    const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                    const bool lit = h.light[3] > 0.f && std::isfinite(length) && length > 1e-4f;
                    const float light[4] = {lit ? v[0] / length : 0.f, lit ? v[1] / length : 1.f, lit ? v[2] / length : 0.f,
                                            lit ? h.light[3] : 0.f};
                    memcpy(rows[k][3], light, sizeof light);
                    const float colour[4] = {h.lightColour[0], h.lightColour[1], h.lightColour[2],
                                             std::clamp(effectScale(strength, 0.8f, 1.f), 0.01f, 1.f)};
                    memcpy(rows[k][4], colour, sizeof colour);
                    memcpy(rows[k][5], h.blood, sizeof h.blood);
            memcpy(rows[k][9], h.condition, sizeof h.condition);
            rows[k][10][0] = h.object ? 2.f : h.apparel ? 1.f : 0.f;
            rows[k][10][1] = itemDepth;
            // z: the blood spots in use, so clean items skip the blood loop (spots fill from the front).
            rows[k][9][2] = 0.f;
            for (unsigned spot = 0; spot < 4; ++spot)
                if (h.blood[spot][3] > 0.f) rows[k][9][2] = float(spot + 1);
                    held = true;
                }
            }
            if (held) {
                g.activeTexture(glc::texture0 + heldNoiseUnit);
                noiseTouched = true;
                if (!prepareHeldNoise(g, r)) held = false;
                else g.bindTexture(texture3D, r.heldNoise);
            }
            if (held) {
                g.activeTexture(glc::texture0 + heldDataUnit);
                if (!r.heldData) {
                    g.genTextures(1, &r.heldData);
                    g.bindTexture(GL_TEXTURE_2D, r.heldData);
                    glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::rgba32f), 16, GLsizei(heldSlotLimit), 0, GL_RGBA, GL_FLOAT, nullptr);
                    g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::nearest);
                    g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::nearest);
                    g.texParameteri(GL_TEXTURE_2D, glc::wrapS, glc::clampToEdge);
                    g.texParameteri(GL_TEXTURE_2D, glc::wrapT, glc::clampToEdge);
                }
                g.bindTexture(GL_TEXTURE_2D, r.heldData);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 16, GLsizei(heldSlotLimit), GL_RGBA, GL_FLOAT, rows);
            }
            // Always on their own units: a 3D sampler may never share a unit with the 2D ones.
            g.uniform1i(u.at[uHeldNoise], GLint(heldNoiseUnit));
            g.uniform1i(u.at[uHeldData], GLint(heldDataUnit));
            if (silhouette || held) {
                g.activeTexture(glc::texture2);
                g.bindTexture(GL_TEXTURE_2D, r.silhouetteMask);
            }
            g.uniform1i(u.at[uSilhouette], 2);
            g.uniform1f(u.at[uSilhouetteOn], silhouette ? 1.f : 0.f);
            // Unit 2 holds the mask only when it was bound just above; otherwise an earlier pass's texture.
            g.uniform1f(u.at[uMaskOn], silhouette || held ? 1.f : 0.f);
            g.uniform4f(u.at[uHeldDetail], held ? 1.f : 0.f, woundPassRan ? 1.f : 0.f, 0.f, 0.f);
            g.uniform4f(u.at[uWoundRect], woundPassBox[0], woundPassBox[1], woundPassBox[2], woundPassBox[3]);
            // World rows (the view matrix is rigid: its rotation transposed, its translation taken back).
            {
                const float* m = projection.view;
                float rows3[3][4];
                for (int j = 0; j < 3; ++j) {
                    rows3[j][0] = m[j * 4 + 0];
                    rows3[j][1] = m[j * 4 + 1];
                    rows3[j][2] = m[j * 4 + 2];
                    rows3[j][3] = -(m[12] * m[j * 4 + 0] + m[13] * m[j * 4 + 1] + m[14] * m[j * 4 + 2]);
                }
                g.uniform4f(u.at[uLevelRow0], rows3[0][0], rows3[0][1], rows3[0][2], rows3[0][3]);
                g.uniform4f(u.at[uLevelRow1], rows3[1][0], rows3[1][1], rows3[1][2], rows3[1][3]);
                g.uniform4f(u.at[uLevelRow2], rows3[2][0], rows3[2][1], rows3[2][2], rows3[2][3]);
                if (g.uniform4fv) uploadGameLights(g, u, projection.view); // blade blood's highlights
            }
            const float up[3] = {projection.worldUpValid ? projection.worldUpX : 0.f,
                                 projection.worldUpValid ? projection.worldUpY : 1.f,
                                 projection.worldUpValid ? projection.worldUpZ : 0.f};
            g.uniform4f(u.at[uWorldUp], up[0], up[1], up[2], 0.f);
            if (held) heldDetailFrames.fetch_add(1, std::memory_order_relaxed);
            g.uniform1f(u.at[uExposure], exposure);
            g.uniform1f(u.at[uWoundDebug], woundDebug.load(std::memory_order_relaxed) ? 1.f : 0.f);
            if (woundPassRan) {
                // Preserve target's native alpha while keeping private chainTex's woundTouch alpha strictly internal.
                if (g.indexedMasks) g.colorMaskIndexed(0, 1, 1, 1, 0);
                else glColorMask(1, 1, 1, 0);
            }
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            if (woundPassRan) {
                if (g.indexedMasks) g.colorMaskIndexed(0, 1, 1, 1, 1);
                else glColorMask(1, 1, 1, 1);
            }
            // Wound skins for the next frame's body draws; the snapshot's restore covers its state.
            if (request.wounds.any()) bakeWoundSkins(g, r);
            bakeItemBlood(g, r); // blood in items' own textures (item_bake.inl)
        }
        // The oval check reads the finished image with the same meter, on one frame in eight between the
        // native readings (frames 0 and 4 of each 8 read the native image), while someone is looking.
        if (watched && adaptMode && r.meterProgram && owner->viewAuditCountdown % 8 == 2) {
            g.useProgram(r.meterProgram);
            const auto& u = viewUniforms[contextIndex][programMeter];
            setViewUniforms(g, u, frame);
            g.uniform2f(u.at[uCells], float(meterWidth), float(meterHeight));
            requestMeter(g, r, *owner, target, viewport, true);
        }
        stampTo(5);
        ok = !audit || glGetError() == GL_NO_ERROR; // errors are looked for on audit frames
    } __finally {
        g.bindFramebuffer(glc::framebuffer, GLuint(expectedFramebuffer)); // entry required this framebuffer for drawing and reading
        setViewport(g, entryViewport[0], entryViewport[1], entryViewport[2], entryViewport[3]);
        if (scissorTouched) glScissor(prevScissorBox[0], prevScissorBox[1], prevScissorBox[2], prevScissorBox[3]);
        g.useProgram(GLuint(program));
        g.bindVertexArray(GLuint(vao));
        g.bindBuffer(glc::arrayBuffer, GLuint(buffer));
        if (prevUnpack != 0) g.bindBuffer(glc::pixelUnpackBuffer, GLuint(prevUnpack));
        if (packNeeded) {
            g.bindBuffer(glc::pixelPackBuffer, GLuint(pack));
            for (unsigned i = 0; i < 3; ++i)
                if (packStore[i]) glPixelStorei(glc::packRowLength + i, packStore[i]);
        }
        for (unsigned unit = 0; unit < viewTextureUnits; ++unit) {
            g.activeTexture(glc::texture0 + unit);
            g.bindTexture(GL_TEXTURE_2D, GLuint(texture[unit]));
            if (samplers && sampler[unit]) g.bindSampler(unit, GLuint(sampler[unit]));
        }
        if (noiseTouched) {
            g.activeTexture(glc::texture0 + heldNoiseUnit);
            g.bindTexture(texture3D, GLuint(noise3D));
        }
        g.activeTexture(GLenum(activeUnit));
        if (polygonTouched) {
            glPolygonMode(glc::front, GLenum(polygon[0]));
            glPolygonMode(glc::backFace, GLenum(polygon[1]));
        }
        if (g.indexedMasks) g.colorMaskIndexed(0, colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        else glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        for (unsigned i = 0; i < capCount; ++i)
            if (enabled[i]) cueEnable(g, caps[i], true);
        if (audit) drainGl();
    }
    if (halfFailed) {
        failViewTargets(*owner, "could not create the view-effect targets");
        return;
    }
    if (ok) {
        if (timed && stamped == 6) {
            r.timerIssued[timerSlot] = true;
            r.timerCall[timerSlot] = r.timerCalls;
            r.timerSlot = (timerSlot + 1) % 4;
        }
        if (temporal && aoMode) {
            owner->viewFrame = frameIndex + 1;
            owner->previousTick = now;
            memcpy(owner->previousView, projection.view, sizeof owner->previousView);
            memcpy(owner->previousProjection, frame.projection, sizeof owner->previousProjection);
        }
        if (skipped) return;
        skipViewEffects("");
        viewEffectsDraws.fetch_add(1, std::memory_order_relaxed);
        owner->viewRetries = 0;
        viewEffectsUnavailable.fetch_and(~unsigned(viewTargetsFailed), std::memory_order_relaxed);
        return;
    }
    // A GL error inside the passes: drop this context's view resources and stop
    // trying on it; the cue and headwear keep running.
    r.retireView(g);
    drainGl();
    failViewTargets(*owner, "OpenGL error while drawing");
}

// The player's real body through walls (third person, the ghost setting). The
// batch submissions of the player's body (playerBodyNode) during the main view's
// world pass are noted by the headwear submit hook. The camera pass runs its
// highlight pass (0x4F1D0) after every opaque and blended list; that call is
// detoured to replay the noted parts into a mask before the native pass: the
// native material bind (0x73F20), the native per-node submit (material +80,
// 0x201630) and the native part draw (part +90, 0x6B8B0), into a framebuffer of
// our own whose depth is a copy of the scene's, with depth GREATER and blending
// that writes 0 whatever the shader outputs. The native calls change GL through the
// game's own state caches; where the replay restores GL raw (texture units, the active
// unit) it restores those caches with it, so the two never disagree afterwards.
// The main view's world pass, plain or Supersample (one camera pass per jittered sample);
// not the multi-view pass (sampleLast above 0), whose batch never submits singly.
// The same replay also draws the player's held items (weapons, a shield, a carried
// thing) where they are visible, depth LEQUAL, each into its own mask channel
// (G, B, A), for the held-item detail; the native calls are the same.
// The main view's offscreen-sampled world pass (see ViewRequest::offscreen): the camera
// pass draws into the game's sampling target, whose framebuffer is bound when the highlight-pass
// hook (silhouettePass) runs; it is noted here (0 = not seen) for the effects that run after the resolve.
static thread_local bool offscreenPassArmed = false;
static thread_local GLint offscreenSceneFramebuffer = 0, offscreenSceneSize[2]{}; // its drawn area: the samples' viewport size

constexpr unsigned silhouetteEntryLimit = 256;
// body: replay as the hidden body (R); slot >= 0: replay as held item slot (G + slot).
// sampled: noted from the multi-sample submit (offscreen sampling), which draws every sample itself.
struct SilhouetteEntry { uintptr_t node, material; int part; bool body; int slot; bool sampled; };
struct SilhouetteScope {
    bool armed, body, apparel; // body: the ghost wants the hidden body; apparel: the Armour row is on
    bool objects;              // the World object row is on
    uintptr_t root;
    unsigned count, heldCount, slotCount; // held items are slots 0..heldCount-1, body parts up to slotCount-1
    uintptr_t heldNodes[heldSlotLimit];   // each slot's frame node: the held mesh, or the body part's mesh
    uintptr_t slotParts[heldSlotLimit];   // the body part of an apparel slot, 0 for a held item
    uintptr_t slotPieces[heldSlotLimit];  // an apparel slot's first worn piece (its item record), 0 for a held item
    bool slotObjects[heldSlotLimit];      // the slot is a loose item or placed object (slotParts holds its node)
    float slotDistanceSq[heldSlotLimit];  // a worn-gear or world-object slot's squared distance from the player, cm²
    float centre[3];                      // the player's mesh, for the 15 m reach
    bool centreValid;
    SilhouetteEntry entries[silhouetteEntryLimit];
};
// Bits of the replay's result: the body was drawn, and each slot (heldMaskSlot << k).
constexpr uint64_t bodyMaskReady = 1, heldMaskSlot = 2;
static thread_local SilhouetteScope* silhouetteScope = nullptr; // this thread's main-view world pass
static thread_local uint64_t silhouetteMaskReady = 0;           // consumed by the next finish pass
// A VR eye's world draw is replayed through the same scene render, so its silhouette replay draws a mask in
// that eye's own view; the eye's finish pass then uses it and the desktop's never does (xr_stereo.inl sets
// viewEffectsEyeDraw around each eye's draw and its effects).
static thread_local bool viewEffectsEyeDraw = false, silhouetteMaskFromEye = false;
static thread_local HeldPose heldMaskPoses[heldSlotLimit];      // the held items' poses as the replay drew them
static bool silhouetteAdmitted = false, silhouetteHooked = false;
static std::atomic<unsigned> silhouetteReplays{0}, silhouetteFaults{0};
using SilhouettePass = void (*)(uintptr_t);
using MaterialBind = unsigned (*)(uintptr_t);
using MaterialSubmit = void (*)(uintptr_t, int);
using SingleSubmit = void (*)(uintptr_t, uintptr_t, int);
using PartDraw = void (*)(uintptr_t);
static SilhouettePass originalSilhouettePass = nullptr;
static bool silhouetteSubmitHooked(); // headwear_render.inl: the submit hook that notes the parts
static std::atomic<ULONGLONG> headwearSeen{0}; // headwear_render.inl: last tick a worn head piece was drawn or hidden

// A piece of armour or clothing: a node hung on a character's body part that is
// neither the limb's own mesh nor the skin aggregate; its part, else 0.
static uintptr_t apparelPartOf(uintptr_t node) {
    if (!readable(node, field::sceneNode::name + 16)) return 0;
    const uintptr_t part = *(const uintptr_t*)(node + field::sceneNode::bodyPart);
    if (!part || !readable(part, field::bodyPart::character + 8)) return 0;
    if (*(const uintptr_t*)(part + field::bodyPart::meshNode) == node || !*(const uintptr_t*)(part + field::bodyPart::character))
        return 0;
    if (!strncmp((const char*)(node + field::sceneNode::name), "_SKIN", 5)) return 0;
    return part;
}

// A loose item or placed object the node belongs to: the nearest ancestor (or itself, within six
// levels) whose scene flags mark an item ((+8 & 0x7000) == 0x4000) or an object (0x2000), stopping
// at a sector; 0 for level geometry or anything worn (a node hung on a body part).
static uintptr_t objectRootOf(uintptr_t node) {
    // A character's skin aggregate hangs under its actor node, which can carry object flags.
    if (!readable(node, field::sceneNode::name + 16) || !strncmp((const char*)(node + field::sceneNode::name), "_SKIN", 5))
        return 0;
    for (int depth = 0; node && depth < 6; ++depth) {
        if (!readable(node, field::sceneNode::bodyPart + 8)) return 0;
        const unsigned flags = *(const unsigned*)(node + field::sceneNode::flags);
        if ((flags & 0xfff) == 0x11) return 0;
        const uintptr_t body = *(const uintptr_t*)(node + field::sceneNode::bodyPart);
        if (body && readable(body, field::bodyPart::character + 8) && *(const uintptr_t*)(body + field::bodyPart::character))
            return 0;
        if ((flags & 0x7000) == 0x4000 || (flags & 0x2000)) return node;
        node = *(const uintptr_t*)(node + field::sceneNode::parent);
    }
    return 0;
}

// A node's slot: a held item (one of the held mesh nodes, or hung straight under one),
// else a body part already given a slot this pass; -1 otherwise.
static int heldSlotOf(const SilhouetteScope& s, uintptr_t node) {
    if (!s.slotCount || !readable(node, field::sceneNode::parent + 8)) return -1;
    uintptr_t ancestor = node;
    for (int depth = 0; ancestor && depth < 4; ++depth) {
        for (unsigned k = 0; k < s.heldCount; ++k)
            if (ancestor == s.heldNodes[k]) return int(k);
        if (!readable(ancestor, field::sceneNode::parent + 8)) break;
        ancestor = *(const uintptr_t*)(ancestor + field::sceneNode::parent);
    }
    if (s.slotCount == s.heldCount) return -1;
    const uintptr_t part = s.apparel ? apparelPartOf(node) : 0;
    for (unsigned k = s.heldCount; part && k < s.slotCount; ++k)
        if (!s.slotObjects[k] && s.slotParts[k] == part) return int(k);
    const uintptr_t object = s.objects && !part ? objectRootOf(node) : 0;
    for (unsigned k = s.heldCount; object && k < s.slotCount; ++k)
        if (s.slotObjects[k] && s.slotParts[k] == object) return int(k);
    return -1;
}

// A character's held things: carried weapons, what each hand holds, the shield.
// Their mesh found, at most five.
static unsigned heldPartsOf(uintptr_t character, uintptr_t* found) {
    if (!readable(character, field::character::heldItems + 16) || !readable(character, field::character::shieldPart + 8))
        return 0;
    uintptr_t parts[5]{};
    const int weapons = std::clamp(*(const int*)(character + field::character::weaponCount), 0, 2);
    for (int i = 0; i < weapons; ++i) parts[i] = *(const uintptr_t*)(character + field::character::weapons + size_t(i) * 8);
    parts[2] = *(const uintptr_t*)(character + field::character::heldItems);
    parts[3] = *(const uintptr_t*)(character + field::character::heldItems + 8);
    parts[4] = *(const uintptr_t*)(character + field::character::shieldPart);
    unsigned count = 0;
    for (uintptr_t part : parts) {
        if (!part || !readable(part, field::bodyPart::meshNode + 8)) continue;
        const uintptr_t node = *(const uintptr_t*)(part + field::bodyPart::meshNode);
        if (!readable(node, field::sceneNode::renderTransform + 64)) continue;
        bool seen = false;
        for (unsigned k = 0; k < count; ++k) seen = seen || found[k] == node;
        if (!seen) found[count++] = node;
    }
    return count;
}

// A node's drawn origin (`+0xA0` row 3) as read, in the one frame the game draws in, with no sector term
// (render-assumptions.md "Coordinate space of render positions"); false when unreadable. Every reach test below
// compares two of these.
static bool heldDrawnOrigin(uintptr_t node, float* out) {
    if (!readable(node, field::sceneNode::renderTransform + 64)) return false;
    const float* sampled = (const float*)(node + field::sceneNode::renderTransform);
    for (int i = 0; i < 3; ++i) out[i] = sampled[12 + i];
    return std::isfinite(out[0] + out[1] + out[2]);
}

// The player's held things first, then other characters' (the world's roster, the
// same read the third-person blocker test makes), nearest first within 6 m, up to
// heldSlotLimit in all. Only the ones the world pass actually draws reach the mask.
// Others' held items and worn gear, and world objects, count only this near: each costs a replay draw.
constexpr float heldOthersReachCm = 1850.f, objectReachCm = 1850.f;
// Worn gear and world objects add at most this many replay draws a frame, nearest first.
constexpr unsigned replayBudget = 28;
static std::atomic<unsigned> replayBudgetCut{0}; // draws left out by the budget, all frames
static std::atomic<unsigned> heldMaskReused{0};  // frames that drew no mask and kept the last one
static std::atomic<unsigned> heldObjects{0}; // loose items and placed objects given a slot, all passes
static std::atomic<unsigned> heldOthers{0};
static void collectHeldNodes(SilhouetteScope& s) {
    s.heldCount = 0;
    uintptr_t found[5];
    const unsigned own = heldPartsOf(s.root, found);
    for (unsigned k = 0; k < own && s.heldCount < heldItemLimit; ++k) s.heldNodes[s.heldCount++] = found[k];
    s.slotCount = s.heldCount;
    float* const centre = s.centre;
    if (!s.centreValid || !supersampleRenderScope.worldView ||
        InterlockedCompareExchange(&stopping, 0, 0)) return;
    const uintptr_t world = *(const uintptr_t*)gameAt(fp::sig::world);
    if (!readable(world, field::worldObject::characters + 8)) return;
    const uintptr_t roster = *(const uintptr_t*)(world + field::worldObject::characters);
    if (!readable(roster, field::list::items + 8)) return;
    const int characters = *(const int*)(roster + field::list::count);
    const uintptr_t entries = *(const uintptr_t*)(roster + field::list::items);
    if (characters <= 0 || characters > 4096 || !readable(entries, size_t(characters) * 8)) return;
    struct Candidate { uintptr_t node; float distanceSq; };
    Candidate closest[16];
    unsigned nearCount = 0;
    for (int i = 0; i < characters; ++i) {
        const uintptr_t character = *(const uintptr_t*)(entries + size_t(i) * 8);
        if (!character || character == s.root) continue;
        const unsigned count = heldPartsOf(character, found);
        for (unsigned k = 0; k < count; ++k) {
            float at[3];
            if (!heldDrawnOrigin(found[k], at)) continue;
            const float d[3] = {at[0] - centre[0], at[1] - centre[1], at[2] - centre[2]};
            const float distanceSq = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
            if (!(distanceSq < heldOthersReachCm * heldOthersReachCm)) continue;
            // Keep the nearest sixteen, by insertion.
            const bool full = nearCount == 16;
            if (full && closest[15].distanceSq <= distanceSq) continue;
            unsigned at16 = full ? 15 : nearCount++;
            while (at16 > 0 && closest[at16 - 1].distanceSq > distanceSq) {
                closest[at16] = closest[at16 - 1];
                --at16;
            }
            closest[at16] = {found[k], distanceSq};
        }
    }
    unsigned others = 0;
    for (unsigned k = 0; k < nearCount && s.heldCount < heldItemLimit; ++k) {
        bool seen = false;
        for (unsigned j = 0; j < s.heldCount; ++j) seen = seen || s.heldNodes[j] == closest[k].node;
        if (!seen) {
            s.heldNodes[s.heldCount++] = closest[k].node;
            ++others;
        }
    }
    s.slotCount = s.heldCount;
    heldOthers.store(others, std::memory_order_relaxed);
}

// From the headwear submit hook, for batch submissions only (0x26F4D0's own call).
static void noteSilhouetteSubmission(uintptr_t node, int part, bool sampled) {
    SilhouetteScope* const s = silhouetteScope;
    if (!s || !s->armed || cueGlDepth || s->count == silhouetteEntryLimit || part < 0 || part >= 256) return;
    __try {
        // The single path draws one sample per submit; offscreen sampling's submit draws all of them.
        if ((*(const int*)gameAt(fp::sig::sampleLast) != 0) != sampled || (sampled && !offscreenPassArmed)) return;
        int slot = heldSlotOf(*s, node);
        // A body part's first armour or clothing piece this pass gives that part a slot (within 6 m).
        if (slot < 0 && s->apparel && s->slotCount < heldSlotLimit) {
            const uintptr_t apparelPart = apparelPartOf(node);
            const uintptr_t mesh = apparelPart ? *(const uintptr_t*)(apparelPart + field::bodyPart::meshNode) : 0;
            float at[3];
            if (mesh && s->centreValid && heldDrawnOrigin(mesh, at)) {
                const float d[3] = {at[0] - s->centre[0], at[1] - s->centre[1], at[2] - s->centre[2]};
                if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < heldOthersReachCm * heldOthersReachCm) {
                    s->heldNodes[s->slotCount] = mesh;
                    s->slotParts[s->slotCount] = apparelPart;
                    s->slotPieces[s->slotCount] = node;
                    s->slotObjects[s->slotCount] = false;
                    s->slotDistanceSq[s->slotCount] = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
                    slot = int(s->slotCount++);
                }
            }
        }
        // A loose item's or placed object's first piece this pass gives it a slot (within 6 m).
        if (slot < 0 && s->objects && s->slotCount < heldSlotLimit) {
            const uintptr_t object = objectRootOf(node);
            float at[3];
            if (object && s->centreValid && heldDrawnOrigin(object, at)) {
                const float d[3] = {at[0] - s->centre[0], at[1] - s->centre[1], at[2] - s->centre[2]};
                if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < objectReachCm * objectReachCm) {
                    s->heldNodes[s->slotCount] = object;
                    s->slotParts[s->slotCount] = object;
                    s->slotPieces[s->slotCount] = object;
                    s->slotObjects[s->slotCount] = true;
                    s->slotDistanceSq[s->slotCount] = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
                    slot = int(s->slotCount++);
                    heldObjects.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
        const bool body = s->body && playerBodyNode(s->root, node);
        if (slot < 0 && !body) return;
        for (unsigned k = 0; k < s->count; ++k)
            if (s->entries[k].node == node && s->entries[k].part == part) return;
        const uintptr_t material = *(const uintptr_t*)gameAt(fp::sig::currentMaterial);
        if (!readable(material, 0x88)) return;
        s->entries[s->count++] = {node, material, part, body, slot, sampled};
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        silhouetteFaults.fetch_add(1, std::memory_order_relaxed);
    }
}

// Mask and depth copy sized to the viewport; preserves the active texture unit's binding so the game's unit cache never desyncs.
static bool prepareSilhouetteTargets(gl::Api& g, fp::CueResources& r, int width, int height) {
    if (r.silhouetteFbo && r.silhouetteWidth == width && r.silhouetteHeight == height) return true;
    r.retireSilhouette(g);
    g.genTextures(1, &r.silhouetteMask);
    g.genTextures(1, &r.silhouetteDepth);
    g.genFramebuffers(1, &r.silhouetteFbo);
    if (!r.silhouetteMask || !r.silhouetteDepth || !r.silhouetteFbo) {
        r.retireSilhouette(g);
        return false;
    }
    GLint savedTex = 0, unpack = 0;
    glGetIntegerv(glc::textureBinding2D, &savedTex);
    glGetIntegerv(glc::pixelUnpackBufferBinding, &unpack);
    if (unpack) g.bindBuffer(glc::pixelUnpackBuffer, 0);
    g.bindTexture(GL_TEXTURE_2D, r.silhouetteMask);
    glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::rgba8), width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::nearest);
    g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::nearest);
    g.texParameteri(GL_TEXTURE_2D, glc::wrapS, glc::clampToEdge);
    g.texParameteri(GL_TEXTURE_2D, glc::wrapT, glc::clampToEdge);
    g.bindTexture(GL_TEXTURE_2D, r.silhouetteDepth);
    glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::depthComponent24), width, height, 0, glc::depthComponent, GL_UNSIGNED_INT, nullptr);
    if (unpack) g.bindBuffer(glc::pixelUnpackBuffer, GLuint(unpack));
    g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::nearest);
    g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::nearest);
    g.bindTexture(GL_TEXTURE_2D, GLuint(savedTex));
    g.bindFramebuffer(glc::framebuffer, r.silhouetteFbo);
    g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, r.silhouetteMask, 0);
    g.framebufferTexture2D(glc::framebuffer, glc::depthAttachment, GL_TEXTURE_2D, r.silhouetteDepth, 0);
    const bool complete = g.checkFramebufferStatus(glc::framebuffer) == glc::framebufferComplete;
    g.bindFramebuffer(glc::framebuffer, 0);
    if (!complete || glGetError() != GL_NO_ERROR) {
        r.retireSilhouette(g);
        return false;
    }
    r.silhouetteWidth = width;
    r.silhouetteHeight = height;
    return true;
}

// The game's own weapon blood stains (its stain pass, the function round 0x1009C0-0x100CE3 with "Error rendering
// weapon blood stains.": per bloody weapon a uniform from its blood, then the weapon's first material drawn again
// through 0x6B8B0 / 0x6B7F0, returning to 0x100ADE / 0x100BCD / 0x100C24). Each of those draws is issued once more,
// as the game set it up (its program, uniforms and multiply blend), into a white texture of ours with the scene's
// own depth attachment, so what is left there is the darkening the stain applied, pixel by pixel. Before the finish
// pass the blood part of it becomes 254 in the held mask's alpha (markGameBloodKept), which the held detail and the
// wound pass leave exactly as the game drew it.
static std::atomic<unsigned> gameBloodStainDraws{0}, gameBloodStainSkips{0}, gameBloodKeptFrames{0}, gameBloodOtherSamples{0},
    gameBloodSizeMismatches{0};
static void markGameBloodStain(gl::Api& g, fp::CueResources& r, void (*native)(uintptr_t), uintptr_t material) {
    if (!g.getAttachmentParameter || !g.genFramebuffers || !g.blendEquationSeparate || !g.blendFuncSeparate) return;
    GLint drawFbo = 0, viewport[4]{};
    glGetIntegerv(glc::drawFramebufferBinding, &drawFbo);
    glGetIntegerv(GL_VIEWPORT, viewport);
    GLint type = 0, name = 0;
    if (drawFbo > 0) {
        g.getAttachmentParameter(glc::drawFramebuffer, glc::depthAttachment, 0x8CD0 /*OBJECT_TYPE*/, &type);
        g.getAttachmentParameter(glc::drawFramebuffer, glc::depthAttachment, 0x8CD1 /*OBJECT_NAME*/, &name);
    }
    // The stain pass sets each sample's viewport before its draw (glViewport at 0x100B47 from the sample table); the
    // held mask is drawn at sample 0's viewport, so only the draws at origin 0, 0 are taken, at that size.
    if (viewport[0] != 0 || viewport[1] != 0) {
        gameBloodOtherSamples.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const int width = viewport[2], height = viewport[3];
    if (drawFbo == 0 && width > 0 && height > 0 && prepareSilhouetteTargets(g, r, width, height)) {
        GLint prevTex = 0;
        glGetIntegerv(glc::textureBinding2D, &prevTex);
        g.bindTexture(GL_TEXTURE_2D, r.silhouetteDepth);
        g.copyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, width, height);
        g.bindTexture(GL_TEXTURE_2D, GLuint(prevTex));
        type = GL_TEXTURE;
        name = GLint(r.silhouetteDepth);
    }
    if (glGetError() != GL_NO_ERROR || drawFbo < 0 || name <= 0 || (type != 0x8D41 && type != GL_TEXTURE) || width <= 0 ||
        height <= 0) {
        gameBloodStainSkips.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    GLint priorTexture = 0;
    glGetIntegerv(glc::textureBinding2D, &priorTexture);
    if (r.gameBloodWidth != width || r.gameBloodHeight != height || !r.gameBloodFbo) {
        r.retireGameBlood(g);
        g.genTextures(1, &r.gameBloodTex);
        g.genFramebuffers(1, &r.gameBloodFbo);
        if (!r.gameBloodTex || !r.gameBloodFbo) { r.retireGameBlood(g); return; }
        // No pixel-unpack buffer for the allocation (the null data pointer is no offset into one); the game's put back.
        GLint unpack = 0;
        glGetIntegerv(glc::pixelUnpackBufferBinding, &unpack);
        if (unpack) g.bindBuffer(glc::pixelUnpackBuffer, 0);
        g.bindTexture(GL_TEXTURE_2D, r.gameBloodTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GLint(glc::rgba8), width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        if (unpack) g.bindBuffer(glc::pixelUnpackBuffer, GLuint(unpack));
        g.texParameteri(GL_TEXTURE_2D, glc::minFilter, glc::nearest);
        g.texParameteri(GL_TEXTURE_2D, glc::magFilter, glc::nearest);
        g.bindTexture(GL_TEXTURE_2D, GLuint(priorTexture)); // the game's unit cache holds this binding
        r.gameBloodWidth = width;
        r.gameBloodHeight = height;
        r.gameBloodClear = true;
    }
    GLboolean mask[4]{}, blending = glIsEnabled(GL_BLEND), scissor = glIsEnabled(GL_SCISSOR_TEST);
    GLint blend[6]{};
    GLfloat clear[4]{};
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    const GLenum queries[6] = {glc::blendSrcRgb, glc::blendDstRgb, glc::blendSrcAlpha, glc::blendDstAlpha,
                               glc::blendEquationRgb, glc::blendEquationAlpha};
    for (unsigned i = 0; i < 6; ++i) glGetIntegerv(queries[i], &blend[i]);
    glGetFloatv(glc::colorClearValue, clear);
    g.bindFramebuffer(glc::drawFramebuffer, r.gameBloodFbo);
    g.framebufferTexture2D(glc::drawFramebuffer, glc::colorAttachment0, GL_TEXTURE_2D, r.gameBloodTex, 0);
    if (type == 0x8D41) g.framebufferRenderbuffer(glc::drawFramebuffer, glc::depthAttachment, 0x8D41, GLuint(name));
    else g.framebufferTexture2D(glc::drawFramebuffer, glc::depthAttachment, GL_TEXTURE_2D, GLuint(name), 0);
    if (g.checkFramebufferStatus(glc::drawFramebuffer) == glc::framebufferComplete) {
        if (r.gameBloodClear) {
            glDisable(GL_SCISSOR_TEST);
            glColorMask(1, 1, 1, 1);
            glClearColor(1.f, 1.f, 1.f, 1.f); // white: nothing multiplied yet
            glClear(GL_COLOR_BUFFER_BIT);
            r.gameBloodClear = false;
            if (scissor) glEnable(GL_SCISSOR_TEST);
        }
        // The game's own multiply (ZERO, SRC_COLOR) on colour, as its stain pass draws it.
        glColorMask(1, 1, 1, 0);
        glEnable(GL_BLEND);
        g.blendEquationSeparate(glc::funcAdd, glc::funcAdd);
        g.blendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_ONE);
        native(material);
        r.gameBloodDrawn = true;
        gameBloodStainDraws.fetch_add(1, std::memory_order_relaxed);
    } else {
        gameBloodStainSkips.fetch_add(1, std::memory_order_relaxed);
    }
    g.framebufferTexture2D(glc::drawFramebuffer, glc::depthAttachment, GL_TEXTURE_2D, 0, 0); // keep no hold on the game's depth
    g.bindFramebuffer(glc::drawFramebuffer, GLuint(drawFbo));
    glColorMask(mask[0], mask[1], mask[2], mask[3]);
    (blending ? glEnable : glDisable)(GL_BLEND);
    g.blendEquationSeparate(GLenum(blend[4]), GLenum(blend[5]));
    g.blendFuncSeparate(GLenum(blend[0]), GLenum(blend[1]), GLenum(blend[2]), GLenum(blend[3]));
    glClearColor(clear[0], clear[1], clear[2], clear[3]);
}

// This frame's stain coverage into the held mask as 254 (alpha only), at the finish pass, after the held replay
// wrote its ids (so the game's stains win). A frame that reuses the last mask keeps its marks and adds these.
static void markGameBloodKept(gl::Api& g, fp::CueResources& r, const ViewProgramUniforms& u, const ViewFrame& frame, bool maskFresh) {
    const bool fits = maskFresh && r.gameBloodDrawn && r.gameBloodKeepProgram && r.silhouetteFbo && r.gameBloodTex &&
                      r.gameBloodWidth == r.silhouetteWidth && r.gameBloodHeight == r.silhouetteHeight;
    if (maskFresh && r.gameBloodDrawn && !fits) {
        gameBloodSizeMismatches.fetch_add(1, std::memory_order_relaxed);
#if FP_DEV_TOOLS
        static ULONGLONG logged = 0;
        if (renderAuditOn() && GetTickCount64() - logged > 1000) {
            logged = GetTickCount64();
            renderAuditLog("game blood keep: not applied: coverage %dx%d, mask %dx%d, program %u, mask fbo %u",
                           r.gameBloodWidth, r.gameBloodHeight, r.silhouetteWidth, r.silhouetteHeight, r.gameBloodKeepProgram,
                           r.silhouetteFbo);
        }
#endif
    }
    r.gameBloodDrawn = false;
    r.gameBloodClear = true;
    if (!fits) return;
    GLint drawFbo = 0, viewport[4]{}, program = 0, vao = 0, texture = 0, activeUnit = 0;
    GLboolean mask[4]{}, blending = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), scissor = glIsEnabled(GL_SCISSOR_TEST);
    glGetIntegerv(glc::drawFramebufferBinding, &drawFbo);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(glc::currentProgram, &program);
    glGetIntegerv(glc::vertexArrayBinding, &vao);
    glGetIntegerv(glc::activeTexture, &activeUnit);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    g.activeTexture(glc::texture0);
    glGetIntegerv(glc::textureBinding2D, &texture);
    g.bindFramebuffer(glc::drawFramebuffer, r.silhouetteFbo);
    setViewport(g, 0, 0, r.silhouetteWidth, r.silhouetteHeight);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(0, 0, 0, 1);
    g.useProgram(r.gameBloodKeepProgram);
    setViewUniforms(g, u, frame);
    if (u.at[uTexel] >= 0 && r.gameBloodWidth > 0 && r.gameBloodHeight > 0)
        g.uniform2f(u.at[uTexel], 1.f / float(r.gameBloodWidth), 1.f / float(r.gameBloodHeight));
    g.bindTexture(GL_TEXTURE_2D, r.gameBloodTex);
    g.bindVertexArray(r.viewVao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    gameBloodKeptFrames.fetch_add(1, std::memory_order_relaxed);
    g.bindVertexArray(GLuint(vao));
    g.bindTexture(GL_TEXTURE_2D, GLuint(texture));
    g.activeTexture(GLenum(activeUnit));
    g.useProgram(GLuint(program));
    glColorMask(mask[0], mask[1], mask[2], mask[3]);
    (blending ? glEnable : glDisable)(GL_BLEND);
    (depth ? glEnable : glDisable)(GL_DEPTH_TEST);
    (scissor ? glEnable : glDisable)(GL_SCISSOR_TEST);
    setViewport(g, viewport[0], viewport[1], viewport[2], viewport[3]);
    g.bindFramebuffer(glc::drawFramebuffer, GLuint(drawFbo));
}

// One noted part, re-checked: still the player's (body) or still held in its slot,
// still drawn by the reviewed functions.
static bool silhouettePart(const SilhouetteScope& s, const SilhouetteEntry& e, uintptr_t& part, bool& body, bool& held) {
    if (!readable(e.node, 0x1d8) || (*(const unsigned*)(e.node + 8) & 0x80000000u)) return false;
    body = e.body && playerBodyNode(s.root, e.node);
    held = e.slot >= 0 && heldSlotOf(s, e.node) == e.slot;
    if (!body && !held) return false;
    const int last = *(const int*)(e.node + 0x1c8);
    const uintptr_t table = *(const uintptr_t*)(e.node + 0x1d0);
    if (e.part > last || last >= 256 || !readable(table, size_t(last + 1) * 8)) return false;
    part = *(const uintptr_t*)(table + size_t(e.part) * 8);
    // Both paths are replayed as one sample through part +90 (see the replay loop).
    return readable(part, 0xa0) && *(const uintptr_t*)(part + 0x90) == gameAt(fp::sig::headwearDraw) &&
           readable(e.material, 0x88) && *(const uintptr_t*)(e.material + 0x80) == gameAt(fp::sig::headwearSubmit);
}

// The game lights (TLightSource, scene kind 5) near a held item, read only, for its
// surface's light direction. Static reading only (review:
// work/verification/excamera-held-light-review.md): placed and dynamic lights hang
// in a sector's child list, directly or under a placed object, with colour +0x210,
// intensity +0x21c, range +0x224 (cm), owner sector +0x130, and the propagated
// sector-local origin +0x64 the renderer uses. Each sector keeps its own list (four
// sectors cached), rebuilt every half second; each frame re-checks every kept node's
// kind before reading it. Never written, never retained across levels
// beyond a pointer that is re-validated before use.
constexpr unsigned heldLightLimit = 24;
struct LightList { uintptr_t sector; ULONGLONG tick; unsigned count; uintptr_t nodes[heldLightLimit]; };
static LightList lightLists[4];
static std::atomic<unsigned> heldLightsSeen{0};
constexpr size_t lightColour = 0x210, lightIntensity = 0x21c, lightRange = 0x224, lightSize = 0x2e8;

static bool heldLightNode(uintptr_t node) {
    return readable(node, lightSize) && (*(const unsigned*)(node + field::sceneNode::flags) & 0xfff) == 5;
}

static void collectHeldLights(LightList& list, uintptr_t sector) {
    unsigned& heldLightCount = list.count;
    uintptr_t* const heldLightNodes = list.nodes;
    heldLightCount = 0;
    list.sector = sector;
    list.tick = GetTickCount64();
    if (!readable(sector, field::sceneNode::children + 8)) return;
    unsigned visits = 0;
    // The sector's children, and one level under each (a wall lamp's flame under its object).
    const int last = *(const int*)(sector + field::sceneNode::lastChild);
    const uintptr_t children = *(const uintptr_t*)(sector + field::sceneNode::children);
    if (last < 0 || last >= 8192 || !readable(children, size_t(last + 1) * 8)) return;
    for (int i = 0; i <= last && heldLightCount < heldLightLimit && visits < 8192; ++i, ++visits) {
        const uintptr_t child = *(const uintptr_t*)(children + size_t(i) * 8);
        if (!child || !readable(child, field::sceneNode::children + 8)) continue;
        if (heldLightNode(child)) {
            heldLightNodes[heldLightCount++] = child;
            continue;
        }
        const int lastInner = *(const int*)(child + field::sceneNode::lastChild);
        const uintptr_t inner = *(const uintptr_t*)(child + field::sceneNode::children);
        if (lastInner < 0 || lastInner >= 64 || !readable(inner, size_t(lastInner + 1) * 8)) continue;
        for (int j = 0; j <= lastInner && heldLightCount < heldLightLimit && visits < 8192; ++j, ++visits) {
            const uintptr_t grand = *(const uintptr_t*)(inner + size_t(j) * 8);
            if (grand && heldLightNode(grand)) heldLightNodes[heldLightCount++] = grand;
        }
    }
    heldLightsSeen.store(heldLightCount, std::memory_order_relaxed);
}

// A sector's light list: its own entry, rebuilt when half a second old; a sector not cached
// takes the oldest entry.
static const LightList& lightsOf(uintptr_t sector) {
    const ULONGLONG now = GetTickCount64();
    LightList* entry = nullptr;
    for (LightList& list : lightLists)
        if (list.sector == sector) entry = &list;
    if (!entry) {
        entry = &lightLists[0];
        for (LightList& list : lightLists)
            if (list.tick < entry->tick) entry = &list;
        entry->tick = 0;
    }
    if (now - entry->tick > 500) collectHeldLights(*entry, sector);
    return *entry;
}

// Inside the replay (game thread, cueLock held): the weighted direction to the lights
// around the held node, as the item's sector sees them. The item's pose and each light node's position are in one
// frame, as read (render-assumptions.md "Coordinate space of render positions").
static void heldLightFor(uintptr_t node, uintptr_t sector, HeldPose& h) {
    memset(h.light, 0, sizeof h.light);
    h.lightColour[0] = h.lightColour[1] = h.lightColour[2] = 1.f;
    if constexpr (!unprovenRenderReads) return; // light-node fields unproven (render-assumptions.md): the default light
    const LightList& list = lightsOf(sector);
    float item[3];
    for (int i = 0; i < 3; ++i) item[i] = h.pose[9 + i];
    // The sector's lights, then any hung on the held item itself (a carried torch's flame).
    uintptr_t lights[heldLightLimit + 16];
    unsigned count = 0;
    for (unsigned k = 0; k < list.count; ++k) lights[count++] = list.nodes[k];
    if (readable(node, field::sceneNode::children + 8)) {
        const int last = *(const int*)(node + field::sceneNode::lastChild);
        const uintptr_t children = *(const uintptr_t*)(node + field::sceneNode::children);
        if (last >= 0 && last < 16 && readable(children, size_t(last + 1) * 8))
            for (int i = 0; i <= last; ++i) {
                const uintptr_t child = *(const uintptr_t*)(children + size_t(i) * 8);
                bool known = false;
                for (unsigned k = 0; k < count; ++k) known = known || lights[k] == child;
                if (child && !known && heldLightNode(child)) lights[count++] = child;
            }
    }
    float sum[3]{}, colour[3]{}, weights = 0.f;
    for (unsigned k = 0; k < count; ++k) {
        const uintptr_t light = lights[k];
        if (!heldLightNode(light)) continue;
        const float* at = (const float*)(light + field::sceneNode::transformOrigin);
        const float* c = (const float*)(light + lightColour);
        const float intensity = *(const float*)(light + lightIntensity), range = *(const float*)(light + lightRange);
        float d[3];
        for (int i = 0; i < 3; ++i) d[i] = at[i] - item[i];
        const float distance = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        const float luma = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
        if (!std::isfinite(distance + intensity + range + luma) || distance < 1.f || intensity <= 0.f || luma <= 0.f)
            continue;
        float reach = range > 1.f ? 1.f - distance / range : 1.f / (1.f + distance * distance / 250000.f);
        if (reach <= 0.f) continue;
        const float w = (std::min)(intensity, 8.f) * luma * reach * reach;
        for (int i = 0; i < 3; ++i) {
            sum[i] += w * d[i] / distance;
            colour[i] += w * c[i];
        }
        weights += w;
    }
    const float length = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
    if (!(weights > 0.f) || !(length > 1e-4f) || !std::isfinite(length)) return;
    for (int i = 0; i < 3; ++i) h.light[i] = sum[i] / length;
    h.light[3] = (std::min)(weights * 2.f, 1.f);
    const float brightest = (std::max)(colour[0], (std::max)(colour[1], colour[2]));
    if (brightest > 0.f)
        for (int i = 0; i < 3; ++i) h.lightColour[i] = colour[i] / brightest;
}

// An item's condition, read-only from its record, the way FUN_100103db0 finds it: the id at node
// +0x180 (written by the item factory 13FB60; 1316D0/1523F0 read a weapon's the same way) selects a
// database (plain ids itemDatabase, 0x40000000 worldItemDatabase, 0x80000000 levelItemDatabase);
// 104660 binary-searches its 16-byte rows (count +8, rows +0x10, id at +0); 104b10 takes the
// row's offset (+8) and size (+0xC) into the data at +0x18; 103a90 walks the record's chunks (u32
// tag, u32 size including the header). Weapons (0x4000): wear +0x15, dirt +0x16, quality +0x14;
// apparel (0x1000): +0x1B9, +0x1BA, +0x1B8 (11C580 reads them so). Shields have no record bytes.
// Every read is guarded; nothing is called or written.
static std::atomic<unsigned> heldConditionReads{0};
static void heldConditionOf(uintptr_t node, bool apparel, float* out) {
    out[0] = out[1] = out[2] = out[3] = 0.f;
    if constexpr (!unprovenRenderReads) return; // item record layout unproven (render-assumptions.md): read as unknown
    // The item id: node +0x184, where the item builder 0x107600 stores it (0x1077B8); +0x180 was wrong.
    if (!node || !layout.optionalGroupAvailable("itemCondition") || !readable(node, 0x188)) return;
    const uint32_t id = *(const uint32_t*)(node + 0x184);
    if (!id) return;
    const fp::sig::Target table = (id & 0x80000000u) ? fp::sig::levelItemDatabase
                                  : (id & 0x40000000u) ? fp::sig::worldItemDatabase : fp::sig::itemDatabase;
    const uintptr_t global = gameAt(table);
    if (!global || !readable(global, 8)) return;
    const uintptr_t db = *(const uintptr_t*)global;
    if (!readable(db, 0x20)) return;
    const int count = *(const int*)(db + 8);
    const uintptr_t rows = *(const uintptr_t*)(db + 0x10), data = *(const uintptr_t*)(db + 0x18);
    const int key = int((id & 0xC0000000u) ? id & 0x3FFFFFFFu : id);
    if (count <= 0 || count > (1 << 20) || !readable(rows, size_t(count) * 0x10)) return;
    int lo = 0, hi = count - 1, row = -1;
    while (lo <= hi) {
        const int mid = lo + (hi - lo) / 2;
        const int rowId = *(const int*)(rows + size_t(mid) * 0x10);
        if (key < rowId) hi = mid - 1;
        else if (key > rowId) lo = mid + 1;
        else { row = mid; break; }
    }
    if (row < 0) return;
    const uint32_t offset = *(const uint32_t*)(rows + size_t(row) * 0x10 + 8), size = *(const uint32_t*)(rows + size_t(row) * 0x10 + 0xC);
    const uintptr_t record = data + offset;
    if (!size || size > (1u << 20) || !readable(record, size)) return;
    const uint32_t tag = apparel ? 0x1000u : 0x4000u;
    const size_t at = apparel ? 0x1B8 : 0x14;
    for (uintptr_t chunk = record; chunk + 8 <= record + size;) {
        const uint32_t chunkTag = *(const uint32_t*)chunk, chunkSize = *(const uint32_t*)(chunk + 4);
        if (chunkSize < 8) return;
        if (chunkTag == tag) {
            if (chunk + at + 3 > record + size) return;
            const unsigned char* b = (const unsigned char*)(chunk + at);
            out[0] = b[1] / 255.f; // wear
            out[1] = b[2] / 255.f; // dirt
            out[2] = b[0] / 255.f; // quality
            out[3] = 1.f;
            heldConditionReads.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        chunk += chunkSize;
    }
}

// Each slot node's light and condition, kept for 500 ms (a small ring, newest replacing oldest).
struct HeldNodeCache { uintptr_t node; ULONGLONG tick; float light[4], lightColour[3], condition[4]; };
static HeldNodeCache heldNodeCaches[64];
static unsigned heldNodeCacheNext = 0;
static HeldNodeCache& heldNodeCache(uintptr_t node) {
    for (HeldNodeCache& c : heldNodeCaches)
        if (c.node == node) return c;
    HeldNodeCache& c = heldNodeCaches[heldNodeCacheNext++ % 64];
    c = {};
    c.node = node;
    return c;
}

using BlendColor = void(APIENTRY*)(GLfloat, GLfloat, GLfloat, GLfloat);
static BlendColor heldBlendColor = nullptr;
static std::atomic<unsigned> materialIdParts{0}, materialIdMisses{0};

// The mask's G for slot k is heldMaskCodeBase + k, of 255 (maskSlot in viewPrelude decodes it). The band is chosen
// so that two codes multiplied (the fallback below writes by blending dst x code) fall below every code, and so
// decode as no slot: (205 x 205) / 255 = 164.8 < 166.
constexpr unsigned heldMaskCodeBase = 166;
static_assert(heldMaskCodeBase + heldSlotLimit - 1 < 255, "the codes stay below the cleared 255");
static_assert(((heldMaskCodeBase + heldSlotLimit - 1) * (heldMaskCodeBase + heldSlotLimit - 1) + 254) / 255 < heldMaskCodeBase,
              "two codes multiplied, rounded up, must stay below the lowest code");
static_assert(heldSlotLimit == 40, "maskSlot (viewPrelude) accepts slots 0-39");

// cueLock held, inside the camera pass, default framebuffer bound. Returns the
// bodyMaskReady / heldMaskSlot bits of what was drawn.
static bool drawMaterialIds(gl::Api& g, uintptr_t unitCacheAt, void (*draw)(uintptr_t), uintptr_t argument,
                            float slotCode); // material_ids.inl
constexpr unsigned materialIdUnit = 14; // matid::ownUnitA: the replay puts it back

static uint64_t drawSilhouetteMaskOwned(const SilhouetteScope& s) {
    GLint framebuffer = -1, readFramebuffer = -1, viewport[4]{};
    // Every GL query and error check below waits for a threaded driver to catch up, so they are few: the game's
    // pending errors drained once, then one error check after the whole snapshot (a failed query leaves its value
    // unset, which the checks before it refuse anyway).
    drainGl();
    glGetIntegerv(glc::drawFramebufferBinding, &framebuffer);
    glGetIntegerv(glc::readFramebufferBinding, &readFramebuffer);
    glGetIntegerv(GL_VIEWPORT, viewport);
    RECT client{};
    // Offscreen sampling draws into the game's sampling target with one viewport per sample
    // (offset by a pixel); the mask takes the target's size and is drawn as sample 0.
    const GLint expected = offscreenPassArmed ? offscreenSceneFramebuffer : 0;
    if (framebuffer != expected || readFramebuffer != expected ||
        (offscreenPassArmed && !expected) || viewport[2] < 32 || viewport[3] < 32) {
        heldMaskWhy = "the highlight pass ran with another framebuffer or a tiny viewport";
        return false;
    }
    if (!offscreenPassArmed && (!hookedWindow || !GetClientRect(hookedWindow, &client) || viewport[0] != 0 ||
                                viewport[1] != 0 || viewport[2] != client.right || viewport[3] != client.bottom)) {
        heldMaskWhy = "the highlight pass's viewport is not the window's";
        return false;
    }
    auto* owner = prepareCue();
    if (!owner) return false;
    auto& g = owner->api;
    auto& r = owner->resources;
    if (!owner->viewApiAttempted) {
        owner->viewApiAttempted = true;
        owner->viewApiFailed = !loadViewEffectsApi(g);
        if (owner->viewApiFailed) noteViewEffectFailure(viewApiMissing, "OpenGL 3.2 entry points missing");
    }
    // The output routing (cueOutputReady: draw buffer 0 alone) is checked on audit frames, as the finish pass checks
    // it (viewAuditFrames), and whenever the bound framebuffer is not the one last audited: the replay draws only
    // into its own framebuffer (silhouetteFbo, draw buffer 0), so the game's routing cannot reach what it draws.
    if (!owner->viewApiFailed && !owner->viewTargetsFailed &&
        (owner->maskAuditCountdown == 0 || owner->maskAuditFramebuffer != expected)) {
        owner->maskOutputsReady = cueOutputReady(g);
        owner->maskAuditFramebuffer = expected;
        owner->maskAuditCountdown = viewAuditFrames;
    } else if (owner->maskAuditCountdown) {
        --owner->maskAuditCountdown;
    }
    if (owner->viewApiFailed || owner->viewTargetsFailed || !owner->maskOutputsReady) {
        owner->maskAuditCountdown = 0; // look again next frame
        heldMaskWhy = "the view-effect API or targets failed, or another output is active";
        return false;
    }

    // Everything changed below without the game's caches, read first.
    const uintptr_t priorMaterial = *(const uintptr_t*)gameAt(fp::sig::currentMaterial);
    // The native material bind (0x73F20) binds units 0-4 through the game's texture-unit cache (0x6FC30:
    // the active unit at DAT_10049B5F0, 16 entries of object and GL target at DAT_10049B600, a bind
    // skipped when the entry already holds the object). The raw restore below puts GL back, so the cache
    // must go back with it: left holding the replayed materials, the game skips its next bind of one of
    // them, and with the active unit out of step its next bind lands on another unit.
    const uintptr_t unitActiveAt = optionalGameAt(fp::sig::textureUnitActive);
    const uintptr_t unitCacheAt = optionalGameAt(fp::sig::textureUnitCache);
    if (!unitActiveAt || !unitCacheAt) return false;
    constexpr unsigned cachedUnits = 16;
    const int priorUnit = *(const int*)unitActiveAt;
    unsigned char priorCache[cachedUnits * 16];
    memcpy(priorCache, (const void*)unitCacheAt, sizeof priorCache);
    GLint priorProgram = 0, priorActiveTexture = 0, priorVao = 0, priorArrayBuffer = 0, priorElementBuffer = 0;
    glGetIntegerv(glc::currentProgram, &priorProgram);
    glGetIntegerv(glc::activeTexture, &priorActiveTexture);
    glGetIntegerv(glc::vertexArrayBinding, &priorVao);
    glGetIntegerv(glc::arrayBufferBinding, &priorArrayBuffer);
    glGetIntegerv(glc::elementArrayBufferBinding, &priorElementBuffer);
    GLint priorTextures[8]{}, priorIdUnit = 0;
    for (int u = 0; u < 8; ++u) {
        g.activeTexture(glc::texture0 + u);
        glGetIntegerv(glc::textureBinding2D, &priorTextures[u]);
    }
    g.activeTexture(glc::texture0 + materialIdUnit);
    glGetIntegerv(glc::textureBinding2D, &priorIdUnit);
    g.activeTexture(priorActiveTexture);
    GLint unitTexture = 0, depthFunc = 0, blend[6]{};
    GLboolean depthMask = 0, colorMask[4]{}, depthTest = 0, blending = 0, scissor = 0, offsetFill = 0;
    GLfloat clear[4]{}, offset[2]{}, blendColor[4]{};
    if (!heldBlendColor) heldBlendColor = (BlendColor)wglGetProcAddress("glBlendColor");
    // The blend colour is read (and put back) only if a part needs the blended fallback below; the id program
    // writes the slot codes without it.
    bool blendColorSaved = false;
    offsetFill = glIsEnabled(GL_POLYGON_OFFSET_FILL);
    glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &offset[0]);
    glGetFloatv(GL_POLYGON_OFFSET_UNITS, &offset[1]);
    glGetIntegerv(glc::textureBinding2D, &unitTexture);
    glGetIntegerv(glc::depthFunc, &depthFunc);
    glGetBooleanv(glc::depthWritemask, &depthMask);
    glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
    glGetFloatv(glc::colorClearValue, clear);
    depthTest = glIsEnabled(GL_DEPTH_TEST);
    scissor = glIsEnabled(GL_SCISSOR_TEST);
    const GLenum blendQueries[6] = {glc::blendSrcRgb, glc::blendDstRgb, glc::blendSrcAlpha, glc::blendDstAlpha,
                                    glc::blendEquationRgb, glc::blendEquationAlpha};
    auto readBlend = [&](GLboolean& on, GLint* values) {
        on = glIsEnabled(GL_BLEND);
        for (unsigned i = 0; i < 6; ++i) glGetIntegerv(blendQueries[i], &values[i]);
    };
    readBlend(blending, blend);
    // What the finally restores. blending/blend below are a working copy the loop re-reads after each
    // material's bind; restoring those left the last replayed material's blending on for the game's
    // next draws (translucent held items and gear, changing with what lies behind them).
    const GLboolean savedBlending = blending;
    GLint savedBlend[6];
    memcpy(savedBlend, blend, sizeof savedBlend);
    if (glGetError() != GL_NO_ERROR) return false;
    const auto bind = (MaterialBind)gameAt(fp::sig::materialBind);
    const auto single = (SingleSubmit)gameAt(fp::sig::silhouetteSingleSubmit);
    bool failed = false;
    uint64_t drawn = 0;
    __try {
        __try {
            if (!prepareSilhouetteTargets(g, r, viewport[2], viewport[3])) {
                failed = true;
                __leave;
            }
            // The scene depth as it stands after every opaque list. The sampling target's own depth
            // renderbuffer can serve directly (depth writes stay off below), saving a copy; the
            // default framebuffer's depth cannot be attached, so it is copied.
            GLint type = 0, name = 0;
            g.bindFramebuffer(glc::framebuffer, GLuint(expected));
            if (offscreenPassArmed && g.framebufferRenderbuffer && g.getAttachmentParameter) {
                g.getAttachmentParameter(glc::framebuffer, glc::depthAttachment, 0x8CD0 /*OBJECT_TYPE*/, &type);
                g.getAttachmentParameter(glc::framebuffer, glc::depthAttachment, 0x8CD1 /*OBJECT_NAME*/, &name);
            }
            // The error check only where the attachment was asked about: onscreen there is nothing to check.
            const bool asked = offscreenPassArmed && g.framebufferRenderbuffer && g.getAttachmentParameter;
            const bool shared = asked && glGetError() == GL_NO_ERROR && type == 0x8D41 /*RENDERBUFFER*/ && name > 0;
            g.bindFramebuffer(glc::framebuffer, r.silhouetteFbo);
            if (shared) g.framebufferRenderbuffer(glc::framebuffer, glc::depthAttachment, 0x8D41, GLuint(name));
            else g.framebufferTexture2D(glc::framebuffer, glc::depthAttachment, GL_TEXTURE_2D, r.silhouetteDepth, 0);
            if (g.checkFramebufferStatus(glc::framebuffer) != glc::framebufferComplete) {
                g.framebufferTexture2D(glc::framebuffer, glc::depthAttachment, GL_TEXTURE_2D, r.silhouetteDepth, 0);
                failed = true;
                __leave;
            }
            if (!shared) {
                g.bindFramebuffer(glc::framebuffer, GLuint(expected));
                g.bindTexture(GL_TEXTURE_2D, r.silhouetteDepth);
                g.copyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, viewport[2], viewport[3]);
            }
        } __finally {
            g.bindTexture(GL_TEXTURE_2D, GLuint(unitTexture)); // the game's unit cache holds this binding
        }
        if (failed) __leave;
        g.bindFramebuffer(glc::framebuffer, r.silhouetteFbo);
        glDisable(GL_SCISSOR_TEST);
        glColorMask(1, 1, 1, 1);
        glClearColor(1.f, 1.f, 1.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GREATER);
        glDepthMask(0);
        // Offscreen/jittered supersampling shifts sample viewports by up to (1..2, 1..2) px in the shared depth buffer,
        // so diagonal blades sloping along +X and +Y have |gx*dx + gy*dy| up to ~3*max(|gx|,|gy|); -3.5f/-64.f keeps
        // sample 0's replay passing GL_LEQUAL across every camera angle without bleeding through walls.
        const bool multiSamplePass = offscreenPassArmed || *(const int*)gameAt(fp::sig::supersampleCount) > 1;
        glPolygonOffset(multiSamplePass ? -3.5f : -1.5f, -64.f);
        if (offscreenPassArmed) setViewport(g, 0, 0, viewport[2], viewport[3]); // sample 0's viewport
        // The draw budget: worn gear and world objects past the nearest replayBudget draws are left
        // out (the player's held items and the ghost's body always draw).
        static bool overBudget[silhouetteEntryLimit];
        {
            unsigned order[silhouetteEntryLimit], extra = 0;
            for (unsigned k = 0; k < s.count; ++k) {
                overBudget[k] = false;
                if (s.entries[k].slot >= int(s.heldCount)) order[extra++] = k;
            }
            if (extra > replayBudget) {
                std::partial_sort(order, order + replayBudget, order + extra, [&](unsigned a, unsigned b) {
                    return s.slotDistanceSq[s.entries[a].slot] < s.slotDistanceSq[s.entries[b].slot];
                });
                for (unsigned j = replayBudget; j < extra; ++j) overBudget[order[j]] = true;
                replayBudgetCut.fetch_add(extra - replayBudget, std::memory_order_relaxed);
            }
        }
        struct HeldMaterialBlend {
            uintptr_t material;
            uintptr_t texture;
            GLboolean blending;
            GLint blend[6];
            bool valid;
        };
        static HeldMaterialBlend heldMaterialBlends[64];
        static unsigned heldMaterialBlendNext = 0;
        bool blendDirty = false;
        for (unsigned k = 0; k < s.count; ++k) {
            const SilhouetteEntry& e = s.entries[k];
            uintptr_t part = 0;
            bool body = false, held = false;
            if (!silhouettePart(s, e, part, body, held)) continue;
            if (overBudget[k]) held = false;
            if (!body && !held) continue;
            const uintptr_t matTex = readable(e.material, 0x50) ? *(const uintptr_t*)(e.material + 0x48) : 0;
            const HeldMaterialBlend* cachedBlend = nullptr;
            for (const HeldMaterialBlend& mb : heldMaterialBlends) {
                if (mb.valid && mb.material == e.material && mb.texture == matTex) {
                    cachedBlend = &mb;
                    break;
                }
            }
            if (cachedBlend) {
                if (blendDirty) {
                    (cachedBlend->blending ? glEnable : glDisable)(GL_BLEND);
                    g.blendEquationSeparate(GLenum(cachedBlend->blend[4]), GLenum(cachedBlend->blend[5]));
                    g.blendFuncSeparate(GLenum(cachedBlend->blend[0]), GLenum(cachedBlend->blend[1]), GLenum(cachedBlend->blend[2]), GLenum(cachedBlend->blend[3]));
                    blendDirty = false;
                }
                bind(e.material);
                blending = cachedBlend->blending;
                memcpy(blend, cachedBlend->blend, sizeof blend);
            } else {
                if (blendDirty) {
                    (blending ? glEnable : glDisable)(GL_BLEND);
                    g.blendEquationSeparate(GLenum(blend[4]), GLenum(blend[5]));
                    g.blendFuncSeparate(GLenum(blend[0]), GLenum(blend[1]), GLenum(blend[2]), GLenum(blend[3]));
                    blendDirty = false;
                }
                bind(e.material);
                readBlend(blending, blend);
                if (e.material) {
                    HeldMaterialBlend& slot = heldMaterialBlends[heldMaterialBlendNext++ % 64];
                    slot.material = e.material;
                    slot.texture = matTex;
                    slot.blending = blending;
                    memcpy(slot.blend, blend, sizeof blend);
                    slot.valid = true;
                }
            }
            // The single path submits (uniforms) then draws. A multi-sample entry is replayed as its
            // first sample only, through the single-sample submit (0x200770, which the dispatcher
            // calls when there is one sample) at sample 0's viewport: one draw instead of one per sample.
            if (e.sampled) single(*(const uintptr_t*)gameAt(fp::sig::headwearWorldRenderer), e.node, e.part);
            else ((MaterialSubmit)(*(const uintptr_t*)(e.material + 0x80)))(e.node, e.part);
            glEnable(GL_BLEND);
            g.blendEquationSeparate(glc::funcAdd, glc::funcAdd);
            g.blendFuncSeparate(GL_ZERO, GL_ZERO, GL_ZERO, GL_ZERO);
            blendDirty = true;
            const auto draw = (PartDraw)(*(const uintptr_t*)(part + 0x90));
            const uintptr_t drawArgument = *(const uintptr_t*)(part + 0x98);
            if (body) { // R: where the body lies behind something
                glColorMask(1, 0, 0, 0);
                glDepthFunc(GL_GREATER);
                glDisable(GL_POLYGON_OFFSET_FILL);
                draw(drawArgument);
                // B: where the body itself is the nearest surface, so its own limbs hiding each other are
                // not shown as through a wall (this replaced a capsule of a guessed radius).
                glColorMask(0, 0, 1, 0);
                glDepthFunc(GL_LEQUAL);
                glEnable(GL_POLYGON_OFFSET_FILL);
                draw(drawArgument);
                drawn |= bodyMaskReady;
            }
            if (held && heldBlendColor) {
                // G: where the slot shows, its code (heldMaskCodeBase + slot); A: the game's material id at each of
                // the part's texels. With ids for its colour texture and a mirrored program (material_ids.inl) one
                // draw of the id program writes both, without blending: where two coded draws meet on a pixel
                // (layered apparel within the polygon offset, a material drawn in several passes) the later one
                // is left whole, its G and A together. Which surfaces reach the mask is the game's depth (LEQUAL,
                // nudged by the polygon offset); among those, the submit order (the order the game drew them).
                const float code = float(heldMaskCodeBase + unsigned(e.slot)) / 255.f;
                glDepthFunc(GL_LEQUAL);
                glEnable(GL_POLYGON_OFFSET_FILL);
                if (drawMaterialIds(g, unitCacheAt, draw, drawArgument, code)) {
                    materialIdParts.fetch_add(1, std::memory_order_relaxed);
                } else {
                    // No ids or no mirrored program: the game's own shader draws, and only blending can write a
                    // constant with it (dst x CONSTANT_COLOR over the cleared 1). Over a pixel another draw already
                    // coded, the product falls below every code (maskSlot): no slot there, never a wrong one. A is
                    // left as it is (255 cleared; an earlier draw's id goes with that draw's code, now gone).
                    if (!blendColorSaved) {
                        glGetFloatv(0x8005 /*BLEND_COLOR*/, blendColor);
                        blendColorSaved = true;
                    }
                    glColorMask(0, 1, 0, 0);
                    heldBlendColor(code, code, code, code);
                    g.blendFuncSeparate(GL_ZERO, 0x8001 /*CONSTANT_COLOR*/, GL_ZERO, 0x8001);
                    draw(drawArgument);
                    materialIdMisses.fetch_add(1, std::memory_order_relaxed);
                }
                drawn |= heldMaskSlot << e.slot;
            }
        }
        if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
            drawn = 0;
            heldMaskWhy = "a GL error during the replay";
            heldMaskGlError = error;
        }
        // The poses the held items and body parts were drawn with, for their detail frames.
        for (unsigned k = 0; k < s.slotCount; ++k) {
            if (!(drawn & (heldMaskSlot << k))) continue;
            const uintptr_t node = s.heldNodes[k];
            const float* sampled = (const float*)(node + field::sceneNode::renderTransform);
            HeldPose& h = heldMaskPoses[k];
            for (int row = 0; row < 4; ++row)
                for (int axis = 0; axis < 3; ++axis) h.pose[row * 3 + axis] = sampled[row * 4 + axis];
            const uintptr_t sector = *(const uintptr_t*)(node + field::sceneNode::sector);
            h.apparel = k >= s.heldCount;
            h.object = h.apparel && s.slotObjects[k];
            // Light and condition change slowly: each node's are worked out at most every 500 ms.
            HeldNodeCache& cached = heldNodeCache(node);
            if (GetTickCount64() - cached.tick > 500) {
                heldLightFor(node, sector, h);
                heldConditionOf(h.apparel ? s.slotPieces[k] : node, h.apparel && !h.object, h.condition);
                if (h.object && h.condition[3] == 0.f) heldConditionOf(node, true, h.condition);
                memcpy(cached.light, h.light, sizeof h.light);
                memcpy(cached.lightColour, h.lightColour, sizeof h.lightColour);
                memcpy(cached.condition, h.condition, sizeof h.condition);
                cached.tick = GetTickCount64();
            } else {
                memcpy(h.light, cached.light, sizeof h.light);
                memcpy(h.lightColour, cached.lightColour, sizeof h.lightColour);
                memcpy(h.condition, cached.condition, sizeof h.condition);
            }
            // No blood of ours on a held item's surface: the game draws its own weapon blood stains (a second
            // pass of the weapon, 0x1009C0-0x100CE3, "Error rendering weapon blood stains."), and ours fought it.
            // Our drips and cast-off stay (wounds.inl WeaponBlood). The surface term below is unused while so.
            memset(h.blood, 0, sizeof h.blood);
        }
    } __finally {
        for (int u = 0; u < 8; ++u) {
            g.activeTexture(glc::texture0 + u);
            g.bindTexture(GL_TEXTURE_2D, GLuint(priorTextures[u]));
        }
        g.activeTexture(glc::texture0 + materialIdUnit);
        g.bindTexture(GL_TEXTURE_2D, GLuint(priorIdUnit));
        // Units whose cache entry the replay changed get the prior entry's texture on its own target
        // (a cube or 3D map is not covered by the 2D restore above), then the cache its prior bytes.
        auto* const unitCache = (unsigned char*)unitCacheAt;
        for (unsigned u = 0; u < cachedUnits; ++u) {
            const unsigned char* const was = priorCache + u * 16;
            if (!memcmp(unitCache + u * 16, was, 16)) continue;
            const uintptr_t object = *(const uintptr_t*)was;
            const GLenum target = *(const GLenum*)(was + 8);
            if (object && target && readable(object, field::texture::glName + 4)) {
                g.activeTexture(glc::texture0 + u);
                g.bindTexture(target, *(const GLuint*)(object + field::texture::glName));
            }
        }
        memcpy(unitCache, priorCache, sizeof priorCache);
        *(int*)unitActiveAt = priorUnit;
        g.activeTexture(priorActiveTexture);
        g.useProgram(GLuint(priorProgram));
        g.bindVertexArray(GLuint(priorVao));
        g.bindBuffer(glc::arrayBuffer, GLuint(priorArrayBuffer));
        g.bindBuffer(glc::elementArrayBuffer, GLuint(priorElementBuffer));
        *(uintptr_t*)gameAt(fp::sig::currentMaterial) = priorMaterial;
        (offsetFill ? glEnable : glDisable)(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(offset[0], offset[1]);
        if (blendColorSaved && heldBlendColor) heldBlendColor(blendColor[0], blendColor[1], blendColor[2], blendColor[3]);
        if (r.silhouetteFbo && r.silhouetteDepth) {
            g.bindFramebuffer(glc::framebuffer, r.silhouetteFbo);
            g.framebufferTexture2D(glc::framebuffer, glc::depthAttachment, GL_TEXTURE_2D, r.silhouetteDepth, 0);
        }
        g.bindFramebuffer(glc::framebuffer, GLuint(expected)); // the scene's own target (0, or the sampling target)
        setViewport(g, viewport[0], viewport[1], viewport[2], viewport[3]);
        (savedBlending ? glEnable : glDisable)(GL_BLEND);
        g.blendEquationSeparate(GLenum(savedBlend[4]), GLenum(savedBlend[5]));
        g.blendFuncSeparate(GLenum(savedBlend[0]), GLenum(savedBlend[1]), GLenum(savedBlend[2]), GLenum(savedBlend[3]));
        glDepthFunc(GLenum(depthFunc));
        glDepthMask(depthMask);
        (depthTest ? glEnable : glDisable)(GL_DEPTH_TEST);
        (scissor ? glEnable : glDisable)(GL_SCISSOR_TEST);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        glClearColor(clear[0], clear[1], clear[2], clear[3]);
        drainGl();
    }
    if (drawn) {
        silhouetteReplays.fetch_add(1, std::memory_order_relaxed);
        heldMaskWhy = nullptr;
    } else if (!heldMaskWhy) {
        heldMaskWhy = "the replay drew no part (none visible, or every part refused)";
    }
    return drawn;
}

static uint64_t drawSilhouetteMask(const SilhouetteScope& s) {
    if (!mainWorldViewMatches() || (*(const int*)gameAt(fp::sig::sampleLast) != 0) != offscreenPassArmed) {
        heldMaskWhy = "the highlight pass was not the main view's sample";
        return 0;
    }
    uint64_t drawn = 0;
    AcquireSRWLockExclusive(&cueLock);
    ++cueGlDepth;
    __try {
        if (!cueDeletesInFlight && !cueRetiring.load() && !cueBindingFailed.load() && !stopping) {
            RenderAuditState auditBefore;
            CueContext* const audited = FP_RENDER_AUDIT ? prepareCue() : nullptr;
            const bool audit = audited && renderAuditBegin(audited->api, auditBefore, "held/silhouette replay");
            drawn = drawSilhouetteMaskOwned(s);
            if (audit) renderAuditEnd(audited->api, auditBefore, "held/silhouette replay");
        }
    } __finally {
        --cueGlDepth;
        ReleaseSRWLockExclusive(&cueLock);
    }
    return drawn;
}

static void silhouettePassBody(uintptr_t camera, uintptr_t caller) {
    if (offscreenPassArmed && !offscreenSceneFramebuffer && caller == gameAt(fp::sig::silhouettePassReturn)) {
        // From the game's own records, not GL queries: a query here, mid-frame, would make the
        // game's thread wait for the driver's (DAT_10049A4F0: the framebuffer it bound last,
        // the sampling target; DAT_10049ACD0: sample 0's viewport, x, y, width, height).
        __try {
            const GLint framebuffer = *(const GLint*)gameAt(fp::sig::boundFramebufferName);
            const int* area = (const int*)gameAt(fp::sig::sampleViewports);
            if (framebuffer > 0 && area[2] >= 32 && area[3] >= 32 && area[2] <= 32768 && area[3] <= 32768) {
                offscreenSceneFramebuffer = framebuffer;
                offscreenSceneSize[0] = area[2];
                offscreenSceneSize[1] = area[3];
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            offscreenSceneFramebuffer = 0;
        }
    }
    originalSilhouettePass(camera);
    SilhouetteScope* const s = silhouetteScope;
    // With Supersample the world is drawn once per jittered sample into the default
    // framebuffer and the last sample's depth stays for the finish pass, so only the
    // last sample's camera pass draws the mask (index + 1 == count; 0 and 1 otherwise).
    if (s && s->armed && !s->count && caller == gameAt(fp::sig::silhouettePassReturn))
        heldMaskWhy = "no player, held or worn part was submitted in the world pass";
    if (s && s->armed && s->count && caller == gameAt(fp::sig::silhouettePassReturn)) {
        __try {
            // Offscreen sampling draws up to four samples a pass (index = first sample of the pass).
            const int index = *(const int*)gameAt(fp::sig::supersampleIndex);
            if (index + (offscreenPassArmed ? 4 : 1) < *(const int*)gameAt(fp::sig::supersampleCount)) return;
            silhouetteMaskReady = drawSilhouetteMask(*s);
            silhouetteMaskFromEye = viewEffectsEyeDraw;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            silhouetteMaskReady = 0;
            silhouetteFaults.fetch_add(1, std::memory_order_relaxed);
        }
    }
}
static void silhouettePass(uintptr_t camera) {
    silhouettePassBody(camera, (uintptr_t)_ReturnAddress());
}

static bool worldInDefaultFramebuffer(uintptr_t view);
static bool materialIdsReady(); // material_ids.inl: the composer hook is in
// The main view's world pass in third person with the ghost on (body: true), or
// in either view with the held-item detail on (body: false).
static bool silhouetteWanted(uintptr_t view, bool body = true) {
    const bool cameraOwned = InterlockedCompareExchange(&active, 0, 0) &&
                             InterlockedCompareExchange(&cameraReady, 0, 0) && viewMode.load() < 2;
    const bool consumer = body ? cameraOwned && viewMode.load() == 1 && playerGhost.load(std::memory_order_relaxed)
                               : panel::heldMaterialDataDecoded && materialIdsReady() &&
                                     (woundMarks.load(std::memory_order_relaxed) > 0.f ||
                                      (cameraOwned &&
                                       (heldDetail.load(std::memory_order_relaxed) > 0.f ||
                                        (panel::armourMaterialDataDecoded && armourDetail.load(std::memory_order_relaxed) > 0.f) ||
                                        (panel::objectMaterialDataDecoded && objectDetail.load(std::memory_order_relaxed) > 0.f))));
    return silhouetteHooked && silhouetteSubmitHooked() && consumer &&
           !InterlockedCompareExchange(&stopping, 0, 0) &&
           !(viewEffectsUnavailable.load(std::memory_order_relaxed) & viewFaulted) &&
           supersampleRenderScope.worldView && view == supersampleRenderScope.view && supersampleRenderScope.root &&
           (worldInDefaultFramebuffer(view) || offscreenPassArmed);
}
static bool playerCapsule(ViewRequest& request) {
    if (!TryAcquireSRWLockShared(&aimLock)) return false;
    const bool valid = aim.valid;
    float eye[3];
    memcpy(eye, aim.origin, sizeof eye);
    ReleaseSRWLockShared(&aimLock);
    if (!valid || !std::isfinite(eye[0] + eye[1] + eye[2])) return false;
    for (int i = 0; i < 3; ++i) request.ghostEye[i] = request.ghostFeet[i] = eye[i];
    request.ghostEye[1] -= playerTopBelowEyeCm;
    request.ghostFeet[1] -= playerBottomBelowEyeCm;
    return true;
}

// Hurt ramps from half health to a tenth. Health is what the HUD's left bar fills to: +D58 (the HUD draws its
// interpolated copy +D70, written from +D58 at 0x17A1F7) over the bar's whole length +103C (0x13E327-0x13E32F).
// The shader's winded input (condition.y) is balance: +10B8 over +10BC, the poise the game refills every step and
// tests for its own recover motions (game_structs.h, docs/GAME-BALANCE-PHYSICS.md). Nothing from 0.8 of the maximum
// up, full at 0.4 (fp::windedTarget), eased by the clock (fp::windedEase) and breathing slowly (fp::windedPulse).
// The blue bar +D74/+D78 the HUD draws is magic (docs/GAME-FIELDS-AUDIT.md) and is not read here.
constexpr float hurtStart = 0.5f, hurtSpan = 0.4f;
static float windedShown = 0.f; // render thread only
static void readCondition(ViewRequest& request) {
    float health = 0.f, healthMax = 0.f, balance = 0.f, balanceMax = 0.f;
    unsigned state = 0;
    __try {
        const uintptr_t root = *(const uintptr_t*)gameAt(fp::sig::playerRoot);
        if (!root) { windedShown = 0.f; return; }
        health = *(const float*)(root + field::character::health); // +D58: current health (see above)
        healthMax = *(const float*)(root + field::character::healthMax);
        balance = *(const float*)(root + field::character::balance);
        balanceMax = *(const float*)(root + field::character::balanceMax);
        state = *(const unsigned*)(root + field::character::stateFlags);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        windedShown = 0.f;
        return;
    }
    if (std::isfinite(health) && std::isfinite(healthMax) && healthMax > 0.f) {
        const float t = std::clamp((hurtStart - health / healthMax) / hurtSpan, 0.f, 1.f);
        request.hurt = t * t * (3.f - 2.f * t);
    }
    // The flash fades by the clock (fp::damageFlashDecay), not per call: this runs once per rendered view, so a
    // fixed step faded faster at a higher frame rate and twice as fast with two eyes. A second view of the same
    // frame finds almost no time gone. Render thread only; the hit side raises the value from its own thread
    // (wounds.inl), so the fade is a compare-exchange and never drops a hit landing meanwhile.
    static unsigned long long flashDecayedNs = 0;
    const unsigned long long nowNs = cpuNowNs();
    const float seconds = nowNs > flashDecayedNs ? float(double(nowNs - flashDecayedNs) * 1e-9) : 0.f;
    flashDecayedNs = nowNs;
    // Off balance follows the same clock: a second view of the frame moves it by almost nothing. Dead or down it
    // aims at nothing (fp::windedTargetFor) and eases out, whatever balance reads while the player lies there.
    windedShown = fp::windedEase(windedShown, fp::windedTargetFor(balance, balanceMax, state), seconds);
    request.winded = fp::windedPulse(windedShown, double(nowNs) * 1e-9);
    float flash = playerDamageFlash.load(std::memory_order_relaxed);
    request.damageFlash = flash;
    while (flash > 0.f && !playerDamageFlash.compare_exchange_weak(flash, fp::damageFlashDecay(flash, seconds),
                                                                   std::memory_order_relaxed)) {}
}

// The light-grid smoothing: a detour on the driver's glShaderSource (the entry the game loads by
// name with wglGetProcAddress). A source that declares "uniform sampler3D VoxelGI" and reads it with
// texture(VoxelGI, ...) gets a tricubic B-spline helper after the declaration and each such read
// redirected to it; every other source, and every source while the row is off, goes through as
// it came. Installed once, on the render thread, with a context current.
using ShaderSourceFn = void(APIENTRY*)(GLuint, GLsizei, const char* const*, const GLint*);
static ShaderSourceFn originalShaderSource = nullptr;
static std::atomic<bool> lightSmoothingHooked{false};
static std::atomic<unsigned> lightSmoothingRewrites{0}, lightSmoothingFaults{0};
// A B-spline (smooth, not interpolating) over the 4 x 4 x 4 cells around the point, from eight
// trilinear reads placed so the hardware weights do the per-axis blends.
static const char* const voxelSmoothSource = R"glsl(
vec4 voxelGISmooth(sampler3D volume, vec3 at) {
    vec3 size = vec3(textureSize(volume, 0));
    vec3 x = at * size - 0.5;
    vec3 i = floor(x), f = x - i;
    vec3 g = 1.0 - f;
    vec3 w0 = g * g * g / 6.0;
    vec3 w1 = (3.0 * f * f * f - 6.0 * f * f + 4.0) / 6.0;
    vec3 w2 = (-3.0 * f * f * f + 3.0 * f * f + 3.0 * f + 1.0) / 6.0;
    vec3 w3 = f * f * f / 6.0;
    vec3 s0 = w0 + w1, s1 = w2 + w3;
    vec3 p0 = (i - 0.5 + w1 / s0) / size, p1 = (i + 1.5 + w3 / s1) / size;
    vec4 a = mix(texture(volume, vec3(p1.x, p0.y, p0.z)), texture(volume, vec3(p0.x, p0.y, p0.z)), s0.x);
    vec4 b = mix(texture(volume, vec3(p1.x, p1.y, p0.z)), texture(volume, vec3(p0.x, p1.y, p0.z)), s0.x);
    vec4 c = mix(texture(volume, vec3(p1.x, p0.y, p1.z)), texture(volume, vec3(p0.x, p0.y, p1.z)), s0.x);
    vec4 d = mix(texture(volume, vec3(p1.x, p1.y, p1.z)), texture(volume, vec3(p0.x, p1.y, p1.z)), s0.x);
    return mix(mix(c, d, s1.y), mix(a, b, s1.y), s0.z);
}
)glsl";

using CreateShaderFn = GLuint(APIENTRY*)(GLenum);
using CompileShaderFn = void(APIENTRY*)(GLuint);
using GetShaderivFn = void(APIENTRY*)(GLuint, GLenum, GLint*);
using DeleteShaderFn = void(APIENTRY*)(GLuint);
static CreateShaderFn smoothCreateShader = nullptr;
static CompileShaderFn smoothCompileShader = nullptr;
static GetShaderivFn smoothGetShaderiv = nullptr;
static DeleteShaderFn smoothDeleteShader = nullptr;
static std::atomic<int> smoothDriverSupported{0}; // 0 = unprobed, 1 = supported, -1 = unsupported

static bool rewriteCompiles(GLuint shader, const char* text) {
    const int status = smoothDriverSupported.load(std::memory_order_relaxed);
    if (status == 1) return true;
    if (status == -1) return false;
    if (!smoothCreateShader || !smoothCompileShader || !smoothGetShaderiv || !smoothDeleteShader) {
        smoothDriverSupported.store(-1, std::memory_order_relaxed);
        return false;
    }
    GLint type = 0, ok = 0;
    smoothGetShaderiv(shader, 0x8B4F /*SHADER_TYPE*/, &type);
    if (type != 0x8B30 && type != 0x8B31) return false;
    const GLuint scratch = smoothCreateShader(GLenum(type));
    if (!scratch) {
        smoothDriverSupported.store(-1, std::memory_order_relaxed);
        return false;
    }
    originalShaderSource(scratch, 1, &text, nullptr);
    smoothCompileShader(scratch);
    smoothGetShaderiv(scratch, 0x8B81 /*COMPILE_STATUS*/, &ok);
    smoothDeleteShader(scratch);
    smoothDriverSupported.store(ok ? 1 : -1, std::memory_order_relaxed);
    return ok != 0;
}

#if FP_DEV_TOOLS
// Dev builds, [Dev] ShaderDump=1: every shader source the game hands the driver from here on, as it is,
// appended to shader-dump.glsl beside first-person.ini. The game ships them packed in Resource.rpk
// (shading.flb); this is how the render assumptions read what its shaders do with each texture unit.
static void dumpGameShader(GLuint shader, GLsizei count, const char* const* strings, const GLint* lengths) {
    static int enabled = -1;
    static unsigned dumped = 0;
    if (enabled < 0) enabled = settingsPath[0] && GetPrivateProfileIntW(L"Dev", L"ShaderDump", 0, settingsPath) ? 1 : 0;
    if (!enabled || !strings || count <= 0 || count >= 256 || dumped >= 2000) return;
    static std::wstring path;
    if (path.empty()) path = settingsFolderFile(L"shader-dump.glsl");
    const HANDLE file = path.empty() ? INVALID_HANDLE_VALUE
                                     : CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    char head[96];
    const int n = snprintf(head, sizeof head, "\r\n// ==== shader %u (GL name %u, %d parts) ====\r\n", dumped++, shader, count);
    DWORD written = 0;
    WriteFile(file, head, DWORD(n), &written, nullptr);
    for (GLsizei k = 0; k < count; ++k) {
        if (!strings[k]) continue;
        const size_t length = lengths && lengths[k] >= 0 ? size_t(lengths[k]) : strlen(strings[k]);
        WriteFile(file, strings[k], DWORD(length), &written, nullptr);
    }
    CloseHandle(file);
}
static void dumpGameShaderGuarded(GLuint shader, GLsizei count, const char* const* strings, const GLint* lengths) {
    __try { dumpGameShader(shader, count, strings, lengths); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
#endif
static void APIENTRY smoothShaderSource(GLuint shader, GLsizei count, const char* const* strings, const GLint* lengths) {
#if FP_DEV_TOOLS
    dumpGameShaderGuarded(shader, count, strings, lengths);
#endif
    if (lightSmoothing.load(std::memory_order_relaxed) && strings && count > 0 && count < 256) {
        try {
            std::string text;
            for (GLsizei k = 0; k < count; ++k) {
                if (!strings[k]) { text.clear(); break; }
                if (lengths && lengths[k] >= 0) text.append(strings[k], size_t(lengths[k]));
                else text.append(strings[k]);
            }
            const size_t declared = text.find("uniform sampler3D VoxelGI");
            const size_t end = declared == std::string::npos ? declared : text.find(';', declared);
            if (end != std::string::npos && text.find("texture(VoxelGI,") != std::string::npos &&
                text.find("voxelGISmooth") == std::string::npos) {
                for (size_t at = text.find("texture(VoxelGI,", end); at != std::string::npos;
                     at = text.find("texture(VoxelGI,", at)) {
                    text.replace(at, 7, "voxelGISmooth");
                    at += 13;
                }
                text.insert(end + 1, voxelSmoothSource);
                // Only a rewrite that compiles on this driver replaces the game's source: it is first
                // compiled in a scratch shader of the same type (textureSize needs GLSL 1.30 or later).
                const char* rewritten = text.c_str();
                if (rewriteCompiles(shader, rewritten)) {
                    originalShaderSource(shader, 1, &rewritten, nullptr);
                    lightSmoothingRewrites.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                lightSmoothingFaults.fetch_add(1, std::memory_order_relaxed);
            }
        } catch (...) {
            lightSmoothingFaults.fetch_add(1, std::memory_order_relaxed);
        }
    }
    originalShaderSource(shader, count, strings, lengths);
}

static void installLightSmoothing() {
    if (lightSmoothingHooked.load(std::memory_order_relaxed) || !wglGetCurrentContext()) return;
    lightSmoothingHooked.store(true, std::memory_order_relaxed); // one attempt, whatever happens
    smoothCreateShader = (CreateShaderFn)wglGetProcAddress("glCreateShader");
    smoothCompileShader = (CompileShaderFn)wglGetProcAddress("glCompileShader");
    smoothGetShaderiv = (GetShaderivFn)wglGetProcAddress("glGetShaderiv");
    smoothDeleteShader = (DeleteShaderFn)wglGetProcAddress("glDeleteShader");
    void* target = (void*)wglGetProcAddress("glShaderSource");
    if (!target || target == (void*)1 || target == (void*)2 || target == (void*)3 || target == (void*)-1) return;
    if (MH_CreateHook(target, (void*)smoothShaderSource, (void**)&originalShaderSource) != MH_OK) return;
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        originalShaderSource = nullptr;
    }
}

static LONG viewEffectsHandledFrame = -1; // swap serial whose desktop image the VR path already processed
// eye: a VR eye target; its passes skip depth of field (a fixed focus plane fights the player's own
// eyes) and the ghost (there is no third person in a headset).
// The window's depth buffer carries stencil (24+8); a copy into plain DEPTH_COMPONENT24 makes the driver
// convert every texel, while the same packed format copies straight. Asked once: the pixel format is fixed.
static GLint defaultDepthFormat() {
    static GLint format = 0;
    if (!format) {
        GLint stencil = 0;
        glGetIntegerv(0x0D57 /* GL_STENCIL_BITS */, &stencil);
        format = stencil > 0 ? GLint(0x88F0) /* DEPTH24_STENCIL8 */ : GLint(glc::depthComponent24);
    }
    return format;
}
static thread_local bool presentingOffscreen = false; // presentViewEffects: the image is in the view texture
static thread_local bool viewEffectsSupersampled = false; // presenting the supersampled pass's image
static void presentViewEffects(uintptr_t view, const ViewRequest* eye = nullptr) {
    installLightSmoothing();
    const int mode = viewMode.load();
    const bool cameraOwned = cameraReady && active && mode < 2;
    const bool worldActive = cameraOwned || (eye == nullptr && supersampleRenderScope.worldView);
    // A free cursor (inventory, a window, RMB) and native overhead view still show the same world, so wounds and blood stay.
    if (!worldActive || stopping) {
        if (!eye) skipViewEffects("the camera is not ready");
        return;
    }
    // The Settings window stands over the scene and the game paused: its frames skip the effects.
    if (!eye) {
        const uintptr_t optionsSlot = optionalGameAt(fp::sig::guiOptionsForm);
        const uintptr_t options = optionsSlot ? *reinterpret_cast<const uintptr_t*>(optionsSlot) : 0;
        if (options && readable(options + field::form::visible, 1) && *reinterpret_cast<const unsigned char*>(options + field::form::visible)) {
            skipViewEffects("the Settings window is open");
            return;
        }
    }
    if (!eye && viewEffectsHandledFrame == InterlockedCompareExchange(&swapCalls, 0, 0)) return; // the VR path drew this desktop image
    ViewRequest request = eye ? *eye : ViewRequest{};
    request.ao = cameraOwned ? ambientOcclusion.load(std::memory_order_relaxed) : 0.f;
    request.dof = cameraOwned && mode == 0 && !eye ? depthOfField.load(std::memory_order_relaxed) : 0;
    // Supersample already averages jittered samples across every edge.
    const bool supersampled = viewEffectsSupersampled || presentingOffscreen;
    request.smooth = cameraOwned && !supersampled ? edgeSmoothing.load(std::memory_order_relaxed) : 0.f;
    // ...which also softens texture detail; the same switch then sharpens it back a little.
    request.sharpen = cameraOwned && supersampled ? edgeSmoothing.load(std::memory_order_relaxed) : 0.f;
    // A worn helmet: a piece hung on the head, or head pieces of the body skin seen in the last half second.
    const bool helmetWorn = headWearNodes.load() > 0 ||
                            GetTickCount64() - headwearSeen.load(std::memory_order_relaxed) < 500;
    // The helmet's shade was shaped by "anything within 18 cm of the eye is helmet", a depth guess, not the
    // helmet's own geometry: off until it is (settings_model.h panel::helmetShapeDecoded).
    request.visor = cameraOwned && panel::helmetShapeDecoded && mode == 0 && helmetWorn ? helmetVisor.load(std::memory_order_relaxed) : 0.f;
    request.visorHidden = helmetMode.load() == fp::HelmetMode::hide;
    request.ghostStrength = cameraOwned ? playerGhost.load(std::memory_order_relaxed) : 0.f;
    request.ghost = cameraOwned && !eye && mode == 1 && request.ghostStrength > 0.f && playerCapsule(request);
    uint64_t mask = silhouetteMaskReady;
    bool maskEye = silhouetteMaskFromEye; // whose view the mask was drawn in
    silhouetteMaskReady = 0;
    silhouetteMaskFromEye = false;
    // Screen-space ownership is valid only for the draw that produced it.
    request.maskFresh = mask != 0 && (eye != nullptr) == maskEye;
    request.silhouette = request.ghost && !maskEye && (mask & bodyMaskReady);
    // The ghost is drawn only from the game's own body draw (the mask). Without it the old fallback drew a
    // capsule of a guessed radius, which is not the body.
    if (!request.silhouette) request.ghost = false;
    // Held-item and armour detail: the slots the replay drew this frame, in this view's own mask (the desktop's,
    // first, third person, or overhead for wound material ids, or a VR eye's, drawn by that eye's replay).
    request.heldSlots = (eye != nullptr) == maskEye ? (mask >> 1) & ((uint64_t(1) << heldSlotLimit) - 1) : 0;
    if (request.heldSlots) {
        request.detail = cameraOwned ? heldDetail.load(std::memory_order_relaxed) : 0.f;
        request.armour = cameraOwned && panel::armourMaterialDataDecoded ? armourDetail.load(std::memory_order_relaxed) : 0.f;
        request.objects = cameraOwned && panel::objectMaterialDataDecoded ? objectDetail.load(std::memory_order_relaxed) : 0.f;
        memcpy(request.held, heldMaskPoses, sizeof request.held);
    }
    // Wounds: desktop (FP, TP, and Overhead) and VR eyes alike, in the space of the matrices this view was drawn with.
    if (woundMarks.load(std::memory_order_relaxed) <= 0.f && cameraOwned && heldDetail.load(std::memory_order_relaxed) > 0.f &&
        TryAcquireSRWLockExclusive(&woundLock)) {
        __try { takeHits(); } __finally { ReleaseSRWLockExclusive(&woundLock); }
    }
    if (woundMarks.load(std::memory_order_relaxed) > 0.f) {
        ViewEffectProjectionSnapshot matrices;
        if (readViewMatrices(view, matrices)) woundViewUniforms(matrices.view, request.wounds);
    } else floorFieldOff();
    // Fire and smoke: desktop and VR eyes alike, like the wounds. Its sources are ScriptRuntime.dll's exports:
    // without that runtime nothing is read and no volume is asked for.
    if (cameraOwned && scriptRuntime() && fireLook.load(std::memory_order_relaxed) > 0.f) {
        ViewEffectProjectionSnapshot matrices;
        if (readViewMatrices(view, matrices) && matrices.worldUpValid)
            fireViewUniforms(matrices.view, viewCpuFrameMs.load(std::memory_order_relaxed), request.fires);
    }
    request.conditionStrength = cameraOwned ? conditionEffects.load(std::memory_order_relaxed) : 0.f;
    if (request.conditionStrength > 0.f) {
        readCondition(request);
        // The old on is 0.5; the full scale doubles it.
        request.hurt = (std::min)(request.hurt * request.conditionStrength * 2.f, 1.f);
        request.winded = (std::min)(request.winded * request.conditionStrength * 2.f, 1.f);
        request.adapt = !eye;
    }
    if (!request.any()) {
        if (!eye) skipViewEffects("every effect is off");
        return;
    }
    if (!eye && presentingOffscreen) {
        // The view texture the resolve wrote and its size, read from the view.
        __try {
            const uintptr_t texture = *(const uintptr_t*)(view + field::view::viewTexture);
            request.viewTexture = texture ? *(const GLuint*)(texture + field::texture::glName) : 0;
            request.outputWidth = *(const int*)(view + field::view::outputWidth);
            request.outputHeight = *(const int*)(view + field::view::outputHeight);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            request.viewTexture = 0;
        }
        request.sceneFramebuffer = GLuint(offscreenSceneFramebuffer);
        request.sceneWidth = offscreenSceneSize[0];
        request.sceneHeight = offscreenSceneSize[1];
        if (!request.viewTexture || request.outputWidth < 32 || request.outputHeight < 32 ||
            request.outputWidth > 16384 || request.outputHeight > 16384)
            return skipViewEffects("the offscreen view texture could not be read");
        request.offscreen = true;
    }
    AcquireSRWLockExclusive(&cueLock);
    ++cueGlDepth;
    __try {
        if (!cueDeletesInFlight && !cueRetiring.load() && !cueBindingFailed.load() && !stopping) {
            RenderAuditState auditBefore;
            CueContext* const audited = FP_RENDER_AUDIT ? prepareCue() : nullptr;
            const bool audit = audited && renderAuditBegin(audited->api, auditBefore, "screen effects");
            drawViewEffectsOwned(view, request);
            if (audit) renderAuditEnd(audited->api, auditBefore, "screen effects");
        }
    } __finally {
        --cueGlDepth;
        ReleaseSRWLockExclusive(&cueLock);
    }
}

// The world passes of the viewport presentation (0x4BAB0) return before the
// native bloom/composite and the UI, which is where the effects belong:
// EXP_render_sampled_views (RVA 0xA0CE0) for its ordinary single-sample call and,
// with offscreen sampling, for Supersample drawn into the game's sampling target and
// resolved into the view texture (0x4BF09); FUN_10004B6D0 for Supersample averaged
// into the default framebuffer.
using RenderSampledViews = void (*)(uintptr_t, unsigned);
static RenderSampledViews originalSampledViews, originalSuperSampledViews;
static bool viewEffectsHooked = false;

// With the view's offscreen-sampling flag set the world goes to the shared
// sampling target and the default framebuffer keeps a stale image.
static bool worldInDefaultFramebuffer(uintptr_t view) {
    __try {
        return *(const char*)(view + field::view::offscreenSampling) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void presentAfterWorldPass(uintptr_t view, bool offscreen = false) {
    if (!supersampleRenderScope.worldView)
        return skipViewEffects("the main gameplay world view is not active (a menu or a cutscene)");
    if (view != supersampleRenderScope.view) return; // another view (a map, a portrait): never ours
    if (viewEffectsUnavailable.load(std::memory_order_relaxed) & viewFaulted)
        return skipViewEffects("a fault turned the effects off until restart");
    if (!offscreen && !worldInDefaultFramebuffer(view))
        return skipViewEffects("the world went to an offscreen target this hook does not resolve");
    if (offscreen && !offscreenSceneFramebuffer)
        return skipViewEffects(silhouetteHooked ? "the offscreen sampling target was not seen this frame"
                                                : "offscreen sampling needs the silhouette hook (game code differs)");
    presentingOffscreen = offscreen;
    __try {
        fp::profile::invoke<fp::profile::Hook::viewEffects>(presentViewEffects, view, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        noteViewEffectFailure(viewFaulted, "fault while drawing; effects off until restart");
    }
    presentingOffscreen = false;
}

// The main view's world pass, single or supersampled, notes the player's parts for
// the silhouette (see silhouettePass).
static void armSilhouette(uintptr_t view, SilhouetteScope& scope) {
    scope.armed = scope.body = scope.apparel = scope.objects = scope.centreValid = false;
    scope.count = scope.heldCount = scope.slotCount = 0;
    scope.root = 0;
    silhouetteMaskReady = 0;
    heldMaskWhy = "the world pass did not reach the highlight pass";
    heldMaskGlError = 0;
    __try {
        scope.body = silhouetteWanted(view, true);
        const bool held = silhouetteWanted(view, false);
        if (scope.body || held) scope.root = supersampleRenderScope.root;
        const bool woundsWantIds = woundMarks.load(std::memory_order_relaxed) > 0.f;
        scope.apparel = panel::armourMaterialDataDecoded && held &&
                        (armourDetail.load(std::memory_order_relaxed) > 0.f || woundsWantIds);
        scope.objects = panel::objectMaterialDataDecoded && held &&
                        (objectDetail.load(std::memory_order_relaxed) > 0.f ||
                         (woundsWantIds && activeNonCharWounds.load(std::memory_order_relaxed) > 0u));
        if (scope.root) {
            const uintptr_t mesh = readable(scope.root, field::character::sceneNode + 8)
                                       ? *(const uintptr_t*)(scope.root + field::character::sceneNode) : 0;
            scope.centreValid = mesh && heldDrawnOrigin(mesh, scope.centre);
        }
        // The ghost needs the held items too: a shield held out in front of the body
        // must not show the body through it.
        if (held || scope.body) collectHeldNodes(scope);
        if (scope.body || scope.heldCount || scope.apparel || scope.objects) {
            scope.armed = true;
            silhouetteScope = &scope;
        } else {
            heldMaskWhy = "nothing wanted the mask (no held item, and gear and object detail off)";
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        silhouetteFaults.fetch_add(1, std::memory_order_relaxed);
    }
}
static void sampledViewsNativeBody(uintptr_t view, unsigned slot, bool world) {
    SilhouetteScope scope;
    SilhouetteScope* const previous = silhouetteScope;
    if (world) armSilhouette(view, scope);
    __try {
        fp::profile::invoke<fp::profile::Hook::sampledViewsNative>(originalSampledViews, view, slot);
    } __finally {
        silhouetteScope = previous;
    }
}
static void superSampledViewsNativeBody(uintptr_t view, unsigned sampleSetting) {
    SilhouetteScope scope;
    SilhouetteScope* const previous = silhouetteScope;
    armSilhouette(view, scope);
    __try {
        fp::profile::invoke<fp::profile::Hook::superSampledViewsNative>(originalSuperSampledViews, view, sampleSetting);
    } __finally {
        silhouetteScope = previous;
    }
}
static void sampledViewsProfileBody(uintptr_t view, unsigned slot, uintptr_t caller) {
    const bool world = slot == 0 && caller == gameAt(fp::sig::sampledViewsWorldReturn);
    // Supersample with offscreen sampling: one call draws every sample into the game's
    // sampling target and resolves them into the view texture (0x4BF09).
    const bool offscreen = slot != 0 && caller == gameAt(fp::sig::sampledViewsOffscreenReturn) &&
                           !worldInDefaultFramebuffer(view);
    const bool previousArmed = offscreenPassArmed;
    offscreenPassArmed = offscreen;
    offscreenSceneFramebuffer = 0;
    __try {
        sampledViewsNativeBody(view, slot, world || offscreen);
    } __finally {
        offscreenPassArmed = previousArmed;
    }
    if (world || offscreen) presentAfterWorldPass(view, offscreen);
}
static void renderSampledViews(uintptr_t view, unsigned slot) {
    const uintptr_t caller = (uintptr_t)_ReturnAddress();
    fp::profile::invoke<fp::profile::Hook::sampledViews>(sampledViewsProfileBody, view, slot, caller);
}

static void superSampledViewsProfileBody(uintptr_t view, unsigned sampleSetting) {
    superSampledViewsNativeBody(view, sampleSetting);
    viewEffectsSupersampled = true;
    __try {
        presentAfterWorldPass(view);
    } __finally {
        viewEffectsSupersampled = false;
    }
}
static void renderSuperSampledViews(uintptr_t view, unsigned sampleSetting) {
    fp::profile::invoke<fp::profile::Hook::superSampledViews>(superSampledViewsProfileBody, view, sampleSetting);
}

// Before any hook exists (and again on F6 re-arm): the whole hooked function
// and the whole viewport presentation that calls it must equal the reviewed
// bytes in the file (startup contract check) and in the loaded image (here),
// or the group's addresses are withheld and no hook is made. The proof is the
// bytes, not the file hash, so byte-identical patched builds (Hellmode) qualify.
static bool admitViewEffectsEntries(const fp::ImageView& file) {
    bool admitted = false;
    __try {
        admitted = layout.optionalGroupAvailable("viewEffects") && loadedOptionalContractsImpl(file, "viewEffects");
    } __except (EXCEPTION_EXECUTE_HANDLER) { admitted = false; }
    if (admitted) return true;
    if (viewEffectsHooked) {
        snprintf(faultDetail, sizeof faultDetail, "view effect contracts changed after hook creation; restart required");
        return false;
    }
    for (unsigned t = 0; t < fp::sig::targetCount; ++t) {
        const char* group = fp::sig::targetOptionalGroups[t];
        if (group && !strcmp(group, "viewEffects")) layout.rva[t] = 0;
    }
    return true;
}

// Optional: an unresolved or unadmitted renderer leaves the game and the rest of
// the mod as they are, and the status file says why the effects are unavailable.
static void createViewEffectsHook() {
    const bool available = layout.optionalGroupAvailable("viewEffects");
    const bool single = available && MH_CreateHook((void*)gameAt(fp::sig::sampledViews), (void*)renderSampledViews,
                                                   (void**)&originalSampledViews) == MH_OK;
    const bool sampled = single && MH_CreateHook((void*)gameAt(fp::sig::superSampledViews),
                                                 (void*)renderSuperSampledViews,
                                                 (void**)&originalSuperSampledViews) == MH_OK;
    if (single && !sampled) MH_RemoveHook((void*)gameAt(fp::sig::sampledViews));
    viewEffectsHooked = sampled;
    if (!viewEffectsHooked) noteViewEffectFailure(viewHookMissing, "renderer code differs from the reviewed game build");
    // The silhouette needs the world-pass hook above; without it the capsule ghost stays.
    silhouetteHooked = viewEffectsHooked && silhouetteAdmitted && layout.optionalGroupAvailable("silhouette") &&
                       MH_CreateHook((void*)gameAt(fp::sig::silhouettePass), (void*)silhouettePass,
                                     (void**)&originalSilhouettePass) == MH_OK;
}

// The silhouette group: the highlight pass it detours, the camera pass that calls
// it once after the opaque lists, and the material bind it calls, byte-exact in the
// file and the loaded image, like the view-effect group above.
static bool admitSilhouetteEntries(const fp::ImageView& file) {
    bool admitted = false;
    __try {
        admitted = layout.optionalGroupAvailable("silhouette") && loadedOptionalContractsImpl(file, "silhouette");
    } __except (EXCEPTION_EXECUTE_HANDLER) { admitted = false; }
    if (admitted) {
        silhouetteAdmitted = true;
        return true;
    }
    if (silhouetteHooked) {
        snprintf(faultDetail, sizeof faultDetail, "silhouette contracts changed after hook creation; restart required");
        return false;
    }
    silhouetteAdmitted = false;
    for (unsigned t = 0; t < fp::sig::targetCount; ++t) {
        const char* group = fp::sig::targetOptionalGroups[t];
        if (group && !strcmp(group, "silhouette")) layout.rva[t] = 0;
    }
    return true;
}
