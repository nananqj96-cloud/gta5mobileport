#include "../src/kbm_focus_policy.h"
#include <cassert>

int main() {
    using namespace vicebox;
    assert(KbmMayCapture(true, true, true, false, false));
    assert(!KbmMustRelease(true, true, true, true, false, false));
    for (int i = 0; i < 5; ++i) {
        bool live = i != 0, enabled = i != 1, focus = i != 2;
        bool menu = i == 3, loading = i == 4;
        assert(!KbmMayCapture(live, enabled, focus, menu, loading));
        assert(KbmMustRelease(true, live, enabled, focus, menu, loading));
        assert(!KbmMustRelease(false, live, enabled, focus, menu, loading));
    }
}
