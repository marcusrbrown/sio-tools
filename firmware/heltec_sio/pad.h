#pragma once

#include <stdint.h>

namespace sio {

enum class Status { NoPad, AckTimeout, BadHeader, Unsupported, Digital, Analog, SpiError };

struct Report {
    Status status = Status::NoPad;
    uint8_t bytes[9] = {};
    uint8_t size = 0;

    bool connected() const { return status == Status::Digital || status == Status::Analog; }
    uint16_t buttons() const {
        return connected() ? uint16_t(~(bytes[3] | (bytes[4] << 8))) : 0;
    }
};

// 01 selects the controller, 42 reads it. The reply ID sets the transfer length.
template<class Bus>
Report poll(Bus &bus) {
    Report r;
    static constexpr uint8_t request[9] = {0x01, 0x42};
    uint8_t length = 5;
    bus.select();
    while (r.size < length) {
        const uint8_t value = bus.transfer(request[r.size]);
        r.bytes[r.size++] = value;
        if (r.size == 2) {
            if (value == 0x73) {
                length = 9;
            } else if (value != 0x41) {
                r.status = Status::Unsupported;
                break;
            }
        }
        if (r.size == length) {
            // The DualShock 2 can return 00 instead of 5A after an Analog toggle.
            if (r.bytes[2] != 0x5a && r.bytes[2] != 0) {
                r.status = Status::BadHeader;
            } else {
                r.status = length == 5 ? Status::Digital : Status::Analog;
            }
        } else if (!bus.waitAck()) {
            r.status = r.size == 1 ? Status::NoPad : Status::AckTimeout;
            break;
        }
    }
    bus.release();
    return r;
}

} // namespace sio
