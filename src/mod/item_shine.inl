// The shine of blood on an item: the item's own shine map, painted from the item's liquid. Included inside
// item_bake.inl, before bakeItemBlood. Render thread, inside bakeItemBlood's paint of one item.
//
// Why: the game's item shader reads the item's second map as three values: red is the strength of the shine, green
// is the gloss (how sharp the highlight is), blue is "metal" (Measured in a shader dump of the playtest build,
// docs/CLOSE-UP-STUDY.md section 6a). Blood in the colour map only is lit as red metal: it shines like the steel
// under it. So where blood covers the item, this paint makes the surface not metal, with a high gloss while the
// blood is wet and a low gloss when it is dry. The game then lights it itself: wet blood has a small sharp glint.
//
// The game has two kinds of shine map (Measured in the same dump: 21 shader forms read it as above, 5 read it as a
// plain colour of the shine with no gloss and no metal). Which kind an item has is not proven. So the clean map is
// looked at one time: a map whose texels are almost all grey is the plain kind and is not painted (`item_shine` in
// the log has the numbers). [BloodTuning] WeaponBloodShine=0 turns this paint off and puts the clean map back.
//
// The clean copy is taken one time for a texture. It is not taken again when the game composes the item again: it
// is not known if the composer writes this map each time, and a copy taken then could hold our own paint.

static const char* const itemShineFragment = R"glsl(
uniform sampler2D baseTex;   // the clean shine map
uniform sampler2D liquidTex; // the item's liquid, as the colour paint has it
uniform vec4 liquidGrid;
uniform vec4 liquidSize;
uniform vec4 liquidLong;
uniform vec4 liquidWide;
uniform float shineOn;       // 0: the clean map only
in vec2 texUv;
in vec3 localPos;
out vec4 fragColor;
void main() {
    vec4 base = textureLod(baseTex, texUv, 0.0);
    vec2 cell = vec2(dot(localPos, liquidLong.xyz) - liquidGrid.x, dot(localPos, liquidWide.xyz) - liquidGrid.y) / liquidGrid.z;
    vec3 map = base.rgb;
    if (shineOn > 0.5 && cell.x > 0.0 && cell.y > 0.0 && cell.x < liquidSize.x && cell.y < liquidSize.y) {
        float height;
        vec4 blood = floorBloodAt(liquidTex, cell, liquidSize.zw, height);
        // The thin film that a run leaves (about 0.003 cm) is a stain on the steel: the steel is still metal under
        // it, and only wet film is glossy. Blood with a body (0.02 cm and more) hides the steel: no metal, and dull
        // when it is dry.
        float cover = smoothstep(0.0, 0.0012, blood.x);
        float body = smoothstep(0.004, 0.02, blood.x);
        float wet = 1.0 - blood.y;
        map.r = mix(base.r, mix(0.15, 0.7, wet), body);
        map.g = mix(mix(base.g, 0.30, body * (1.0 - wet)), 0.97, cover * wet);
        map.b = base.b * (1.0 - body);
    }
    fragColor = vec4(map, base.a);
}
)glsl";
static const char* itemShineSource() { return itemShineFragment; }

// The GL name of the item's own shine map (the second texture of its set); 0 when it has none.
static GLuint itemOwnShineTexture(uintptr_t node, uintptr_t material) {
    if (!readable(material, 0x108)) return 0;
    const uintptr_t set = *reinterpret_cast<const uintptr_t*>(material + 0x100);
    if (!readable(set, 0x28) || *reinterpret_cast<const uintptr_t*>(set + 8) != node) return 0;
    const uintptr_t texture = *reinterpret_cast<const uintptr_t*>(set + 0x18);
    if (!readable(texture, 0x5c) || *reinterpret_cast<const GLenum*>(texture + 0x40) != 0x0DE1 /* TEXTURE_2D */) return 0;
    return *reinterpret_cast<const GLuint*>(texture + field::texture::glName);
}
static GLuint itemOwnShineTextureGuarded(uintptr_t node, uintptr_t material) { // SEH-only frame
    __try { return itemOwnShineTexture(node, material); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// The entry's shine copy is of another texture or another GL context now. `sameContext`: its name is of this GL
// context and can be deleted (a name of an old context is never deleted: it can be a texture of the game now).
static void itemShineForget(ItemTexture& t, bool sameContext) {
    if (t.shinePristine && sameContext) glDeleteTextures(1, &t.shinePristine);
    t.shinePristine = t.shineName = 0;
    t.shineRefused = t.shineLogged = false;
}

// Paints the shine map of `t` from its liquid. The caller (the colour paint) has: the bake framebuffer bound, the
// item's vertices in the bound vertex array, the liquid's texels on unit 1 with unit 1 active, blend and tests off.
// It leaves unit 1 active, as it found it. A map that cannot be painted is left as the game made it.
static void itemShinePaint(gl::Api& g, const WoundSkinGl& s, ItemBakeProgram& program, ItemTexture& t,
                           const float grid[4], const float size[4], const float axes[2][3]) {
    if (!program.shine || t.shineRefused) return;
    const GLuint name = itemOwnShineTextureGuarded(t.node, t.material);
    if (!name || !glIsTexture(name)) return;
    const bool newMap = name != t.shineName; // another texture object: its clean copy is taken (bakeItemBlood zeroes the old copy's name when the GL context is new)
    t.shineName = name;
    if (newMap || !t.shinePristine) {
        GLint width = 0, height = 0, format = 0;
        s.level(name, 0, 0x1000 /* WIDTH */, &width);
        s.level(name, 0, 0x1001 /* HEIGHT */, &height);
        s.level(name, 0, 0x1003 /* INTERNAL_FORMAT */, &format);
        const bool plain = format == 0x8058 /* RGBA8 */ || format == 0x8051 /* RGB8 */;
        if (t.shinePristine) { glDeleteTextures(1, &t.shinePristine); t.shinePristine = 0; }
        if (width < 16 || height < 16 || width > 4096 || height > 4096 || !plain) {
            t.shineRefused = true;
            wd::event("item_shine_refused node=%llx width=%d height=%d format=0x%X", (unsigned long long)t.node, width, height, format);
            return;
        }
        s.stone.create(GL_TEXTURE_2D, 1, &t.shinePristine);
        if (!t.shinePristine) return;
        s.stone.storage(t.shinePristine, 1, GLenum(format), width, height);
        s.stone.parameter(t.shinePristine, 0x2801, 0x2601); // LINEAR: one level
        s.stone.parameter(t.shinePristine, 0x2800, 0x2601);
        s.copy(name, GL_TEXTURE_2D, 0, 0, 0, 0, t.shinePristine, GL_TEXTURE_2D, 0, 0, 0, 0, width, height, 1);
        if (glGetError() != GL_NO_ERROR) {
            while (glGetError() != GL_NO_ERROR) {}
            glDeleteTextures(1, &t.shinePristine);
            t.shinePristine = 0;
            return;
        }
        t.shineWidth = width; t.shineHeight = height;
    }
    g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, name, 0);
    if (g.checkFramebufferStatus(glc::framebuffer) != glc::framebufferComplete) { t.shineRefused = true; return; }
    if (!t.shineLogged) { // the mean of the clean map, one time for each item: steel must have a high blue (metal) value
        t.shineLogged = true;
        unsigned char mean[4]{};
        g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, t.shinePristine, 0);
        std::vector<unsigned char> pixels(size_t(t.shineWidth) * size_t(t.shineHeight) * 4);
        // With a pack buffer bound, glReadPixels writes into that buffer and `pixels` stays 0 (a play session gave a
        // mean of 0, 0, 0 for each sword, which this can be). So no pack buffer is bound for the read.
        GLint packBuffer = 0, packAlignment = 4;
        glGetIntegerv(0x88ED /* PIXEL_PACK_BUFFER_BINDING */, &packBuffer);
        glGetIntegerv(0x0D05 /* PACK_ALIGNMENT */, &packAlignment);
        if (packBuffer && g.bindBuffer) g.bindBuffer(0x88EB /* PIXEL_PACK_BUFFER */, 0);
        glPixelStorei(0x0D05, 1);
        glReadPixels(0, 0, t.shineWidth, t.shineHeight, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        glPixelStorei(0x0D05, packAlignment);
        if (packBuffer && g.bindBuffer) g.bindBuffer(0x88EB, GLuint(packBuffer));
        const bool readOk = glGetError() == GL_NO_ERROR;
        unsigned long long sum[3]{};
        size_t grey = 0;
        for (size_t k = 0; k + 3 < pixels.size(); k += 4) {
            const int r0 = pixels[k], g0 = pixels[k + 1], b0 = pixels[k + 2];
            sum[0] += r0; sum[1] += g0; sum[2] += b0;
            if ((std::max)((std::max)(r0, g0), b0) - (std::min)((std::min)(r0, g0), b0) <= 10) ++grey;
        }
        const size_t texels = (std::max<size_t>)(pixels.size() / 4, 1);
        for (int c = 0; c < 3; ++c) mean[c] = static_cast<unsigned char>(sum[c] / texels);
        const unsigned greyPercent = unsigned(grey * 100 / texels);
        // A map of grey texels is a plain shine colour, not strength / gloss / metal: it is left as the game made it.
        // An empty map (all 0) has nothing to lose: it is painted, so blood gets its shine where the game gives none.
        const bool empty = mean[0] <= 2 && mean[1] <= 2 && mean[2] <= 2;
        t.shineRefused = !readOk || (greyPercent >= 90 && !empty);
        wd::event("item_shine node=%llx tex=%u size=%dx%d mean_strength=%u mean_gloss=%u mean_metal=%u grey_percent=%u empty=%d read_ok=%d pack_buffer=%d painted=%d",
                  (unsigned long long)t.node, name, t.shineWidth, t.shineHeight, unsigned(mean[0]), unsigned(mean[1]), unsigned(mean[2]),
                  greyPercent, empty ? 1 : 0, readOk ? 1 : 0, packBuffer, t.shineRefused ? 0 : 1);
        g.framebufferTexture2D(glc::framebuffer, glc::colorAttachment0, GL_TEXTURE_2D, name, 0);
        if (t.shineRefused) return;
    }
    setViewport(g, 0, 0, t.shineWidth, t.shineHeight);
    glDisable(glc::framebufferSrgb);
    g.useProgram(program.shine);
    g.activeTexture(glc::texture0);
    g.bindTexture(GL_TEXTURE_2D, t.shinePristine);
    if (program.shineBase >= 0) g.uniform1i(program.shineBase, 0);
    if (program.shineLiquid >= 0) g.uniform1i(program.shineLiquid, 1);
    if (program.shineGrid >= 0) g.uniform4f(program.shineGrid, grid[0], grid[1], grid[2], grid[3]);
    if (program.shineSize >= 0) g.uniform4f(program.shineSize, size[0], size[1], size[2], size[3]);
    if (program.shineLong >= 0) g.uniform4f(program.shineLong, axes[0][0], axes[0][1], axes[0][2], 0.f);
    if (program.shineWide >= 0) g.uniform4f(program.shineWide, axes[1][0], axes[1][1], axes[1][2], 0.f);
    if (program.shineOn >= 0) g.uniform1f(program.shineOn, fp::blood::tune(fp::blood::Tune::weaponBloodShine) > 0.5f ? 1.f : 0.f);
    glDrawArrays(GL_TRIANGLES, 0, GLsizei(t.vertices->size() / 5));
    s.mipmap(name);
    wd::hit(wd::item_shine_paints);
    g.activeTexture(glc::texture0 + 1);
}
