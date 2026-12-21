---
title: "How the Dragon adapter translates USB reports into SIO motor commands"
date: "2026-12-21"
category: documentation-gaps
module: dragon-controller
problem_type: documentation_gap
component: tooling
severity: medium
applies_when:
  - "Decoding the two ports of a HuiJia USB GamePad (0e8f:3013)"
  - "Comparing Dragon rumble reports with controller bus captures"
tags: [dragon, usb-hid, dualshock, rumble, sio]
---

# How the Dragon adapter translates USB reports into SIO motor commands

## Context

The Dragon presents one USB Human Interface Device (HID) with two report IDs.
It sends eight-byte input reports even for an empty port. The first ID to arrive varies between runs.
The device rejected output readback with a USB stall, but accepted five-byte output reports.

## Guidance

Identify each port by moving one controller between the two sockets. Keep a separate last report for each ID.
With the logo upright and the USB cable at the top, the left port uses `01` and the right uses `02`.

For output, match the full report descriptor, not just the USB ID.
See `matches_dragon` in [src/macos.c:94-115](../../../src/macos.c#L94-L115).
Keep output explicit and port-specific. After a pulse, attempt to stop even if the start failed.

## Why This Matters

The adapter builds its own SIO transactions. After the Analog switch, it sent `01 43`, `01 4D`, then `01 43` before resuming polls.
The motor map was `01 4D 00 00 01 FF FF FF FF`.
A USB rumble report changed two fields in the regular `01 42` poll. It did not appear verbatim on the bus.

With both ports empty, all 834 complete address bursts during startup began with `01`. None began with `81`.
These traces show no raw forwarding path on the tested adapter. They do not rule out undocumented commands.

## When to Apply

Use the mapping below for the tested two-port layout and a DualShock 2 in analog mode.
Repeat the measurements before applying the mapping to another adapter or firmware revision.

## Examples

The following measurements isolate the two fields on the right port. They are not commands for the CLI.

| USB output | SIO command during a poll | Effect |
|---|---|---|
| `02 00 00 00 00` | `01 42 00 00 00 00 00 00 00` | Stop |
| `02 00 00 7F 00` | `01 42 00 00 7F 00 00 00 00` | Large motor |
| `02 00 00 00 7F` | `01 42 00 01 00 00 00 00 00` | Small motor |
| `02 00 00 7F 7F` | `01 42 00 01 7F 00 00 00 00` | Both motors |

A 300 ms request affected 19 polls. The first active poll and the first stopped poll were 304 ms apart.
Setting bit 0 of either byte between the port ID and motor fields produced no visible change on SIO. Keep both bytes zero.

## Related

- [Nintendont report that identified the rumble format](https://github.com/FIX94/Nintendont/issues/643#issuecomment-2380643968)
- [Preview a pulse without opening USB](../../../README.md#test-rumble)
- [Decode both directions on the extension cable](../../logic-analyzer.md#decode-both-directions)
