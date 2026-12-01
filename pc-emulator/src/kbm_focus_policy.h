#pragma once

namespace vicebox {
// Pure policy shared by the window loop and regression tests. Never capture or
// retain the cursor when gameplay is not the active foreground interaction.
inline bool KbmMayCapture(bool sessionVisible, bool enabled, bool foreground,
                          bool menuOpen, bool loading) {
    return sessionVisible && enabled && foreground && !menuOpen && !loading;
}
inline bool KbmAcceptClick(bool pending, bool withinViewport, bool onGameWindow,
                           unsigned long long ageMs) {
    return pending && withinViewport && onGameWindow && ageMs <= 500;
}
inline bool KbmMustRelease(bool locked, bool sessionVisible, bool enabled,
                           bool foreground, bool menuOpen, bool loading) {
    return locked && !KbmMayCapture(sessionVisible, enabled, foreground, menuOpen, loading);
}
}
