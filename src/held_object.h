#pragma once
// Holding an object (an item dragged with the hand, drag flag 0x2000), as in Half-Life 2: it stays at the
// distance it was grabbed at, measured from the eye, wherever the pointer's ray starts (the eye in first
// person, the camera behind the shoulder in third); the wheel pushes it out or pulls it in; the rotate key
// (default right mouse) turns it with the mouse. Pure: first_person.cpp feeds it the game's numbers.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <string>

namespace fp {

// Where along the pointer's ray the held object goes: `distance` from the eye. From the eye itself that is
// `distance`; from a camera behind it, the far side of the sphere of that radius around the eye (in front of
// the eye). -1: the ray never comes within `distance` of the eye (pointing well away from the character).
inline float holdAlongRay(const float* origin, const float* dir, const float* eye, float distance) {
    float m[3];
    for (int i = 0; i < 3; ++i) m[i] = origin[i] - eye[i];
    const float b = m[0] * dir[0] + m[1] * dir[1] + m[2] * dir[2];
    const float c = m[0] * m[0] + m[1] * m[1] + m[2] * m[2] - distance * distance;
    const float disc = b * b - c;
    if (!(disc >= 0.f) || !(distance > 0.f)) return -1.f;
    const float t = -b + std::sqrt(disc);
    return t >= 0.f ? t : -1.f;
}

// The eye-to-point distance of a point on a ray (the grab's start: where the click's pick hit).
inline float eyeDistance(const float* origin, const float* dir, float t, const float* eye) {
    float s = 0.f;
    for (int i = 0; i < 3; ++i) {
        const float d = origin[i] + dir[i] * t - eye[i];
        s += d * d;
    }
    return std::sqrt(s);
}

// Turns the three axes of a 3x3 orientation (rows) about a unit axis through the origin (Rodrigues).
inline void rotateAxes(float* axes, const float* axis, float angle) {
    const float c = std::cos(angle), s = std::sin(angle), k = 1.f - c;
    for (int r = 0; r < 3; ++r) {
        float* v = axes + r * 3;
        const float d = axis[0] * v[0] + axis[1] * v[1] + axis[2] * v[2];
        const float x[3] = {axis[1] * v[2] - axis[2] * v[1], axis[2] * v[0] - axis[0] * v[2],
                            axis[0] * v[1] - axis[1] * v[0]};
        for (int i = 0; i < 3; ++i) v[i] = v[i] * c + x[i] * s + axis[i] * d * k;
    }
}

// Mouse to rotation while the rotate key is held: moving right turns the object about the view's up axis,
// moving up tips it about the view's right axis, both through the object's own centre. radiansPerPixel: the
// mouse's turn rate.
inline constexpr float heldRotateRadiansPerPixel = 0.006f;

// Held-object rotation (Turn item, default RMB) is eligible whenever a world object (drag 0x2000) is held
// in close view—both when gameplay owns the captured pointer and when Cursor Look (V) or an open
// Inventory/Container window frees the cursor—provided Mod Settings (F8) is closed.
inline constexpr bool heldRotateEligible(bool settingsCursorFree,
                                         bool gameplayOwned,
                                         bool holdingWorldItem,
                                         bool ownedFreeCursorHeldItem) noexcept {
    if (settingsCursorFree) return false;
    return (gameplayOwned && holdingWorldItem) || ownedFreeCursorHeldItem;
}

// Pins the OS cursor at the screen point where free-cursor rotation began and returns the mouse delta
// (preferring Raw Input when present, otherwise cursor displacement from the pinned anchor).
inline bool stepFreeCursorRotateDelta(bool activeRotate,
                                      long cursorX,
                                      long cursorY,
                                      bool hasRawDelta,
                                      long rawX,
                                      long rawY,
                                      bool& anchoredInOut,
                                      long& anchorXInOut,
                                      long& anchorYInOut,
                                      float& outDx,
                                      float& outDy) noexcept {
    outDx = 0.f;
    outDy = 0.f;
    if (!activeRotate) {
        anchoredInOut = false;
        return false;
    }
    if (!anchoredInOut) {
        anchoredInOut = true;
        anchorXInOut = cursorX;
        anchorYInOut = cursorY;
        return true;
    }
    if (hasRawDelta) {
        outDx = float(rawX);
        outDy = float(rawY);
    } else {
        outDx = float(cursorX - anchorXInOut);
        outDy = float(cursorY - anchorYInOut);
    }
    return true;
}

// A fresh outward wheel gesture or live 3D drag/camera whip imparts release velocity.
// Strength of wheel notches matches holdApproach's initial rate (12 * requested distance increase),
// accumulating rapid multi-notch spins while keeping gentle stationary releases below flingMinSpeed at zero.
inline constexpr float flingMaxSpeed = 1200.f;
inline constexpr float flingMinSpeed = 45.f;
inline constexpr unsigned long long flingFreshMs = 450;
inline constexpr unsigned long long flingMotionFreshMs = 200;
inline constexpr unsigned long long flingWheelChainMs = 250;
inline float wheelThrowSpeed(float distance, int wheel) {
    if (!(distance > 0.f) || !std::isfinite(distance) || wheel <= 0) return 0.f;
    const float speed = 12.f * distance * std::expm1(std::log(1.12f) * float(wheel) / 120.f);
    return std::isfinite(speed) ? std::fmin(speed, flingMaxSpeed) : 0.f;
}

inline float wheelAccumulateThrowSpeed(float previousSpeed,
                                       unsigned long long previousAtMs,
                                       unsigned long long nowMs,
                                       float distance,
                                       int wheel) noexcept {
    if (wheel <= 0) return 0.f;
    const float step = wheelThrowSpeed(distance, wheel);
    if (!(step > 0.f)) return 0.f;
    const bool chain = previousSpeed > 0.f && std::isfinite(previousSpeed) && previousAtMs != 0 &&
                       nowMs >= previousAtMs && (nowMs - previousAtMs) <= flingWheelChainMs;
    const float total = chain ? (previousSpeed + step) : step;
    return std::isfinite(total) ? std::fmin(total, flingMaxSpeed) : 0.f;
}

// Tracks smoothed 3D sector-space velocity (cm/s) of a world object held via LMB (captured or free cursor).
// Fast attack captures cursor/camera flicks; smooth release tail preserves velocity across button-up lag
// while decaying below flingMinSpeed within ~0.18 s when held steady to place an item on a surface.
struct HeldMomentumTracker {
    uintptr_t object = 0;
    uintptr_t sector = 0;
    unsigned long long hold = 0;
    double lastTimeSec = 0.0;
    float prevPos[3]{};
    float vel[3]{};
    bool initialized = false;

    void reset() noexcept { *this = {}; }

    bool sample(uintptr_t obj,
                uintptr_t sec,
                unsigned long long holdGen,
                const float pos[3],
                double nowSec) noexcept {
        if (!obj || !sec || !pos || !std::isfinite(nowSec) ||
            !std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) {
            reset();
            return false;
        }
        if (!initialized || obj != object || sec != sector || holdGen != hold) {
            object = obj;
            sector = sec;
            hold = holdGen;
            lastTimeSec = nowSec;
            for (int i = 0; i < 3; ++i) {
                prevPos[i] = pos[i];
                vel[i] = 0.f;
            }
            initialized = true;
            return true;
        }
        const double dt = nowSec - lastTimeSec;
        if (dt < 0.0005) return true;
        lastTimeSec = nowSec;
        if (dt > 0.25) {
            for (int i = 0; i < 3; ++i) {
                prevPos[i] = pos[i];
                vel[i] = 0.f;
            }
            return true;
        }
        float inst[3];
        float instSq = 0.f, curSq = 0.f;
        const float invDt = float(1.0 / dt);
        for (int i = 0; i < 3; ++i) {
            inst[i] = (pos[i] - prevPos[i]) * invDt;
            prevPos[i] = pos[i];
            if (!std::isfinite(inst[i])) {
                reset();
                return false;
            }
            instSq += inst[i] * inst[i];
            curSq += vel[i] * vel[i];
        }
        const float maxInst = flingMaxSpeed * 1.5f;
        if (instSq > maxInst * maxInst) {
            const float scale = maxInst / std::sqrt(instSq);
            for (int i = 0; i < 3; ++i) inst[i] *= scale;
            instSq = maxInst * maxInst;
        }
        const float tau = instSq >= curSq ? 0.028f : 0.075f;
        const float alpha = 1.f - std::exp(-float(dt) / tau);
        for (int i = 0; i < 3; ++i) vel[i] += alpha * (inst[i] - vel[i]);
        return true;
    }
};

// Combines live 3D drag/camera motion velocity with any fresh outward scroll-wheel impulse along wheelDir
// without double-counting radial travel already present in motionVel.
inline bool combineHeldThrowVelocity(const float* motionVel,
                                     bool motionFresh,
                                     const float* wheelDir,
                                     float wheelSpeed,
                                     bool wheelFresh,
                                     float outVel[3]) noexcept {
    if (!outVel) return false;
    outVel[0] = outVel[1] = outVel[2] = 0.f;
    float v[3]{};
    if (motionFresh && motionVel &&
        std::isfinite(motionVel[0]) && std::isfinite(motionVel[1]) && std::isfinite(motionVel[2])) {
        for (int i = 0; i < 3; ++i) v[i] = motionVel[i];
    }
    if (wheelFresh && wheelDir && wheelSpeed > 0.f && std::isfinite(wheelSpeed) &&
        std::isfinite(wheelDir[0]) && std::isfinite(wheelDir[1]) && std::isfinite(wheelDir[2])) {
        const float dNorm = std::sqrt(wheelDir[0] * wheelDir[0] + wheelDir[1] * wheelDir[1] + wheelDir[2] * wheelDir[2]);
        if (dNorm > 0.5f && std::isfinite(dNorm)) {
            const float d[3] = {wheelDir[0] / dNorm, wheelDir[1] / dNorm, wheelDir[2] / dNorm};
            const float along = v[0] * d[0] + v[1] * d[1] + v[2] * d[2];
            const float boost = wheelSpeed - std::fmax(along, 0.f);
            if (boost > 0.f) {
                for (int i = 0; i < 3; ++i) v[i] += d[i] * boost;
            }
        }
    }
    const float speedSq = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    if (!(speedSq >= flingMinSpeed * flingMinSpeed) || !std::isfinite(speedSq)) return false;
    const float speed = std::sqrt(speedSq);
    const float scale = speed > flingMaxSpeed ? (flingMaxSpeed / speed) : 1.f;
    for (int i = 0; i < 3; ++i) outVel[i] = v[i] * scale;
    return true;
}

// How long a queued throw may wait for its velocity: the work queue, the native release and the nine
// integrate steps of its settling count (8..0) must all fit. 250 ms, or the time of twelve steps at the
// captured physics rate when that is longer (below 48 Hz), never more than a second.
inline constexpr unsigned long long flingDeadlineBaseMs = 250, flingDeadlineMaxMs = 1000;
inline constexpr int flingDeadlineSteps = 12;
inline unsigned long long flingDeadlineMs(int frequencyHz) {
    if (frequencyHz <= 0) return flingDeadlineBaseMs;
    const unsigned long long hz = static_cast<unsigned long long>(frequencyHz);
    const unsigned long long steps = (flingDeadlineSteps * 1000ull + hz - 1) / hz;
    return steps < flingDeadlineBaseMs ? flingDeadlineBaseMs : steps > flingDeadlineMaxMs ? flingDeadlineMaxMs : steps;
}

// An inventory drag's hold is reset once: when its object or its native admission is not the one last reset
// for, or the hold generation has moved on since (something else began or ended a hold in between).
// admissionCounted false: nothing counts the native admissions (the optional group that hooks them is not
// there), so a cancelled drag and a new one at the same address cannot be told apart: every placement resets.
inline bool inventoryDragBegins(bool admissionCounted, uintptr_t object, unsigned long long admission,
                                unsigned long long hold, uintptr_t lastObject, unsigned long long lastAdmission,
                                unsigned long long lastHold) {
    return !admissionCounted || !lastObject || object != lastObject || admission != lastAdmission ||
           hold != lastHold;
}

// Preserve the grabbed point and proportional wheel motion in the physical plane.
inline bool heldPlaneRadiusScale(const float* origin, const float* grabbed, const float* plane,
                                  float rayDistance, float& scale) {
    const float nn = plane[0]*plane[0] + plane[1]*plane[1] + plane[2]*plane[2];
    if (!(nn > .5f) || !std::isfinite(nn) || !(rayDistance > 0.f)) return false;
    float delta[3], dot = 0.f;
    for (int i = 0; i < 3; ++i) { delta[i] = grabbed[i] - origin[i]; dot += delta[i]*plane[i]; }
    float length2 = 0.f;
    for (int i = 0; i < 3; ++i) { delta[i] -= plane[i]*dot/nn; length2 += delta[i]*delta[i]; }
    if (!(length2 > 1.e-6f) || !std::isfinite(length2) || !std::isfinite(rayDistance)) return false;
    scale = std::sqrt(length2) / rayDistance;
    return std::isfinite(scale) && scale > 0.f;
}

// Native 088D30 adds (history - history2) to current points, then 089330 rolls
// history -> history2 and current -> history. At the live pre-integration seam,
// changing ONLY history2 adds velocity without doubling it after that rollover.
// Preserve existing translation/rotation and stage all12 finite results before writing.
inline bool addFlingHistoryDelta(const float* velocity, float stepSeconds, float (*older)[3]) {
    if (!(stepSeconds > 0.f && stepSeconds < .1f) || !std::isfinite(stepSeconds)) return false;
    double v[3] = {velocity[0], velocity[1], velocity[2]};
    for (double x : v) if (!std::isfinite(x)) return false;
    const double speed = std::hypot(std::hypot(v[0], v[1]), v[2]);
    if (!(speed > 1.) || !std::isfinite(speed)) return false;
    if (speed > flingMaxSpeed)
        for (double& x : v) x *= double(flingMaxSpeed) / speed;
    float staged[4][3];
    for (int k = 0; k < 4; ++k)
        for (int i = 0; i < 3; ++i) {
            if (!std::isfinite(older[k][i])) return false;
            staged[k][i] = float(double(older[k][i]) - v[i] * double(stepSeconds));
            if (!std::isfinite(staged[k][i])) return false;
        }
    std::memcpy(older, staged, sizeof staged);
    return true;
}

// [Input] RotateHeldKey: a name (rmb, mmb, mouse4, mouse5, shift, ctrl, alt), a letter, or a virtual-key code as
// a number (so "0" is unbound, as every binding in first-person.ini). Unknown text: unbound.
inline int heldKeyFromText(const wchar_t* t) {
    if (!t) return 0;
    while (*t == L' ') ++t;
    wchar_t s[16]{};
    size_t n = 0;
    for (; t[n] && t[n] != L' ' && n < 15; ++n)
        s[n] = wchar_t(t[n] >= L'A' && t[n] <= L'Z' ? t[n] + 32 : t[n]);
    if (!n) return 0;
    const struct {
        const wchar_t* name;
        int key;
    } names[] = {{L"rmb", 0x02},   {L"mmb", 0x04},  {L"mouse4", 0x05}, {L"mouse5", 0x06},
                 {L"shift", 0x10}, {L"ctrl", 0x11}, {L"alt", 0x12}};
    for (const auto& e : names)
        if (!wcscmp(s, e.name)) return e.key;
    if (n == 1 && s[0] >= L'a' && s[0] <= L'z') return s[0] - 32; // a letter key
    wchar_t* end = nullptr;
    const long v = std::wcstol(s, &end, 10);
    return end && !*end && v > 0 && v < 255 ? int(v) : 0;
}
inline std::wstring heldKeyName(int key) {
    switch (key) {
    case 0:
        return L"unbound";
    case 0x01:
        return L"left mouse";
    case 0x02:
        return L"right mouse";
    case 0x04:
        return L"middle mouse";
    case 0x05:
        return L"mouse 4";
    case 0x06:
        return L"mouse 5";
    case 0x08:
        return L"Backspace";
    case 0x09:
        return L"Tab";
    case 0x0d:
        return L"Enter";
    case 0x10:
        return L"Shift";
    case 0x11:
        return L"Ctrl";
    case 0x12:
        return L"Alt";
    case 0x13:
        return L"Pause";
    case 0x14:
        return L"Caps Lock";
    case 0x1b:
        return L"Esc";
    case 0x20:
        return L"Space";
    case 0x21:
        return L"Page Up";
    case 0x22:
        return L"Page Down";
    case 0x23:
        return L"End";
    case 0x24:
        return L"Home";
    case 0x25:
        return L"Left";
    case 0x26:
        return L"Up";
    case 0x27:
        return L"Right";
    case 0x28:
        return L"Down";
    case 0x2d:
        return L"Insert";
    case 0x2e:
        return L"Delete";
    }
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return std::wstring(1, wchar_t(key));
    if (key >= 0x70 && key <= 0x87) return L"F" + std::to_wstring(key - 0x70 + 1);
    if (key >= 0x60 && key <= 0x69) return L"Num " + std::to_wstring(key - 0x60);
    // The other named keys. A symbol key has the name of the US layout here; the Settings pane asks the
    // keyboard layout for the symbol (settings_presentation.cpp keyName).
    static const struct {
        int key;
        const wchar_t* name;
    } named[] = {{0x0c, L"Clear"},     {0x2c, L"Print Screen"}, {0x5b, L"Left Win"},   {0x5c, L"Right Win"},
                 {0x5d, L"Menu"},      {0x6a, L"Num *"},        {0x6b, L"Num +"},      {0x6d, L"Num -"},
                 {0x6e, L"Num ."},     {0x6f, L"Num /"},        {0x90, L"Num Lock"},   {0x91, L"Scroll Lock"},
                 {0xa0, L"Left Shift"}, {0xa1, L"Right Shift"},  {0xa2, L"Left Ctrl"},  {0xa3, L"Right Ctrl"},
                 {0xa4, L"Left Alt"},  {0xa5, L"Right Alt"},    {0xba, L";"},          {0xbb, L"="},
                 {0xbc, L","},         {0xbd, L"-"},            {0xbe, L"."},          {0xbf, L"/"},
                 {0xc0, L"`"},         {0xdb, L"["},            {0xdc, L"\\"},         {0xdd, L"]"},
                 {0xde, L"'"},         {0xe2, L"\\"}};
    for (const auto& e : named)
        if (e.key == key) return e.name;
    return L"key " + std::to_wstring(key);
}

} // namespace fp
