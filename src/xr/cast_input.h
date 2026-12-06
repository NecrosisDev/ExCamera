#pragma once
#include <cstdint>

namespace fp::xr {
class CastButton {
    uintptr_t owner_ = 0;
    uint64_t stream_ = 0, epoch_ = 0;
    unsigned generation_ = 0, hand_ = 0;
    bool released_ = false;

public:
    bool sample(uintptr_t owner, uint64_t stream, uint64_t epoch, unsigned generation,
                unsigned hand, bool down) noexcept {
        if (!owner || owner != owner_ || stream != stream_ || epoch != epoch_ ||
            generation != generation_ || hand != hand_) {
            owner_ = owner;
            stream_ = stream;
            epoch_ = epoch;
            generation_ = generation;
            hand_ = hand;
            released_ = false;
        }
        const bool pressed = owner && released_ && down;
        released_ = owner && !down;
        return pressed;
    }
};
}
