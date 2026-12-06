// The scroll position of the Mod Settings pane (native_scroll_coordinates.h nativeScrollSettled).
// Play test of 2026-12-04: rows sat too far down the page. The game places a pane's rows (0x2CF20) at
// (content height - shown height) x position with no limit, so a position kept from a long page moves the rows
// of a short page down. The rule under test is the game's own: content that fits holds position 0.
#include "native_scroll_coordinates.h"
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

using namespace panel;

// How far the game moves the rows up the pane (pixels), as its transforms (0x2CF20, 0x2CE40) compute it. A negative
// value moves the rows down: that is the fault.
int64_t rowsMovedUp(int32_t extent, int32_t top, int32_t bottom, float fraction) {
    int64_t out = 0;
    CHECK(nativeScrollDisplacement(extent, top, bottom, fraction, out));
    return out;
}

// Hunter's screen: the pane shows 600 pixels; a long section is 1100 high, a short one 340.
constexpr int32_t top = 6, bottom = 606, longPage = 1100, shortPage = 340;

void test_the_fault_a_kept_position_moves_a_short_page_down() {
    // Without the rule: the position 0.8 of the long page stays, and the short page sits 208 pixels low.
    CHECK(rowsMovedUp(longPage, top, bottom, 0.8f) == 400);
    CHECK(rowsMovedUp(shortPage, top, bottom, 0.8f) == -208);
}

void test_a_page_that_fits_holds_no_position() {
    const float keptPositions[] = {0.f, 0.001f, 0.35f, 0.8f, 1.f};
    for (const float kept : keptPositions) {
        // The same section rebuilt (the help line changed its height): it fits now, so the position goes to 0.
        const float settled = nativeScrollSettled(shortPage, top, bottom, kept, false);
        CHECK(settled == 0.f);
        CHECK(rowsMovedUp(shortPage, top, bottom, settled) == 0);
        // A page exactly as high as the pane also fits.
        CHECK(nativeScrollSettled(bottom - top, top, bottom, kept, false) == 0.f);
    }
    // No rows are ever moved down, at each content height and each kept position.
    for (int32_t extent = 0; extent <= 1400; extent += 7)
        for (int step = 0; step <= 20; ++step) {
            const float settled = nativeScrollSettled(extent, top, bottom, float(step) / 20.f, false);
            CHECK(rowsMovedUp(extent, top, bottom, settled) >= 0);
        }
}

void test_a_long_page_keeps_its_place_when_it_is_rebuilt() {
    // The pointer moved over another row: the page is rebuilt for its help line and must not jump to the top.
    CHECK(nativeScrollSettled(longPage, top, bottom, 0.8f, false) == 0.8f);
    CHECK(nativeScrollSettled(longPage + 42, top, bottom, 0.8f, false) == 0.8f);
    CHECK(nativeScrollSettled(longPage, top, bottom, 1.f, false) == 1.f);
}

void test_a_pane_with_no_scroll_bar_holds_no_position() {
    // The mod decides the scroll bar from the frame; when it shows none, no position may stay.
    CHECK(nativeScrollSettled(longPage, top, bottom, 0.8f, false, false) == 0.f);
    CHECK(nativeScrollSettled(longPage, top, bottom, 0.8f, false, true) == 0.8f);
}

void test_another_page_or_section_starts_at_the_top() {
    CHECK(nativeScrollSettled(longPage, top, bottom, 0.8f, true) == 0.f);
    CHECK(nativeScrollSettled(shortPage, top, bottom, 0.8f, true) == 0.f);
}

void test_a_bad_position_is_made_safe() {
    CHECK(nativeScrollSettled(longPage, top, bottom, std::nanf(""), false) == 0.f);
    CHECK(nativeScrollSettled(longPage, top, bottom, -0.5f, false) == 0.f);
    CHECK(nativeScrollSettled(longPage, top, bottom, 1.5f, false) == 1.f);
    CHECK(nativeScrollSettled(longPage, bottom, top, 0.5f, false) == 0.5f); // a pane with no height: nothing to fit
}
} // namespace

int main() {
    test_the_fault_a_kept_position_moves_a_short_page_down();
    test_a_page_that_fits_holds_no_position();
    test_a_long_page_keeps_its_place_when_it_is_rebuilt();
    test_a_pane_with_no_scroll_bar_holds_no_position();
    test_another_page_or_section_starts_at_the_top();
    test_a_bad_position_is_made_safe();
    if (failures) {
        std::fprintf(stderr, "%d settings scroll check(s) failed\n", failures);
        return 1;
    }
    std::printf("settings scroll tests passed\n");
    return 0;
}
