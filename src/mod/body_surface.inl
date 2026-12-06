// A run of blood on a body, drawn by the game's own lit shader for each pixel (docs/BLOOD-FLUID-SCOPE.md section 6e,
// slice 2). Included at the top of item_surface.inl, which puts these texts into the game's shaders with its own
// and feeds them at a character's draws. tools/body_gym.py draws with the same texts.
//
// The texts go into the game's fragment shader at the places of the surface term (surface_rewrite.h, item_surface.inl):
// the declarations after the item term's own (they use its cuNoise), then after the normal, the shine, and the colour.
// The word CU_RGB in the colour text is the game's own name for the surface's colour at that place: `smp.rgb` in the
// forms of worn gear and items, `difCol` in the skin form.
//
// A run is a row of pieces (blood_body_trail.h Piece). A piece is a part of a line on the surface of a body part.
// The mod knows the body part only as a bar (a line) with the run at a direction out from it. So the test for a
// pixel does not use a radius: it takes the pixel's own distance from the bar, and compares the pixel's direction
// from the bar with the run's direction. Skin under the assumed surface and gear over it get the same run.
// A pixel whose surface does not face out from the bar is of another part (a trunk beside an arm): it gets no blood.

static constexpr const char* const bodyRunDeclarations = R"glsl(
uniform vec4 cuRunA[32];    // xyz: the older end of a piece, on the part's bar (world, cm); w: the run's half width (cm)
uniform vec4 cuRunB[32];    // xyz: the newer end; w: the wet share (1 fresh, 0 dry)
uniform vec4 cuRunOutA[32]; // xyz: the unit direction from the bar to the run at the older end; w: the reach (cm from the bar)
uniform vec4 cuRunOutB[32]; // xyz: the same at the newer end
uniform vec4 cuRunBar[32];  // xyz: the unit direction of the bar
uniform vec4 cuRuns;        // x: the count of pieces; 0: this draw has no run
// The run at a pixel. x: how much of the surface the blood covers (0 to 1); y: its wet share; z: 1 on the run's
// middle line, 0 at its edge.
vec3 cuRunAt(vec3 p, vec3 n) {
    vec3 best = vec3(0.0);
    int count = int(cuRuns.x + 0.5);
    for (int i = 0; i < 32; ++i) {
        if (i >= count) break;
        vec3 a = cuRunA[i].xyz, bar = cuRunBar[i].xyz, oa = cuRunOutA[i].xyz, ob = cuRunOutB[i].xyz;
        float t = dot(p - a, bar);
        vec3 r = (p - a) - bar * t;
        float rho = length(r);
        if (rho < 0.3 || rho > cuRunOutA[i].w) continue;
        vec3 rd = r / rho;
        if (dot(n, rd) < 0.15) continue; // the surface does not face out from this bar: it is another part
        // The surface round the bar, rolled flat at the pixel's own distance: x along the bar, y round it. The
        // piece is the line from (0, 0) to its newer end.
        float turn = atan(dot(cross(oa, rd), bar), dot(oa, rd));
        float turnB = atan(dot(cross(oa, ob), bar), dot(oa, ob));
        vec2 q = vec2(t, rho * turn), e = vec2(dot(cuRunB[i].xyz - a, bar), rho * turnB);
        float s = clamp(dot(q, e) / max(dot(e, e), 1e-6), 0.0, 1.0);
        float d = length(q - e * s);
        // The run is not a ruled line: its width changes along its way, the same at each place of the body.
        float along = dot(a, bar) + t;
        // (No name of this text is a word that the shader language keeps for itself: `half` is one.)
        float cuWide = cuRunA[i].w * (0.7 + 0.6 * cuNoise(vec2(along * 0.8, dot(oa, vec3(3.1, 5.7, 7.3)))));
        float cover = 1.0 - smoothstep(cuWide * 0.6, cuWide, d);
        if (cover > best.x) best = vec3(cover, cuRunB[i].w, clamp(1.0 - d / cuWide, 0.0, 1.0));
    }
    return best;
}
)glsl";

// After the game's normal is complete (`nrm`, a world direction). The pixel's world place is the game's `vrPos`.
static const char* const bodyRunAtNormal = R"glsl(
vec3 cuRun = vec3(0.0);
if (cuRuns.x > 0.5) cuRun = cuRunAt(vrPos.xyz, nrm);
)glsl";

// After the game read the shine map (red strength, green gloss, blue metal): wet blood is glossy, dried blood is
// dull, and blood is not metal. The same values as the blood on an item (item_surface.inl).
static const char* const bodyRunAtShine = R"glsl(
if (cuRun.x > 0.0) {
    SpcRGM.r = mix(SpcRGM.r, mix(0.15, 0.75, cuRun.y), cuRun.x);
    SpcRGM.g = mix(SpcRGM.g, mix(0.30, 0.98, cuRun.y), cuRun.x);
    SpcRGM.b *= 1.0 - cuRun.x;
}
)glsl";

// After the game read the surface's colour (CU_RGB). A thin run is the surface seen through the blood: fresh blood
// lets through what the game's own blood on a body lets through (wound_glsl.h gameBloodTint; the owner's rule
// "games look": no blood of the mod lets more through), and dried blood lets less red through and is browner. On
// the run's middle line the blood is deeper: there its own colour (the item term's) comes in.
static const char* const bodyRunAtColour = R"glsl(
if (cuRun.x > 0.0) {
    vec3 cuRunThrough = CU_RGB * mix(vec3(0.20, 0.045, 0.028), vec3(0.42, 0.021, 0.004), cuRun.y);
    vec3 cuRunOwn = mix(vec3(0.035, 0.016, 0.011), vec3(0.055, 0.003, 0.002), cuRun.y);
    CU_RGB = mix(CU_RGB, mix(cuRunThrough, cuRunOwn, 0.55 * cuRun.z), cuRun.x);
}
)glsl";
