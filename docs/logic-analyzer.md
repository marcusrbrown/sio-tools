# Capture PlayStation controller traffic

A logic analyzer records the signals between the controller and its host.
The PlayStation serial bus (SIO) carries different bytes from the Dragon USB reports.
Use this guide to tell a missing command from a missing acknowledgment (ACK).

The examples use `sigrok-cli` 0.7.2, an eight-channel FX2 analyzer (`0925:3881`) and Python 3.

## Connect one host

Disconnect USB and battery power before wiring. Never join the Dragon and Heltec to the same bus.
Use an analyzer with 3.3 V compatible inputs. Connect only signal leads and ground.
**Never probe pin 3.** Motor power can exceed the analyzer input rating. Leave pins 5 and 8 off the analyzer too.

For the Dragon, tap a controller extension cable. Keep the power connections between the adapter and controller intact.
Do not add pull-ups. For the Heltec, use the [breadboard layout and pull-ups](../firmware/heltec_sio/README.md#breadboard-layout) instead.

![Dragon extension socket pin numbers and passive analyzer leads](images/dragon-tap.svg)

Look into the socket that accepts the controller with the beveled corners down.
The contacts run `9 8 7 | 6 5 4 | 3 2 1` from left to right.

| Analyzer lead | sigrok | Socket pin | Signal |
|---|---|---|---|
| CH1 | D0 | 7 | CLK, clock from the host |
| CH2 | D1 | 2 | CMD, command from the host |
| CH3 | D2 | 1 | DATA, reply from the controller |
| CH4 | D3 | 6 | ATT, low while the host selects this port |
| CH5 | D4 | 9 | ACK, short low pulse from the controller |
| GND | Ground | 4 | Common ground |

Connect the controller, then power the analyzer by USB. Power the host last.

## Record and validate a trace

Run `sigrok-cli -d fx2lafw --scan`. Expect `D0` through `D7`.
If the first scan loads firmware, wait for USB to reconnect before you capture.
Use a new directory for each run to avoid reading an older trace after a failed capture.

```sh
cd "$(mktemp -d)" || exit 1
RATE=24000000 COUNT=24000000
sigrok-cli -d fx2lafw --config samplerate="$RATE" --samples "$COUNT" -o bus.sr 2>bus.log
```

The example records one second at 24 million samples per second. For a shorter capture, use `RATE=4000000 COUNT=400000`.
An exit status of zero does not guarantee a complete trace. Inspect `bus.log` for USB errors and compare the sample count:

```sh
sigrok-cli -i bus.sr --show
sigrok-cli -i bus.sr -O binary > bus.bin
wc -c < bus.bin
```

Expect `Samplerate: 24000000`, `Logic sample count: 24000000` and 24,000,000 bytes for the one-second example.
The eight channels share one byte per sample. If the counts differ, exclude the run from timing comparisons.
See [incomplete FX2 captures](solutions/integration-issues/incomplete-fx2-captures-2026-12-21.md) for an automated count test.

## Decode both directions

Use SPI mode 3, least significant bit first. CLK idles high. Read CMD and DATA on rising edges while ATT is low.
Keep the two directions separate so the order of decoder annotations cannot swap them.

```sh
SPI=spi:clk=D0:mosi=D1:miso=D2:cs=D3:cpol=1:cpha=1:bitorder=lsb-first
sigrok-cli -i bus.sr -P "$SPI" -A spi=mosi-data > cmd.txt
sigrok-cli -i bus.sr -P "$SPI" -A spi=miso-data > data.txt
paste cmd.txt data.txt
sigrok-cli -i bus.sr -P timing:data=D4 -A timing=time --protocol-decoder-samplenum
```

## Cross-check the raw edges

This independent decoder reads the first address and reply directly from the samples. Use the same `RATE` as above.

```sh
python3 - bus.bin "$RATE" <<'PY'
import sys

s = open(sys.argv[1], "rb").read()
rate = int(sys.argv[2])

def up(i, n):
    return not (s[i - 1] & (1 << n)) and s[i] & (1 << n)

def down(i, n):
    return s[i - 1] & (1 << n) and not (s[i] & (1 << n))

att = next((i for i in range(1, len(s)) if down(i, 3)), None)
if att is None:
    sys.exit("no falling ATT edge")
clk, i = [], att
while len(clk) < 8 and i < len(s) - 1:
    i += 1
    if s[i] >> 3 & 1:
        sys.exit("ATT went high before eight rising edges")
    if up(i, 0):
        clk.append(i)
if len(clk) < 8:
    sys.exit("capture ended inside the first command")
cmd = sum((s[k] >> 1 & 1) << n for n, k in enumerate(clk))
dat = sum((s[k] >> 2 & 1) << n for n, k in enumerate(clk))
print(f"ATT low at {att * 1e6 / rate:.3f} us, CMD {cmd:02X}, DATA {dat:02X}")
for i in range(clk[-1] + 1, len(s)):
    if up(i, 3) or up(i, 0):
        sys.exit("no ACK before deselection or the next clock")
    if down(i, 4):
        print(f"ACK starts {(i - clk[-1]) * 1e6 / rate:.3f} us after the eighth rising edge")
        break
else:
    sys.exit("capture ended before ACK or deselection")
PY
```

The first selected poll from a Dragon with a DualShock 2 in digital mode gave:

```text
ATT low at 744.708 us, CMD 01, DATA FF
ACK starts 11.292 us after the eighth rising edge
```

Compare the bytes with `cmd.txt` and `data.txt` for the same poll. Match ACK to the timing decoder on D4.
If the decoders disagree, inspect the channel order, sample rate and ATT polarity before you interpret the trace.

## Read the result

| Dragon poll | CMD | DATA | ACK after bytes |
|---|---|---|---|
| Empty port | `01` | `FF` | None |
| Digital, buttons released | `01 42 00 00 00` | `FF 41 5A FF FF` | 1 to 4 |
| Analog, Cross pressed | `01 42 00 00 00 00 00 00 00` | `FF 73 5A FF BF 86 7E 7F 86` | 1 to 8 |

The first `FF` alone does not establish that a controller answered. Look for ACK after the address.
The host clocks the rest of a normal poll only after it detects the pulse.

In one second the Dragon polled the selected digital controller 63 times at 250 kHz.
The median interval was 16.002 ms. On the Dragon, ACK went low for about 1.9 µs, typically 11 µs after a byte.
The trace also contained 62 eight-clock bursts with ATT high. Exclude those from this port's polls.

A Heltec without a controller also sent `01` at 250 kHz about every 16 ms.
Between those polls, CMD idled low and CLK idled high.
The [Heltec ACK measurements](solutions/integration-issues/heltec-no-pad-2026-12-21.md) cover a fault where the board missed the pulse.
USB serial confirmed successful Heltec polls after the repair.

| Symptom | Next step |
|---|---|
| The address decodes as `FF` instead of `01` | Trace CMD back to the host. On the Heltec, inspect GPIO2. |
| No ACK follows `01` | Inspect controller power, ground, the socket and ATT. |
| ACK pulses but the Heltec reports `NO PAD` | Inspect the ACK connection to GPIO5 and its pull-up. |
| ACK arrives but DATA stays high after the address | Inspect DATA on pin 1, its pull-up and the connection to GPIO4. |
| `LIBUSB_ERROR_PIPE` or missing samples | Repeat the capture in a fresh directory. Do not infer a bus fault from missing USB data. |
