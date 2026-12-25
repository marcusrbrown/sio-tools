#include "../firmware/heltec_sio/inspect.h"
#include "../firmware/heltec_sio/spi_clock.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

using sio::Report;
using sio::Status;

// A captured reply plus the number of bytes acknowledged by the controller.
struct Trace {
    const uint8_t *reply;
    size_t length;
    size_t acks;
    size_t sent = 0;
    size_t waits = 0;
    bool selected = false;

    void select() {
        assert(!selected);
        selected = true;
    }
    uint8_t transfer(uint8_t command) {
        assert(selected && sent < length && sent == waits);
        if (sent == 0) assert(command == 0x01);
        else if (sent == 1) assert(command == 0x42);
        else assert(command == 0);
        return reply[sent++];
    }
    bool waitAck() {
        assert(selected && waits < sent);
        return ++waits <= acks;
    }
    void release() {
        assert(selected);
        selected = false;
    }
};

template<size_t N>
static Report replay(const uint8_t (&reply)[N], size_t acks) {
    Trace bus{reply, N, acks};
    auto result = sio::poll(bus);
    assert(!bus.selected);
    assert(bus.sent == N);
    bool timedOut = result.status == Status::NoPad || result.status == Status::AckTimeout;
    assert(bus.waits == acks + (timedOut ? 1 : 0));
    assert(result.size == N);
    assert(!memcmp(result.bytes, reply, result.size));
    return result;
}

// A frequency change in SPIClass discards any custom divider.
struct SpiStartup {
    bool beginOk = true;
    bool acceptsDivider = true;
    bool begun = false;
    uint32_t cachedHz = 0;
    uint32_t divider = 0;

    bool begin(int8_t sck, int8_t miso, int8_t mosi, int8_t ss) {
        assert(sck == 7 && miso == 4 && mosi == 2 && ss == -1);
        begun = beginOk;
        return begun;
    }
    void setFrequency(uint32_t hz) {
        assert(begun);
        if (hz != cachedHz) divider = 0; // No custom duty cycle.
        cachedHz = hz;
    }
    void setClockDivider(uint32_t value) {
        assert(begun);
        if (acceptsDivider) divider = value;
    }
    uint32_t getClockDivider() const { return divider; }
};

static void checkClock(uint32_t sourceHz) {
    SpiStartup spi;
    assert(sio::beginPadSpi(spi, sourceHz, 7, 4, 2));
    spi.setFrequency(sio::padClockHz); // First transaction requests this rate again.
    const uint32_t divider = spi.getClockDivider();
    const uint32_t pre = ((divider >> 18) & 15) + 1;
    const uint32_t period = ((divider >> 12) & 63) + 1;
    const uint32_t high = ((divider >> 6) & 63) + 1;
    assert((divider >> 22) == 0);
    assert((divider & 63) + 1 == period);
    assert(sourceHz == 250000 * pre * period);
    assert(100 * high == 35 * period);
}

int main() {
    checkClock(40000000);
    checkClock(80000000);
    assert(sio::padClockDivider(40000000) == 0x1d3193); // Measured RAM probe setting.
    assert(!sio::padClockDivider(0));
    assert(!sio::padClockDivider(85000000));

    SpiStartup badClock, noBus, noReadback;
    noBus.beginOk = false;
    noReadback.acceptsDivider = false;
    assert(!sio::beginPadSpi(badClock, 81000000, 7, 4, 2) && !badClock.begun);
    assert(!sio::beginPadSpi(noBus, 80000000, 7, 4, 2));
    assert(!sio::beginPadSpi(noReadback, 80000000, 7, 4, 2));

    const auto digital = replay({0xff, 0x41, 0x5a, 0xff, 0xff}, 4);
    assert(digital.status == Status::Digital && digital.buttons() == 0);

    // D-pad Left and Square use the last bit of each button byte.
    assert(replay({0xff, 0x41, 0x5a, 0x7f, 0xff}, 4).buttons() == 0x0080);
    assert(replay({0xff, 0x41, 0x5a, 0xff, 0x7f}, 4).buttons() == 0x8000);
    assert(replay({0xff, 0xc1}, 1).status == Status::Unsupported);
    assert(replay({0xff, 0x41, 0xda, 0xff, 0xff}, 4).status == Status::BadHeader);

    const auto analog = replay({0xff, 0x73, 0x5a, 0xff, 0xbf, 0x86, 0x7e, 0x7f, 0x86}, 8);
    assert(analog.status == Status::Analog && analog.buttons() == (1 << 14));
    const auto switched = replay({0xff, 0x73, 0x00, 0xff, 0xff, 0x86, 0x7a, 0x7f, 0x86}, 8);
    assert(switched.status == Status::Analog);
    const auto combo = replay({0xff, 0x41, 0x5a, 0xee, 0x3f}, 4);
    assert(combo.buttons() == 0xc011);

    const auto empty = replay({0xff}, 0);
    assert(empty.status == Status::NoPad && !empty.connected());
    const auto lost = replay({0xff, 0x73, 0x5a, 0, 0}, 4);
    assert(lost.status == Status::AckTimeout && !lost.connected() && !lost.buttons());
    const auto invalid = replay({0xff, 0x41, 0x7e, 0, 0}, 4);
    assert(invalid.status == Status::BadHeader && !invalid.connected() && !invalid.buttons());
    assert(replay({0xff, 0xff}, 1).status == Status::Unsupported);
    sio::Line line;
    sio::describe(digital, line);
    assert(!strcmp(line, "DIGITAL buttons=- raw=FF415AFFFF"));
    sio::describe(analog, line);
    assert(!strcmp(line, "ANALOG buttons=Cross lx=127 ly=134 rx=134 ry=126 raw=FF735AFFBF867E7F86"));
    sio::describe(combo, line);
    assert(!strcmp(line, "DIGITAL buttons=Select,DPadUp,Cross,Square raw=FF415AEE3F"));
    sio::describe(lost, line);
    assert(!strcmp(line, "ACK TIMEOUT byte=5 raw=FF735A0000"));
    sio::describe(empty, line);
    assert(!strcmp(line, "NO PAD raw=FF"));
    Report failed;
    failed.status = Status::SpiError;
    sio::describe(failed, line);
    assert(!strcmp(line, "SPI ERROR raw=-"));
    const auto all = replay({0xff, 0x73, 0x5a, 0, 0, 255, 255, 255, 255}, 8);
    sio::describe(all, line);
    assert(!strcmp(line, "ANALOG buttons=Select,L3,R3,Start,DPadUp,DPadRight,DPadDown,DPadLeft,"
                         "L2,R2,L1,R1,Triangle,Circle,Cross,Square lx=255 ly=255 rx=255 ry=255 raw=FF735A0000FFFFFFFF"));
    sio::Screen screen = {}, other = {};
    sio::render(digital, screen, false);
    assert(memcmp(screen, other, sizeof screen));
    sio::render(analog, screen, false);
    sio::render(analog, other, true);
    assert(memcmp(screen[0], other[0], sizeof screen[0])); // heartbeat
    assert(!memcmp(screen + 1, other + 1, sizeof screen - sizeof screen[0]));
    auto released = analog;
    released.bytes[4] = 0xff;
    sio::render(released, other, false);
    assert(memcmp(screen[3], other[3], sizeof screen[3])); // Cross highlight
    assert(memcmp(screen[7], other[7], sizeof screen[7])); // raw reply
    auto moved = analog;
    moved.bytes[7] = 255;
    sio::render(moved, other, false);
    assert(memcmp(screen[6], other[6], sizeof screen[6])); // left X
    sio::render(empty, screen, false);
    sio::render(empty, other, false);
    assert(!memcmp(screen, other, sizeof screen)); // no stale controls on disconnect
    sio::render(lost, other, false);
    assert(memcmp(screen, other, sizeof screen));
    puts("Controller protocol, serial and OLED inspection passed");
}
