"""Read one PS1 memory card through the RAM-only Heltec V3 probe (never writes flash or card)."""

import io
import os
import subprocess
import sys
import tempfile
from contextlib import contextmanager, redirect_stderr, redirect_stdout
from functools import reduce
from hashlib import sha256
from operator import xor
from pathlib import Path
from time import monotonic

SOURCE = Path(__file__).resolve().parent.parent / "firmware" / "ps1_probe"
TOOLS = "~/Library/Arduino15/packages/esp32/tools"  # ESP32_TOOLS overrides
IRAM, IRAM_SIZE = 0x40380000, 4096
CXXFLAGS = (
    "-std=c++17 -O2 -ffreestanding -fno-jump-tables -fno-tree-switch-conversion -nostdlib "
    "-fno-exceptions -fno-rtti -fno-builtin -mlongcalls -mtext-section-literals -Wall -Wextra -Werror"
).split()
SECTORS, REPLY = 1024, 140
LINE = len("S0000008C ") + 2 * REPLY
IDLE, TOTAL = 3.0, 110.0  # seconds; a good dump takes well under a minute
STATUS = ("Ok", "Transfer", "AckTimeout", "BadId", "BadSync", "BadAddress", "BadEnd", "BadChecksum")


@contextmanager
def _quiet():
    """Keep loader output, including the board MAC, out of the terminal."""
    sink = io.StringIO()
    with redirect_stdout(sink), redirect_stderr(sink):
        yield


def _check_image(image: bytes) -> None:
    """Accept only an ESP32-S3 image with one small IRAM segment and a good digest."""
    def require(ok, what):
        if not ok:
            raise ValueError(f"invalid probe image: {what}")

    require(len(image) >= 80 and image[0] == 0xE9, "not an ESP image")
    entry, chip, address, size = (
        int.from_bytes(image[a:b], "little") for a, b in ((4, 8), (12, 14), (24, 28), (28, 32))
    )
    require(chip == 9, "not built for ESP32-S3")
    require(image[1] == 1, "expected exactly one segment")
    require(address == IRAM and 0 < size <= IRAM_SIZE, "segment is outside the 4 KiB IRAM window")
    require(IRAM <= entry < IRAM + size and entry % 4 == 0, "invalid entry point")
    # header + segment, padded to 16 bytes (checksum last), then SHA-256
    require(len(image) == (32 + size) // 16 * 16 + 16 + 32, "unexpected length")
    require(image[23] == 1 and sha256(image[:-32]).digest() == image[-32:], "digest mismatch")


def _run(command, cwd) -> str:
    name = Path(command[0]).name
    try:
        done = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=120)
    except (OSError, subprocess.SubprocessError) as error:
        raise RuntimeError(f"cannot run {name}: {error}; check ESP32_TOOLS") from error
    if done.returncode:
        raise RuntimeError(f"{name} failed (exit {done.returncode}): {done.stderr.strip()[-2000:]}")
    return done.stdout


def compile_probe_elf() -> bytes:
    """Compile and link the checked-in probe in a temporary directory and return its ELF."""
    tools = Path(os.environ.get("ESP32_TOOLS") or TOOLS).expanduser().resolve()
    xtensa = f"{tools}/esp-x32/2512/bin/xtensa-esp32s3-elf"
    sdk = tools / "esp32s3-libs" / "4.0.0"
    includes = ("soc/esp32s3/register", "soc/esp32s3/include",
                "esp_rom/esp32s3/include", "esp_common/include")
    with tempfile.TemporaryDirectory(prefix="ps1-probe-") as work:
        _run([f"{xtensa}-g++", *CXXFLAGS, *(f"-I{sdk}/include/{path}" for path in includes),
              "-T", str(SOURCE / "ram.ld"), "-T", f"{sdk}/ld/esp32s3.rom.ld",
              str(SOURCE / "probe.cpp"), "-o", "probe.elf"], work)
        undefined = _run([f"{xtensa}-nm", "-u", "probe.elf"], work).strip()
        if undefined:
            raise RuntimeError(f"probe has undefined symbols: {undefined}")
        return Path(work, "probe.elf").read_bytes()


def build_probe() -> bytes:
    """Compile the checked-in probe and return its RAM image."""
    elf = compile_probe_elf()
    try:
        from esptool.cmds import elf2image
    except ImportError as error:
        raise RuntimeError("run dump with the Python interpreter that includes esptool 5.7") from error
    try:
        with _quiet():
            image = elf2image(elf, "esp32s3")
    except Exception as error:
        raise RuntimeError(f"cannot build RAM image with esptool: {error}") from error
    if not isinstance(image, bytes):
        raise RuntimeError("expected a single ESP32-S3 RAM image")
    _check_image(image)
    return image


def _line(serial, deadline: float, where: str) -> bytes:
    """One newline-terminated line, bounded in length, idle time and total time."""
    line, last = b"", monotonic()
    while not line.endswith(b"\n"):
        part = serial.read_until(size=LINE + 1 - len(line))
        now = monotonic()
        if now >= deadline:
            raise RuntimeError(f"{where}: dump exceeded {TOTAL:.0f} s")
        if part:
            line, last = line + part, now
        elif now - last >= IDLE:
            raise RuntimeError(f"{where}: no data from the probe for {IDLE:.0f} s")
        if len(line) > LINE and not line.endswith(b"\n"):
            raise RuntimeError(f"{where}: line too long")
    return line[:-1]


def _sector(line: bytes, sector: int) -> bytes:
    """Validate one `SaaaaSSCC <hex>` frame and its wire reply; return the 128 data bytes."""
    where = f"sector {sector}"

    def require(ok, what):
        if not ok:
            raise RuntimeError(f"{where}: {what}")

    require(line != b"E", "probe aborted without a frame")
    fields, text = line[5:9], line[10:]
    require(line[:1] == b"S" and line[9:10] == b" " and len(fields) == 4
            and not (line[1:5] + fields + text).translate(None, b"0123456789ABCDEF"),
            f"malformed frame ({len(line)} characters)")
    require(line[1:5] == b"%04X" % sector, "frame out of sequence")
    status, count = int(fields[:2], 16), int(fields[2:], 16)
    require(count <= REPLY and len(text) == 2 * count, f"malformed frame ({len(line)} characters)")
    if status:
        name = STATUS[status] if status < len(STATUS) else "unknown"
        location = {
            1: f"at byte {count + 1} of {REPLY}",
            2: f"after byte {count} of {REPLY}",
            3: "at bytes 3-4",
            4: "at bytes 7-8",
            5: "at bytes 9-10",
            6: "at byte 140",
            7: "at byte 139",
        }.get(status, f"after {count} bytes")
        raise RuntimeError(f"{where}: {name} (status {status:02X}) {location}")
    require(count == REPLY, f"malformed frame ({len(line)} characters)")
    raw = bytes.fromhex(text.decode("ascii"))
    require(raw[2:4] == b"\x5a\x5d", "bad card ID (bytes 3-4)")
    require(raw[6:8] == b"\x5c\x5d", "bad command sync (bytes 7-8)")
    require(raw[8:10] == sector.to_bytes(2, "big"), "wrong sector echo (bytes 9-10)")
    require(not reduce(xor, raw[8:139]), "checksum mismatch (byte 139)")
    require(raw[139] == 0x47, "bad end byte (byte 140)")
    return raw[10:138]


def _go(serial) -> None:
    """Start the probe only after the ROM loader stops reading from the port."""
    serial.write_timeout = 1.0
    if serial.write(b"G") != 1:
        raise RuntimeError("could not send the start byte to the probe")


def _receive(serial) -> bytes:
    serial.timeout = 0.18
    deadline = monotonic() + TOTAL
    first = _line(serial, deadline, "start marker")
    if first == b"E":
        raise RuntimeError("probe setup failed: check the serial handoff, CPU clock and SPI wiring")
    if first != b"R":
        raise RuntimeError("probe did not send the start marker")
    data = bytearray()
    for sector in range(SECTORS):
        data += _sector(_line(serial, deadline, f"sector {sector}"), sector)
    if _line(serial, deadline, "completion marker") != b"Z":
        raise RuntimeError("bad completion marker")
    if serial.read(1):
        raise RuntimeError("unexpected data after completion marker")
    return bytes(data)


def read_card(port: str, probe: bytes) -> bytes:
    """Load the probe into RAM once and return all 131072 verified bytes.

    After connecting, request a hard reset even on failure or Ctrl-C.
    """
    _check_image(probe)
    try:
        from esptool.cmds import connect_esp, load_ram, reset_chip
        from serial.tools.list_ports import comports
    except ImportError as error:
        raise RuntimeError("esptool and pyserial are required: run with esptool's Python") from error
    if not any(p.device == port and (p.vid, p.pid) == (0x10C4, 0xEA60) for p in comports()):
        raise ValueError(f"{port!r} is not a connected CP2102 (10c4:ea60) serial port")

    with _quiet():
        esp = connect_esp(port=port, chip="esp32s3", initial_baud=115200, connect_attempts=2)
    failure = None
    try:
        if esp.CHIP_NAME != "ESP32-S3" or esp.IS_STUB:
            raise RuntimeError("expected an ESP32-S3 ROM loader; nothing was loaded")
        with _quiet():
            load_ram(esp, probe)
        _go(esp._port)
        return _receive(esp._port)  # Keep the same serial connection after loading RAM.
    except BaseException as error:
        failure = error
        raise
    finally:
        try:
            try:
                with _quiet():
                    reset_chip(esp, "hard-reset")
            finally:
                esp._port.close()
        except Exception as error:
            message = f"board reset/close failed ({error}); press RST on the board"
            if failure is None:
                raise RuntimeError(message) from error
            print(message, file=sys.stderr)  # keep the first error
