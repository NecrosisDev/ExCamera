#pragma once
// The shown cursor (the game's Cursor Look key): the rule of the pointer and the aim while the cursor shows.
// Engine-free. The mod part is src/mod/aim_update.inl; the tests are tests/unit/shown_cursor_tests.cpp.
//
// The rule (owner, 2026-12-04, after the play test of the first fix): with the cursor shown, the pointer moves
// freely over the whole game screen, so it reaches each button. The view turns only when the mouse pushes the
// pointer into the edge band of the screen; between the aim oval and the band nothing turns. The aim point of the
// character follows the pointer, held to the aim oval, so a pointer on a button low on the screen does not aim
// the character at the floor. In both modes the view never turns by itself: the slow turn of the view to the aim
// point is removed (a still picture; less motion sickness, steadier video). With the cursor hidden the aim moves in
// the oval and a push against its rim turns the view, as before.
#include "camera_motion.h"
#include <cmath>

namespace fp {

// The edge band: the outer strip of the game screen in which a mouse push turns the view. The pointer does not
// stay in the band: the mod puts it back on the band's inner side, and the distance it went into the band turns
// the view as the same mouse move does with the cursor hidden (the Sensitivity setting; no other speed value).
// The two numbers below are the only tuning values of the shown cursor.
//   Wider band: a faster turn is possible at a true screen edge (the system stops the pointer there, so one game
//   tick can turn the view by the band's width at most), but a wider strip cannot be clicked.
//   At 1920 x 1080 the band is 27 pixels.
constexpr float shownEdgeBandPercent = 2.5f; // percent of the screen height, the same number of pixels on each side
constexpr long shownEdgeBandMinPixels = 8;
inline long shownEdgeBand(long screenHeight) {
    const long band = std::lround(double(screenHeight) * double(shownEdgeBandPercent) * 0.01);
    return band > shownEdgeBandMinPixels ? band : shownEdgeBandMinPixels;
}
// The farthest place of the pointer from the screen centre on one axis (half the screen less the band).
inline long shownCursorLimit(long screenExtent, long band) {
    const long limit = screenExtent / 2 - band;
    return limit > 1 ? limit : 1;
}

// The mod owns the aim (the view angles, the turn of the body, the gaze) when no reason frees the cursor, and
// also when the shown cursor is the only reason. Settings (F8) and a game panel free the cursor fully: the mod
// holds the aim still there, as before.
inline bool aimOwnedWithCursor(unsigned freeMask, unsigned shownBit) { return (freeMask & ~shownBit) == 0; }
// The cursor shows and nothing else frees it.
inline bool cursorShownOnly(unsigned freeMask, unsigned shownBit) { return freeMask != 0 && freeMask == shownBit; }
// The view turns to the aim point only on the player's own click (Middle Mouse), and only with the cursor
// hidden: the shown pointer is the system's and stays where the player put it.
inline bool aimRecenterAllowed(bool middleClick, bool cursorShown) { return middleClick && !cursorShown; }

// The first view angles of a new aim (a new character, a new fight, or the first frame). The entry angle of
// a fight (toward the opponent) comes first, then the angles the camera shows, then the way the body faces.
struct AimSeed {
    float yaw = 0.f, pitch = 0.f;
};
inline AimSeed aimSeed(bool entry, float entryYaw, bool haveView, float viewYaw, float viewPitch, float facingYaw,
                       float pitchLimit) {
    if (entry) return {entryYaw, 0.f};
    if (haveView && std::isfinite(viewYaw) && std::isfinite(viewPitch))
        return {viewYaw, viewPitch > pitchLimit ? pitchLimit : (viewPitch < -pitchLimit ? -pitchLimit : viewPitch)};
    return {facingYaw, 0.f};
}

// Where the mod last saw or put the system pointer (screen pixels).
struct ShownCursor {
    bool anchored = false;
    long x = 0, y = 0;
};

// One frame of the shown cursor.
struct ShownCursorStep {
    float moveX = 0.f, moveY = 0.f; // the whole mouse move of the frame, pixels (for a swing and a held object)
    float turnX = 0.f, turnY = 0.f; // the part of it that went into the edge band: it turns the view
    long x = 0, y = 0;              // the pixel where the pointer must show
    bool write = false;             // the pointer is not there and must be put there
};

// cursor: the system pointer. center: the centre of the game screen. limit: shownCursorLimit for each axis.
// ovalHalf: the half extents of the aim oval. Sets the aim point (box) to the pointer's place, held to the oval.
// On the first frame, and for a pointer that is outside the screen then, nothing turns: the pointer only comes
// inside. A mouse that does not move gives exactly zero for each output and no write.
inline ShownCursorStep shownCursorStep(ShownCursor& s, AimBox& box, long cursorX, long cursorY, long centerX,
                                       long centerY, long limitX, long limitY, float ovalHalfWidth,
                                       float ovalHalfHeight) {
    ShownCursorStep step;
    const long offX = cursorX - centerX, offY = cursorY - centerY;
    const long keptX = offX > limitX ? limitX : (offX < -limitX ? -limitX : offX);
    const long keptY = offY > limitY ? limitY : (offY < -limitY ? -limitY : offY);
    if (s.anchored) {
        step.moveX = float(cursorX - s.x);
        step.moveY = float(cursorY - s.y);
        step.turnX = float(offX - keptX);
        step.turnY = float(offY - keptY);
    }
    box.x = float(keptX);
    box.y = float(keptY);
    aimBoxClamp(box, ovalHalfWidth, ovalHalfHeight);
    step.x = centerX + keptX;
    step.y = centerY + keptY;
    step.write = keptX != offX || keptY != offY;
    s.anchored = true;
    s.x = step.x;
    s.y = step.y;
    return step;
}

} // namespace fp
