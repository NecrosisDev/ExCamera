#include "xr/cast_input.h"
#include "../test_support.hpp"

namespace {
bool casts_once_per_press() {
    fp::xr::CastButton button;
    CHECK(!button.sample(1, 2, 3, 4, 0, true));
    CHECK(!button.sample(1, 2, 3, 4, 0, false));
    CHECK(button.sample(1, 2, 3, 4, 0, true));
    CHECK(!button.sample(1, 2, 3, 4, 0, true));
    CHECK(!button.sample(1, 2, 3, 4, 0, false));
    CHECK(button.sample(1, 2, 3, 4, 0, true));
    return true;
}

bool ownership_changes_require_a_new_release() {
    fp::xr::CastButton button;
    CHECK(!button.sample(1, 2, 3, 4, 0, false));
    CHECK(!button.sample(0, 0, 0, 0, 0, false));
    CHECK(!button.sample(1, 2, 3, 4, 0, true));
    CHECK(!button.sample(1, 2, 3, 4, 0, false));
    CHECK(!button.sample(1, 2, 3, 4, 1, true));
    CHECK(!button.sample(1, 2, 3, 4, 1, false));
    CHECK(!button.sample(1, 3, 3, 4, 1, true));
    CHECK(!button.sample(1, 3, 3, 4, 1, false));
    CHECK(!button.sample(1, 3, 4, 4, 1, true));
    CHECK(!button.sample(1, 3, 4, 4, 1, false));
    CHECK(!button.sample(1, 3, 4, 5, 1, true));
    CHECK(!button.sample(1, 3, 4, 5, 1, false));
    CHECK(!button.sample(2, 3, 4, 5, 1, true));
    CHECK(!button.sample(2, 3, 4, 5, 1, false));
    CHECK(button.sample(2, 3, 4, 5, 1, true));
    return true;
}
}

int main() {
    return casts_once_per_press() && ownership_changes_require_a_new_release() ? 0 : 1;
}
