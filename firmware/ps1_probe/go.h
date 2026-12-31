#pragma once

#include <stdint.h>

namespace sio {

// The loader can consume early probe output with its last reply.
// Poll for the host's first byte for up to about three seconds.
template<class Link>
bool waitForGo(Link &link) {
    for (unsigned poll = 0; poll < 30000; ++poll) {
        uint8_t byte;
        if (link.receive(byte)) return byte == 'G';
        link.pause(100);
    }
    return false;
}

} // namespace sio
