# sio-tools

Read PS1 and PS2 controllers over USB. Neither path accesses memory cards.

- The macOS CLI reads both ports of a Dragon USB adapter (`HuiJia USB GamePad`, `0e8f:3013`) and supports rumble.
- The [Heltec V3 firmware](firmware/heltec_sio/) polls one controller directly and shows the reply on the OLED and USB serial port.

## Build and test the macOS CLI

Use the Xcode Command Line Tools. The tests run without the adapter.

```sh
cc -std=c11 -Wall -Wextra src/main.c src/macos.c -framework IOKit -framework CoreFoundation -o sio-tools
sh tests/cli.sh
```

## Read a controller

Connect one adapter and run `./sio-tools`. Press a button on one controller at a time.
The tool prints the first report for each ID and then prints only changes.
Press Ctrl-C to stop.

```text
id=1 port=left lx=117 ly=139 rx=133 ry=147 hat=- buttons=Triangle vendor=0x0
id=2 port=right lx=0 ly=128 rx=128 ry=128 hat=- buttons=DPadLeft vendor=0x0
```

With the Dragon logo upright and the USB cable at the top, ID 1 is left and ID 2 is right.
An idle report does not prove that a controller is connected.

`lx` and `ly` show the left stick. `rx` and `ry` show the right stick.
Each axis ranges from 0 to 255. Resting values can vary around 128.

`buttons` lists pressed controls by name. In digital mode, the D-pad also drives `lx` and `ly`.
In analog mode, `hat` shows the D-pad direction instead.
A dash means no direction or no pressed buttons. `vendor` shows four bits with no known meaning.

## Test rumble

Connect a DualShock 2 and enable Analog mode. Choose `left` or `right` with the logo upright.
The first command previews the reports without opening USB. The second sends a 300 ms pulse and then stops it.

```sh
./sio-tools --rumble right --dry-run
./sio-tools --rumble right
```

If vibration continues, run `./sio-tools --stop right` for that port. If the stop fails, unplug the adapter.
A successful command means the adapter accepted the reports, even if the selected port is empty.

Only `--rumble` and `--stop` send reports. They require the tested Dragon report layout.
The five bytes are the port ID, two zeros, and `7f 7f` for vibration or `00 00` to stop.

## Capture and replay

Use `--raw` to save every report, including repeats. Stop the capture with Ctrl-C.
Use `--stdin` to decode the file without opening a USB device.

```sh
./sio-tools --raw > capture.hex
./sio-tools --stdin < capture.hex
```

Each line contains eight hex bytes separated by spaces, for example `01 80 80 80 80 0f 00 00`.
The first byte is the report ID (`01` or `02`). The next four bytes hold `rx`, `ry`, `lx`, and `ly` (HID Z, Rz, X, and Y).
The last three bytes contain the D-pad (4 bits), buttons (16 bits), and vendor data (4 bits), least significant bits first.
