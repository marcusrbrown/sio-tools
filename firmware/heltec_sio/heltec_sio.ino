#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include "inspect.h"
#include "spi_clock.h"
#ifndef HELTEC_WIFI_LORA_32_V3
#error Select Heltec WiFi LoRa 32 (V3) as the target board.
#endif

constexpr uint8_t clkPin = 7, cmdPin = 2, dataPin = 4, attPin = 6, ackPin = 5;
constexpr uint32_t pollMs = 16;
static bool spiReady;
static bool oledReady;

// ACK measured about 1.9 us on the Dragon and 3.5-3.75 us on the Heltec.
// Latch the falling edge in case the pulse ends before SPI.transfer returns.
static volatile bool ackSeen;
static void ARDUINO_ISR_ATTR onAck() {
    ackSeen = true;
}

struct ControllerBus {
    void select() {
        SPI.beginTransaction(SPISettings(sio::padClockHz, SPI_LSBFIRST, SPI_MODE3));
        digitalWrite(attPin, LOW);
        delayMicroseconds(36);
    }

    uint8_t transfer(uint8_t command) {
        ackSeen = false;
        return SPI.transfer(command);
    }

    bool waitAck() {
        uint32_t start = micros();
        while (!ackSeen) {
            if (micros() - start >= 250) return false;
        }
        delayMicroseconds(35);
        return digitalRead(ackPin) == HIGH;
    }

    void release() {
        delayMicroseconds(5);
        digitalWrite(attPin, HIGH);
        SPI.endTransaction();
    }
};

static bool sendOled(uint8_t control, const uint8_t *bytes, size_t size) {
    Wire.beginTransmission(0x3c);
    Wire.write(control);
    size_t sent = Wire.write(bytes, size);
    return Wire.endTransmission() == 0 && sent == size;
}

static bool beginOled() {
    pinMode(Vext, OUTPUT);
    digitalWrite(Vext, LOW);
    delay(100);
    pinMode(RST_OLED, OUTPUT);
    digitalWrite(RST_OLED, LOW);
    delay(10);
    digitalWrite(RST_OLED, HIGH);
    delay(10);
    if (!Wire.setBufferSize(129) || !Wire.begin(SDA_OLED, SCL_OLED, 400000)) return false;
    Wire.setTimeOut(6);
    static const uint8_t init[] = {
        0xae, 0xd5, 0x80, 0xa8, 63, 0xd3, 0, 0x40, // display off, 64 rows
        0x8d, 0x14, 0xa1, 0xc8, 0xda, 0x12,        // charge pump and panel orientation
        0x81, 0x9f, 0xd9, 0xf1, 0xdb, 0x40, 0xa4, 0xa6,
        0x20, 0, 0x21, 0, 127, 0x22, 0, 7,         // horizontal addressing, full panel
    };
    return sendOled(0, init, sizeof init);
}

static bool updateOled(const sio::Report &r, uint32_t now) {
    // Two pages take about 6 ms at 400 kHz. Keep the same snapshot for all eight.
    static sio::Screen screen;
    static unsigned page = 0;
    static bool firstFrame = true;
    if (page == 0) sio::render(r, screen, (now / 500) % 2);
    for (int i = 0; i < 2; ++i) {
        if (!sendOled(0x40, screen[page], sizeof screen[page])) return false;
        page = (page + 1) % 8;
    }
    if (firstFrame && page == 0) {
        firstFrame = false;
        const uint8_t on = 0xaf;
        return sendOled(0, &on, 1);
    }
    return true;
}

static void reportSerial(const sio::Report &r, uint32_t now) {
    static sio::Report last;
    static uint32_t sentAt;
    if (now - sentAt < 1000 && last.status == r.status && last.size == r.size &&
        !memcmp(last.bytes, r.bytes, r.size)) return;
    sio::Line line;
    sio::describe(r, line);
    Serial.println(line);
    last = r;
    sentAt = now;
}

void setup() {
    pinMode(attPin, OUTPUT);
    digitalWrite(attPin, HIGH);
    Serial.setTxBufferSize(512);
    Serial.begin(115200);
    pinMode(ackPin, INPUT_PULLUP);
    attachInterrupt(ackPin, onAck, FALLING);

    const uint32_t divider = sio::padClockDivider(getApbFrequency());
    spiReady = divider != 0 && SPI.begin(clkPin, dataPin, cmdPin, -1);
    if (spiReady) {
        // Cache the rate first or beginTransaction will replace the custom divider.
        SPI.setFrequency(sio::padClockHz);
        SPI.setClockDivider(divider);
        spiReady = SPI.getClockDivider() == divider;
    }

    oledReady = beginOled();
    if (!oledReady) Serial.println("OLED init failed");
}

void loop() {
    static uint32_t previous;
    uint32_t now = millis();
    if (now - previous < pollMs) {
        delay(1);
        return;
    }
    previous = now;
    ControllerBus bus;
    sio::Report report;
    if (spiReady) report = sio::poll(bus);
    else report.status = sio::Status::SpiError;
    reportSerial(report, now);
    if (oledReady && !updateOled(report, now)) {
        oledReady = false;
        Serial.println("OLED update failed");
    }
}
