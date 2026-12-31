# Read a PS1 memory card

Run both commands from the repository root. `list` works offline with Python 3.10 or later.
`dump` uses a Heltec WiFi LoRa 32 V3 and the Sony PS1 card interface. Neither command writes to the card.

## List saves offline

Use a raw 128 KiB image, not a single exported save. No board, Arduino tools or serial modules are necessary.

```sh
python3 tools/ps1_card.py list "$HOME/card.mcr"
```

The listing shows the blocks, filename and title for each active save.
It uses Shift-JIS for standard title characters and CP932 for NEC and IBM extensions.
Deleted entries count as free space. Their old titles can remain after deletion and do not prove that the saves still work.

The tool rejects invalid directory checksums, broken block chains and images with remapped sectors.
It does not test the contents of each save in a game. Keep images and listings private.

## Prepare the Heltec

Use the V3 board with the ESP32-S3 and CP2102 USB serial bridge (`10c4:ea60`).
The reader runs from RAM. It does not replace the installed firmware or use the OLED.
A reset restarts the installed firmware, so use a board whose firmware is safe for this wiring.
The [controller reader](../heltec_sio/README.md) is compatible. It displays `NO PAD` with only a card attached.

The tested macOS setup uses these tools:

- Python 3.10 or later with esptool 5.7 and pySerial in the same interpreter.
- [Espressif Arduino core `esp32:esp32@4.0.0`](../heltec_sio/README.md#build-and-test) for the compiler and ESP32-S3 headers.
- The `esp-x32/2512` and `esp32s3-libs/4.0.0` directories under `~/Library/Arduino15/packages/esp32/tools`.

If the tools are elsewhere, set `ESP32_TOOLS` to the directory that contains those two directories.
If you use Homebrew esptool, select its Python interpreter:

```sh
PYTHON="$(brew --prefix esptool)/libexec/bin/python"
"$PYTHON" -c 'from esptool.cmds import connect_esp, elf2image, load_ram, reset_chip; from serial.tools.list_ports import comports'
```

Otherwise, set `PYTHON` to the path of the interpreter with those modules.

## Wire the Sony card

Disconnect USB power before you move any leads. Disconnect the controller extension and the Dragon.
Use a card socket or secure each contact separately. Adjacent metal jaws can short the power supply.

For the Sony `SPC02K1020B` board, face the components toward you with the gold contacts at the top.
Read the three groups from left to right. This is the card view, not the socket view.

```text
Card contact    1    2  |  3    4    5  |  6    7    8
Signal         DATA CMD | open GND  3V3 | ATT  CLK  ACK
Heltec GPIO     4    2  |  -   GND  3V3 |  6    7    5
Breadboard      c1   c2 |  -   c4   c5  |  c6   c7   c9
```

Use the [Heltec breadboard layout](../heltec_sio/README.md#breadboard-layout) with the card in place of the extension.
Card contact 8 goes to strip 9, not strip 8. Leave contact 3 open. Do not use 5 V or motor power.
Keep both 4.7 kΩ resistors: DATA to 3V3 and ACK to 3V3. This wiring does not cover third-party or PS2 cards.

If you use a [logic analyzer](../../docs/logic-analyzer.md), connect its USB cable first. Then connect the Heltec.
Unplug the Heltec first when you finish.

## Save a backup

Close other serial monitors. Identify the serial port for your V3 board. The USB ID alone cannot identify the board.
Replace the example port below. Choose a new file in a private directory on a filesystem that supports hard links.
Before it builds the probe or opens the port, `dump` tests a temporary hard link in that directory.

```sh
"$PYTHON" tools/ps1_card.py dump --port /dev/cu.usbserial-0001 "$HOME/card.mcr"
```

The command builds the probe from source and loads it into RAM at 115200 baud for each of two passes.
After the loader returns, the host sends `G` over USB serial. The probe waits up to about three seconds for that byte.
If the first byte differs or the wait expires, the probe stops without selecting the card.

Each pass reads sectors 0 through 1023. The probe sends only the PS1 read command (`81 52`) to the card.
The host checks each sector address, checksum and end marker. It requests a board reset after each pass.

The command saves one new file only if both images match and the `MC` header and its checksum are valid.
It prints the byte count (131072) and SHA-256 digest. It never replaces an existing file.

If the loader fails or the board does not restart, press RST on the Heltec.
If `AckTimeout` follows byte 1, disconnect power and inspect the ACK contact, power and ground.
Sony cards can delay ACK after byte 7. The probe allows 3 ms there instead of the usual 250 µs.
See the [read protocol](https://psx-spx.consoledev.net/controllersandmemorycards/#reading-data-from-memory-card) and [Sony board pinout](https://psx-spx.consoledev.net/pinouts/#sony-playstation-memory-card-scph-1020).

## Test without hardware

Run the card tests with GNU Make, a C++17 compiler and Python 3.10 or later.
They use synthetic replies and images, not your saves. `make test` also runs these tests.

```sh
make test-ps1
```

Without the esptool Python module, the suite skips the loader handoff test.
To include it, use the interpreter from the [Heltec setup](#prepare-the-heltec):

```sh
make test-ps1 PYTHON="$PYTHON"
```

CI installs esptool 5.7.0 in a temporary virtual environment and runs the tests with it, including the loader handoff test.
It also builds the RAM probe with the ESP32 core and validates the image. It does not load the probe onto a board.
