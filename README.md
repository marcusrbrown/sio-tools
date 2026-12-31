# sio-tools

Read PS1 and PS2 controllers with a Dragon USB adapter or a Heltec WiFi LoRa 32 V3.
Both setups work with a DualShock 2 in digital and analog modes.
A separate Heltec tool backs up PS1 memory cards and lists saves. The Dragon cannot read cards.

| Goal | Setup |
|---|---|
| Read two ports, record input or test rumble | [Dragon USB adapter on macOS](#read-a-controller) |
| Inspect one controller without a computer | [Heltec V3 firmware and wiring](firmware/heltec_sio/README.md) |
| Back up a PS1 card or list saves in a raw image | [Read-only PS1 card tool](firmware/ps1_probe/README.md) |
| Compare USB reports with signals on the wire | [Logic analyzer guide](docs/logic-analyzer.md) |

Never connect the Dragon and the Heltec to the same controller bus. Both drive the signal lines.

## Try the CLI without hardware

On macOS, install the Xcode Command Line Tools. The tests also need Python 3.10 or later.
From the repository root, run:

```sh
make
make test
```

`make` builds `./sio-tools`. On macOS and Linux, `make test` checks the Make targets and runs the Heltec and PS1 card tests.
On macOS, it also builds and tests the Dragon CLI.
Neither command needs Arduino CLI or a connected device.

To compile the [Heltec firmware](firmware/heltec_sio/README.md#build-and-test) without uploading it, run `make firmware`.

Decode a sample report. `--stdin` reads text instead of opening USB:

```sh
printf '01 85 93 75 8b 4f 00 00\n' | ./sio-tools --stdin
```

```text
id=1 port=left lx=117 ly=139 rx=133 ry=147 hat=- buttons=Cross vendor=0x0
```

## Read a controller

Connect one Dragon adapter and run `./sio-tools`. Press Ctrl-C to stop.
The tested adapter identifies itself as `HuiJia USB GamePad` (`0e8f:3013`).
The CLI looks for a USB joystick with this ID. Other adapters can share the ID.

With the logo upright and USB cable at the top, report ID 1 is left and ID 2 is right.
The CLI prints the first report from each port and then only changes, for example:

```text
id=1 port=left lx=117 ly=139 rx=133 ry=147 hat=- buttons=Triangle vendor=0x0
id=2 port=right lx=0 ly=128 rx=128 ry=128 hat=- buttons=DPadLeft vendor=0x0
```

Reports go to standard output. Diagnostics go to standard error. An empty port can still send idle reports.

### How to read a line

| Field | Meaning |
|---|---|
| `id`, `port` | Report ID (`1` or `2`) and the matching port, `left` or `right`. |
| `lx`, `ly` | Left stick, 0 to 255. Resting values can vary around 128. |
| `rx`, `ry` | Right stick, 0 to 255. |
| `hat` | D-pad direction (`N`, `NE`, `E`, `SE`, `S`, `SW`, `W`, `NW`). A dash means none. |
| `buttons` | Pressed controls by name, separated by commas. A dash means none. |
| `vendor` | Four bits with no known meaning. |

In digital mode, the D-pad drives `lx` and `ly`, and `hat` stays at `-`.
In analog mode, `hat` shows the D-pad direction. Use the controller's Analog button to change modes.

The adapter reports 16 buttons, including L3, R3 and the four D-pad directions.
The USB report has no known flag for the Analog button.

## Flag reference

| Flag | Effect |
|---|---|
| none | Read the adapter and print changes. |
| `--raw` | Print every input report as eight hex bytes, including repeats. |
| `--stdin` | Read raw reports from standard input. Do not open USB. |
| `--rumble left\|right` | Send a 300 ms vibration pulse to one port, then stop it. |
| `--stop left\|right` | Send a stop report to one port. |
| `--dry-run` | With `--rumble` or `--stop`, print the output reports. Do not open USB. |
| `-h`, `--help` | Print the usage text and exit. |

Combine `--raw` with `--stdin` to replay every report. Use `--dry-run` only with `--rumble` or `--stop`.
Keep rumble commands separate from input and replay.

## Test rumble

Enable Analog mode on the controller. Preview the right port first:

```sh
./sio-tools --rumble right --dry-run
```

```text
02 00 00 7f 7f
02 00 00 00 00
```

The first byte selects the port. The next two bytes stay zero. The last two control the motors.
The second report stops both motors. To send the pulse, run `./sio-tools --rumble right`.

The CLI checks the USB report layout before it writes. It attempts to stop after 300 ms or a failed start.
It defers `SIGINT`, `SIGTERM`, `SIGHUP`, `SIGQUIT` and `SIGTSTP` until after the stop attempt.
Success means the adapter accepted the reports, not that a controller vibrated.

If vibration continues, run `./sio-tools --stop right`. If the stop fails, unplug the adapter.

## Capture and replay

Use `--raw` to save every report, including repeats. Stop the capture with Ctrl-C.
Use `--stdin` to decode the file without opening a USB device.

```sh
./sio-tools --raw > capture.hex
./sio-tools --stdin < capture.hex
```

Each line holds eight hex bytes separated by spaces, for example `01 80 80 80 80 0f 00 00`.
The first byte is the report ID (`01` or `02`). The next four bytes hold `rx`, `ry`, `lx`, and `ly` (HID Z, Rz, X, and Y).
The last three bytes contain the D-pad (4 bits), buttons (16 bits), and vendor data (4 bits), least significant bits first.

A line that does not match this format stops the replay. The tool names the line number.

## Troubleshooting

| Message | What to do |
|---|---|
| `Found 0 Dragon adapters (0e8f:3013). Connect exactly one.` | Plug in the adapter. A second adapter gives the same message with a different count. |
| `Cannot open the Dragon adapter (0x...)` | The adapter could not be opened. Unplug it, plug it in again, and retry. |
| `Dragon adapter disconnected.` | Reconnect the adapter and restart the CLI. |
| `Unexpected HID descriptor. No output reports sent.` | The adapter does not match the tested layout. Rumble is refused. |
| `Invalid report on line N.` | A replay file line is not eight hex bytes that start with `01` or `02`. |

## Bench notes

- [How Dragon USB reports map to SIO motor commands](docs/solutions/documentation-gaps/dragon-hid-to-sio-2026-12-21.md)
- [How to detect a short recording after a successful capture command](docs/solutions/integration-issues/incomplete-fx2-captures-2026-12-21.md)
- [How to trace `NO PAD` to the CMD or ACK connection](docs/solutions/integration-issues/heltec-no-pad-2026-12-21.md)

## License

[MIT](LICENSE)
