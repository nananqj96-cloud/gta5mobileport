#include "../src/chiaki_diagnostics.h"
#include <cassert>
using namespace vicebox;
int main() {
    assert(!ChiakiStreamHandshakeComplete("[I] Ctrl connected"));
    assert(!ChiakiStreamHandshakeComplete("[I] Using hardware decoder d3d11va"));
    assert(!ChiakiStreamHandshakeComplete("[E] StreamConnection Takion connect failed"));
    assert(ChiakiStreamHandshakeComplete("[I] StreamConnection successfully received streaminfo"));
    assert(ChiakiTransportFailure("\x1b[38;5;31m[E] \x1b[0mTakion failed to receive init ack"));
    assert(ChiakiTransportFailure("[E] Senkusha connect timeout"));
    assert(!ChiakiTransportFailure("Haptics already connected"));
}
