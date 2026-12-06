// Picture gym: the floor as a volume field (blood_floor_field.h) on scripted cases.
// tools/shader_gym.py builds and runs this program. It writes <dir>/<case>.t16 for each case: int32 width,
// int32 height, float x0, float z0, then width*height map texels (4 x uint16: blood_floor_feed.h encodeTile),
// row by row. So the gym draws what the game's floor map would hold.
#include "blood_floor_feed.h"
#include "blood_surface_sim.h"
#include "motion.h"
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

namespace {
using namespace fp::floorfield;

Field field;
std::string outDir;
const float dt = 0.02f; // the contact step runs at about 50 Hz

// The wound's loss in this step, from the same bleed-out curve as the mod (blood_surface_sim.h).
float bledMl(float t) {
    const auto now = fp::blood::evaluateDownedPool(true, t, 0.f, 1.0f, 0.8f);
    const auto before = fp::blood::evaluateDownedPool(true, t - dt, 0.f, 1.0f, 0.8f);
    return (std::max)(now.volumeMl - before.volumeMl, 0.f);
}

void write(const char* name, double carriedMl, double inMl, double relaxMs, unsigned relaxCalls) {
    int x0 = 1 << 30, z0 = 1 << 30, x1 = -(1 << 30), z1 = -(1 << 30);
    for (const Tile& t : field.tiles()) {
        if (!t.used) continue;
        x0 = (std::min)(x0, t.tx * tileCells); z0 = (std::min)(z0, t.tz * tileCells);
        x1 = (std::max)(x1, (t.tx + 1) * tileCells); z1 = (std::max)(z1, (t.tz + 1) * tileCells);
    }
    const int w = x1 - x0, h = z1 - z0;
    std::vector<uint16_t> image(size_t(w) * size_t(h) * texelWords, 0);
    static uint16_t texels[tileCells * tileCells * texelWords];
    for (const Tile& t : field.tiles()) {
        if (!t.used) continue;
        encodeTile(t, 0.f, 8000.f, texels);
        for (int iz = 0; iz < tileCells; ++iz)
            std::memcpy(&image[(size_t(t.tz * tileCells + iz - z0) * size_t(w) + size_t(t.tx * tileCells - x0)) * texelWords],
                        &texels[size_t(iz) * tileCells * texelWords], sizeof(uint16_t) * tileCells * texelWords);
    }
    const std::string path = outDir + "/" + name + ".t16";
    FILE* file = nullptr;
    if (fopen_s(&file, path.c_str(), "wb") || !file) return;
    const float origin[2] = {float(x0), float(z0)};
    std::fwrite(&w, 4, 1, file); std::fwrite(&h, 4, 1, file); std::fwrite(origin, 4, 2, file);
    std::fwrite(image.data(), sizeof(uint16_t), image.size(), file);
    std::fclose(file);
    std::printf("%s tiles=%u in_ml=%.1f floor_ml=%.1f carried_ml=%.1f lost_ml=%.2f relax_ms_each=%.3f\n", name, field.tilesUsed(), inMl,
                field.totalMl(), carriedMl, field.lostMl(), relaxCalls ? relaxMs / relaxCalls : 0.0);
}

// One wound bleeds at (x, z) for `seconds`. The pool forms by itself.
void restCase(const char* name, int wounds, float apartCm, float seconds) {
    field.clear();
    double in = 0.0;
    for (float t = dt; t < seconds; t += dt) {
        for (int k = 0; k < wounds; ++k) {
            const float ml = bledMl(t);
            field.deposit(apartCm * float(k), 0.f, ml);
            in += ml;
        }
        field.relax(2);
    }
    write(name, 0.0, in, 0.0, 0);
}

// The body lies and bleeds, then it is pulled. `parts` of it touch the floor (tests/gym/motion.h).
void dragCase(const char* name, float restSec, int parts, bool tumble) {
    field.clear();
    Contact contact[gym::tumbleParts];
    double in = 0.0, relaxMs = 0.0;
    unsigned relaxCalls = 0;
    const float speed = 60.f, total = restSec + 300.f / speed;
    for (float t = dt; t < total; t += dt) {
        const float travel = gym::dragTravel(t, restSec, speed);
        const gym::PartAt wound = gym::dragTorso(travel); // the wound is on the torso: blood lands under it
        const float ml = bledMl(t);
        field.deposit(wound.x, wound.z, ml);
        in += ml;
        if (t >= restSec)
            for (int p = 0; p < parts; ++p) {
                const gym::PartAt at = tumble ? gym::tumblePart(p, travel, t - restSec) : gym::dragTorso(travel);
                if (at.down) field.sweep(contact[p], at.x, at.z, gym::tumbleRadius[p]);
                else Field::lift(contact[p]);
            }
        const auto begin = std::chrono::steady_clock::now();
        field.relax(2);
        relaxMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        ++relaxCalls;
    }
    double carried = 0.0;
    for (const Contact& c : contact) carried += double(c.loadMl);
    write(name, carried, in, relaxMs, relaxCalls);
}

// A fighter walks through a pool that is 20 s old: a foot is on the floor for 0.5 s at each place.
void stepsCase(const char* name) {
    field.clear();
    double in = 0.0;
    for (float t = dt; t < 20.f; t += dt) {
        const float ml = bledMl(t);
        field.deposit(0.f, 0.f, ml);
        in += ml;
        field.relax(2);
    }
    Contact feet[2];
    for (int step = 0; step < 8; ++step) {
        Contact& foot = feet[step & 1];
        const float x = -68.f + 68.f * float(step), z = (step & 1) ? 4.f : -4.f;
        Field::lift(foot);
        for (int k = 0; k < 25; ++k) { // 0.5 s on the floor, with the small slide of a planted foot
            field.sweep(foot, x + 0.06f * float(k), z, 5.f);
            field.relax(2);
        }
    }
    write(name, double(feet[0].loadMl) + double(feet[1].loadMl), in, 0.0, 0);
}
// A fight's drops over a floor of 6 m by 6 m: 500 stains of the four classes, as sampleStain makes them
// (blood_fluid.h). Each one lands in the field as its volume.
void fightCase(const char* name) {
    field.clear();
    uint32_t state = 4242u;
    auto next = [&] { state = state * 1664525u + 1013904223u; return float((state >> 8) & 0xFFFFu) / 65535.f; };
    double in = 0.0;
    for (unsigned n = 0; n < 500; ++n) {
        const float pick = next();
        const fp::blood::StainClass cls = pick < 0.35f ? fp::blood::StainClass::passiveDrop : pick < 0.70f ? fp::blood::StainClass::impact
                                          : pick < 0.90f ? fp::blood::StainClass::castOff : fp::blood::StainClass::arterial;
        const float speed = cls == fp::blood::StainClass::passiveDrop ? 0.f : 200.f + 500.f * next();
        const fp::blood::Stain stain = fp::blood::sampleStain(cls, n * 2654435761u + 17u, speed, 80.f + 80.f * next());
        // The drops fall in groups (round a wound, along a swing), not evenly over the floor.
        const float groupX = 300.f * std::floor(next() * 3.f) / 3.f, groupZ = 300.f * std::floor(next() * 3.f) / 3.f;
        const float x = groupX + 160.f * next() - 300.f, z = groupZ + 160.f * next() - 300.f;
        const float angle = 6.2831853f * next();
        const bool flew = cls != fp::blood::StainClass::passiveDrop && stain.along > stain.across * 1.15f;
        const float dx = flew ? std::cos(angle) : 0.f, dz = flew ? std::sin(angle) : 0.f;
        depositStain(field, x, z, dx, dz, stain);
        in += double(stain.volumeMl);
        (void)next(); // one value went to the stamp model's line here: the fight stays the same fight
        if (n % 10u == 0u) field.relax(1);
    }
    field.relax(200);
    write(name, 0.0, in, 0.0, 0);
}
} // namespace

int main(int argc, char** argv) {
    outDir = argc > 1 ? argv[1] : ".";
    restCase("field_pool", 1, 0.f, 40.f);
    restCase("field_merge", 2, 22.f, 40.f);
    dragCase("field_drag_pooled", 40.f, 1, false);
    dragCase("field_tumble", 40.f, gym::tumbleParts, true);
    {   // The cost of a long session: every tile in use.
        field.clear();
        for (unsigned k = 0; k < tileLimit; ++k) field.deposit(float(k % 32u) * 64.f + 30.f, float(k / 32u) * 64.f + 30.f, 35.f);
        {   // Four bodies of 18 parts walk over a part of the floor with no blood: the cost of one contact step.
            Contact parts[72];
            const auto t0 = std::chrono::steady_clock::now();
            for (int step = 0; step < 500; ++step)
                for (int p = 0; p < 72; ++p) field.sweep(parts[p], -3000.f - float(p) * 20.f + float(step) * 1.2f, -3000.f - float(p % 7) * 15.f, 6.f);
            std::printf("dry_contacts: 72 parts, ms for each step=%.4f\n",
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 500.0);
        }
        auto begin = std::chrono::steady_clock::now();
        for (int k = 0; k < 20; ++k) field.relax(2);
        const double moving = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count() / 20.0;
        for (int k = 0; k < 2500; ++k) field.relax(2);
        begin = std::chrono::steady_clock::now();
        unsigned stepped = 0;
        for (int k = 0; k < 20; ++k) stepped += field.relax(2);
        std::printf("full_field tiles=%u relax_ms_each: all_moving=%.3f at_rest=%.4f (tiles stepped at rest: %u)\n", field.tilesUsed(), moving,
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count() / 20.0, stepped);
    }
    stepsCase("field_steps");
    fightCase("field_fight");
    return 0;
}
