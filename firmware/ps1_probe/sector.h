#pragma once

#include <stdint.h>

namespace sio {

constexpr unsigned sectorCount = 1024;

// Card replies to a sector read, by wire position:
// 0-1 none/FLAG, 2-3 ID 5A 5D, 4-5 don't care, 6-7 sync 5C 5D,
// 8-9 sector echo (MSB LSB), 10-137 data, 138 XOR of 8-137, 139 end 47.
struct Sector {
    uint8_t raw[140];
    unsigned count; // bytes actually exchanged; the rest of raw is unset
};

enum class CardStatus : uint8_t {
    Ok, Transfer, AckTimeout, BadId, BadSync, BadAddress, BadEnd, BadChecksum
};

// Read-only: sends 81 52 00 00 MSB LSB, then zeros.
// A sector out of range is BadAddress and never touches the bus.
template<class Bus>
CardStatus readSector(Bus &bus, unsigned sector, Sector &frame) {
    frame.count = 0;
    if (sector >= sectorCount) return CardStatus::BadAddress;
    const uint8_t msb = uint8_t(sector >> 8), lsb = uint8_t(sector & 0xff);

    const uint8_t request[] = {0x81, 0x52, 0, 0, msb, lsb};
    CardStatus status = CardStatus::Ok;
    uint8_t sum = 0;
    bus.select();
    while (frame.count < 140) {
        const unsigned at = frame.count;
        const uint8_t command = at < sizeof request ? request[at] : 0;
        uint8_t reply;
        if (!bus.exchange(command, reply)) {
            status = CardStatus::Transfer;
            break;
        }
        frame.raw[frame.count++] = reply;
        if (at >= 8 && at <= 138) sum ^= reply;

        if (at == 3 && (frame.raw[2] != 0x5a || reply != 0x5d)) {
            status = CardStatus::BadId;
        } else if (at == 7 && (frame.raw[6] != 0x5c || reply != 0x5d)) {
            status = CardStatus::BadSync;
        } else if (at == 9 && (frame.raw[8] != msb || reply != lsb)) {
            status = CardStatus::BadAddress;
        } else if (at < 139 && !bus.waitAck(at == 6 ? 3000 : 250)) {
            // Original Sony cards are slow to ACK the seventh byte.
            status = CardStatus::AckTimeout;
        }
        if (status != CardStatus::Ok) break;
    }
    bus.release();

    if (status != CardStatus::Ok) return status;
    if (frame.raw[139] != 0x47) return CardStatus::BadEnd;
    return sum ? CardStatus::BadChecksum : CardStatus::Ok;
}

// Sector 0 only. Checks the data; transport is judged by readSector's status.
inline bool validMcHeader(const Sector &frame) {
    if (frame.count != 140 || frame.raw[8] || frame.raw[9]) return false;
    if (frame.raw[10] != 'M' || frame.raw[11] != 'C') return false;
    uint8_t sum = 0;
    for (unsigned at = 10; at < 138; ++at) sum ^= frame.raw[at];
    return !sum;
}

} // namespace sio
