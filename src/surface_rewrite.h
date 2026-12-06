// The mod's surface term inside one of the game's own lit fragment shaders. Engine-free.
// docs/RENDER-PROPER-SCOPE.md (milestone M1).
//
// rewriteFragment puts four pieces of the mod's text into a game shader's text. Each place is found by the names
// that the game's text uses, never by a copy of a game line. A text that does not have each place exactly one
// time, in the expected order, is left as it is: the caller then keeps the game's own shader.
// worldToLocalRows turns the game's model matrix of a draw into rows that give the mesh-frame place of a world place.
#pragma once
#include <cmath>
#include <cstddef>
#include <string>

namespace fp::surface {

inline constexpr const char* marker = "cuItem"; // a text that has this word already has the term

struct Pieces {
    const char* declarations; // before `void main() {`: uniforms and functions
    const char* atNormal;     // after the statement that sets `nrm.z`: the surface normal is complete
    const char* atShine;      // after the statement that declares `SpcRGM`: strength, gloss, metal
    const char* atColour;     // after the statement `smp = texture(DifTex ...`: the surface's own colour (items, worn gear)
    // The skin form reads the surface's colour into `difCol`, one time with `texture(` and one time more with
    // `textureLod(` (for the light that goes through skin). This piece goes after each. Null: a skin form is left as it is.
    const char* atColourSkin = nullptr;
};

enum class Result { rewritten, already, notLit, noPlace };

// The one place of `word` in `text`; npos when it is there no time or more than one time.
inline size_t onlyPlace(const std::string& text, const char* word) {
    const size_t at = text.find(word);
    return at == std::string::npos || text.find(word, at + 1) != std::string::npos ? std::string::npos : at;
}
// The same for a word that is a whole name at its start: a place with a letter before it does not count (so
// "nrm.z = " is not found in "SSnrm.z = ").
inline size_t onlyNamePlace(const std::string& text, const char* word) {
    size_t found = std::string::npos;
    for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) {
        const char before = at ? text[at - 1] : ' ';
        if ((before >= 'A' && before <= 'Z') || (before >= 'a' && before <= 'z') || before == '_') continue;
        if (found != std::string::npos) return std::string::npos;
        found = at;
    }
    return found;
}
inline size_t countOf(const std::string& text, const char* word) {
    size_t n = 0;
    for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) ++n;
    return n;
}

inline Result rewriteFragment(const std::string& text, const Pieces& pieces, std::string& out) {
    if (text.find(marker) != std::string::npos) return Result::already;
    // A lit form of the game: it has the lights, the world place of the pixel, and a shine map with three values.
    if (text.find("uniform vec4 Light") == std::string::npos || text.find("vrPos") == std::string::npos ||
        text.find("SpcRGM") == std::string::npos)
        return Result::notLit;
    const size_t mainAt = onlyPlace(text, "void main() {");
    const size_t normalAt = onlyNamePlace(text, "nrm.z = ");
    const size_t shineAt = onlyPlace(text, "vec3 SpcRGM = ");
    if (mainAt == std::string::npos || normalAt == std::string::npos || shineAt == std::string::npos) return Result::noPlace;
    // The colour: the form of items and worn gear has one place. The skin form has one place, or two.
    size_t colourAt[2] = {onlyPlace(text, "smp = texture(DifTex"), std::string::npos};
    const char* colourPiece = pieces.atColour;
    if (colourAt[0] == std::string::npos) {
        if (!pieces.atColourSkin || countOf(text, "smp = texture(DifTex") != 0 || countOf(text, "difCol = textureLod(DifTex") > 1) return Result::noPlace;
        colourAt[0] = onlyPlace(text, "difCol = texture(DifTex");
        colourAt[1] = onlyPlace(text, "difCol = textureLod(DifTex");
        colourPiece = pieces.atColourSkin;
        if (colourAt[0] == std::string::npos) return Result::noPlace;
    }
    // Each piece goes after the end of its statement. The order that the pieces need: the blood is worked out at
    // the normal, then used at the shine and at each colour.
    const size_t starts[4] = {normalAt, shineAt, colourAt[0], colourAt[1]};
    const char* texts[4] = {pieces.atNormal, pieces.atShine, colourPiece, colourPiece};
    size_t ends[4]{};
    size_t last = mainAt;
    int count = 0;
    for (int k = 0; k < 4; ++k) {
        if (starts[k] == std::string::npos) continue; // (only the second colour place can be absent here)
        const size_t end = text.find(';', starts[k]);
        if (end == std::string::npos || !(last < starts[k])) return Result::noPlace;
        ends[count] = end;
        texts[count] = texts[k];
        last = end;
        ++count;
    }
    out.clear();
    out.reserve(text.size() + 8192);
    out.append(text, 0, mainAt).append("\n").append(pieces.declarations).append("\n");
    size_t from = mainAt;
    for (int k = 0; k < count; ++k) {
        out.append(text, from, ends[k] + 1 - from).append("\n").append(texts[k]).append("\n");
        from = ends[k] + 1;
    }
    out.append(text, from, std::string::npos);
    return Result::rewritten;
}
// `model` is the game's model matrix of a draw as OpenGL gives it (16 floats, column by column): world = M * local.
// `rows` gets three rows of four values: local[k] = dot(world, rows[k].xyz) + rows[k].w. So a pixel's world place
// gives its place in the mesh's own frame. False: the matrix cannot be inverted (rows of no use).
inline bool worldToLocalRows(const float model[16], float rows[3][4]) noexcept {
    if (!model) return false;
    double a[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) a[r][c] = double(model[c * 4 + r]);
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (!std::isfinite(det) || std::fabs(det) < 1e-12) return false;
    const double t[3] = {double(model[12]), double(model[13]), double(model[14])};
    float sum = 0.f;
    for (int axis = 0; axis < 3; ++axis) {
        // The row `axis` of the inverse: cofactors of column `axis`, divided by the determinant.
        const int j = (axis + 1) % 3, k = (axis + 2) % 3;
        const double inv[3] = {(a[1][j] * a[2][k] - a[1][k] * a[2][j]) / det, (a[2][j] * a[0][k] - a[2][k] * a[0][j]) / det,
                               (a[0][j] * a[1][k] - a[0][k] * a[1][j]) / det};
        for (int c = 0; c < 3; ++c) rows[axis][c] = float(inv[c]);
        rows[axis][3] = float(-(inv[0] * t[0] + inv[1] * t[1] + inv[2] * t[2]));
        sum += rows[axis][0] + rows[axis][1] + rows[axis][2] + rows[axis][3];
    }
    return std::isfinite(sum);
}

} // namespace fp::surface
