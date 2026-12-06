// Picture gym: blood on a sword as a liquid (src/blood_item_field.h). Each case runs the mod's own engine-free
// model and writes the grid as map texels (<dir>/blade_<case>.t16: int width, int height, float origin along,
// float origin across, float cell size, then RGBA16 texels, one row for each line across the sword). tools/shader_gym.py draws them with the colour rule of the floor blood.
#include "blood_item_field.h"
#include <cstdio>
#include <string>
#include <vector>

namespace {
using namespace fp::itemfield;
std::string outDir = ".";

// A sword as the game has it: long along Y, wide along X, thin along Z. A pommel, a grip, a guard, and a blade
// that tapers to its tip over the last 14 cm.
std::vector<float> sword() {
    std::vector<float> v;
    auto vertex = [&](float x, float y, float z) { v.insert(v.end(), {0.f, 0.f, x, y, z}); };
    auto part = [&](float halfWide0, float halfWide1, float y0, float y1) {
        for (float z : {0.3f, -0.3f}) {
            vertex(-halfWide0, y0, z); vertex(halfWide0, y0, z); vertex(halfWide1, y1, z);
            vertex(-halfWide0, y0, z); vertex(halfWide1, y1, z); vertex(-halfWide1, y1, z);
        }
    };
    part(1.8f, 1.8f, 0.f, 2.5f);
    part(1.2f, 1.2f, 2.5f, 18.f);
    part(9.f, 9.f, 18.f, 20.f);
    part(1.9f, 1.6f, 20.f, 98.f);
    part(1.6f, 0.15f, 98.f, 112.f);
    return v;
}

// Three cuts with the places and sizes of one play session (wounds-20261203-164534.log, item_mark lines).
void cuts(Field& field) {
    const float a[3] = {-1.0f, 85.9f, 0.f}, b[3] = {-1.6f, 55.7f, 0.f}, c[3] = {1.0f, 103.2f, 0.f};
    field.deposit(a, 8.4f, 1.97f, 1.0f);
    field.deposit(b, 7.7f, 1.86f, 0.8f);
    field.deposit(c, 6.4f, 1.62f, 0.6f);
}

void write(const Field& field, const char* name, unsigned drops) {
    const std::string path = outDir + "/blade_" + name + ".t16";
    FILE* file = nullptr;
    if (fopen_s(&file, path.c_str(), "wb") || !file) return;
    const int size[2] = {field.along(), field.across()};
    std::fwrite(size, sizeof size, 1, file);
    const float grid[3] = {field.originAlong(), field.originAcross(), field.cellCm()};
    std::fwrite(grid, sizeof grid, 1, file);
    for (int j = 0; j < field.across(); ++j)
        for (int i = 0; i < field.along(); ++i) {
            uint16_t texel[4];
            field.texel(i, j, texel);
            std::fwrite(texel, sizeof texel, 1, file);
        }
    std::fclose(file);
    std::printf("blade_%s: in %.2f mL = wet %.2f + dry %.2f + hanging %.3f + dropped %.2f (%u drops) + dried beads %.3f\n", name, field.inMl(),
                field.wetMl(), field.dryMl(), field.hangMl(), field.droppedMl(), drops, field.beadDryMl());
}

// The cuts, then `seconds` with one push (cm/s2 in the sword's frame). The blood dries while it runs.
void poseCase(const char* name, const float accel[3], float seconds) {
    Field field;
    const std::vector<float> mesh = sword();
    if (!field.build(mesh.data(), mesh.size() / 5, 1)) return;
    cuts(field);
    unsigned drops = 0;
    float sinceDry = 0.f;
    for (float t = 0.f; t < seconds; t += 1.f / 60.f) {
        drops += field.step(1.f / 60.f, accel, [](const Drop&) {});
        if ((sinceDry += 1.f / 60.f) >= 1.f) { field.dry(sinceDry); sinceDry = 0.f; }
    }
    write(field, name, drops);
}
} // namespace

int main(int argc, char** argv) {
    if (argc > 1) outDir = argv[1];
    const float g = gravityCmS2;
    const float none[3] = {0.f, 0.f, 0.f}, tipDown[3] = {0.f, g, 0.f}, tipUp[3] = {0.f, -g, 0.f}, level[3] = {g, 0.f, 0.f};
    const float carried[3] = {0.5f * g, -0.85f * g, 0.f};    // held with the tip up and one edge a little down
    const float swing[3] = {0.f, 30.f * g, 0.f};              // 30 g to the tip
    poseCase("0_cuts", none, 0.1f);
    poseCase("tip_down_02s", tipDown, 2.f);
    poseCase("tip_down_10s", tipDown, 10.f);
    poseCase("tip_down_90s", tipDown, 90.f);
    poseCase("tip_up_90s", tipUp, 90.f);
    poseCase("level_30s", level, 30.f);
    poseCase("carried_90s", carried, 90.f);
    poseCase("swing_0.3s", swing, 0.3f);
    return 0;
}
