#pragma once
// Session policy shared by the XR host (xr_host.cpp) and its owner (mod/xr_stereo.inl): when another start is
// tried, which start failures only mean "no headset", why a render target is refused, what a delivered frame is
// called in the status file and where an eye sits in the native target. No OpenXR or GL types, so the unit
// tests build it.
#include <algorithm>
#include <cstdint>

namespace fp::xr {
// The pause before another host is tried, after the runtime was lost, a start failed or the render target was
// refused: the short pause first, doubled per failure up to a minute, short again once a frame was delivered.
// A start that only found no headset or no runtime (headsetAbsent) keeps doubling up to ten minutes: every try
// builds a whole OpenXR instance, and a runtime may start its own program for that, so a game left running
// without a headset must not do it once a minute for hours. asked() is the player forcing a try at once.
struct RetryBackoff {
    static constexpr uint64_t firstMs = 5000, maxMs = 60000, absentMaxMs = 600000;
    uint64_t delayMs = firstMs, at = 0; // at: no new host before this tick; 0 when none is pending
    bool waiting(uint64_t now) const { return at != 0 && now < at; }
    void failed(uint64_t now, bool headsetAbsent = false) {
        const uint64_t cap = headsetAbsent ? absentMaxMs : maxMs;
        const uint64_t pause = (std::min)(delayMs, cap); // a real error after a long no-headset pause waits a minute at most
        at = (std::max<uint64_t>)(now + pause, 1);
        delayMs = (std::min)(pause * 2, cap);
    }
    void elapsed() { at = 0; }                    // the pause is over; the delay keeps growing until a success
    void succeeded() { delayMs = firstMs; at = 0; }
    void asked() { delayMs = firstMs; at = 0; }   // the player asked for a try now: no pause, and the short one after it
};
// The remembered recentre origin owed to a host (the "recenter memory"). A host that begins its first frame owes
// the restore when an origin is remembered and no recenter of the player's is waiting to be saved. The room-fixed
// space may not be locatable on that first frame, so the restore is tried on each begun frame until it takes,
// until the player recenters (which replaces it) or until giveUpMs has passed, so that it cannot move the view
// under the player long after the start. While it is owed, no origin is saved over the remembered one.
struct OriginRestore {
    static constexpr uint64_t giveUpMs = 10000;
    bool owed = false;
    uint64_t until = 0;
    void hostBegan(uint64_t now, bool remembered, bool recenterWaiting) {
        owed = remembered && !recenterWaiting;
        until = now + giveUpMs;
    }
    bool due(uint64_t now) { // whether to try now; gives the debt up once the time is over
        if (owed && now >= until) owed = false;
        return owed;
    }
    void settled() { owed = false; } // restored, recentred by the player, or nothing left to restore
};
// Why a host could not be made. noHeadset is expected (the headset is off or unplugged, no runtime is running,
// the loader is not there): a state, never a fault. error is everything else.
enum class StartFailure { none, noHeadset, error };
// XR_ERROR_FORM_FACTOR_UNAVAILABLE and XR_ERROR_RUNTIME_UNAVAILABLE as openxr.h numbers them (xr_host.cpp
// asserts the two against the SDK it is built with).
inline constexpr int resultFormFactorUnavailable = -35, resultRuntimeUnavailable = -51;
constexpr bool headsetAbsent(int xrResult) { return xrResult == resultFormFactorUnavailable || xrResult == resultRuntimeUnavailable; }
// Why the bound native target cannot be backed up and copied (Target::admitted): the first test that fails.
enum class TargetRefusal { none, antiAliasing, stencil, coreProfile, depthFormat };
constexpr TargetRefusal targetRefusal(int samples, int stencilBits, int profileMask, int depthBits) {
    return samples > 1 ? TargetRefusal::antiAliasing
           : stencilBits != 0 ? TargetRefusal::stencil
           : (profileMask & 1) ? TargetRefusal::coreProfile
           : (depthBits != 16 && depthBits != 24 && depthBits != 32) ? TargetRefusal::depthFormat
           : TargetRefusal::none;
}
constexpr const char* targetRefusalState(TargetRefusal why) {
    return why == TargetRefusal::antiAliasing ? "refused_anti_aliasing_retrying"
           : why == TargetRefusal::stencil ? "refused_stencil_buffer_retrying"
           : why == TargetRefusal::coreProfile ? "refused_core_profile_retrying"
           : why == TargetRefusal::depthFormat ? "refused_depth_format_retrying"
           : "";
}
// The status file's name for a delivered frame. The emulator keeps the names its probes read.
constexpr const char* frameState(bool emulator, bool reconstruction, bool mirror) {
    return emulator ? (reconstruction ? "emulated_reconstruction" : mirror ? "emulated_stereo_mirror" : "emulated_stereo")
                    : (reconstruction ? "reconstruction" : mirror ? "stereo_mirror" : "stereo");
}
// The part of the native target that holds the eye just drawn: all of it, or the corner at the origin that a
// lower eye scale draws into (Backend::eyeRect). Whatever is drawn onto an eye belongs inside this.
struct PixelRect { int x, y, width, height; };
constexpr PixelRect eyeRectangle(int targetWidth, int targetHeight, int copyWidth, int copyHeight) {
    const bool scaled = copyWidth > 0 && copyHeight > 0 && copyWidth <= targetWidth && copyHeight <= targetHeight;
    return {0, 0, scaled ? copyWidth : targetWidth, scaled ? copyHeight : targetHeight};
}
}
