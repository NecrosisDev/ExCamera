#pragma once
#include <cmath>
#include <cstdint>
#include <emmintrin.h>

namespace panel {
// Fields used by the verified native 2CE40/2CEB0 coordinate transforms.
struct NativeScrollGeometry {
    int32_t left=0, top=0, right=0, bottom=0, width=0, height=0;
    float horizontal=0, vertical=0;
};
inline bool nativeScrollDisplacement(int32_t extent,int32_t begin,int32_t end,float fraction,int64_t& out) {
    if (extent<0 || int64_t(end)<=int64_t(begin) || !std::isfinite(fraction)) return false;
    const int64_t distance=int64_t(extent)-(int64_t(end)-int64_t(begin));
    // Match CVTSI2SS, MULSS, CVTSS2SI: current MXCSR rounding, not std::round.
    const __m128 product=_mm_mul_ss(_mm_cvtsi64_ss(_mm_setzero_ps(),distance),_mm_set_ss(fraction));
    const float value=_mm_cvtss_f32(product);
    if (!std::isfinite(value) || value < -1073741824.f || value > 1073741824.f) return false;
    out=_mm_cvtss_si64(product);
    return true;
}
// The scroll position a pane must hold after its content changed. The game's own setter (0x2C070) holds the
// position at 0 while the content fits the shown height; new content (another page or section) starts at the top.
// A pane that shows no scroll bar holds 0 too: the player could not put another position right.
inline float nativeScrollSettled(int32_t extent, int32_t top, int32_t bottom, float fraction, bool newContent,
                                 bool scrollBar = true) {
    if (newContent || !scrollBar || !std::isfinite(fraction) || int64_t(bottom) - int64_t(top) >= int64_t(extent))
        return 0.f;
    return fraction < 0.f ? 0.f : (fraction > 1.f ? 1.f : fraction);
}
inline bool correctNativeCheckboxPoint(uint32_t& packed,const NativeScrollGeometry& g,bool& changed) {
    int64_t sx=0,sy=0;
    if (!nativeScrollDisplacement(g.width,g.left,g.right,g.horizontal,sx) ||
        !nativeScrollDisplacement(g.height,g.top,g.bottom,g.vertical,sy)) return false;
    const int64_t x=int16_t(uint16_t(packed))-2*sx;
    const int64_t y=int16_t(uint16_t(packed>>16))-2*sy;
    if (x < -32768 || x > 32767 || y < -32768 || y > 32767) return false;
    changed=sx!=0 || sy!=0;
    packed=uint32_t(uint16_t(x))|(uint32_t(uint16_t(y))<<16);
    return true;
}

// Extract the scaled-form virtual geometry slot (TGuiForm::UpdateGeometry, +0x108 -> 0x2BE20)
// from guiFormElements (0x2B200): `and eax, 0x4000; jne +rel8; ...; call qword ptr [rax + disp32]`.
// Fails closed if missing, misaligned, out of VMT bounds, or contradicted by another match.
inline bool extractScaledFormGeometryVmtOffset(const uint8_t* code, size_t len, uint32_t& vmtOffsetOut) noexcept {
    vmtOffsetOut = 0;
    if (!code || len < 16) return false;
    bool found = false;
    uint32_t matched = 0;
    for (size_t i = 0; i + 13 <= len; ++i) {
        if (code[i] != 0x25 || code[i + 1] != 0x00 || code[i + 2] != 0x40 ||
            code[i + 3] != 0x00 || code[i + 4] != 0x00 || code[i + 5] != 0x75)
            continue;
        const uint8_t rel = code[i + 6];
        if (rel < 4 || rel > 0x30) continue;
        const size_t target = i + 7 + size_t(rel);
        if (target + 6 > len) continue;
        const size_t scanEnd = target + 16 <= len ? target + 16 : len;
        for (size_t j = target; j + 6 <= scanEnd; ++j) {
            if (code[j] != 0xFF || (code[j + 1] != 0x90 && code[j + 1] != 0x92)) continue;
            uint32_t disp = 0;
            for (int b = 0; b < 4; ++b) disp |= uint32_t(code[j + 2 + size_t(b)]) << (b * 8);
            if (disp < 0x60u || disp > 0x400u || (disp & 7u) != 0u) return false;
            if (found && matched != disp) return false;
            found = true;
            matched = disp;
            break;
        }
    }
    if (!found) return false;
    vmtOffsetOut = matched;
    return true;
}

// Models Exanima's 0x2B2D7 geometry dispatch: scaled forms (stateFlags & 0x4000) run vmt[+0x108]
// (0x2BE20: width - contentLeft - 2*uiScale, keeping scaled contentLeft), whereas unscaled forms
// run 0x2BCC0 (resets contentLeft to savedBorder=4 and subtracts unscaled scrollbarWidth=8).
inline int32_t nativeFormScrollbarContentRight(int32_t width, uint32_t stateFlags, int32_t& contentLeft,
                                               int32_t savedBorder, int32_t uiScale) noexcept {
    if ((stateFlags & 0x4000u) != 0u) return width - contentLeft - 2 * uiScale;
    if (4 > contentLeft) contentLeft = 4;
    else if (savedBorder != 0) contentLeft = savedBorder;
    return width - contentLeft - 8;
}

// Ornate skin (0x221E72..0x22285F) continuous horizontal midpoints for the scrollbar arrows/diamond
// vs. the artistic scroll-track capsule border rails.
inline float nativeOrnateScrollbarThumbCenter(int32_t contentRight, int32_t uiScale) noexcept {
    return float(contentRight + int32_t(std::lround(0.15 * double(uiScale))) + 2 * uiScale);
}
inline float nativeOrnateCapsuleCenter(int32_t width, int32_t uiScale) noexcept {
    return float(width) - 0.894f * float(uiScale) + 0.5f * float(std::lround(0.2 * double(uiScale)));
}
} // namespace panel
