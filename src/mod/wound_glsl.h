#pragma once

// Shared procedural wound GLSL helpers (valid in both GLSL 1.20 screen-space woundShader and
// GLSL 1.30 UV-space woundSkin* bake shaders). Deduplicates hash, value noise, bruise mottling,
// cut lens/lip/smear geometry, and scar healing tint.
#define FP_WOUND_GLSL_HELPERS R"glsl(
float woundHash(float x) {
    return fract(sin(x * 12.9898) * 43758.5453);
}

float woundValueNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = woundHash(i.x + i.y * 57.0), b = woundHash(i.x + 1.0 + i.y * 57.0);
    float c = woundHash(i.x + (i.y + 1.0) * 57.0), d = woundHash(i.x + 1.0 + (i.y + 1.0) * 57.0);
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float woundFbm(vec2 p) {
    return 0.62 * woundValueNoise(p) + 0.38 * woundValueNoise(p * 2.13 + vec2(7.3, 3.7));
}

// Beer-Lambert blood layer absorption (fresh crimson oxyhaemoglobin -> dried brown-black methaemoglobin), shared across screen & UV shaders.
vec3 woundBloodFilm(float thickness, float dryness) {
    vec3 absorb = mix(vec3(1.1, 9.0, 10.0), vec3(2.2, 4.5, 5.5), dryness);
    vec3 through = exp(-2.0 * max(thickness, 0.0) * absorb);
    return through + (1.0 - through) * mix(vec3(0.12, 0.004, 0.003), vec3(0.07, 0.033, 0.024), dryness);
}

// Floor blood from the floor field (blood_floor_feed.h). `stored` is the map texel's a value; the depth in cm
// is stored * 0.64 (depthFullCm). The colour over the floor comes from the depth alone: a wiped film of 0.02 cm
// lets the floor show, a pool of 0.2 cm does not. The picture gym and the game's floor pass both use these.
float floorBloodDepthCm(float stored) { return stored * 0.64; }
// How much of the floor's own colour the blood replaces at its outline: any blood counts, with a soft start.
float floorBloodCover(float depthCm) { return smoothstep(0.0, 0.004, depthCm); }
// What multiplies the floor's colour (linear light).
// Film value for each cm of depth. It was 6: a drop of 0.03 cm then kept two thirds of the floor's red light and
// was bright red, where blood on a body (film 0.3 to 0.45) is deep red (owner, 2026-12-04: "too bright" on the
// ground, right on the character). 12 gives that drop the body's film value; a pool is near black with a red glow.
const float floorFilmPerCm = 12.0;
// The game's own blood on a body, at full blood, keeps this share of the surface's colour (Measured in the game's
// lit shader: 0.6, 0.03, 0 times 0.7). The owner finds that blood right and the mod's blood on floors and weapons
// too bright (2026-12-04). So no blood of the mod on a floor or an item lets more of the surface through than this.
// A thin film was brighter: it kept up to 0.8 of the red.
const vec3 gameBloodTint = vec3(0.42, 0.021, 0.004);
vec3 floorBloodTint(float depthCm, float dryShare) {
    return mix(vec3(1.0), min(woundBloodFilm(floorFilmPerCm * depthCm, dryShare), gameBloodTint), floorBloodCover(depthCm));
}
// Blood on an item (blood_item_field.h), over the item's own colour (linear light). A film on steel is thin: 30
// micrometres stay where blood ran. Light goes through it two times (in, and back from the metal), and blood takes
// green and blue light away in a very short distance, so this thin film is red already. The factor 28 gives a film of
// 30 micrometres about 22% of the green light (two passes at about 250 for each cm; recalled, not looked up).
vec3 itemBloodTint(float depthCm, float dryShare) {
    return mix(vec3(1.0), min(woundBloodFilm(28.0 * depthCm, dryShare), gameBloodTint), smoothstep(0.0, 0.0012, depthCm));
}
// The floor field at a place of the floor map. `texel` is the place in texels (one texel is 1 cm) and `invSize`
// is 1 / the map's size. x: the depth of all blood (cm); y: its dried share; z, w: the slope of the depth along
// the map's two axes (cm for each cm). `height` gets the stored floor height. No blood there: all 0.
vec4 floorBloodAt(sampler2D map, vec2 texel, vec2 invSize, out float height) {
    height = 0.0;
    // The depth through a cubic B-spline (four bilinear reads): a drop one or two texels across comes out round,
    // not as a square. A speck of 0.001 cm must stay, so the least stored value that counts is very small.
    vec2 cell = texel - 0.5, f = fract(cell), i0 = floor(cell);
    vec2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0, w1 = (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0;
    vec2 w2 = (1.0 + 3.0 * f + 3.0 * f * f - 3.0 * f * f * f) / 6.0, w3 = f * f * f / 6.0;
    vec2 g0 = w0 + w1, g1 = w2 + w3;
    vec2 h0 = (i0 - 0.5 + w1 / max(g0, vec2(1e-5))) * invSize, h1 = (i0 + 1.5 + w3 / max(g1, vec2(1e-5))) * invSize;
    float stored = g0.y * (g0.x * texture2D(map, vec2(h0.x, h0.y)).a + g1.x * texture2D(map, vec2(h1.x, h0.y)).a) +
                   g1.y * (g0.x * texture2D(map, vec2(h0.x, h1.y)).a + g1.x * texture2D(map, vec2(h1.x, h1.y)).a);
    if (stored < 0.00002) return vec4(0.0);
    // The height and the dried share from the four nearest texels, each by how much blood it holds (an empty
    // texel has no say); with none, from the texel at the place.
    vec2 base = i0 + 0.5;
    vec4 t00 = texture2D(map, base * invSize), t10 = texture2D(map, (base + vec2(1.0, 0.0)) * invSize);
    vec4 t01 = texture2D(map, (base + vec2(0.0, 1.0)) * invSize), t11 = texture2D(map, (base + vec2(1.0)) * invSize);
    vec4 k = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y) * vec4(t00.a, t10.a, t01.a, t11.a);
    float kSum = k.x + k.y + k.z + k.w;
    vec2 rg = kSum > 1e-9 ? (k.x * t00.rg + k.y * t10.rg + k.z * t01.rg + k.w * t11.rg) / kSum
                          : texture2D(map, (floor(texel) + 0.5) * invSize).rg;
    height = rg.r;
    vec2 at = texel * invSize;
    float sx = texture2D(map, at + vec2(invSize.x, 0.0)).a - texture2D(map, at - vec2(invSize.x, 0.0)).a;
    float sz = texture2D(map, at + vec2(0.0, invSize.y)).a - texture2D(map, at - vec2(0.0, invSize.y)).a;
    return vec4(floorBloodDepthCm(stored), rg.g, floorBloodDepthCm(sx) * 0.5, floorBloodDepthCm(sz) * 0.5);
}

vec3 woundBruiseTint(vec2 q, float radius, float severity, float aux, float seed, float fracture, float debugGlow,
                     out float weight) {
    float nLow = woundFbm(q * (1.15 / max(radius * 0.35, 0.8)) + vec2(seed * 19.0, seed * 31.0));
    float mottle = 0.74 + 0.38 * nLow;
    float r = length(q) / max(radius * mottle, 0.25);
    weight = min((1.0 - smoothstep(0.22, 1.0, r)) * (0.52 + 0.44 * severity) * (1.0 + 0.35 * fracture), 1.0);
    vec3 outer = mix(mix(vec3(0.84, 0.44, 0.42), vec3(0.56, 0.42, 0.58), aux), vec3(0.46, 0.30, 0.48), fracture);
    vec3 inner = mix(mix(vec3(0.52, 0.13, 0.13), vec3(0.35, 0.13, 0.18), aux), vec3(0.22, 0.06, 0.11), fracture);
    vec3 bruise = mix(outer, inner, 1.0 - smoothstep(0.0, 0.72, r));
    if (debugGlow > 0.5) bruise = vec3(1.0, 0.05, 0.9) * 2.2;
    float grazeNoise = woundFbm(q * 3.2 + vec2(seed * 67.0, seed * 23.0));
    float graze = severity > 0.52 ? smoothstep(0.58, 0.82, grazeNoise) * (1.0 - smoothstep(0.0, 0.52, r)) * severity : 0.0;
    return mix(bruise, vec3(0.30, 0.035, 0.03), graze * 0.85);
}

// Organic directional parent droplet + 6 asymmetrical satellite droplets/micro-flecks (zero spiky sea-urchin starbursts!).
// Shared across screen-space woundShader and UV-space diffuse/spec bakes so albedo & gloss match pixel-for-pixel.
float woundSpatterMask(vec2 q, float hLen, float hWid, float cloth, float seed, out float parentCore) {
    float warp = 0.16 * (woundFbm(q * 0.95 + vec2(seed * 23.0, seed * 41.0)) - 0.5) * (1.0 + 1.1 * cloth);
    float effW = max(hWid * (1.0 + 0.28 * cloth), 0.28);
    float effL = max(hLen * (1.0 + 0.18 * cloth), effW * 1.15);
    float u = q.x / effL;
    float pinch = u > 0.0 ? pow(max(1.0 - clamp(u, 0.0, 1.0), 1e-4), 0.58) *
                            (0.86 + 0.14 * sin(u * 5.2 + seed * 17.0) * (1.0 - 0.6 * cloth))
                          : 1.0;
    float rHead = u > 0.0
                      ? (u > 1.04 ? 2.5 : abs(q.y + warp * effW) / max(effW * pinch, 0.05))
                      : length(vec2(q.x / max(effW * 1.10, 0.28), (q.y + warp * effW) / effW));
    rHead += 0.14 * (woundValueNoise(q * 1.8 + seed * 31.0) - 0.5) * (1.0 + 0.8 * cloth);
    float edgeLo = mix(0.72, 0.30, cloth);
    float edgeHi = mix(1.00, 1.08, cloth);
    parentCore = 1.0 - smoothstep(edgeLo, edgeHi, rHead);
    float sp = parentCore;
    // 6 varied satellite droplets & fine directional flecks bounded cleanly within quad/screen reach:
    for (int sk = 0; sk < 6; ++sk) {
        float fsk = float(sk);
        float h1 = woundHash(seed * 13.7 + fsk * 4.31);
        float h2 = woundHash(seed * 29.3 + fsk * 7.19);
        float h3 = woundHash(seed * 53.1 + fsk * 2.83);
        float alongOff = effL * (-0.25 + 1.35 * h1);
        float sideSign = mod(fsk, 2.0) < 0.5 ? 1.0 : -1.0;
        float sideOff = sideSign * effW * (0.78 + 1.42 * h2) * (0.78 + 0.28 * h1);
        vec2 sc = vec2(alongOff, sideOff);
        float sr = effW * (0.12 + 0.25 * h3) * (1.0 + 0.28 * cloth);
        float stretch = 1.0 + (0.60 * h1) * (1.0 - 0.4 * cloth);
        vec2 dq = q - sc;
        float dSat = length(vec2(dq.x / stretch, dq.y)) / max(sr, 0.06);
        dSat += 0.12 * (woundValueNoise(dq * 3.0 + fsk * 9.0) - 0.5);
        float sat = (1.0 - smoothstep(mix(0.60, 0.25, cloth), 1.0, dSat)) * (0.94 - 0.14 * cloth);
        sp = max(sp, sat);
    }
    if (cloth > 0.01) {
        float fiber = 0.84 + 0.24 * woundFbm(q * 2.1 + vec2(seed * 11.0, seed * 19.0));
        sp *= mix(1.0, fiber, cloth);
    }
    return clamp(sp, 0.0, 1.0);
}

void woundCutShape(vec2 q, float halfLen, float halfWid, float severity, float seed, out float a, out float taper,
                   out float wobble, out float x, out float inside, out float lip) {
    a = q.x / max(halfLen, 0.15);
    taper = sqrt(max(1.0 - a * a, 0.0));
    float edgeRip = woundValueNoise(vec2(a * 4.5 + seed * 29.0, seed * 13.0)) - 0.5;
    wobble = halfWid * (0.20 * sin(a * 5.0 + seed * 40.0) + 0.16 * edgeRip);
    // Heavy/lethal cuts physically part and gape wider across their belly, while shallow nicks stay razor-tight:
    float gape = 1.0 + 0.85 * smoothstep(0.42, 0.95, severity) * taper;
    float effWid = max(halfWid * (0.22 + 0.78 * taper) * gape, 0.045);
    x = abs(q.y - wobble) / effWid;
    inside = taper > 0.0 ? 1.0 - smoothstep(0.70, 1.02, x) : 0.0;
    lip = taper * smoothstep(0.72, 1.04, x) * (1.0 - smoothstep(1.12, 1.68, x));
}

vec3 woundCutSkinTint(vec2 q, float a, float x, float inside, float lip, float severity, float aux, float seed,
                      float facing, float bonyPart, out float smear) {
    float dry = 1.0 - aux;
    float smearNoise = woundFbm(q * 1.15 + vec2(seed * 17.0, seed * 43.0));
    // Asymmetric blade-wipe & inflamed erythema halo (zero blocky floor() cells, tightly bounded to cut ends!):
    smear = (1.0 - smoothstep(1.02, 3.1 + 1.0 * severity, x)) * (1.0 - smoothstep(0.72, 1.08, abs(a))) *
            (0.48 + 0.56 * smearNoise);
    vec3 skinFlush = mix(vec3(0.74, 0.36, 0.35), vec3(0.64, 0.40, 0.38), dry);
    vec3 bloodWipe = woundBloodFilm(0.16 + 0.32 * smear * severity, dry);
    vec3 cut = mix(vec3(1.0), mix(skinFlush, bloodWipe, 0.64), smear * (0.44 + 0.36 * severity));

    // Parted 3D epidermal lip: natural fleshy pink-crimson bevel without glowing orange halo:
    vec3 lipCol = vec3(0.92, 0.48, 0.45) * clamp(1.0 + 0.28 * facing, 0.70, 1.24);
    cut = mix(cut, lipCol, lip * (0.56 + 0.24 * severity));

    // Anatomical interior layers (Half Sword / Gladio Mori depth):
    // 1. Pale dermal / subcutaneous margin just inside the parted skin on medium-to-deep cuts (lifted > 1.0 so it reads on skin):
    float deepCut = smoothstep(0.45, 0.76, severity);
    float dermisBand = smoothstep(0.60, 0.80, x) * (1.0 - smoothstep(0.84, 1.02, x)) * deepCut;
    vec3 dermisCol = mix(vec3(1.18, 0.86, 0.72), woundBloodFilm(0.22, dry), 0.32 + 0.28 * aux);

    // 2. Striated dark crimson muscle fascia + deep cavity occlusion:
    float fiber = woundValueNoise(vec2(q.x * 2.2 + q.y * 0.6 + seed * 11.0, q.y * 7.5 - q.x * 0.4));
    float fasciaStreak = smoothstep(0.66, 0.86, woundValueNoise(vec2(q.x * 1.6 - seed * 7.0, q.y * 5.2)));
    vec3 muscleShallow = mix(vec3(0.44, 0.032, 0.026), vec3(0.22, 0.014, 0.012), fiber);
    muscleShallow = mix(muscleShallow, vec3(0.72, 0.34, 0.30), fasciaStreak * 0.35 * deepCut);
    vec3 muscleDeep = vec3(0.055, 0.004, 0.004);
    vec3 cavity = mix(muscleDeep, muscleShallow, smoothstep(0.06, 0.70, x));
    cavity = mix(cavity, woundBloodFilm(0.50 + 0.40 * severity, dry), 0.26 * aux * (1.0 - 0.55 * deepCut));
    cavity = mix(cavity, dermisCol, dermisBand * 0.85);

    // 3. Recessed wet ivory periosteum/bone glint at the deepest trench of severe cleaves on skull/ribs/shins/forearms:
    float boneExpose = bonyPart * smoothstep(0.74, 0.92, severity) * (1.0 - smoothstep(0.08, 0.28, x)) *
                       (1.0 - smoothstep(0.18, 0.50, abs(a)));
    if (boneExpose > 0.001) {
        float boneGrain = 0.90 + 0.10 * woundValueNoise(q * 4.5 + vec2(seed * 51.0, 0.0));
        // Tint > 1.0 in ivory channels compensates for base skin albedo (~0.42) so exposed bone reads as pale wet ivory!
        vec3 wetBone = mix(vec3(1.38, 1.24, 1.04) * boneGrain, woundBloodFilm(0.18, dry), 0.26 + 0.22 * aux);
        cavity = mix(cavity, wetBone, boneExpose * 0.88);
    }

    cut = mix(cut, cavity, inside);
    return cut;
}

vec3 woundScarApply(vec3 cut, float taper, float x, float scar) {
    float scarLine = taper * (1.0 - smoothstep(0.25, 0.6, x));
    float scarHalo = taper * (1.0 - smoothstep(0.6, 2.0, x));
    return mix(cut, mix(mix(vec3(1.0), vec3(1.05, 0.9, 0.88), scarHalo * 0.45), vec3(1.14, 1.02, 0.97), scarLine * 0.85), scar);
}
)glsl"
