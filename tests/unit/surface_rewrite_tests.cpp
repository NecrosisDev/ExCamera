// The mod's surface term inside a game shader's text, and the cell row of a draw (surface_rewrite.h).
// The shader text here is made up for the test. It has only the names that the rule looks for.
#include "surface_rewrite.h"
#include <cstdio>

namespace {
int failures = 0;
void check(bool ok, const char* msg, int line) {
    if (!ok) {
        std::fprintf(stderr, "FAIL (%d): %s\n", line, msg);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

using namespace fp::surface;
const Pieces pieces{"DECL uniform vec4 cuItem;", "AT_NORMAL", "AT_SHINE", "AT_COLOUR"};

std::string lit() {
    return "in vec4 vrPos;\nuniform vec4 Light[9];\nvoid Lighting() { x = 1; }\nvoid main() {\nnrm.x = a;\nnrm.z = dot(v, w);\n"
           "vec3 SpcRGM = texture(SpcTex, t).xyz;\nsmp = texture(DifTex, t);\ndone = 1;\n}\n";
}
bool before(const std::string& s, const char* a, const char* b) {
    const size_t x = s.find(a), y = s.find(b);
    return x != std::string::npos && y != std::string::npos && x < y;
}

void test_the_four_places() {
    std::string out;
    CHECK(rewriteFragment(lit(), pieces, out) == Result::rewritten);
    CHECK(before(out, "void Lighting()", "DECL") && before(out, "DECL", "void main() {"));
    CHECK(before(out, "nrm.z = dot(v, w);", "AT_NORMAL") && before(out, "AT_NORMAL", "vec3 SpcRGM"));
    CHECK(before(out, "texture(SpcTex, t).xyz;", "AT_SHINE") && before(out, "AT_SHINE", "smp = texture(DifTex"));
    CHECK(before(out, "smp = texture(DifTex, t);", "AT_COLOUR") && before(out, "AT_COLOUR", "done = 1;"));
    // Nothing of the first text is lost: with the pieces taken out again, it is the same text.
    std::string back = out;
    for (const char* piece : {"\nDECL uniform vec4 cuItem;\n", "\nAT_NORMAL\n", "\nAT_SHINE\n", "\nAT_COLOUR\n"}) {
        const size_t at = back.find(piece);
        CHECK(at != std::string::npos);
        if (at != std::string::npos) back.erase(at, std::char_traits<char>::length(piece));
    }
    CHECK(back == lit());
    // A text that has the term is not changed a second time.
    std::string again;
    CHECK(rewriteFragment(out, pieces, again) == Result::already && again.empty());
}

void test_a_text_that_does_not_fit_stays() {
    std::string out = "kept";
    auto without = [](std::string s, const char* word) { s.erase(s.find(word), std::char_traits<char>::length(word)); return s; };
    CHECK(rewriteFragment(without(lit(), "uniform vec4 Light[9];\n"), pieces, out) == Result::notLit);
    CHECK(rewriteFragment(without(lit(), "vec3 SpcRGM = texture(SpcTex, t).xyz;\n"), pieces, out) == Result::notLit);
    CHECK(rewriteFragment(without(lit(), "in vec4 vrPos;\n"), pieces, out) == Result::notLit);
    CHECK(rewriteFragment(without(lit(), "nrm.z = dot(v, w);\n"), pieces, out) == Result::noPlace);
    CHECK(rewriteFragment(without(lit(), "smp = texture(DifTex, t);\n"), pieces, out) == Result::noPlace);
    // A place that is there two times is not a place.
    CHECK(rewriteFragment(lit() + "nrm.z = 2;\n", pieces, out) == Result::noPlace);
    // The places in another order: the colour before the shine.
    std::string swapped = lit();
    const std::string shine = "vec3 SpcRGM = texture(SpcTex, t).xyz;\n", colour = "smp = texture(DifTex, t);\n";
    swapped.replace(swapped.find(shine), shine.size() + colour.size(), colour + shine);
    CHECK(rewriteFragment(swapped, pieces, out) == Result::noPlace);
    // A statement with no end.
    CHECK(rewriteFragment(without(lit(), ";\ndone = 1;\n}\n") , pieces, out) == Result::noPlace);
    CHECK(out == "kept"); // a text that stays does not touch the result
}

void test_world_to_local_rows() {
    // A model matrix: a turn of 90 degrees round Z, a scale of 2, and a move. Column by column.
    const float m[16] = {0, 2, 0, 0, -2, 0, 0, 0, 0, 0, 2, 0, 10, 20, 30, 1};
    const float local[3] = {3.5f, 71.25f, -0.4f};
    float w[3], rows[3][4];
    for (int r = 0; r < 3; ++r) w[r] = m[r] * local[0] + m[4 + r] * local[1] + m[8 + r] * local[2] + m[12 + r];
    CHECK(worldToLocalRows(m, rows));
    for (int axis = 0; axis < 3; ++axis)
        CHECK(std::fabs(w[0] * rows[axis][0] + w[1] * rows[axis][1] + w[2] * rows[axis][2] + rows[axis][3] - local[axis]) < 1e-3f);
    // The identity with a move: each row is its axis, and the move comes back with the other sign.
    const float one[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, 6, 7, 1};
    CHECK(worldToLocalRows(one, rows) && rows[0][0] == 1.f && rows[1][1] == 1.f && rows[2][2] == 1.f && rows[0][1] == 0.f);
    CHECK(rows[0][3] == -5.f && rows[1][3] == -6.f && rows[2][3] == -7.f);
    // A matrix that cannot be inverted, one that is almost flat (a determinant of 1e-15), and no matrix.
    const float flat[16] = {1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const float thin[16] = {1e-5f, 0, 0, 0, 0, 1e-5f, 0, 0, 0, 0, 1e-5f, 0, 0, 0, 0, 1};
    CHECK(!worldToLocalRows(flat, rows) && !worldToLocalRows(thin, rows) && !worldToLocalRows(nullptr, rows));
}

// The skin form: the same normal and shine places (and one more name that ends in the normal's name), and the
// colour in another name, one time with `texture(` and one time with `textureLod(`.
const Pieces skinPieces{"DECL uniform vec4 cuItem;", "AT_NORMAL", "AT_SHINE", "AT_COLOUR", "AT_SKIN"};
std::string skin(bool second = true) {
    return std::string("in vec4 vrPos;\nuniform vec4 Light[9];\nvoid main() {\nnrm.z = a;\nSSnrm.z = b;\n"
                       "vec3 SpcRGM = texture(SpcTex, t).xyz;\ndifCol = texture(DifTex, t).rgb;\nmid = 1;\n") +
           (second ? "difCol = textureLod(DifTex, t, 1.5).rgb;\n" : "") + "end = 1;\n}\n";
}
size_t times(const std::string& s, const char* word) { return countOf(s, word); }

void test_the_skin_form() {
    std::string out;
    CHECK(rewriteFragment(skin(), skinPieces, out) == Result::rewritten);
    CHECK(before(out, "nrm.z = a;", "AT_NORMAL") && before(out, "AT_NORMAL", "SSnrm.z = b;")); // at the normal, not at the other name
    CHECK(before(out, "texture(SpcTex, t).xyz;", "AT_SHINE") && before(out, "AT_SHINE", "difCol = texture(DifTex"));
    CHECK(times(out, "AT_SKIN") == 2 && times(out, "AT_COLOUR") == 0 && times(out, "AT_NORMAL") == 1 && times(out, "AT_SHINE") == 1 && times(out, "DECL") == 1);
    const size_t first = out.find("AT_SKIN"), second = out.find("AT_SKIN", first + 1);
    CHECK(out.find("difCol = texture(DifTex, t).rgb;") < first && first < out.find("mid = 1;"));
    CHECK(out.find("difCol = textureLod(DifTex, t, 1.5).rgb;") < second && second < out.find("end = 1;"));
    // Nothing of the first text is lost.
    std::string back = out;
    for (const char* piece : {"\nDECL uniform vec4 cuItem;\n", "\nAT_NORMAL\n", "\nAT_SHINE\n", "\nAT_SKIN\n", "\nAT_SKIN\n"}) {
        const size_t at = back.find(piece);
        CHECK(at != std::string::npos);
        if (at != std::string::npos) back.erase(at, std::char_traits<char>::length(piece));
    }
    CHECK(back == skin());
    // A skin form with one read of the colour gets the piece one time.
    CHECK(rewriteFragment(skin(false), skinPieces, out) == Result::rewritten && times(out, "AT_SKIN") == 1);
    // A caller with no piece for skin leaves a skin form as it is.
    CHECK(rewriteFragment(skin(), pieces, out) == Result::noPlace);
    // Three reads of the colour are not the form that the rule knows.
    CHECK(rewriteFragment(skin() + "difCol = textureLod(DifTex, t, 3.0).rgb;\n", skinPieces, out) == Result::noPlace);
    std::string twice = skin();
    twice.insert(twice.find("mid = 1;"), "difCol = texture(DifTex, t).rgb;\n");
    CHECK(rewriteFragment(twice, skinPieces, out) == Result::noPlace);
    // Only the other name, and no normal of its own: not a place.
    std::string noNormal = skin();
    noNormal.erase(noNormal.find("nrm.z = a;\n"), 11);
    CHECK(rewriteFragment(noNormal, skinPieces, out) == Result::noPlace);
    // The form of items and gear gets its own colour piece, also from a caller that has a piece for skin.
    CHECK(rewriteFragment(lit(), skinPieces, out) == Result::rewritten && times(out, "AT_COLOUR") == 1 && times(out, "AT_SKIN") == 0);
    // The second read before the first: not the order of the form.
    std::string swapped = skin();
    const std::string lod = "difCol = textureLod(DifTex, t, 1.5).rgb;\n";
    swapped.erase(swapped.find(lod), lod.size());
    swapped.insert(swapped.find("difCol = texture(DifTex"), lod);
    CHECK(rewriteFragment(swapped, skinPieces, out) == Result::noPlace);
}
} // namespace

int main() {
    test_the_skin_form();
    test_the_four_places();
    test_a_text_that_does_not_fit_stays();
    test_world_to_local_rows();
    if (failures) {
        std::fprintf(stderr, "%d surface rewrite check(s) failed\n", failures);
        return 1;
    }
    std::printf("[PASS] surface rewrite: the term goes into a lit shader text at four places, or the text stays\n");
    return 0;
}
