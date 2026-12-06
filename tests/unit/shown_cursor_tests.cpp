// The shown cursor (shown_cursor.h): the pointer while the game's Cursor Look shows the cursor.
// The rule changed after the play test of the first fix (owner, 2026-12-04): the pointer is free on the whole
// screen and the view turns only at the screen's edge. The tests of the old rule (pointer kept in the aim oval,
// the same turn as the hidden cursor inside the screen) are replaced, not weakened: that rule is gone.
#include "shown_cursor.h"
#include <algorithm>
#include <cstdint>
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

constexpr unsigned settingsBit = 1u << 0, shownBit = 1u << 1, panelBit = 1u << 2; // as in mod/state.inl
constexpr long width = 1920, height = 1080, centerX = 960, centerY = 540;
constexpr float ovalHalfWidth = 480.f, ovalHalfHeight = 270.f; // the aim oval: 25 % of the screen
const long band = fp::shownEdgeBand(height);
const long limitX = fp::shownCursorLimit(width, band), limitY = fp::shownCursorLimit(height, band);

// The system pointer and the mod, as mod/aim_update.inl runs them for one frame with the cursor shown.
struct Shown {
    fp::ShownCursor state;
    fp::AimBox box;
    long cursorX = centerX, cursorY = centerY; // the system pointer
    int writes = 0;                            // SetCursorPos calls
    float turnX = 0.f, turnY = 0.f;            // what turns the view in this frame
    float moveX = 0.f, moveY = 0.f;            // the whole mouse move of this frame
    void frame(long mouseX, long mouseY) {
        // The system moves the pointer with the mouse and stops it at the true edge of the screen.
        cursorX = (std::min)((std::max)(cursorX + mouseX, 0L), width - 1);
        cursorY = (std::min)((std::max)(cursorY + mouseY, 0L), height - 1);
        step();
    }
    void place(long x, long y) { // a pointer that is anywhere, also outside the game window
        cursorX = x;
        cursorY = y;
        step();
    }
    void step() {
        const fp::ShownCursorStep s = fp::shownCursorStep(state, box, cursorX, cursorY, centerX, centerY, limitX,
                                                          limitY, ovalHalfWidth, ovalHalfHeight);
        turnX = s.turnX;
        turnY = s.turnY;
        moveX = s.moveX;
        moveY = s.moveY;
        if (s.write) {
            cursorX = s.x;
            cursorY = s.y;
            ++writes;
        }
    }
};

bool inOval(float x, float y) {
    const double nx = double(x) / ovalHalfWidth, ny = double(y) / ovalHalfHeight;
    return nx * nx + ny * ny <= 1.0 + 1e-4;
}

// The band and the limit: one place for the numbers (shown_cursor.h).
void test_the_edge_band_values() {
    CHECK(band == 27); // 2.5 % of 1080
    CHECK(fp::shownEdgeBand(200) == fp::shownEdgeBandMinPixels);
    CHECK(limitX == 960 - 27 && limitY == 540 - 27);
    CHECK(fp::shownCursorLimit(40, 27) == 1); // never zero or negative
}

// Jitter: a mouse that does not move must turn nothing and must not move the pointer, at each place: in the
// middle, on a button at the bottom middle, at each edge after a hard push, and in a corner.
void test_a_still_mouse_turns_nothing_and_writes_nothing() {
    const long pushes[][2] = {{0, 0},     {37, -11},  {0, 480},    {5000, 0},    {-5000, 0},
                              {0, 5000},  {0, -5000}, {5000, 5000}, {-5000, -5000}, {5000, -5000}};
    for (const auto& push : pushes) {
        Shown s;
        s.frame(0, 0);
        s.frame(13, 7);
        for (int i = 0; i < 40; ++i) s.frame(push[0], push[1]); // push as far as it goes
        const int writes = s.writes;
        const long x = s.cursorX, y = s.cursorY;
        const fp::AimBox box = s.box;
        for (int i = 0; i < 200; ++i) {
            s.frame(0, 0);
            CHECK(s.turnX == 0.f && s.turnY == 0.f);
            CHECK(s.moveX == 0.f && s.moveY == 0.f);
        }
        CHECK(s.writes == writes);
        CHECK(s.cursorX == x && s.cursorY == y);
        CHECK(s.box.x == box.x && s.box.y == box.y);
    }
}

// The fault of the first fix: the Next Fight button (bottom middle of the screen, outside the aim oval) could
// not be reached. The pointer goes there, pixel for pixel, with no turn of the view and no write of the pointer.
void test_the_pointer_reaches_the_bottom_middle_with_no_turn() {
    Shown s;
    s.frame(0, 0);
    long wantX = centerX, wantY = centerY;
    for (int i = 0; i < 48; ++i) { // 480 pixels down: 44 % of the screen height below the centre
        s.frame(i % 2 ? 3 : -3, 10);
        wantX += i % 2 ? 3 : -3;
        wantY += 10;
        CHECK(s.turnX == 0.f && s.turnY == 0.f);
        CHECK(s.cursorX == wantX && s.cursorY == wantY);
        CHECK(s.moveY == 10.f);
    }
    CHECK(s.writes == 0);
    CHECK(s.cursorY == centerY + 480 && s.cursorY > centerY + long(ovalHalfHeight)); // well outside the oval
    // The same for each other place inside the limit: a walk over the screen turns nothing.
    uint32_t seed = 20261204u;
    for (int i = 0; i < 4000; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const long x = long((seed >> 8) % uint32_t(2 * limitX + 1)) - limitX;
        seed = seed * 1664525u + 1013904223u;
        const long y = long((seed >> 8) % uint32_t(2 * limitY + 1)) - limitY;
        s.place(centerX + x, centerY + y);
        CHECK(s.turnX == 0.f && s.turnY == 0.f);
    }
    CHECK(s.writes == 0);
}

// The view turns at each edge of the screen, by what the mouse pushed into the band, and on that axis only.
void test_the_view_turns_at_each_screen_edge_and_not_inside() {
    const struct { long dx, dy; } edges[] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (const auto& e : edges) {
        Shown s;
        s.frame(0, 0);
        const long limit = e.dx ? limitX : limitY;
        s.frame(e.dx * (limit - 5), e.dy * (limit - 5)); // 5 pixels inside the limit
        CHECK(s.turnX == 0.f && s.turnY == 0.f && s.writes == 0);
        s.frame(e.dx * 5, e.dy * 5); // exactly on the limit
        CHECK(s.turnX == 0.f && s.turnY == 0.f && s.writes == 0);
        s.frame(e.dx * 9, e.dy * 9); // 9 pixels into the band
        CHECK(s.turnX == float(e.dx * 9) && s.turnY == float(e.dy * 9));
        CHECK(s.writes == 1);
        CHECK(s.cursorX == centerX + e.dx * limitX * (e.dx ? 1 : 0) && s.cursorY == centerY + e.dy * limitY * (e.dy ? 1 : 0));
        // A harder push than the band: the system stops the pointer at the true edge, so the turn is the band.
        s.frame(e.dx * 500, e.dy * 500);
        const float most = float(e.dx ? (e.dx > 0 ? width - 1 - centerX - limitX : centerX - limitX)
                                      : (e.dy > 0 ? height - 1 - centerY - limitY : centerY - limitY));
        CHECK(s.turnX == float(e.dx) * most && s.turnY == float(e.dy) * most);
        CHECK(most >= float(band - 1) && most <= float(band));
        // A slide along the edge with no push outward turns nothing.
        s.frame(e.dy * 40, e.dx * 40);
        CHECK(s.turnX == 0.f && s.turnY == 0.f);
        // Away from the edge: no turn, and the pointer moves freely again.
        s.frame(-e.dx * 30, -e.dy * 30);
        CHECK(s.turnX == 0.f && s.turnY == 0.f);
        CHECK(s.writes == 2);
    }
}

// A game window on a larger desktop: the pointer can be outside the window. On the first frame it only comes
// inside (no turn). Later, what is outside the limit turns the view and the pointer is put back.
void test_a_pointer_outside_the_window() {
    Shown first;
    first.place(centerX + 3000, centerY - 2000);
    CHECK(first.turnX == 0.f && first.turnY == 0.f);
    CHECK(first.writes == 1);
    CHECK(first.cursorX == centerX + limitX && first.cursorY == centerY - limitY);
    Shown later;
    later.frame(0, 0);
    later.place(centerX - limitX - 300, centerY + 20);
    CHECK(later.turnX == -300.f && later.turnY == 0.f);
    CHECK(later.cursorX == centerX - limitX && later.cursorY == centerY + 20);
}

// The aim point of the character follows the pointer but stays in the aim oval, as with the cursor hidden: a
// pointer on a button low on the screen does not aim the character at the floor.
void test_the_aim_point_stays_in_the_oval() {
    Shown s;
    s.frame(0, 0);
    s.frame(100, -50);
    CHECK(s.box.x == 100.f && s.box.y == -50.f); // inside the oval: the aim is the pointer
    s.frame(-100, 530);                          // the bottom middle, 480 below the centre
    CHECK(s.cursorY == centerY + 480);
    CHECK(s.box.x == 0.f && std::fabs(s.box.y - ovalHalfHeight) < 0.01f);
    uint32_t seed = 7u;
    for (int i = 0; i < 2000; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const long x = long((seed >> 8) % 4000u) - 2000;
        seed = seed * 1664525u + 1013904223u;
        s.place(centerX + x, centerY + long((seed >> 8) % 3000u) - 1500);
        CHECK(inOval(s.box.x, s.box.y));
    }
}

// The view never turns to the aim point by itself. Only a Middle Mouse click does it, and only with the cursor hidden.
void test_the_slow_turn_is_off_with_the_cursor_shown() {
    CHECK(fp::aimRecenterAllowed(true, false));
    CHECK(!fp::aimRecenterAllowed(true, true));
    CHECK(!fp::aimRecenterAllowed(false, false));
    CHECK(!fp::aimRecenterAllowed(false, true));
}

// Fault 3 of 3: the next arena fight with the cursor shown. The mod must own the aim there, so it takes the
// fight's entry angle (toward the opponent) and not an old angle or the game's turn to the cursor.
void test_a_new_fight_with_the_cursor_shown_starts_at_the_entry_angle() {
    // Who owns the aim: the mod with no free cursor and with the shown cursor only; not in Settings or a panel.
    CHECK(fp::aimOwnedWithCursor(0, shownBit));
    CHECK(fp::aimOwnedWithCursor(shownBit, shownBit));
    CHECK(!fp::aimOwnedWithCursor(settingsBit, shownBit));
    CHECK(!fp::aimOwnedWithCursor(panelBit, shownBit));
    CHECK(!fp::aimOwnedWithCursor(shownBit | panelBit, shownBit));
    CHECK(!fp::aimOwnedWithCursor(shownBit | settingsBit, shownBit));
    CHECK(fp::cursorShownOnly(shownBit, shownBit));
    CHECK(!fp::cursorShownOnly(0, shownBit));
    CHECK(!fp::cursorShownOnly(shownBit | panelBit, shownBit));

    // The fight before ended with the view at 2.9 rad (behind the new start). The new fight asks for 0.4 rad.
    const float oldYaw = 2.9f, oldPitch = -0.6f, entryYaw = 0.4f, facingYaw = -1.2f;
    const bool owned = fp::aimOwnedWithCursor(shownBit, shownBit);
    CHECK(owned);
    const fp::AimSeed start = fp::aimSeed(owned, entryYaw, true, oldYaw, oldPitch, facingYaw, 1.15f);
    CHECK(start.yaw == entryYaw);
    CHECK(start.pitch == 0.f);
    // With no entry the view that shows stays (its pitch held to the limit); with no view, the body's facing.
    const fp::AimSeed kept = fp::aimSeed(false, entryYaw, true, oldYaw, -2.f, facingYaw, 1.15f);
    CHECK(kept.yaw == oldYaw && kept.pitch == -1.15f);
    const fp::AimSeed faced = fp::aimSeed(false, entryYaw, false, oldYaw, oldPitch, facingYaw, 1.15f);
    CHECK(faced.yaw == facingYaw && faced.pitch == 0.f);

    // The first frames of the fight with the pointer left on the Next Fight button: nothing turns the view.
    Shown s;
    s.frame(0, 0);
    s.frame(60, 480);
    float yaw = start.yaw;
    for (int i = 0; i < 120; ++i) {
        s.frame(0, 0);
        yaw += -s.turnX * 0.002f; // the mod's turn from what the oval did not keep
    }
    CHECK(yaw == entryYaw);
}
} // namespace

int main() {
    test_the_edge_band_values();
    test_a_still_mouse_turns_nothing_and_writes_nothing();
    test_the_pointer_reaches_the_bottom_middle_with_no_turn();
    test_the_view_turns_at_each_screen_edge_and_not_inside();
    test_a_pointer_outside_the_window();
    test_the_aim_point_stays_in_the_oval();
    test_the_slow_turn_is_off_with_the_cursor_shown();
    test_a_new_fight_with_the_cursor_shown_starts_at_the_entry_angle();
    if (failures) {
        std::fprintf(stderr, "%d shown cursor check(s) failed\n", failures);
        return 1;
    }
    std::printf("shown cursor tests passed\n");
    return 0;
}
