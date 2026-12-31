#include "../firmware/ps1_probe/go.h"
#include "../firmware/ps1_probe/sector.h"

#include <assert.h>
#include <initializer_list>
#include <stdio.h>
#include <string.h>

using sio::CardStatus;
using sio::Sector;

static_assert(sio::sectorCount == 1024, "128 KiB card");
static_assert(sizeof(CardStatus) == 1, "one byte status");
static_assert(int(CardStatus::Ok) == 0 && int(CardStatus::Transfer) == 1 &&
              int(CardStatus::AckTimeout) == 2 && int(CardStatus::BadId) == 3 &&
              int(CardStatus::BadSync) == 4 && int(CardStatus::BadAddress) == 5 &&
              int(CardStatus::BadEnd) == 6 && int(CardStatus::BadChecksum) == 7,
              "status order");

static constexpr unsigned frameBytes = 140;
static constexpr unsigned dataAt = 10, checksumAt = 138, endAt = 139;

// The card's side of one sector read. It rejects anything but that exact command.
struct Card {
    unsigned sector;
    uint8_t wire[frameBytes] = {};
    unsigned failAt = frameBytes;  // exchange that hits an SPI timeout
    unsigned acks = frameBytes;    // bytes acknowledged by the card
    unsigned sent = 0, waits = 0, selects = 0, releases = 0;
    bool selected = false;

    // A valid envelope around a header frame, whichever sector it sits in.
    explicit Card(unsigned number = 0) : sector(number) {
        wire[0] = 0xff;
        wire[1] = 0x08;
        wire[2] = 0x5a;
        wire[3] = 0x5d;
        wire[6] = 0x5c;
        wire[7] = 0x5d;
        wire[8] = uint8_t(number >> 8);
        wire[9] = uint8_t(number & 0xff);
        wire[dataAt] = 'M';
        wire[dataAt + 1] = 'C';
        wire[dataAt + 0x7f] = 0x0e;
        wire[endAt] = 0x47;
        seal();
    }
    // Recompute the transport checksum: address echo and 128 data bytes.
    void seal() {
        uint8_t sum = 0;
        for (unsigned i = 8; i < checksumAt; ++i) sum ^= wire[i];
        wire[checksumAt] = sum;
    }

    void select() {
        assert(!selected && !selects);
        selected = true;
        ++selects;
    }
    bool exchange(uint8_t command, uint8_t &reply) {
        assert(selected && sent < frameBytes);
        assert(sent == waits); // every later byte follows exactly one ACK
        const unsigned wanted = sent == 0 ? 0x81 : sent == 1 ? 0x52 :
                                sent == 4 ? sector >> 8 : sent == 5 ? sector & 0xff : 0;
        assert(command == wanted);
        if (sent == failAt) {
            reply = 0xa5;
            return false;
        }
        reply = wire[sent++];
        return true;
    }
    bool waitAck(unsigned timeoutUs) {
        assert(selected && waits + 1 == sent);
        assert(sent < frameBytes); // the last byte has no ACK
        assert(timeoutUs == (sent == 7 ? 3000u : 250u));
        return ++waits <= acks;
    }
    void release() {
        assert(selected);
        selected = false;
        ++releases;
    }
};

// Runs one transaction into a dirty buffer and checks what every exit must do.
static CardStatus read(Card &card, Sector &frame) {
    memset(frame.raw, 0xcc, sizeof frame.raw);
    frame.count = 999;
    const CardStatus status = sio::readSector(card, card.sector, frame);
    assert(card.selects == 1 && card.releases == 1 && !card.selected);
    assert(frame.count == card.sent);
    assert(!memcmp(frame.raw, card.wire, frame.count));
    return status;
}

static void expect(Card card, CardStatus wanted, unsigned count, unsigned waits) {
    Sector frame;
    assert(read(card, frame) == wanted);
    assert(frame.count == count);
    assert(card.waits == waits);
}

static void expectComplete(Card card, CardStatus wanted) {
    expect(card, wanted, frameBytes, frameBytes - 1);
}

static void expectHeader(Card card, bool valid) {
    Sector frame;
    assert(read(card, frame) == CardStatus::Ok);
    assert(frame.count == frameBytes && card.waits == frameBytes - 1);
    assert(sio::validMcHeader(frame) == valid);
}

// The host's side of the serial line: one byte, arriving at a chosen time.
struct Host {
    uint64_t arrivesUs;
    uint8_t value;
    uint64_t nowUs = 0;
    bool taken = false;

    bool receive(uint8_t &byte) {
        if (taken || nowUs < arrivesUs) return false;
        taken = true;
        byte = value;
        return true;
    }
    void pause(unsigned us) {
        nowUs += us;
        assert(us && nowUs <= 4000000);
    }
};

static void expectGo() {
    // Ready at once, and after a host pause far longer than any fixed delay.
    for (uint64_t at : {0u, 500000u, 2900000u}) {
        Host host{at, 'G'};
        assert(sio::waitForGo(host));
        assert(host.taken && host.nowUs >= at && host.nowUs < at + 1000);
    }
    // The first byte decides: nothing but G starts the probe.
    for (unsigned value : {0x00u, 0x0au, 0x0du, 0x46u, 0x48u, 0x67u, 0xc0u, 0xffu}) {
        Host host{500000, uint8_t(value)};
        assert(!sio::waitForGo(host));
        assert(host.taken && host.nowUs < 501000);
    }
    // Silence, or a G that comes too late, gives up after about 3 s.
    for (uint64_t at : {uint64_t(3100000), ~uint64_t(0)}) {
        Host host{at, 'G'};
        assert(!sio::waitForGo(host));
        assert(!host.taken && host.nowUs >= 2900000 && host.nowUs <= 3100000);
    }
}

int main() {
    expectGo();

    // Every address: command bytes, echo, checksum coverage, and header only at 0.
    for (unsigned sector = 0; sector < 1024; ++sector) {
        expectHeader(Card(sector), sector == 0);

        for (unsigned at : {8u, 9u}) {
            for (unsigned flip : {0x01u, 0x80u, 0xffu}) {
                Card card(sector);
                card.wire[at] ^= uint8_t(flip);
                card.seal(); // consistent checksum, wrong sector
                expect(card, CardStatus::BadAddress, 10, 9);
            }
        }

        // A checksum over the data alone is wrong unless the echo XORs to zero.
        const uint8_t echo = uint8_t((sector >> 8) ^ (sector & 0xff));
        Card dataOnly(sector);
        dataOnly.wire[checksumAt] ^= echo;
        expectComplete(dataOnly, echo ? CardStatus::BadChecksum : CardStatus::Ok);
    }

    // Out of range never touches the bus, including values that would truncate to 0.
    for (unsigned sector : {1024u, 1025u, 65535u, 65536u, 65537u, ~0u}) {
        Card card;
        Sector frame;
        frame.count = 999;
        assert(sio::readSector(card, sector, frame) == CardStatus::BadAddress);
        assert(!frame.count && !card.selects && !card.sent && !card.waits && !card.releases);
    }

    // FLAG and don't-care positions carry no meaning.
    for (unsigned at : {0u, 1u, 4u, 5u}) {
        for (unsigned value : {0x00u, 0x47u, 0x5cu, 0xffu}) {
            Card card;
            card.wire[at] = uint8_t(value);
            expectHeader(card, true);
        }
    }

    // SPI timeout on each byte, including the first and the last.
    for (unsigned at = 0; at < frameBytes; ++at) {
        Card card(0x2a5);
        card.failAt = at;
        expect(card, CardStatus::Transfer, at, at);
    }
    // Missing ACK after each nonterminal byte.
    for (unsigned acked = 0; acked < frameBytes - 1; ++acked) {
        Card card(0x2a5);
        card.acks = acked;
        expect(card, CardStatus::AckTimeout, acked + 1, acked + 1);
    }
    {
        Card empty;
        memset(empty.wire, 0xff, sizeof empty.wire);
        empty.acks = 0;
        expect(empty, CardStatus::AckTimeout, 1, 1);
    }

    // Wrong markers stop the transaction at the end of their pair.
    const struct { unsigned at, count; CardStatus status; } markers[] = {
        {2, 4, CardStatus::BadId},   {3, 4, CardStatus::BadId},
        {6, 8, CardStatus::BadSync}, {7, 8, CardStatus::BadSync},
    };
    for (const auto &marker : markers) {
        for (unsigned flip : {0x01u, 0x80u, 0xffu}) {
            Card card;
            card.wire[marker.at] ^= uint8_t(flip);
            expect(card, marker.status, marker.count, marker.count - 1);
        }
    }

    {
        Card badEnd;
        badEnd.wire[endAt] = 0x4e;
        expectComplete(badEnd, CardStatus::BadEnd);
        badEnd.wire[checksumAt] ^= 1;
        expectComplete(badEnd, CardStatus::BadEnd); // framing is reported first
    }

    // Any one corrupted data or checksum byte breaks the transport XOR.
    for (unsigned sector : {0u, 0x100u, 0x2a5u, 0x3ffu}) {
        for (unsigned at = dataAt; at <= checksumAt; ++at) {
            Card card(sector);
            card.wire[at] ^= 0x40;
            expectComplete(card, CardStatus::BadChecksum);
        }
    }

    // Good transport, structurally corrupt header.
    {
        Card card;
        card.wire[dataAt + 0x20] = 0xa5;
        card.seal();
        expectHeader(card, false);

        // Nonzero padding is fine when the header's own XOR covers it.
        card.wire[dataAt + 0x7f] ^= 0xa5;
        card.seal();
        expectHeader(card, true);
    }
    for (unsigned at : {0u, 1u}) {
        Card card;
        card.wire[dataAt + at] ^= 0x20;
        card.wire[dataAt + 0x7f] ^= 0x20; // XOR still holds; only the magic is wrong
        card.seal();
        expectHeader(card, false);
    }

    // A header needs a complete frame that echoed sector 0.
    {
        Card card;
        Sector frame;
        assert(read(card, frame) == CardStatus::Ok);
        for (unsigned count : {0u, 12u, 138u, 139u, 141u}) {
            frame.count = count;
            assert(!sio::validMcHeader(frame));
        }
        frame.count = frameBytes;
        for (unsigned at : {8u, 9u}) {
            frame.raw[at] = 1;
            assert(!sio::validMcHeader(frame));
            frame.raw[at] = 0;
        }
        assert(sio::validMcHeader(frame));
    }

    puts("PS1 sector read passed");
}
