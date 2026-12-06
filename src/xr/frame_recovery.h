#pragma once
#include <cstdint>

namespace fp::xr {
enum class FrameCall { ready, lost, failed };

template<class Wait, class Begin>
bool startRuntimeFrame(bool& begun, bool& lost, Wait wait, Begin begin) noexcept {
    if (begun || lost) return false;
    if (wait() != FrameCall::ready) {
        lost = true;
        return false;
    }
    const auto result = begin();
    begun = result != FrameCall::failed;
    lost = result != FrameCall::ready;
    return begun;
}

inline constexpr int64_t imageWaitNanoseconds = 100'000'000;
template<class Acquire, class Wait>
bool acquireRuntimeImage(bool& lost, Acquire acquire, Wait wait) noexcept {
    if (lost) return false;
    const bool ready = acquire() && wait(imageWaitNanoseconds);
    if (!ready) lost = true;
    return ready;
}

// The host owns the render context. Any exit before handing off or submitting
// a frame restores that context's desktop target, then ends the frame empty.
template<class Restore, class End>
class FrameRecovery {
    Restore restore_;
    End end_;
    bool armed_ = true;

public:
    FrameRecovery(Restore restore, End end) noexcept : restore_(restore), end_(end) {}
    FrameRecovery(const FrameRecovery&) = delete;
    FrameRecovery& operator=(const FrameRecovery&) = delete;
    ~FrameRecovery() {
        if (!armed_) return;
        restore_();
        end_();
    }
    void dismiss() noexcept { armed_ = false; }
};

// Clear ownership before calling the runtime. Even a rejected end consumes the
// host's frame, and recovery must not issue a second end for that frame.
template<class End>
bool endBegunFrame(bool& begun, bool& lost, unsigned& copied, uint32_t layers, End end) noexcept {
    if (!begun) return false;
    begun = false;
    copied = 0;
    const uint32_t submitted = lost ? 0u : layers;
    if (!end(submitted)) lost = true;
    return !lost && submitted != 0;
}
}
