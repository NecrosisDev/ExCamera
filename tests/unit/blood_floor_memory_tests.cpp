// The floor blood of the areas that the player left (blood_floor_memory.h): it comes back as it was, only drier.
#include "blood_floor_memory.h"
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

Field field, other; // static: their tiles are large
Memory memory;

bool near(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

void start() {
    field.clear();
    other.clear();
    memory.clear();
    field.atFloor(0.f);
    other.atFloor(0.f);
}

// A pool, a thin film, and a dried stain, in three tiles.
void scene(Field& f) {
    f.atFloor(0.f);
    f.deposit(10.f, 10.f, 40.f, 8.f);   // a pool: about 0.2 cm deep
    f.deposit(200.f, 10.f, 2.f, 8.f);   // a film: about 0.01 cm
    f.deposit(400.f, -90.f, 1.f, 6.f);
    f.relax(40);
}

void test_blood_comes_back_as_it_was() {
    start();
    scene(field);
    field.dry(100.f); // some of it is dried blood now
    const double wet = field.wetMl(), dry = field.dryMl();
    const float atPool = field.depthAt(10.f, 10.f), atFilmDry = field.dryAt(200.f, 10.f);
    const unsigned tiles = field.tilesUsed();
    CHECK(wet > 1.0 && dry > 0.1 && tiles >= 3);
    CHECK(memory.save(7, field, 50.0) == tiles && memory.areas() == 1 && memory.tiles() == tiles && memory.holds(7));
    field.clear();
    CHECK(field.tilesUsed() == 0);
    double away = -1.0;
    CHECK(memory.restore(7, field, 50.0, &away) == tiles && away == 0.0);
    CHECK(field.tilesUsed() == tiles);
    CHECK(field.wetMl() == wet && field.dryMl() == dry); // the same cells: the sums are the same to the bit
    CHECK(field.depthAt(10.f, 10.f) == atPool && field.dryAt(200.f, 10.f) == atFilmDry);
    CHECK(field.lostMl() == 0.0);
    // The field is the blood now: the memory forgot the area, and a second return adds nothing.
    CHECK(!memory.holds(7) && memory.areas() == 0 && memory.tiles() == 0);
    CHECK(memory.restore(7, field, 60.0) == 0 && field.wetMl() == wet);
}

void test_another_area_gets_nothing() {
    start();
    scene(field);
    CHECK(memory.save(7, field, 0.0) > 0);
    field.clear();
    CHECK(memory.restore(8, field, 10.0) == 0 && field.tilesUsed() == 0 && memory.holds(7));
    // No area (key 0): nothing is kept and nothing comes back.
    scene(field);
    CHECK(memory.save(0, field, 0.0) == 0 && memory.areas() == 1);
    field.clear();
    CHECK(memory.restore(0, field, 10.0) == 0 && field.tilesUsed() == 0);
    // A field with no blood keeps nothing, and removes the older save of its area.
    CHECK(memory.save(7, field, 20.0) == 0 && !memory.holds(7) && memory.tiles() == 0);
}

void test_the_picture_is_made_again() {
    start();
    scene(field);
    const unsigned tiles = memory.save(7, field, 0.0);
    field.clear();
    CHECK(field.takeDirty([](const Tile&) {}) == 0);
    CHECK(memory.restore(7, field, 0.0) == tiles);
    unsigned withBlood = 0;
    CHECK(field.takeDirty([&](const Tile& t) {
        for (float d : t.depth) if (d > 0.f) { ++withBlood; break; }
    }) == tiles);
    CHECK(withBlood == tiles); // each tile came to the picture with its blood
}

void test_time_away_dries_as_time_on_screen() {
    start();
    scene(field);
    scene(other);
    CHECK(field.wetMl() == other.wetMl());
    const double total = field.totalMl();
    // 20 minutes on screen, a second at a time.
    for (int s = 0; s < 1200; ++s) other.dry(1.f);
    // 20 minutes away.
    memory.save(7, field, 100.0);
    field.clear();
    double away = 0.0;
    memory.restore(7, field, 1300.0, &away);
    CHECK(away == 1200.0);
    CHECK(near(field.wetMl(), other.wetMl(), 1e-3 * total) && near(field.dryMl(), other.dryMl(), 1e-3 * total));
    CHECK(near(field.totalMl(), total, 1e-4 * total)); // drying moves blood from wet to dried: none is made or lost
    CHECK(field.dryMl() > 0.5);                       // 20 minutes dried something
    // A film (0.01 cm) is a dry stain after 20 minutes. A pool (0.2 cm) is still wet in its middle.
    CHECK(field.depthAt(200.f, 10.f) == 0.f && field.dryAt(200.f, 10.f) > 0.f);
    CHECK(field.depthAt(10.f, 10.f) > 0.05f);
    // A clock that went back dries nothing.
    memory.save(7, field, 2000.0);
    const double wet = field.wetMl();
    field.clear();
    memory.restore(7, field, 1500.0, &away);
    CHECK(away == 0.0 && field.wetMl() == wet);
}

void test_a_newer_save_replaces_the_older() {
    start();
    scene(field);
    memory.save(7, field, 0.0);
    field.deposit(1000.f, 1000.f, 5.f, 4.f);
    const double wet = field.wetMl();
    const unsigned tiles = field.tilesUsed();
    CHECK(memory.save(7, field, 1.0) == tiles && memory.areas() == 1 && memory.tiles() == tiles);
    field.clear();
    memory.restore(7, field, 1.0);
    CHECK(field.wetMl() == wet);
}

void test_two_floors_at_one_place_come_back_as_two() {
    start();
    field.atFloor(0.f);
    field.deposit(10.f, 10.f, 3.f, 4.f);
    field.atFloor(300.f); // a balcony above it
    field.deposit(10.f, 10.f, 9.f, 4.f);
    field.atFloor(0.f);
    const float low = field.depthAt(10.f, 10.f);
    field.atFloor(300.f);
    const float high = field.depthAt(10.f, 10.f);
    CHECK(low > 0.f && high > 2.f * low && field.tilesUsed() == 2);
    CHECK(memory.save(7, field, 0.0) == 2);
    field.clear();
    field.atFloor(150.f); // the player comes in at another height
    CHECK(memory.restore(7, field, 0.0) == 2 && field.tilesUsed() == 2);
    field.atFloor(0.f);
    CHECK(field.depthAt(10.f, 10.f) == low);
    field.atFloor(300.f);
    CHECK(field.depthAt(10.f, 10.f) == high);
}

void test_two_areas_do_not_mix() {
    start();
    field.deposit(10.f, 10.f, 3.f, 4.f);
    const double a = field.wetMl();
    memory.save(1, field, 0.0);
    field.clear();
    field.deposit(10.f, 10.f, 11.f, 4.f); // the same place in another area
    const double b = field.wetMl();
    memory.save(2, field, 5.0);
    field.clear();
    CHECK(memory.areas() == 2);
    memory.restore(1, field, 5.0);
    CHECK(field.wetMl() + field.dryMl() > 0.0 && near(field.totalMl(), a, 1e-6) && memory.holds(2));
    field.clear();
    memory.restore(2, field, 5.0);
    CHECK(near(field.totalMl(), b, 1e-6));
}

void test_a_full_memory_forgets_the_oldest_area() {
    start();
    // More areas than the memory holds: the area that was left first goes.
    for (unsigned k = 1; k <= savedAreaLimit + 1; ++k) {
        field.clear();
        field.atFloor(0.f);
        field.deposit(float(k) * 100.f, 0.f, 1.f, 2.f);
        CHECK(memory.save(k, field, double(k)) > 0);
    }
    CHECK(memory.areas() == savedAreaLimit && memory.evicted() == 1);
    CHECK(!memory.holds(1) && memory.holds(2) && memory.holds(savedAreaLimit + 1));
    // More tiles than the memory holds: three areas of 1,000 tiles each. The oldest goes, whole.
    memory.clear();
    const unsigned evictedBefore = memory.evicted();
    for (unsigned k = 1; k <= 3; ++k) {
        field.clear();
        field.atFloor(0.f);
        for (int i = 0; i < 1000; ++i) field.deposit(float(i % 40) * 64.f + 5.f, float(i / 40) * 64.f + 5.f, 0.5f);
        CHECK(field.tilesUsed() == 1000);
        CHECK(memory.save(k, field, double(k)) == 1000);
    }
    CHECK(memory.tiles() == 2000 && memory.areas() == 2 && memory.evicted() == evictedBefore + 1);
    CHECK(!memory.holds(1) && memory.holds(2) && memory.holds(3));
    field.clear();
    CHECK(memory.restore(3, field, 3.0) == 1000 && near(field.totalMl(), 500.0, 1e-3) && memory.tiles() == 1000);
}

void test_new_blood_on_a_saved_place_stays() {
    start();
    field.deposit(10.f, 10.f, 3.f, 4.f);
    const double saved = field.totalMl();
    memory.save(7, field, 0.0);
    field.clear();
    // Blood lands in the first moment after the load, on the place of a saved tile, before the saved blood is back.
    field.deposit(20.f, 20.f, 1.f);
    const float fresh = field.depthAt(20.f, 20.f);
    CHECK(memory.restore(7, field, 0.0) == 0 && field.tilesUsed() == 1);
    CHECK(field.depthAt(20.f, 20.f) == fresh && field.depthAt(10.f, 10.f) == 0.f); // the new blood stays as it is
    CHECK(near(field.lostMl(), saved, 1e-6));                                      // the saved blood is counted as lost
}

Keeper keeper;

void startKeeper() {
    start();
    keeper = Keeper{};
}

void test_leave_and_return() {
    startKeeper();
    // The start of play: the area is known at once, and nothing comes back.
    Keeper::Arrival a = keeper.step(field, 11, 0.0);
    CHECK(a.arrived && !a.swapped && a.tiles == 0 && keeper.area() == 11);
    CHECK(!keeper.step(field, 11, 1.0).arrived); // the same area: nothing to do
    scene(field);
    const double total = field.totalMl();
    const unsigned tiles = field.tilesUsed();
    // The player goes through a door. The game still gives the old name for a moment: nothing comes back yet.
    CHECK(keeper.left(field, 100.0) == tiles && keeper.area() == 0);
    field.clear();
    CHECK(!keeper.step(field, 11, 100.2).arrived && field.tilesUsed() == 0);
    a = keeper.step(field, 22, 100.6);
    CHECK(a.arrived && !a.swapped && a.tiles == 0 && field.tilesUsed() == 0 && keeper.memory.holds(11));
    field.deposit(10.f, 10.f, 5.f, 3.f); // a fight in the second area
    const double second = field.totalMl();
    // Back to the first area 20 minutes later.
    keeper.left(field, 1300.0);
    field.clear();
    a = keeper.step(field, 11, 1300.6);
    CHECK(a.arrived && a.tiles == tiles && near(a.awaySec, 1200.6, 1e-6));
    CHECK(near(field.totalMl(), total, 1e-4 * total) && field.dryMl() > 0.5);
    CHECK(keeper.memory.holds(22) && !keeper.memory.holds(11));
    // And the second area again: its blood, not the first area's.
    keeper.left(field, 1400.0);
    field.clear();
    a = keeper.step(field, 22, 1401.0);
    CHECK(a.arrived && a.tiles == 1 && near(field.totalMl(), second, 1e-4 * second));
}

void test_the_same_room_again() {
    startKeeper();
    keeper.step(field, 5, 0.0);
    scene(field);
    const double total = field.totalMl();
    // The arena makes the room again for the next fight: the name is the same.
    keeper.left(field, 60.0);
    field.clear();
    CHECK(!keeper.step(field, 5, 60.25).arrived && field.tilesUsed() == 0); // not before the name is sure
    const Keeper::Arrival a = keeper.step(field, 5, 60.5);
    CHECK(a.arrived && a.tiles > 0 && near(field.totalMl(), total, 1e-4 * total));
}

void test_a_late_name_puts_the_blood_right() {
    startKeeper();
    keeper.step(field, 11, 0.0);
    scene(field);
    const double total = field.totalMl();
    keeper.left(field, 10.0);
    field.clear();
    // The load is slow: half a second after the scene change the game still gives the old name. The old area's
    // blood comes into the field. Then the new name comes: that blood goes back to its own area.
    Keeper::Arrival a = keeper.step(field, 11, 10.6);
    CHECK(a.arrived && a.tiles > 0);
    a = keeper.step(field, 22, 12.0);
    CHECK(a.arrived && a.swapped && a.tiles == 0 && field.tilesUsed() == 0 && keeper.area() == 22);
    CHECK(keeper.memory.holds(11));
    keeper.left(field, 50.0);
    field.clear();
    a = keeper.step(field, 11, 51.0);
    CHECK(a.arrived && near(field.totalMl(), total, 1e-4 * total));
}

void test_no_area_and_forget() {
    startKeeper();
    keeper.step(field, 11, 0.0);
    scene(field);
    // The key is not readable for a time: nothing changes.
    CHECK(!keeper.step(field, 0, 5.0).arrived && keeper.area() == 11 && field.tilesUsed() > 0);
    keeper.left(field, 10.0);
    field.clear();
    CHECK(keeper.memory.areas() == 1);
    keeper.forget(); // Wounds off, or a stop of the mod
    CHECK(keeper.memory.areas() == 0 && keeper.area() == 0);
    CHECK(keeper.step(field, 11, 20.0).tiles == 0 && field.tilesUsed() == 0);
}

void test_area_names() {
    char name[17];
    const char a[16] = "exanima02", b[16] = "exanima01", arena[16] = "arena3";
    CHECK(areaKeyOf(a, name) != 0 && std::strcmp(name, "exanima02") == 0);
    CHECK(areaKeyOf(a) == areaKeyOf(a) && areaKeyOf(a) != areaKeyOf(b) && areaKeyOf(a) != areaKeyOf(arena));
    const char full[16] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o', 'p'}; // no zero at the end
    CHECK(areaKeyOf(full, name) != 0 && std::strlen(name) == 16);
    const char none[16] = {};
    CHECK(areaKeyOf(none, name) == 0 && name[0] == 0);
    char afterZero[16] = "abc";
    afterZero[8] = 'x'; // text after the end: not a name
    CHECK(areaKeyOf(afterZero) == 0);
    char binary[16] = "abc";
    binary[1] = static_cast<char>(static_cast<unsigned char>(0x90)); // a pointer's byte: not a name
    CHECK(areaKeyOf(binary) == 0);
    binary[1] = 7;
    CHECK(areaKeyOf(binary) == 0);
}
} // namespace

int main() {
    test_new_blood_on_a_saved_place_stays();
    test_leave_and_return();
    test_the_same_room_again();
    test_a_late_name_puts_the_blood_right();
    test_no_area_and_forget();
    test_area_names();
    test_blood_comes_back_as_it_was();
    test_another_area_gets_nothing();
    test_the_picture_is_made_again();
    test_time_away_dries_as_time_on_screen();
    test_a_newer_save_replaces_the_older();
    test_two_floors_at_one_place_come_back_as_two();
    test_two_areas_do_not_mix();
    test_a_full_memory_forgets_the_oldest_area();
    if (failures) {
        std::fprintf(stderr, "%d floor memory check(s) failed\n", failures);
        return 1;
    }
    std::printf("[PASS] floor memory: blood of an area comes back as it was, time away dries it, areas do not mix\n");
    return 0;
}
