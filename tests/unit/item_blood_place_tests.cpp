// Where a mark of blood lies on an item's mesh (item_blood_place.h).
#include "item_blood_place.h"
#include <cstdio>
#include <vector>

namespace {
int failures = 0;

void check(bool ok, const char* msg, int line) {
    if (!ok) {
        std::fprintf(stderr, "FAIL (%d): %s\n", line, msg);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

using namespace fp::itemblood;

// A thin blade along Y: 100 cm long, 5 cm wide along Z, 0.6 cm thick along X. Two faces, each of two triangles.
std::vector<float> blade() {
    std::vector<float> v;
    auto vertex = [&](float x, float y, float z) { v.insert(v.end(), {0.f, 0.f, x, y, z}); };
    for (float x : {0.3f, -0.3f}) {
        vertex(x, 0.f, -2.5f); vertex(x, 0.f, 2.5f); vertex(x, 100.f, 2.5f);
        vertex(x, 0.f, -2.5f); vertex(x, 100.f, 2.5f); vertex(x, 100.f, -2.5f);
    }
    return v;
}

bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }

void test_nearest_on_a_triangle() {
    const float a[3] = {0.f, 0.f, 0.f}, b[3] = {10.f, 0.f, 0.f}, c[3] = {0.f, 10.f, 0.f};
    float out[3];
    const float inside[3] = {2.f, 3.f, 7.f};
    nearestOnTriangle(a, b, c, inside, out);
    CHECK(near(out[0], 2.f) && near(out[1], 3.f) && near(out[2], 0.f)); // straight down onto the face
    const float pastA[3] = {-4.f, -5.f, 1.f};
    nearestOnTriangle(a, b, c, pastA, out);
    CHECK(near(out[0], 0.f) && near(out[1], 0.f));                      // the corner a
    const float pastB[3] = {15.f, -2.f, 0.f};
    nearestOnTriangle(a, b, c, pastB, out);
    CHECK(near(out[0], 10.f) && near(out[1], 0.f));                     // the corner b
    const float pastC[3] = {-1.f, 14.f, 0.f};
    nearestOnTriangle(a, b, c, pastC, out);
    CHECK(near(out[0], 0.f) && near(out[1], 10.f));                     // the corner c
    const float underAb[3] = {5.f, -3.f, 2.f};
    nearestOnTriangle(a, b, c, underAb, out);
    CHECK(near(out[0], 5.f) && near(out[1], 0.f));                      // the edge a-b
    const float leftOfAc[3] = {-3.f, 6.f, 0.f};
    nearestOnTriangle(a, b, c, leftOfAc, out);
    CHECK(near(out[0], 0.f) && near(out[1], 6.f));                      // the edge a-c
    const float beyondBc[3] = {8.f, 8.f, 0.f};
    nearestOnTriangle(a, b, c, beyondBc, out);
    CHECK(near(out[0], 5.f) && near(out[1], 5.f));                      // the edge b-c
}

void test_a_point_off_the_blade_goes_onto_it() {
    const std::vector<float> mesh = blade();
    // A hit point 2.6 cm off the blade's side and 1.3 cm past its edge (values of this size were in a play log).
    const float hit[3] = {2.6f, 88.9f, -3.8f};
    const Snap snap = snapToMesh(mesh.data(), mesh.size() / 5, hit);
    CHECK(snap.found);
    CHECK(near(snap.point[0], 0.3f) && near(snap.point[1], 88.9f) && near(snap.point[2], -2.5f)); // the +X face, at its edge
    CHECK(near(std::fabs(snap.normal[0]), 1.f) && near(snap.normal[1], 0.f) && near(snap.normal[2], 0.f));
    CHECK(std::fabs(snap.distanceCm - std::sqrt(2.3f * 2.3f + 1.3f * 1.3f)) < 1e-3f);
    // From the place on the mesh, the other face is 0.6 cm away: inside the paint step's 1.5 cm.
    CHECK(std::fabs(snap.point[0] - (-0.3f)) < 1.5f);
    // A point on the other side goes to the other face.
    const float other[3] = {-1.2f, 34.4f, 0.5f};
    const Snap back = snapToMesh(mesh.data(), mesh.size() / 5, other);
    CHECK(back.found && near(back.point[0], -0.3f) && near(back.point[1], 34.4f) && near(back.point[2], 0.5f));
    // A point past the tip goes to the tip, and its distance tells that it was far.
    const float far[3] = {0.f, 130.f, 0.f};
    const Snap tip = snapToMesh(mesh.data(), mesh.size() / 5, far);
    CHECK(tip.found && near(tip.point[1], 100.f) && tip.distanceCm > offMeshCm);
}

void test_bad_input() {
    const std::vector<float> mesh = blade();
    const float p[3] = {0.f, 10.f, 0.f}, bad[3] = {NAN, 0.f, 0.f};
    CHECK(!snapToMesh(nullptr, 6, p).found);
    CHECK(!snapToMesh(mesh.data(), 2, p).found);   // less than one face
    CHECK(!snapToMesh(mesh.data(), mesh.size() / 5, bad).found);
    // A face with no area has no say.
    std::vector<float> flat = {0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1};
    CHECK(!snapToMesh(flat.data(), 3, p).found);
}

// The blade above with a guard at its base: 18 cm wide along Z, from Y = -2 to 0.
std::vector<float> sword() {
    std::vector<float> v = blade();
    auto vertex = [&](float x, float y, float z) { v.insert(v.end(), {0.f, 0.f, x, y, z}); };
    for (float x : {0.5f, -0.5f}) {
        vertex(x, -2.f, -9.f); vertex(x, -2.f, 9.f); vertex(x, 0.f, 9.f);
        vertex(x, -2.f, -9.f); vertex(x, 0.f, 9.f); vertex(x, 0.f, -9.f);
    }
    // The grip and the pommel, below the guard: the run must not get there.
    for (float x : {0.5f, -0.5f}) {
        vertex(x, -20.f, -1.f); vertex(x, -20.f, 1.f); vertex(x, -2.f, 1.f);
        vertex(x, -20.f, -1.f); vertex(x, -2.f, 1.f); vertex(x, -2.f, -1.f);
    }
    return v;
}

void test_where_a_drop_leaves() {
    const std::vector<float> mesh = sword();
    const size_t count = mesh.size() / 5;
    const float from[3] = {0.3f, 60.f, 1.f};
    // The tip points down: the blood runs to the tip.
    const float tipDown[3] = {0.f, 1.f, 0.f};
    const DripPlace tip = dripPlace(mesh.data(), count, from, tipDown, 1, 2.5f);
    CHECK(tip.found && near(tip.point[1], 100.f));
    // The tip points up: the blood runs to the guard and stops there. It does not go on to the pommel.
    const float tipUp[3] = {0.f, -1.f, 0.f};
    const DripPlace guard = dripPlace(mesh.data(), count, from, tipUp, 1, 2.5f);
    CHECK(guard.found && guard.point[1] <= 0.f && guard.point[1] >= -2.f - dripSliceCm);
    CHECK(guard.point[1] > -10.f);
    // The tip points up and the sword leans: the drop leaves from the low end of the guard.
    const float lean[3] = {0.f, -0.8f, 0.6f};
    const DripPlace low = dripPlace(mesh.data(), count, from, lean, 1, 2.5f);
    CHECK(low.found && near(low.point[2], 9.f));
    // The blade is level, one edge down: the drop leaves from that edge, below the blood.
    const float level[3] = {0.f, 0.1f, -0.995f};
    const DripPlace edge = dripPlace(mesh.data(), count, from, level, 1, 2.5f);
    CHECK(edge.found && near(edge.point[2], -2.5f) && near(edge.point[1], 60.f)); // this mesh has corners only at its ends
    const float levelUp[3] = {0.f, -0.1f, 0.995f};
    const DripPlace otherEdge = dripPlace(mesh.data(), count, from, levelUp, 1, 2.5f);
    CHECK(otherEdge.found && near(otherEdge.point[2], 2.5f) && near(otherEdge.point[1], 60.f));
    // Bad input.
    const float bad[3] = {NAN, 0.f, 0.f};
    CHECK(!dripPlace(nullptr, count, from, tipDown, 1, 2.5f).found);
    CHECK(!dripPlace(mesh.data(), count, bad, tipDown, 1, 2.5f).found);
    CHECK(!dripPlace(mesh.data(), count, from, tipDown, 3, 2.5f).found);
}
} // namespace

int main() {
    test_nearest_on_a_triangle();
    test_a_point_off_the_blade_goes_onto_it();
    test_bad_input();
    test_where_a_drop_leaves();
    if (failures) {
        std::fprintf(stderr, "%d item blood place check(s) failed\n", failures);
        return 1;
    }
    std::printf("[PASS] item blood place: a hit point goes onto the nearest place of the mesh\n");
    return 0;
}
