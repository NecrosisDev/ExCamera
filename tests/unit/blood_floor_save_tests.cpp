// The floor blood of a save as bytes (blood_floor_save.h): what is saved comes back, and bad bytes load nothing.
#include "blood_floor_save.h"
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
Keeper keeper;
std::vector<uint8_t> bytes;

bool near(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

// A play session: blood in area 11 (left at 100 s), blood in area 22 (the player is there at the save, 400 s).
// Returns the volumes: {area 11, area 22}.
struct Volumes { double first, second; };
Volumes play() {
    field.clear();
    keeper = Keeper{};
    field.atFloor(0.f);
    keeper.step(field, 11, 0.0);
    field.deposit(10.f, 10.f, 40.f, 8.f); // a pool
    field.deposit(200.f, 10.f, 2.f, 8.f); // a film
    field.relax(40);
    field.dry(30.f); // some dried blood, so both planes have values
    const double first = field.totalMl();
    keeper.left(field, 100.0);
    field.clear();
    keeper.step(field, 22, 101.0);
    field.atFloor(250.f);
    field.deposit(-500.f, 70.f, 6.f, 3.f);
    return {first, field.totalMl()};
}

void test_a_save_comes_back() {
    const Volumes v = play();
    unsigned dropped = 9;
    encode(keeper.memory, field, keeper.area(), 400.0, bytes, &dropped);
    CHECK(dropped == 0 && bytes.size() > 100 && bytes.size() < 200000); // sparse blood: far less than a tile's 32 KB each
    // The game is closed and started again: the clock is another one (5 s after the start of the program).
    Memory loaded;
    CHECK(decode(bytes.data(), bytes.size(), 5.0, loaded));
    CHECK(loaded.areas() == 2 && loaded.holds(11) && loaded.holds(22));
    // The keeper and the field still hold the blood of before the load: it goes.
    CHECK(keeper.area() == 22 && field.tilesUsed() > 0);
    keeper.replace(std::move(loaded), field, 5.0);
    CHECK(keeper.area() == 0 && field.tilesUsed() == 0);
    // The player is in area 22, as at the save. Its blood is as it was: no time went by for it.
    CHECK(!keeper.step(field, 22, 5.2).arrived); // not before the name is sure
    Keeper::Arrival a = keeper.step(field, 22, 5.6);
    CHECK(a.arrived && a.tiles == 1 && near(a.awaySec, 0.6, 1e-3));
    field.atFloor(250.f);
    CHECK(near(field.totalMl(), v.second, 1e-6) && field.depthAt(-500.f, 70.f) > 0.f);
    // Area 11 was left 300 s before the save. The player goes there 100 s after the load: 400 s of drying.
    keeper.left(field, 105.0);
    field.clear();
    a = keeper.step(field, 11, 105.6);
    CHECK(a.arrived && a.tiles > 0 && near(a.awaySec, 400.6, 1e-2));
    CHECK(near(field.totalMl(), v.first, 1e-4 * v.first));
    // The same blood, with no save between: dried for the same time.
    const double wet = field.wetMl();
    play();
    keeper.left(field, 400.0);
    field.clear();
    keeper.step(field, 11, 500.6);
    CHECK(near(field.wetMl(), wet, 1e-3 * v.first));
}

void test_the_cells_are_exact() {
    play();
    // The field's area only.
    other.clear();
    const Memory none;
    encode(none, field, 22, 0.0, bytes);
    Memory loaded;
    CHECK(decode(bytes.data(), bytes.size(), 0.0, loaded) && loaded.areas() == 1);
    loaded.restore(22, other, 0.0);
    CHECK(other.tilesUsed() == field.tilesUsed() && other.wetMl() == field.wetMl() && other.dryMl() == field.dryMl());
    other.atFloor(250.f);
    field.atFloor(250.f);
    for (float x = -506.f; x <= -494.f; x += 1.f) CHECK(other.depthAt(x, 70.f) == field.depthAt(x, 70.f));
    // An area that is not known (key 0) is not in the snapshot; a field with no blood gives no area.
    encode(none, field, 0, 0.0, bytes);
    CHECK(decode(bytes.data(), bytes.size(), 0.0, loaded) && loaded.areas() == 0);
    field.clear();
    encode(none, field, 22, 0.0, bytes);
    CHECK(bytes.size() == 12 && decode(bytes.data(), bytes.size(), 0.0, loaded) && loaded.areas() == 0);
    // A tile of the field that holds no blood is not in the snapshot (bytes with such a tile are not a save).
    field.atFloor(0.f);
    CHECK(field.restoreTile(5, 5, 0.f, nullptr, nullptr));
    field.deposit(1.f, 1.f, 1.f);
    CHECK(field.tilesUsed() == 2);
    encode(none, field, 22, 0.0, bytes);
    CHECK(decode(bytes.data(), bytes.size(), 0.0, loaded) && loaded.areas() == 1 && loaded.tiles() == 1);
}

void test_bad_bytes_load_nothing() {
    play();
    encode(keeper.memory, field, keeper.area(), 400.0, bytes);
    Memory kept;
    field.clear();
    field.deposit(1.f, 1.f, 1.f);
    kept.save(77, field, 0.0); // what the memory holds before a load
    // Each shorter length is not a save.
    unsigned accepted = 0;
    for (size_t n = 0; n < bytes.size(); n += (n < 64 ? 1 : 97)) accepted += decode(bytes.data(), n, 0.0, kept) ? 1u : 0u;
    CHECK(accepted == 0);
    CHECK(kept.areas() == 1 && kept.holds(77)); // a load that failed changed nothing
    CHECK(!decode(nullptr, 0, 0.0, kept));
    auto broken = [&](size_t at, uint8_t value) {
        std::vector<uint8_t> b = bytes;
        b[at] = value;
        return !decode(b.data(), b.size(), 0.0, kept);
    };
    CHECK(broken(0, 'Y'));    // not this kind of file
    CHECK(broken(4, 2));      // a later version
    CHECK(broken(8, 33));     // more areas than the memory holds
    CHECK(broken(8, 3));      // more areas than the bytes hold
    // The first area's key, age, and tile count are at 12, 20, and 24; its first tile is at 28.
    for (float bad : {-1.f, std::nanf(""), INFINITY}) { // an age that is not a time
        std::vector<uint8_t> b = bytes;
        std::memcpy(b.data() + 20, &bad, 4);
        CHECK(!decode(b.data(), b.size(), 0.0, kept));
    }
    {
        std::vector<uint8_t> b = bytes; // no area has the key 0
        std::memset(b.data() + 12, 0, 8);
        CHECK(!decode(b.data(), b.size(), 0.0, kept));
    }
    {
        std::vector<uint8_t> b = bytes; // an area with no tile
        std::memset(b.data() + 24, 0, 4);
        CHECK(!decode(b.data(), b.size(), 0.0, kept));
    }
    // The first area's tile count: more tiles than a field holds.
    {
        std::vector<uint8_t> b = bytes;
        const uint32_t many = tileLimit + 1;
        std::memcpy(b.data() + 24, &many, 4);
        CHECK(!decode(b.data(), b.size(), 0.0, kept));
    }
    // A run that goes past the end of the plane. The first tile starts at 28: 12 bytes, then the plane's run count, then the run.
    {
        std::vector<uint8_t> b = bytes;
        const uint16_t zeros = 4090;
        std::memcpy(b.data() + 28 + 12 + 2, &zeros, 2);
        CHECK(!decode(b.data(), b.size(), 0.0, kept));
    }
    // A cell's value that is not a depth: negative, not a number, too large.
    const size_t firstValue = 28 + 12 + 2 + 4;
    for (float bad : {-1.f, 0.f, std::nanf(""), maxDepthCm * 2.f}) {
        std::vector<uint8_t> b = bytes;
        std::memcpy(b.data() + firstValue, &bad, 4);
        CHECK(!decode(b.data(), b.size(), 0.0, kept));
    }
    // Bytes after the last area.
    {
        std::vector<uint8_t> b = bytes;
        b.push_back(0);
        CHECK(!decode(b.data(), b.size(), 0.0, kept));
    }
    // The same key two times: one area, written two times, with a count of two.
    {
        play();
        std::vector<uint8_t> one;
        encode(Memory{}, field, 22, 0.0, one);
        Memory good;
        CHECK(decode(one.data(), one.size(), 0.0, good) && good.areas() == 1);
        std::vector<uint8_t> b = one;
        const uint32_t two = 2;
        std::memcpy(b.data() + 8, &two, 4);
        b.insert(b.end(), one.begin() + 12, one.end());
        CHECK(!decode(b.data(), b.size(), 0.0, kept));
        // With another key in the second copy the same bytes are a save: the key was the fault.
        b[one.size()] ^= 1;
        CHECK(decode(b.data(), b.size(), 0.0, good) && good.areas() == 2);
    }
    CHECK(kept.areas() == 1 && kept.holds(77));
    CHECK(decode(bytes.data(), bytes.size(), 0.0, kept) && !kept.holds(77) && kept.areas() == 2); // the good bytes replace it
}

void test_a_ceiling_drops_the_oldest_areas() {
    field.clear();
    keeper = Keeper{};
    // Area 1 has one drop (some bytes). Areas 2 and 3 have a full tile of blood each (about 16 KB of bytes). They
    // were left at 10 s, 20 s, 30 s. The player is in area 4, also with a full tile.
    for (uint64_t k = 1; k <= 4; ++k) {
        keeper.step(field, k, double(k) * 10.0 - 5.0);
        field.atFloor(0.f);
        if (k == 1) field.deposit(3.5f, 3.5f, 0.2f);
        else
            for (int z = 0; z < tileCells; ++z)
                for (int x = 0; x < tileCells; ++x) field.deposit(float(x) + 0.5f, float(z) + 0.5f, 0.01f * float(k));
        if (k < 4) { keeper.left(field, double(k) * 10.0); field.clear(); }
    }
    unsigned dropped = 0;
    encode(keeper.memory, field, keeper.area(), 40.0, bytes, &dropped);
    const size_t all = bytes.size();
    CHECK(dropped == 0 && all > 3u * 16000u);
    Memory loaded;
    CHECK(decode(bytes.data(), bytes.size(), 0.0, loaded) && loaded.areas() == 4);
    // Area 2 does not fit by 1,000 bytes. It is left out, and so is the older area 1, which is small and has room:
    // an area never stays without the areas that are newer.
    encode(keeper.memory, field, keeper.area(), 40.0, bytes, &dropped, all - 1000);
    CHECK(dropped == 2 && bytes.size() <= all - 1000);
    CHECK(decode(bytes.data(), bytes.size(), 0.0, loaded) && loaded.areas() == 2 && loaded.holds(4) && loaded.holds(3) && !loaded.holds(2) && !loaded.holds(1));
    // No room for the field's own area: nothing is in the snapshot, and each area counts as dropped.
    encode(keeper.memory, field, keeper.area(), 40.0, bytes, &dropped, 1000);
    CHECK(dropped == 4 && bytes.size() == 12 && decode(bytes.data(), bytes.size(), 0.0, loaded) && loaded.areas() == 0);
}

void test_the_blood_file_knows_its_save() {
    play();
    std::vector<uint8_t> snapshot, file;
    encode(keeper.memory, field, keeper.area(), 400.0, snapshot);
    const SaveStamp stamp{1914933, 0x01DC1234ABCD5678ull};
    encodeFile(stamp, snapshot, file);
    CHECK(file.size() == snapshot.size() + stampBytes);
    SaveStamp read;
    const uint8_t* at = nullptr;
    size_t size = 0;
    CHECK(fileStamp(file.data(), file.size(), read, &at, &size) && read == stamp && size == snapshot.size());
    Memory loaded;
    CHECK(decode(at, size, 0.0, loaded) && loaded.areas() == 2);
    // Not a blood file: too short, another kind, no stamp.
    CHECK(!fileStamp(file.data(), stampBytes - 1, read) && !fileStamp(nullptr, 0, read));
    CHECK(!fileStamp(snapshot.data(), snapshot.size(), read)); // a snapshot with no stamp
    std::vector<uint8_t> none;
    encodeFile(SaveStamp{}, snapshot, none);
    CHECK(!fileStamp(none.data(), none.size(), read));
    const SaveStamp a{1, 2}, otherMark{1, 3}, otherSize{2, 2}, markOnly{0, 5}, sizeOnly{5, 0};
    CHECK(!(a == otherMark) && !(a == otherSize) && markOnly.known() && sizeOnly.known());
}

void test_a_save_with_no_snapshot_keeps_its_blood() {
    play();
    std::vector<uint8_t> snapshot, file;
    encode(keeper.memory, field, keeper.area(), 400.0, snapshot);
    const SaveStamp first{1000, 11}, second{1040, 12}, another{1000, 99};
    encodeFile(first, snapshot, file);
    const std::vector<uint8_t> before = file;
    // The game writes the save again and the mod can take no snapshot: the blood file follows the save.
    CHECK(restamp(file, first, second));
    SaveStamp read;
    const uint8_t* at = nullptr;
    size_t size = 0;
    CHECK(fileStamp(file.data(), file.size(), read, &at, &size) && read == second);
    CHECK(bloodFileFor(second, read, SaveStamp{}) == BloodFile::save); // the next load finds it
    Memory loaded;
    CHECK(decode(at, size, 0.0, loaded) && loaded.areas() == 2);       // and its blood is as it was
    CHECK(file.size() == before.size() && std::equal(file.begin() + stampBytes, file.end(), before.begin() + stampBytes));
    // A blood file of another state of the save is not given the stamp: its blood is not of this save.
    file = before;
    CHECK(!restamp(file, another, second) && file == before);
    // No stamp before the write (a new save), no stamp after it (the save file is gone), or not a blood file: no change.
    CHECK(!restamp(file, SaveStamp{}, second) && !restamp(file, first, SaveStamp{}) && file == before);
    std::vector<uint8_t> junk(40, 7), empty;
    CHECK(!restamp(junk, first, second) && !restamp(empty, first, second) && !restamp(snapshot, first, second));
}

void test_the_blood_of_the_loaded_save_is_picked() {
    const SaveStamp now{100, 7}, old{90, 5}, another{100, 8}, none{};
    // The game loaded the save as it was last written: the save's blood.
    CHECK(bloodFileFor(now, now, old) == BloodFile::save);
    // The player died: the game put the checkpoint back, so its save file has the checkpoint's stamp.
    CHECK(bloodFileFor(old, now, old) == BloodFile::checkpoint);
    // A checkpoint that was made right at the save: the two are the same blood, the save's file is taken.
    CHECK(bloodFileFor(now, now, now) == BloodFile::save);
    // The game's save is of a state that no blood file is of (it was written while the mod was off, or a new game
    // took the slot): no blood. A file that does not exist is never picked.
    CHECK(bloodFileFor(another, now, old) == BloodFile::none);
    CHECK(bloodFileFor(now, none, none) == BloodFile::none && bloodFileFor(now, none, now) == BloodFile::checkpoint);
    CHECK(bloodFileFor(none, none, none) == BloodFile::none && bloodFileFor(none, now, old) == BloodFile::none);
    CHECK(bloodFileFor(none, now, none) == BloodFile::none && bloodFileFor(none, none, now) == BloodFile::none);
}
} // namespace

int main() {
    test_the_blood_file_knows_its_save();
    test_a_save_with_no_snapshot_keeps_its_blood();
    test_the_blood_of_the_loaded_save_is_picked();
    test_a_save_comes_back();
    test_the_cells_are_exact();
    test_bad_bytes_load_nothing();
    test_a_ceiling_drops_the_oldest_areas();
    if (failures) {
        std::fprintf(stderr, "%d floor save check(s) failed\n", failures);
        return 1;
    }
    std::printf("[PASS] floor save: the blood of a save comes back with its ages, bad bytes load nothing, a ceiling drops the oldest\n");
    return 0;
}
