#pragma once
// The byte pattern of the game's own "add blood to a character" routine, and a search for it.
//
// Exanima 0.9.5.2g, RVA 0x158D70 (docs/BLOOD-RENDER-STUDY.md section 5):
//   void addBlood(character, const float point[3], bodyPart, float amount)   rcx, rdx, r8, xmm3
// It puts one record in a list on the character (count at +0x78C, at most 7; records of 0x30 bytes from +0x790).
// The character's own step (0x158B30, called from the combat update 0x169200) applies it 7 steps later to every
// mesh of the character. The whole routine is matched, byte for byte; only the target of its one call is free.
// A game build where it is not found exactly once gets no call.
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace fp::gameblood {

inline constexpr int16_t addBloodPattern[] = {
    0x53, 0x48, 0x8D, 0x64, 0x24, 0xC0, 0x66, 0x0F, 0x7F, 0x74, 0x24, 0x30, 0x48, 0x89, 0xCB, 0x0F, 0x28, 0xF3, 0x48, 0x8B,
    0x02, 0x48, 0x89, 0x44, 0x24, 0x20, 0x8B, 0x42, 0x08, 0x89, 0x44, 0x24, 0x28, 0x83, 0xBB, 0x8C, 0x07, 0x00, 0x00, 0x07,
    0x0F, 0x8D, 0x8B, 0x00, 0x00, 0x00, 0x66, 0x90, 0x8B, 0x83, 0x8C, 0x07, 0x00, 0x00, 0x48, 0x6B, 0xC0, 0x30, 0x4C, 0x89,
    0x84, 0x03, 0x90, 0x07, 0x00, 0x00, 0x8B, 0x83, 0x8C, 0x07, 0x00, 0x00, 0x48, 0x6B, 0xC0, 0x30, 0x48, 0x8D, 0x8C, 0x03,
    0x98, 0x07, 0x00, 0x00, 0x49, 0x81, 0xC0, 0xF0, 0x00, 0x00, 0x00, 0x48, 0x8D, 0x54, 0x24, 0x20, 0xE8, -1, -1, -1,
    -1, 0x8B, 0x83, 0x8C, 0x07, 0x00, 0x00, 0x48, 0x6B, 0xD0, 0x30, 0x48, 0x8B, 0x44, 0x24, 0x20, 0x48, 0x89, 0x84, 0x13,
    0xA8, 0x07, 0x00, 0x00, 0x8B, 0x44, 0x24, 0x28, 0x89, 0x84, 0x13, 0xB0, 0x07, 0x00, 0x00, 0x8B, 0x83, 0x8C, 0x07, 0x00,
    0x00, 0x48, 0x6B, 0xC0, 0x30, 0xC7, 0x84, 0x03, 0xB4, 0x07, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x8B, 0x83, 0x8C, 0x07,
    0x00, 0x00, 0x48, 0x6B, 0xC0, 0x30, 0x0F, 0x28, 0xC6, 0xF3, 0x0F, 0x11, 0x84, 0x03, 0xB8, 0x07, 0x00, 0x00, 0x83, 0x83,
    0x8C, 0x07, 0x00, 0x00, 0x01, 0x90, 0x66, 0x0F, 0x6F, 0x74, 0x24, 0x30, 0x48, 0x8D, 0x64, 0x24, 0x40, 0x5B, 0xC3};
inline constexpr size_t addBloodPatternSize = sizeof(addBloodPattern) / sizeof(addBloodPattern[0]);

// What the pattern proves about the character: where the list's count is, and how many records it holds.
inline constexpr size_t pendingCountOffset = 0x78C;
inline constexpr int pendingLimit = 7;
// The mod's own share of that list. The game's routine drops a record when the list is full, so a list that the
// mod filled would lose the blood of the game's own hits. The other 4 places stay free for the game.
inline constexpr int pendingModShare = 3;

// The offset of the only place in `data` where the pattern matches (-1 in the pattern matches any byte).
// Returns -1 when it matches nowhere, and -2 when it matches in more than one place.
inline ptrdiff_t findOnly(const uint8_t* data, size_t size, const int16_t* pattern, size_t patternSize) noexcept {
    if (!data || !pattern || !patternSize || size < patternSize) return -1;
    ptrdiff_t found = -1;
    for (size_t at = 0; at + patternSize <= size; ++at) {
        if (data[at] != uint8_t(pattern[0])) continue;
        size_t k = 1;
        while (k < patternSize && (pattern[k] < 0 || data[at + k] == uint8_t(pattern[k]))) ++k;
        if (k != patternSize) continue;
        if (found >= 0) return -2;
        found = ptrdiff_t(at);
    }
    return found;
}

// The amount for a stain of this radius. The game's step makes the radius amount x 30 + 10 cm (10 cm at least).
inline float amountForRadiusCm(float radiusCm) noexcept {
    const float r = radiusCm > 10.f ? (radiusCm < 40.f ? radiusCm : 40.f) : 10.f;
    return (r - 10.f) / 30.f;
}

// ---- The game's "clean an item" routine (the brush) ----
// Exanima 0.9.5.2g, RVA 0x11C750: clean(manager, int itemId, object or 0). It is the only code that uses the sound
// name "CleanItem01". It reads the item's dirt value from its record and, above 0x20, queues an action that
// lowers it; the game then composes the item's textures again. Two callers: a brush used on an object in the
// world (the object is given) and on an item in the inventory (no object).
// It is found by that name, not by an address: the one `lea reg, [rip + name]` in the code, then the routine's
// first bytes in the 0x100 bytes before it. Those bytes also prove where the arguments go (rcx to rbx, edx to
// esi, r8 to rdi).
inline constexpr char cleanSoundName[] = "CleanItem01";
inline constexpr uint8_t cleanPrologue[] = {0x53, 0x57, 0x56, 0x41, 0x54, 0x41, 0x55, 0x48, 0x8D, 0x64,
                                            0x24, 0xC0, 0x48, 0x89, 0xCB, 0x89, 0xD6, 0x4C, 0x89, 0xC7};

// The offset in `image` of the clean routine, or -1. `textBegin..textEnd` is the code; the name is looked for in
// the whole image. The name must be there once, with one reference to it from the code.
inline ptrdiff_t findCleanRoutine(const uint8_t* image, size_t size, size_t textBegin, size_t textEnd) noexcept {
    if (!image || textEnd > size || textBegin >= textEnd) return -1;
    const size_t nameSize = sizeof(cleanSoundName) - 1;
    ptrdiff_t name = -1;
    for (size_t at = 0; at + nameSize <= size; ++at) {
        if (image[at] != uint8_t(cleanSoundName[0]) || std::memcmp(image + at, cleanSoundName, nameSize) != 0) continue;
        if (name >= 0) return -1;
        name = ptrdiff_t(at);
    }
    if (name < 0) return -1;
    ptrdiff_t reference = -1;
    for (size_t at = textBegin; at + 7 <= textEnd; ++at) { // lea r64, [rip + disp32]: 48/4C 8D, modrm 00 reg 101
        if ((image[at] != 0x48 && image[at] != 0x4C) || image[at + 1] != 0x8D || (image[at + 2] & 0xC7) != 0x05) continue;
        int32_t disp = 0;
        std::memcpy(&disp, image + at + 3, 4);
        if (ptrdiff_t(at) + 7 + disp != name) continue;
        if (reference >= 0) return -1;
        reference = ptrdiff_t(at);
    }
    if (reference < 0) return -1;
    const size_t lowest = size_t(reference) > textBegin + 0x100 ? size_t(reference) - 0x100 : textBegin;
    for (size_t at = size_t(reference); at-- > lowest;)
        if (std::memcmp(image + at, cleanPrologue, sizeof cleanPrologue) == 0) return ptrdiff_t(at);
    return -1;
}

// True when a stain at `point` is a new one against the last stain on the same part: the place moved by 8 cm or
// more, or 5 s passed. The game's routine stamps a full stain each time, so a repeat at one place only makes a
// sudden darker patch.
inline bool stainIsNew(const float lastPoint[3], const float point[3], float secondsSinceLast) noexcept {
    const float dx = point[0] - lastPoint[0], dy = point[1] - lastPoint[1], dz = point[2] - lastPoint[2];
    return dx * dx + dy * dy + dz * dz >= 8.f * 8.f || !(secondsSinceLast < 5.f);
}

} // namespace fp::gameblood
