# Heltec WiFi LoRa 32 V3 controller reader

The board polls one PlayStation controller over the serial bus (SIO) every 16 ms. It supports digital (`41`) and analog (`73`) replies.
A complete poll sends `01 42` followed by zeros. Use the controller's Analog button to change modes.
This sketch does not configure rumble, access memory cards, or use the radios.

The tested setup uses a DualShock 2, an extension socket and two 4.7 kΩ resistors. The logic analyzer is optional.

## Build and test

From the repository root, run the host tests with GNU Make and a C++17 compiler:

```sh
make test-heltec
```

The tests run without Arduino CLI or a board. Expect `Controller protocol, serial and OLED inspection passed`.

To compile the sketch, use Arduino CLI and the Espressif core. The tested versions are Arduino CLI 1.5.1 and `esp32:esp32@4.0.0`.
On macOS, `make firmware` looks for `arduino-cli` on `PATH` first, then in Arduino IDE.
To use the bundled CLI for the commands below, run:

```sh
export PATH="/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources:$PATH"
```

Install the core if needed:

```sh
ESP32_INDEX=https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index --additional-urls "$ESP32_INDEX"
arduino-cli core install esp32:esp32@4.0.0 --additional-urls "$ESP32_INDEX"
```

Compile the sketch without uploading it:

```sh
make firmware
```

The build writes the firmware files to `build/heltec_sio/`. To select another executable, run `make firmware ARDUINO_CLI=/path/to/arduino-cli`.

## Upload to the board

Back up the original flash and verify the backup before you upload. An upload replaces the current firmware.
For the first boot, connect only USB. Run `arduino-cli board list` to find the port.

Set `PORT` to the serial device for the Heltec. The example below uses a placeholder.
The tested CP2102 connection worked at 115200 baud. A backup at 460800 baud failed partway through.

```sh
PORT=/dev/cu.usbserial-REPLACE_ME
arduino-cli compile --upload --port "$PORT" \
  --fqbn esp32:esp32:heltec_wifi_lora_32_V3:UploadSpeed=115200 \
  --warnings all firmware/heltec_sio
```

Expect `NO PAD` and a blinking square. Without the pull-up resistors, the first byte can vary.

## Wiring

Disconnect all power before wiring or rewiring. Unplug the board's USB cable and battery. Unplug the Dragon adapter. Unplug the logic analyzer.
Never tie the Dragon adapter and the Heltec board onto the same controller bus, even if only one of them is plugged in.

Use the GPIO numbers printed on the [V3 board](https://resource.heltec.cn/download/WiFi_LoRa_32_V3/HTIT-WB32LA%28F%29_V3.png), not physical header positions.
Use the extension socket that accepts the controller.
Looking into the mating face of that socket with the beveled corners down, the pins run left to right: `9 8 7 | 6 5 4 | 3 2 1`.

| Socket pin | Signal | Heltec | Analyzer (optional) |
|---|---|---|---|
| 1 | DATA, from controller | GPIO4 | D2 (CH3) |
| 2 | CMD, to controller | GPIO2 | D1 (CH2) |
| 4 | Ground | GND | GND |
| 5 | Logic power | 3V3 | Leave open |
| 6 | ATT, active-low select | GPIO6 | D3 (CH4) |
| 7 | CLK | GPIO7 | D0 (CH1) |
| 9 | ACK, active-low acknowledgment | GPIO5 | D4 (CH5) |

Add two separate 4.7 kΩ pull-up resistors: one from DATA to 3V3 and one from ACK to 3V3. These keep both lines high when idle.
Use these resistors on the Heltec only. The Dragon adapter does not need them.

Leave pins 3 (motor power) and 8 disconnected. Do not use 5 V.
Connect the analyzer only to the five signal lines and ground. Power it from its own USB cable.

### Breadboard layout

Use one half of a breadboard. Number the strips 1 to 9 to match the socket pins. Keep every part on the a–e side.
In each strip, holes a to e are joined.

![Breadboard wiring for the Heltec board, the extension socket, and the optional logic analyzer](../../docs/images/heltec-wiring.svg)

Connect the Heltec to row a, the extension to row c and the optional analyzer to row e.
Place one resistor from b1 to b5 (DATA to 3V3). Place the other from d9 to d5 (ACK to 3V3). Leave strips 3 and 8 empty.

## Inspect a controller

With power off, plug the controller into the extension socket. Connect the analyzer first if present, then power the Heltec over USB.

### OLED display

The firmware renders these previews at 128 × 64 pixels. The images show the display at four times its size.
The header shows the mode and reply ID. Pressed buttons appear in reverse video.

| Digital (`41`): Up, Cross, Square and Select | Analog (`73`): Cross |
|---|---|
| ![Digital button grid](../../docs/images/oled-digital.png) | ![Analog button grid and stick values](../../docs/images/oled-analog.png) |
| No acknowledgment after the address | Missing acknowledgment after byte 4 |
| ![No pad](../../docs/images/oled-no-pad.png) | ![ACK timeout](../../docs/images/oled-ack-timeout.png) |

Only analog replies contain stick coordinates. `L` and `R` show X then Y, from 0 to 255.
The raw reply shows the right stick first. A zero bit in the two button bytes means pressed.

### Serial port

Use the same `PORT` as above. The serial settings are 115200 baud, 8N1. Opening the port can reset the board.

```sh
arduino-cli monitor -p "$PORT" --config baudrate=115200
```

The board prints changes and repeats the current state once a second when idle.
These are SIO replies, not Dragon HID reports. Do not pipe them into `sio-tools --stdin`.

```text
NO PAD raw=FF
DIGITAL buttons=Select,DPadUp,Cross,Square raw=FF415AEE3F
ANALOG buttons=Cross lx=127 ly=134 rx=134 ry=126 raw=FF735AFFBF867E7F86
ACK TIMEOUT byte=4 raw=FF735AFF
```

Each line starts with the status. A dash means no pressed buttons. The `raw` field shows the reply in wire order.

### Troubleshooting

- `NO PAD` means the board did not detect a valid ACK after the address. Inspect power, ground, ATT and both pull-ups.
- `ACK TIMEOUT byte=n` means the board missed an ACK or the line stayed low after byte `n`. The `raw` field holds the `n` bytes received so far.
- `BAD HEADER`: inspect DATA and CLK.
- `UNSUPPORTED` shows the unrecognized ID.
- `SPI ERROR` means the board could not start its SPI bus or set its clock.
- If the display fails, the serial port prints `OLED init failed` or `OLED update failed`. Use the serial output.

### Bus trace

The clock runs at 250 kHz. Decode as SPI mode 3, least significant bit first, with ATT active low.
The sketch sets CLK high for 35% of each cycle: about 1.4 µs high and 2.6 µs low.
At 50%, the Heltec sometimes read `41` as `C1` or `5A` as `DA` on a PS1 pad.
A RAM-only probe read the same pad without those errors at 35%.
Expect five bytes for digital and nine for analog. The controller acknowledges every byte except the last.
See the [logic analyzer guide](../../docs/logic-analyzer.md) for tap setup.
If the analyzer sees ACK but the display shows `NO PAD`, [trace the signal to GPIO5](../../docs/solutions/integration-issues/heltec-no-pad-2026-12-21.md).
