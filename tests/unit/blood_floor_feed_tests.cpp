// Floor levels, stains as volume, and the texels of a tile (blood_floor_field.h, blood_floor_feed.h).
#include "blood_floor_feed.h"
#include <cmath>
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

using namespace fp::floorfield;

Field field; // static: its tiles are large

void test_two_floors_at_one_place_do_not_share_blood() {
    field.clear();
    field.atFloor(0.f);
    field.deposit(10.f, 10.f, 35.f);
    field.atFloor(300.f); // a balcony 3 m above
    CHECK(field.depthAt(10.f, 10.f) == 0.f);
    field.deposit(10.f, 10.f, 5.f);
    CHECK(field.tilesUsed() == 2);
    field.relax(1500); // each tile runs on its own floor
    CHECK(std::fabs(field.totalMl() - 40.0) < 0.01);
    field.atFloor(0.f);
    double below = 0.0, above = 0.0;
    for (const Tile& t : field.tiles())
        if (t.used)
            for (float d : t.depth) (std::fabs(t.y) < 1.f ? below : above) += double(d);
    CHECK(std::fabs(below - 35.0) < 0.01 && std::fabs(above - 5.0) < 0.01);
    // A floor that is 20 cm higher at the same place is the same level (a step, an uneven floor).
    field.atFloor(20.f);
    CHECK(field.depthAt(10.f, 10.f) > 0.f);
    // A part on the balcony does not take the blood of the floor below.
    field.atFloor(300.f);
    Contact part;
    for (float x = -30.f; x <= 40.f; x += 1.f) field.sweep(part, x, 10.f, 6.f);
    field.atFloor(0.f);
    below = 0.0;
    for (const Tile& t : field.tiles())
        if (t.used && std::fabs(t.y) < 1.f)
            for (float d : t.depth) below += double(d);
    CHECK(std::fabs(below - 35.0) < 0.01 && part.loadMl > 0.f && part.loadMl <= 5.f);
    // relax leaves the caller's floor as it was: the caller is on a third floor while the two others flow.
    field.atFloor(0.f);
    field.deposit(10.f, 10.f, 5.f);
    field.atFloor(300.f);
    field.deposit(10.f, 10.f, 5.f);
    field.atFloor(600.f);
    CHECK(field.relax(3) >= 2);
    field.deposit(500.f, 500.f, 1.f);
    bool onThird = false;
    for (const Tile& t : field.tiles()) onThird = onThird || (t.used && t.tx == 7 && t.tz == 7 && std::fabs(t.y - 600.f) < 1.f);
    CHECK(onThird);
    field.atFloor(0.f);
}

void test_a_tile_takes_the_highest_floor_seen() {
    // The first blood in a tile lands with a floor value that is 8 cm too low; later blood has the right one.
    field.clear();
    field.atFloor(92.f);
    field.deposit(10.f, 10.f, 35.f);
    field.atFloor(100.f);
    field.deposit(40.f, 10.f, 1.f);
    CHECK(field.tilesUsed() == 1);
    for (const Tile& t : field.tiles()) CHECK(!t.used || std::fabs(t.y - 100.f) < 0.01f);
    // A lower value later does not bring it down.
    field.atFloor(95.f);
    field.deposit(40.f, 12.f, 1.f);
    for (const Tile& t : field.tiles()) CHECK(!t.used || std::fabs(t.y - 100.f) < 0.01f);
    // The flow into the next tile does not carry a height: a new tile gets the height of the tile that gives,
    // and a tile that exists keeps its own.
    field.atFloor(70.f);
    field.deposit(-20.f, 10.f, 0.5f); // the tile to the left, 30 cm lower: the same level
    field.atFloor(100.f);
    field.deposit(1.f, 10.f, 60.f); // near the border: it runs into the left tile
    field.relax(1500);
    bool left = false;
    for (const Tile& t : field.tiles())
        if (t.used && t.tx == -1 && t.tz == 0) { left = true; CHECK(std::fabs(t.y - 70.f) < 0.01f); }
    CHECK(left && field.depthAt(-3.f, 10.f) > 0.f);
    field.atFloor(0.f);
}

void test_a_stain_lands_as_its_volume() {
    using fp::blood::Stain;
    field.clear();
    // A round drop: its volume, over its own outline.
    Stain drop;
    drop.across = drop.along = 1.5f;
    drop.volumeMl = 0.05f;
    depositStain(field, 100.f, 100.f, 0.f, 0.f, drop);
    CHECK(std::fabs(field.totalMl() - 0.05) < 1e-5);
    CHECK(field.depthAt(100.f, 100.f) > 0.f && field.depthAt(101.f, 100.f) > 0.f && field.depthAt(103.f, 100.f) == 0.f);
    // A streak: the same volume along its direction, and not across it.
    field.clear();
    Stain streak;
    streak.across = 0.6f;
    streak.along = 5.f;
    streak.volumeMl = 0.2f;
    depositStain(field, 100.f, 100.f, 0.f, 3.f, streak); // it flew along +z
    CHECK(std::fabs(field.totalMl() - 0.2) < 1e-5);
    CHECK(field.depthAt(100.f, 104.f) > 0.f && field.depthAt(100.f, 96.f) > 0.f);
    CHECK(field.depthAt(104.f, 100.f) == 0.f && field.depthAt(96.f, 100.f) == 0.f);
    CHECK(field.depthAt(100.f, 107.f) == 0.f);
    // A speck smaller than a cell: all of it in one cell.
    field.clear();
    Stain speck;
    speck.across = speck.along = 0.1f;
    speck.volumeMl = 0.001f;
    depositStain(field, 100.5f, 100.5f, 1.f, 0.f, speck);
    CHECK(std::fabs(field.depthAt(100.5f, 100.5f) - 0.001f) < 1e-6f && field.depthAt(101.5f, 100.5f) == 0.f);
    // No volume, or no place: nothing.
    speck.volumeMl = 0.f;
    depositStain(field, 300.f, 300.f, 0.f, 0.f, speck);
    drop.volumeMl = 1.f;
    depositStain(field, NAN, 0.f, 0.f, 0.f, drop);
    CHECK(std::fabs(field.totalMl() - 0.001) < 1e-6);
    // The stains of the tuning table carry a volume.
    for (int cls = 0; cls < 4; ++cls) CHECK(fp::blood::sampleStain(fp::blood::StainClass(cls), 99u, 400.f, 100.f).volumeMl > 0.f);
}

void test_a_mist_lands_as_specks_in_its_fan() {
    field.clear();
    depositMist(field, 200.f, 200.f, 1.f, 0.f, 6.f, 20.f, 0.37f); // a fan 40 cm long along +x and 12 cm wide
    double cells = 0.0;
    float minX = 1e9f, maxX = -1e9f, minZ = 1e9f, maxZ = -1e9f;
    for (const Tile& t : field.tiles())
        if (t.used)
            for (int i = 0; i < tileCells * tileCells; ++i)
                if (t.depth[i] > 0.f) {
                    cells += 1.0;
                    const float x = float(t.tx * tileCells + i % tileCells), z = float(t.tz * tileCells + i / tileCells);
                    minX = (std::min)(minX, x); maxX = (std::max)(maxX, x); minZ = (std::min)(minZ, z); maxZ = (std::max)(maxZ, z);
                }
    CHECK(cells >= 10.0 && cells <= 24.0);                       // 16 to 24 specks; some share a cell
    CHECK(minX >= 179.f && maxX <= 221.f && minZ >= 193.f && maxZ <= 207.f); // inside the fan
    CHECK(maxX - minX > 2.f * (maxZ - minZ) * 0.8f);              // longer along the flight than across it
    // Its volume: 16 to 24 specks of 2 to 6 mm, each a disc 0.3 mm deep.
    const double least = 16.0 * double(fp::blood::stainVolumeMl(0.1f, 0.1f)), most = 24.0 * double(fp::blood::stainVolumeMl(0.3f, 0.3f));
    CHECK(field.totalMl() >= least && field.totalMl() <= most);
    // The one volume rule: an ellipse 0.3 mm deep; sampleStain uses it for a stain that is not a passive drop.
    CHECK(std::fabs(fp::blood::stainVolumeMl(1.f, 2.f) - 3.14159f * 2.f * 0.03f) < 1e-6f);
    const fp::blood::Stain s = fp::blood::sampleStain(fp::blood::StainClass::castOff, 7u, 500.f, 0.f);
    CHECK(std::fabs(s.volumeMl - fp::blood::stainVolumeMl(s.across, s.along)) < 1e-6f);
}

void test_the_texels_of_a_tile() {
    field.clear();
    field.atFloor(150.f);
    field.deposit(5.f, 3.f, 0.16f);  // one cell: 0.16 cm deep
    field.deposit(70.f, 3.f, 0.02f); // a film in the next tile
    field.dry(0.5f * fp::blood::tune(fp::blood::Tune::floorFilmDrySec)); // half of the film's drying time: the film is half dry
    static uint16_t texels[tileCells * tileCells * texelWords];
    unsigned seen = 0;
    field.takeDirty([&](const Tile& t) {
        ++seen;
        encodeTile(t, 100.f, 8000.f, texels);
        const uint16_t* cell = &texels[(3 * tileCells + (t.tx == 0 ? 5 : 6)) * texelWords];
        // Height: (150 - 100) / 8000 + 0.5.
        CHECK(std::abs(int(cell[0]) - int(std::lround((50.f / 8000.f + 0.5f) * 65535.f))) <= 1);
        CHECK(cell[2] == 65535);
        const float depth = float(cell[3]) / 65535.f * depthFullCm, dryShare = float(cell[1]) / 65535.f;
        if (t.tx == 0) {
            CHECK(std::fabs(depth - 0.16f) < 2e-5f);          // drying does not change the depth of all blood
            CHECK(std::fabs(dryShare - 0.01f / 0.16f) < 1e-3f); // 0.01 cm of it is dry
        } else {
            CHECK(std::fabs(depth - 0.02f) < 2e-5f && std::fabs(dryShare - 0.5f) < 1e-3f);
        }
        // A cell with no blood: no depth, and still a texel of the field.
        CHECK(texels[3] == 0 && texels[2] == 65535 && texels[1] == 0);
        int x = 0, z = 0;
        tileTexel(t, 4096, x, z);
        CHECK(x == (t.tx == 0 ? 0 : 64) && z == 0);
    });
    CHECK(seen == 2);
    // A depth above the full value is held to it; a tile left of the origin lies at the map's far side.
    field.clear();
    field.atFloor(0.f);
    field.deposit(-5.f, -5.f, 3.f);
    field.takeDirty([&](const Tile& t) {
        encodeTile(t, 0.f, 8000.f, texels);
        CHECK(texels[((tileCells - 5) * tileCells + (tileCells - 5)) * texelWords + 3] == 65535);
        int x = 0, z = 0;
        tileTexel(t, 4096, x, z);
        CHECK(x == 4096 - 64 && z == 4096 - 64);
    });
}
} // namespace

int main() {
    test_two_floors_at_one_place_do_not_share_blood();
    test_a_tile_takes_the_highest_floor_seen();
    test_a_stain_lands_as_its_volume();
    test_a_mist_lands_as_specks_in_its_fan();
    test_the_texels_of_a_tile();
    if (failures) {
        std::fprintf(stderr, "%d floor feed check(s) failed\n", failures);
        return 1;
    }
    std::printf("[PASS] floor feed: floors keep their own blood, a stain lands as its volume, a tile becomes map texels\n");
    return 0;
}
