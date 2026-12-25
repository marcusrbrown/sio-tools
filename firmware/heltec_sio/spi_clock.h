#pragma once

#include <stdint.h>

namespace sio {

constexpr uint32_t padClockHz = 250000;

// ESP32-S3 SPI_CLOCK_REG value for padClockHz with CLK high for 7 of 20 ticks (35%).
// Returns 0 if the source clock cannot produce that waveform exactly.
constexpr uint32_t padClockDivider(uint32_t sourceHz) {
    constexpr uint32_t period = 20, high = 7;
    constexpr uint32_t tickHz = padClockHz * period;
    const uint32_t pre = sourceHz / tickHz;
    if (sourceHz % tickHz || pre < 1 || pre > 16) return 0;

    // SPI_CLOCK fields PRE, N, H and L store counts minus one. L must match N.
    return (pre - 1) << 18 | (period - 1) << 12 | (high - 1) << 6 | (period - 1);
}

template<class Spi>
bool beginPadSpi(Spi &spi, uint32_t sourceHz, int8_t sck, int8_t miso, int8_t mosi) {
    const uint32_t divider = padClockDivider(sourceHz);
    if (divider == 0 || !spi.begin(sck, miso, mosi, -1)) return false;
    // Cache the rate first or beginTransaction will replace the custom divider.
    spi.setFrequency(padClockHz);
    spi.setClockDivider(divider);
    return spi.getClockDivider() == divider;
}

} // namespace sio
