// Single-pass ESP32-S3 RAM reader. No Arduino runtime or flash-backed code.
#include <stddef.h>
#include "esp32s3/rom/ets_sys.h"
#include "esp32s3/rom/gpio.h"
#include "esp32s3/rom/uart.h"
#include "soc/gpio_sig_map.h"
#include "soc/gpio_struct.h"
#include "soc/spi_struct.h"
#include "soc/system_struct.h"
#include "../heltec_sio/spi_clock.h"
#include "go.h"
#include "sector.h"

namespace {
constexpr unsigned cmd = 2, data = 4, ack = 5, att = 6, clk = 7;
constexpr unsigned outputs = (1u << cmd) | (1u << att) | (1u << clk);
constexpr unsigned ackMask = 1u << ack, attMask = 1u << att;
constexpr unsigned ticksPerUs = 40;
static auto &pins = *reinterpret_cast<gpio_dev_t *>(DR_REG_GPIO_BASE);
static auto &spi = *reinterpret_cast<spi_dev_t *>(DR_REG_SPI2_BASE);

static unsigned cycles() {
    unsigned n;
    asm volatile("rsr.ccount %0" : "=a"(n) :: "memory");
    return n;
}

static bool ready() {
    const unsigned start = cycles();
    while (spi.cmd.update || spi.cmd.usr) {
        if (cycles() - start >= 100 * ticksPerUs) return false;
    }
    return true;
}

struct HostLink {
    bool receive(uint8_t &byte) { return uart_rx_one_char(&byte) == ETS_OK; }
    void pause(unsigned us) { ets_delay_us(us); }
};

struct CardBus {
    void select() {
        pins.out_w1tc = attMask;
        ets_delay_us(36);
    }
    bool exchange(uint8_t command, uint8_t &reply) {
        spi.data_buf[0] = command;
        spi.cmd.update = 1;
        if (!ready()) return false;
        pins.status_w1tc = ackMask;
        spi.cmd.usr = 1;
        if (!ready()) return false;
        reply = uint8_t(spi.data_buf[0]);
        return true;
    }
    bool waitAck(unsigned timeoutUs) {
        const unsigned start = cycles();
        while (!(pins.status & ackMask)) {
            if (cycles() - start >= timeoutUs * ticksPerUs) return false;
        }
        ets_delay_us(35);
        return (pins.in & ackMask) != 0;
    }
    void release() {
        ets_delay_us(5);
        pins.out_w1ts = attMask;
    }
};

static bool setup() {
    rom_gpio_output_set(0, 0, 0, outputs | ackMask | (1u << data));
    for (unsigned pin = cmd; pin <= clk; ++pin) {
        if (pin == 3) continue;
        rom_gpio_pad_select_gpio(pin);
        rom_gpio_pad_input_enable(pin);
        if ((1u << pin) & outputs) rom_gpio_matrix_out(pin, SIG_GPIO_OUT_IDX, false, false);
    }
    rom_gpio_output_set(outputs, 0, outputs, 0);
    // Latch falling ACK edges even if the pulse ends before the transfer returns.
    pins.pin[ack].int_type = 2;
    pins.pin[ack].int_ena = 1;

    auto &sys = *reinterpret_cast<system_dev_t *>(DR_REG_SYSTEM_BASE);
    sys.perip_clk_en0.spi2_clk_en = 1;
    sys.perip_rst_en0.spi2_rst = 1;
    sys.perip_rst_en0.spi2_rst = 0;
    spi.clk_gate.val = 0;
    spi.clk_gate.clk_en = 1;
    spi.clk_gate.mst_clk_active = 1;
    spi.clk_gate.mst_clk_sel = 0; // 40 MHz crystal, not Arduino's APB clock.
    spi.slave.val = 0;
    spi.misc.val = 0x3f; // All hardware selects disabled; ATT is manual.
    spi.misc.ck_idle_edge = 1;
    spi.dma_conf.val = 0;
    spi.dma_conf.rx_afifo_rst = 1;
    spi.dma_conf.buf_afifo_rst = 1;
    spi.user.val = 0;
    spi.user.usr_mosi = 1;
    spi.user.usr_miso = 1;
    spi.user.doutdin = 1;
    spi.ctrl.val = 0;
    spi.ctrl.rd_bit_order = 1;
    spi.ctrl.wr_bit_order = 1;
    spi.ms_dlen.val = 7;
    constexpr uint32_t divider = sio::padClockDivider(40000000);
    static_assert(divider == 0x1d3193);
    spi.clock.val = divider;
    spi.cmd.update = 1;
    if (!ready() || spi.clock.val != divider) return false;
    rom_gpio_matrix_in(data, FSPIQ_IN_IDX, false);
    rom_gpio_matrix_out(cmd, FSPID_OUT_IDX, false, false);
    rom_gpio_matrix_out(clk, FSPICLK_OUT_IDX, false, false);
    ets_delay_us(2500);
    constexpr unsigned idle = (1u << clk) | attMask | ackMask | (1u << data);
    return (pins.in & idle) == idle;
}

static void hex(uint8_t value) {
    for (int shift = 4; shift >= 0; shift -= 4) {
        unsigned digit = (value >> shift) & 15;
        uart_tx_one_char(digit < 10 ? '0' + digit : 'A' + digit - 10);
    }
}

// Send the complete reply so the host can verify transport independently.
static void dump(CardBus &bus) {
    sio::Sector frame;
    for (unsigned sector = 0; sector < sio::sectorCount; ++sector) {
        const auto status = sio::readSector(bus, sector, frame);
        uart_tx_one_char('S');
        hex(uint8_t(sector >> 8));
        hex(uint8_t(sector));
        hex(uint8_t(status));
        hex(uint8_t(frame.count));
        uart_tx_one_char(' ');
        for (unsigned i = 0; i < frame.count; ++i) hex(frame.raw[i]);
        uart_tx_one_char('\n');
        if (status != sio::CardStatus::Ok) {
            uart_tx_one_char('E');
            return;
        }
    }
    uart_tx_one_char('Z');
}
} // namespace

extern "C" [[noreturn]] void start() {
    HostLink host;
    if (sio::waitForGo(host) && ets_get_cpu_frequency() == ticksPerUs && setup()) {
        uart_tx_one_char('R');
        uart_tx_one_char('\n');
        ets_delay_us(250000); // Let the host start a logic capture.
        CardBus bus;
        dump(bus);
        pins.pin[ack].int_ena = 0;
    } else {
        uart_tx_one_char('E');
    }
    uart_tx_one_char('\n');
    for (;;) ets_delay_us(1000);
}
