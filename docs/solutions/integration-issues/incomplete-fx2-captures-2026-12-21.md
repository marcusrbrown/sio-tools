---
title: "Reject incomplete FX2 captures even when sigrok-cli exits 0"
date: "2026-12-21"
category: integration-issues
module: logic-analyzer
problem_type: integration_issue
component: tooling
symptoms:
  - "A capture exits 0 but its archive is missing or short"
  - "The SPI decoder shows valid bytes from a truncated recording"
root_cause: missing_validation
resolution_type: workflow_improvement
severity: high
tags: [sigrok, fx2lafw, usb, logic-analyzer, sample-count]
---

# Reject incomplete FX2 captures even when sigrok-cli exits 0

## Problem

On macOS, `sigrok-cli` 0.7.2 sometimes returned success after a USB transfer failed.
A short trace can make a working controller look silent.

## Symptoms

The log contained `LIBUSB_TRANSFER_ERROR` or `LIBUSB_ERROR_PIPE`. Each capture below exited 0.

| Sample rate | Requested samples | Recorded samples |
|---|---:|---:|
| 1 MHz | 100,000 | 40,960 |
| 4 MHz | 600,000 | 0 |
| 4 MHz | 400,000 | 400,000 |
| 12 MHz | 24,000,000 | 240,640 |

## What Didn't Work

Reducing the rate alone did not solve the problem. Even the short 1 MHz recording contained three complete polls.
Two decoders agreed on all three. Neither could detect the missing end of the recording from those polls.

## Solution

Use a fresh directory for each capture. Wait for the analyzer to reconnect after the first `fx2lafw` scan.
Keep the requested `RATE` and `COUNT` from the [capture command](../../logic-analyzer.md#record-and-validate-a-trace).
For the eight-channel setup, run this test in the same shell:

```sh
(
  set -eu
  test -s bus.sr
  sigrok-cli -i bus.sr --show > metadata.txt
  grep -Fx "Samplerate: $RATE" metadata.txt
  grep -Fx "Logic sample count: $COUNT" metadata.txt
  sigrok-cli -i bus.sr -O binary > bus.bin
  test "$(wc -c < bus.bin)" -eq "$COUNT"
)
```

If any test fails, repeat the capture. For a short diagnostic, request 400,000 samples at 4 MHz.
The complete 100 ms run contained six selected polls. The raw edge and SPI decoders agreed on every byte.

## Why This Works

An FX2 sample packs eight channels into one byte. The exported binary size must match the requested sample count.
Do not compare the size of the compressed `.sr` archive with that count.
The count catches incomplete acquisitions. It does not identify the cause of the USB errors.

## Prevention

Record the capture and validation exit codes separately. Keep the USB error log with the trace.
Use a partial trace only for observations about complete transactions inside it. Do not infer what happened in the missing interval.

## Related Issues

- [Compare raw edges with the SPI decoder](../../logic-analyzer.md#cross-check-the-raw-edges)
- [Distinguish a missing command from a missed ACK](heltec-no-pad-2026-12-21.md)
