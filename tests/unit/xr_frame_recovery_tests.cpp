#include "xr/frame_recovery.h"
#include "../test_support.hpp"
#include <stdexcept>

namespace {
using fp::xr::FrameCall;
struct FakeRuntime {
    bool begun = false, lost = false, desktopDirty = false;
    unsigned copied = 0, waitCalls = 0, beginCalls = 0, ends = 0, restores = 0, layers = 0;
    FrameCall waitResult = FrameCall::ready, beginResult = FrameCall::ready;
    bool acceptEnd = true, restoredBeforeEnd = true;

    bool start() {
        return fp::xr::startRuntimeFrame(begun, lost,
            [&]() noexcept { ++waitCalls; return waitResult; },
            [&]() noexcept { ++beginCalls; return beginResult; });
    }
    bool submit(unsigned count) {
        return fp::xr::endBegunFrame(begun, lost, copied, count, [&](unsigned submitted) noexcept {
            ++ends;
            layers = submitted;
            restoredBeforeEnd = !desktopDirty;
            return acceptEnd;
        });
    }
    auto recover() {
        return fp::xr::FrameRecovery{
            [this]() noexcept { ++restores; desktopDirty = false; },
            [this]() noexcept { submit(0); },
        };
    }
};

bool menu_failure_and_no_render_close_frames() {
    FakeRuntime xr;
    CHECK(xr.start());
    try {
        auto recovery = xr.recover();
        xr.desktopDirty = true;
        throw std::runtime_error("simulated overlay failure");
    } catch (const std::runtime_error&) {}
    CHECK(!xr.begun && xr.ends == 1 && xr.restores == 1 && xr.restoredBeforeEnd && xr.layers == 0);
    CHECK(xr.start());
    { auto recovery = xr.recover(); } // shouldRender false, no draw performed
    CHECK(xr.ends == 2 && xr.layers == 0 && !xr.begun);
    return true;
}

bool timeout_and_end_failure_allow_one_closure() {
    FakeRuntime xr;
    CHECK(xr.start());
    {
        auto recovery = xr.recover();
        xr.copied = 1;
        xr.desktopDirty = true;
        int64_t timeout = 0;
        CHECK(!fp::xr::acquireRuntimeImage(xr.lost, []() noexcept { return true; },
            [&](int64_t duration) noexcept { timeout = duration; return false; }));
        CHECK(timeout == 100'000'000);
        xr.acceptEnd = false;
    }
    CHECK(!xr.begun && xr.lost && xr.copied == 0 && xr.layers == 0 && xr.restoredBeforeEnd);
    CHECK(!xr.submit(2) && xr.ends == 1);
    CHECK(!xr.start() && xr.waitCalls == 1);
    FakeRuntime restarted;
    CHECK(restarted.start());
    {
        auto recovery = restarted.recover();
        CHECK(restarted.submit(1));
        recovery.dismiss();
    }
    CHECK(restarted.ends == 1 && restarted.restores == 0 && restarted.layers == 1);
    return true;
}

bool runtime_loss_during_start() {
    FakeRuntime waiting;
    waiting.waitResult = FrameCall::lost;
    CHECK(!waiting.start() && waiting.lost && !waiting.begun && waiting.beginCalls == 0);
    FakeRuntime beginning;
    beginning.beginResult = FrameCall::lost;
    CHECK(beginning.start() && beginning.begun && beginning.lost);
    CHECK(!beginning.submit(1) && beginning.ends == 1 && beginning.layers == 0);
    FakeRuntime failed;
    failed.beginResult = FrameCall::failed;
    CHECK(!failed.start() && failed.lost && !failed.begun && failed.ends == 0);
    return true;
}
}

int main() {
    return menu_failure_and_no_render_close_frames() &&
           timeout_and_end_failure_allow_one_closure() &&
           runtime_loss_during_start() ? 0 : 1;
}
