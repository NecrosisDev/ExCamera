// The frames and the scroll position of the Settings form's panes while ExCamera owns them (a part of
// NativeSettingsIntegration, split from native_settings.cpp). docs/NATIVE-UI-STUDY.md tells why each exists.
#include "native_settings.h"
#include <cmath>

namespace panel {
int NativeSettingsIntegration::baselineExtent() const { return int(int64_t(originalExtent) * scale() / extentScale); }

// Grow the form and its panes by widthGain, only when every frame reads as the game built it:
// the root at its constructor size, the Graphics pane 8 units narrower, Controls 16, the
// Controller pane 16 narrower than Controls, and the root already placed by the desktop. The game may
// hold the frames at a scale; the Graphics inset gives the factor and the gain follows it. The
// root shifts left by half the gain to stay centred, and the Graphics pane, whose rows are the game's own,
// moves right by the same half instead of growing. The frames read are kept for the status line.
void NativeSettingsIntegration::widen() {
    if (widened || !frame || !setFrame) return;
    constexpr int unplaced = int(0xC521974Fu); // the game's marker for a form the desktop has not placed yet
    Frame r{}, g{}, c{}, k{};
    if (!frame(root, r) || !frame(children.graphics, g) || !frame(children.controls, c)) return;
    if (children.controller && !frame(children.controller, k)) return;
    frames = {r, g, c, k};
    const double s = (r.width - g.width) / 8.0;
    frameScale = int(s * 100 + (s < 0 ? -.5 : .5));
    // Hellmode's form reads 1066 high at scale 2, not 1072: allow a few units per scale step.
    if (s < .9 || s > 8 || std::abs(r.width - nativeWidth * s) > 4 * s || std::abs(r.height - nativeHeight * s) > 8 * s ||
        std::abs((r.width - c.width) - 16 * s) > 2 || r.x == unplaced || r.y == unplaced) return;
    if (children.controller && std::abs((c.width - k.width) - 16 * s) > 2) return;
    originalFrames = {r, g, c, k};
    const int gain = int(widthGain * s + .5);
    r.x -= gain / 2; r.width += gain; setFrame(root, r);
    g.x += gain / 2; setFrame(children.graphics, g); // the game's own rows keep their width: centre them
    c.width += gain; setFrame(children.controls, c);
    if (children.controller) { k.width += gain; setFrame(children.controller, k); }
    widenedFrames = {r, g, c, k};
    widened = true;
}

// The game can lay the form out again at its own size while it is open; the widened width is put back when
// it differs. Only the root's: the panes' frames follow their scroll bars, and setting them every tick reset
// the scroll position and left the thumb where the old frame had it.
// The Controls pane's scroll bar sits at its own right edge, past the game's frame rule; the vanilla list never
// scrolls, so it never shows. While the Mod Settings page scrolls, the pane is narrowed by the bar's width so the
// bar lands inside the frame; any other page gets the pane back as it was.
void NativeSettingsIntegration::insetScrollPane(bool inset) {
    if (!frame || !setFrame || !children.controls || inset == paneInset) return;
    if (inset) {
        if (!frame(children.controls, paneHome)) return;
        const int s = frameScale > 0 ? frameScale : 100;
        setFrame(children.controls, {paneHome.x, paneHome.y, paneHome.width - 8 * s / 100, paneHome.height});
    } else {
        setFrame(children.controls, paneHome);
    }
    paneInset = inset;
}
void NativeSettingsIntegration::holdWidened() {
    if (!widened || !frame || !setFrame) return;
    Frame now{};
    if (frame(root, now) && now.width != widenedFrames[0].width) setFrame(root, widenedFrames[0]);
}

void NativeSettingsIntegration::narrow() {
    insetScrollPane(false);
    if (!widened) return;
    widened = false;
    if (contains(root) != 1) return; // the game already released the form
    setFrame(root, originalFrames[0]);
    setFrame(children.graphics, originalFrames[1]);
    setFrame(children.controls, originalFrames[2]);
    if (children.controller) setFrame(children.controller, originalFrames[3]);
}

// The scroll position of the Controls pane. The game places a pane's rows at
// (content height - shown height) x position, with no limit and no look at the scroll flag (0x2CF20), and only
// its own scroll setter (0x2C070) puts the position back to 0 when the content fits. ExCamera writes the content
// height and the scroll flag itself, so it must apply that rule itself: a position kept from a long page moved
// the rows of a short page down the pane (play test, 2026-12-04).
void NativeSettingsIntegration::takeScroll() {
    NativeScrollGeometry g;
    originalScroll = scrollGeometry && scrollGeometry(children.controls, g) && std::isfinite(g.vertical) ? g.vertical : 0.f;
    scrollShown = none;
}

// After a rebuild of a Mod Settings page: shownKey names the page and its section. Another page or section starts
// at the top; the same one keeps its place (a rebuild also comes from the help line under the pointer).
void NativeSettingsIntegration::settleScroll(int shownKey, bool scrollBar) {
    NativeScrollGeometry g;
    if (!setVerticalScroll || !scrollGeometry || !scrollGeometry(children.controls, g)) return;
    const float settled = nativeScrollSettled(g.height, g.top, g.bottom, g.vertical, shownKey != scrollShown, scrollBar);
    scrollShown = shownKey;
    if (!(settled == g.vertical)) {
        setVerticalScroll(children.controls, settled);
        scrollResets.fetch_add(1, std::memory_order_relaxed);
    }
    seenScroll[0].store(int(settled * 1000.f + .5f), std::memory_order_relaxed);
    seenScroll[1].store(g.height, std::memory_order_relaxed);
    seenScroll[2].store(g.bottom - g.top, std::memory_order_relaxed);
    seenScroll[3].store(openedFromKey ? 1 : 0, std::memory_order_relaxed);
}

// The pane goes back to the game's own rows: they get the position they had when ExCamera took the pane.
void NativeSettingsIntegration::returnScroll() {
    NativeScrollGeometry g;
    if (!setVerticalScroll || !scrollGeometry || !scrollGeometry(children.controls, g)) return;
    const float settled = nativeScrollSettled(g.height, g.top, g.bottom, originalScroll, false);
    if (!(settled == g.vertical)) setVerticalScroll(children.controls, settled);
    scrollShown = none;
}

NativeSettingsIntegration::ScrollDiagnostics NativeSettingsIntegration::scrollDiagnostics() const {
    return {seenScroll[0].load(std::memory_order_relaxed), seenScroll[1].load(std::memory_order_relaxed),
            seenScroll[2].load(std::memory_order_relaxed), seenScroll[3].load(std::memory_order_relaxed) != 0,
            scrollResets.load(std::memory_order_relaxed)};
}
} // namespace panel
