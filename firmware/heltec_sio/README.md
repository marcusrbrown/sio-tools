# Heltec WiFi LoRa 32 V3 controller reader

The board polls one PlayStation controller every 16 ms. It supports digital (`41`) and analog (`73`) replies.
It sends only `01 42` followed by zeros. Use the controller's Analog button to change modes.
This sketch does not configure rumble, access memory cards, or use the radios.

## Build and test

From the repository root, run the host tests without a board:

```sh
c++ -std=c++17 -Wall -Wextra -Werror tests/heltec.cpp firmware/heltec_sio/inspect.cpp -o "${TMPDIR:-/tmp}/test-heltec-sio"
"${TMPDIR:-/tmp}/test-heltec-sio"
```

Use Arduino CLI with Espressif's `esp32:esp32@4.0.0` core. The core includes the SPI and Wire libraries.
On macOS, Arduino IDE also ships the CLI at `/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli`.

```sh
arduino-cli compile --fqbn esp32:esp32:heltec_wifi_lora_32_V3 --warnings all firmware/heltec_sio
```

Compilation does not flash the board. Back up the board before replacing its firmware.

## Wiring

Disconnect USB and battery power before wiring. Remove the Dragon connections, including its power and ground.
Never connect both hosts to the controller bus at once.

Use the GPIO numbers printed on the [V3 board](https://resource.heltec.cn/download/WiFi_LoRa_32_V3/HTIT-WB32LA%28F%29_V3.png), not physical header positions.
Looking into the controller socket with the beveled corners down, the pins run `9 8 7 | 6 5 4 | 3 2 1`.

| Socket pin | Signal | Heltec | Analyzer (optional) |
|---|---|---|---|
| 1 | DATA, from controller | GPIO4 | D2 |
| 2 | CMD, to controller | GPIO2 | D1 |
| 4 | Ground | GND | GND |
| 5 | Logic power | 3V3 | Leave open |
| 6 | ATT, active-low select | GPIO6 | D3 |
| 7 | CLK | GPIO7 | D0 |
| 9 | ACK, active-low acknowledgment | GPIO5 | D4 |

Connect one 4.7 kΩ resistor from DATA to 3V3 and another from ACK to 3V3. These keep both lines high when idle.
Leave pins 3 (motor power) and 8 disconnected. Do not use 5 V.

## Inspect a controller

The OLED header shows the mode, controller ID and a blinking activity indicator. Pressed controls light up in reverse video.
In analog mode, `L` and `R` each show X then Y, from 0 to 255.
The bottom line shows the reply in wire order: header, active-low buttons, then right and left stick bytes if present.

Open the USB serial port at 115200 baud, 8N1. The board prints changes and repeats the current state once a second when idle.
These are SIO replies, not Dragon HID reports. Do not pipe them into `sio-tools --stdin`.

```text
NO PAD raw=FF
DIGITAL buttons=- raw=FF415AFFFF
ANALOG buttons=Cross lx=127 ly=134 rx=134 ry=126 raw=FF735AFFBF867E7F86
```

`NO PAD` means the address received no ACK. `ACK TIMEOUT` identifies the last byte sent before a missing acknowledgment.
For `BAD HEADER`, inspect DATA and CLK. `UNSUPPORTED` shows the unrecognized ID. If the display fails, use the serial output.

For a bus trace, decode at 250 kHz, SPI mode 3, least significant bit first, with ATT active low.
Expect five bytes for digital and nine for analog. The controller acknowledges every byte except the last.
