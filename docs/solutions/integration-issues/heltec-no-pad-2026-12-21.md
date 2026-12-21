---
title: "Heltec reports NO PAD with a connected DualShock 2"
date: "2026-12-21"
category: integration-issues
module: heltec-sio
problem_type: integration_issue
component: infrastructure
symptoms:
  - "CMD stays high and decodes as FF instead of 01"
  - "The analyzer sees ACK but the OLED still shows NO PAD"
root_cause: incomplete_setup
resolution_type: environment_setup
severity: high
tags: [heltec, esp32-s3, dualshock, gpio, soldering, sio, ack]
---

# Heltec reports NO PAD with a connected DualShock 2

## Problem

The Heltec stopped after the first byte. The OLED and serial port both reported `NO PAD` with a controller connected.
Tests pointed to two separate header connections.

## Symptoms

- CLK ran at 250 kHz every 16 ms, but CMD decoded as `FF` instead of `01`.
- After CMD recovered, the analyzer saw an acknowledgment (ACK) but the Heltec still ended the transfer after eight clocks.

## What Didn't Work

`NO PAD raw=FF` alone did not locate the fault. An empty port also returns `FF` for the first byte.
The controller's Analog LED showed power, not whether the Heltec received ACK.

## Solution

Disconnect both USB cables and the battery before moving leads or soldering. Never probe motor power on pin 3.

1. Isolate CMD. With the controller disconnected, swap only the GPIO2 and GPIO7 leads at the Heltec end.
   The clock moved to the other analyzer channel. The stuck signal followed GPIO2. Restore the original wiring before connecting the controller.
2. Compare pin readback with the external signal. A temporary RAM test toggled GPIO2 and GPIO7 without SPI.
   All 128 status reports indicated success inside the chip. The analyzer still read `FF` for 377 complete test bytes.
3. Inspect the GPIO2 joint. After reflow, the address changed from `FF` to `01` in all six polls of a complete capture.
4. Follow ACK from socket pin 9 to GPIO5. After reseating the lead, the analyzer saw ACK on eight complete polls.
   On this Heltec trace, each ACK pulse lasted 3.5 to 3.75 µs. ATT rose 248 to 250 µs after ACK returned high.
5. Inspect the GPIO5 joint. After reflow, the same firmware returned both digital and analog replies.

## Why This Works

The analyzer measures the extension wiring, not the ESP32 input buffer. The two sides of a poor joint can disagree.
The `poll` function in [firmware/heltec_sio/pad.h:22-52](../../../firmware/heltec_sio/pad.h#L22-L52) reports `NO PAD` when the first ACK fails.
The `waitAck` function in [firmware/heltec_sio/heltec_sio.ino:34-41](../../../firmware/heltec_sio/heltec_sio.ino#L34-L41) waits up to 250 µs for the falling edge.
The observed ACK began about 11 µs after the last clock edge. A longer timeout cannot repair an open connection.

## Prevention

Inspect the jumper and solder joint at both ends before changing the firmware. Compare CMD first, then ACK, then DATA.
Confirm recovery by switching modes. These serial replies came from the repaired board:

```text
ANALOG buttons=- lx=94 ly=136 rx=145 ry=122 raw=FF735AFFFF917A5E88
DIGITAL buttons=- raw=FF415AFFFF
```

Two serial captures contained 420 valid reports and no errors. A manual test covered all 16 buttons and both sticks on the OLED.
Only analog replies include stick coordinates. The analyzer was unavailable after the GPIO5 repair, so the final evidence is serial and visual.

## Related Issues

- [Heltec wiring and pull-ups](../../../firmware/heltec_sio/README.md#wiring)
- [Reject incomplete analyzer recordings](incomplete-fx2-captures-2026-12-21.md)
