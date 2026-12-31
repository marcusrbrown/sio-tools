"""Hardware-free tests for ps1_reader. Card data and serial devices are synthetic."""

import io
import subprocess
import sys
import types
import unittest
from contextlib import contextmanager, redirect_stderr, redirect_stdout
from functools import reduce
from hashlib import sha256
from importlib.util import find_spec
from operator import xor
from pathlib import Path
from unittest import mock

import ps1_reader

PORT = "/dev/fake-port"
BASE = 0x40380000


def payload(n):
    return bytes((n * 31 + (n >> 8) * 101 + i * 7 + 1) & 0xFF for i in range(128))


def reply(n):
    body = n.to_bytes(2, "big") + payload(n)
    head = bytes([0xFF, 0x08, 0x5A, 0x5D, 0x00, 0x00, 0x5C, 0x5D])
    return bytearray(head + body + bytes([reduce(xor, body), 0x47]))


def frame(n, raw=None):
    return b"S%04X008C %s\n" % (n, (reply(n) if raw is None else raw).hex().upper().encode())


FRAMES = [frame(n) for n in range(1024)]
IMAGE = b"".join(payload(n) for n in range(1024))


def stream(first=(), tail=b"Z\n", head=b"R\n"):
    """A full probe recording; `first` replaces the leading frames."""
    return head + b"".join([*first, *FRAMES[len(first):]]) + tail


def image(data=b"\x36\x41\x00\x00" * 8, entry=BASE + 4, addr=BASE, chip=9, segments=1):
    header = bytearray(24)
    header[0], header[1], header[23] = 0xE9, segments, 1
    header[4:8], header[12:14] = entry.to_bytes(4, "little"), chip.to_bytes(2, "little")
    body = bytes(header) + addr.to_bytes(4, "little") + len(data).to_bytes(4, "little") + data
    body += bytes(16 - len(body) % 16)
    return body + sha256(body).digest()


class Serial:
    """A probe behind a port: silent until it gets G, then `data` in small pieces.

    An empty read costs one timeout of fake time.
    """

    def __init__(self, data, piece=97, error=None, sent=1, write_error=None):
        self.data, self.piece, self.error = io.BytesIO(data), piece, error
        self.sent, self.write_error = sent, write_error
        self.timeout, self.now, self.closed = 0.0, 0.0, False
        self.write_timeout, self.events = None, []
        self.started = False

    def write(self, data):
        self.events.append(("write", data, self.write_timeout))
        if self.write_error:
            raise self.write_error
        self.started = self.sent == 1 and data == b"G"
        return self.sent

    def writes(self):
        return [event for event in self.events if event[0] == "write"]

    def read_until(self, *, size):
        self.events.append("read")
        part = self.data.readline(min(size, self.piece)) if self.started else b""
        if not part:
            if self.error:
                raise self.error
            self.now += self.timeout
        return part

    def read(self, size=1):
        return self.data.read(size)

    def close(self):
        self.closed = True


class Trickle(Serial):
    def read_until(self, *, size):
        self.now += 1.0
        return b"0"


class Queued(Serial):
    """One receive queue: the late ROM reply, then what the first G makes the probe send."""

    ROM = b"\x01\x06\x04\x00" + bytes(8)

    def __init__(self):
        super().__init__(b"\xc0" + self.ROM + b"\xc0")

    def write(self, data):
        waiting_for_go = not self.started
        sent = super().write(data)
        if waiting_for_go and self.started:
            at = self.data.tell()
            self.data.seek(0, io.SEEK_END)
            self.data.write(stream())
            self.data.seek(at)
        return sent

    def inWaiting(self):
        return len(self.data.getvalue()) - self.data.tell()


class Bench:
    """Fake esptool and pyserial modules around one Serial."""

    def __init__(self, serial, ids=(0x10C4, 0xEA60), device=PORT, chip="ESP32-S3", stub=False):
        self.serial = serial
        self.esp = types.SimpleNamespace(CHIP_NAME=chip, IS_STUB=stub, _port=serial)
        self.ports = [types.SimpleNamespace(device=device, vid=ids[0], pid=ids[1])]
        self.connect = mock.Mock(side_effect=self.chatter)
        self.load = mock.Mock(side_effect=lambda *a: print("loading MAC aa:bb"))
        self.reset = mock.Mock(side_effect=lambda *a: print("Hard resetting"))

    def chatter(self, **kwargs):
        print("MAC: aa:bb:cc:dd:ee:ff")
        print("warning MAC aa:bb", file=sys.stderr)
        return self.esp

    def modules(self):
        cmds = types.SimpleNamespace(connect_esp=self.connect, load_ram=self.load, reset_chip=self.reset)
        ports = types.SimpleNamespace(comports=lambda: self.ports)
        return mock.patch.dict(sys.modules, {
            "esptool": types.SimpleNamespace(cmds=cmds), "esptool.cmds": cmds,
            "serial": types.ModuleType("serial"), "serial.tools": types.ModuleType("serial.tools"),
            "serial.tools.list_ports": ports,
        })

    def run(self, probe=None, port=PORT):
        self.out, self.err = io.StringIO(), io.StringIO()
        with self.modules(), redirect_stdout(self.out), redirect_stderr(self.err), \
                mock.patch.object(ps1_reader, "monotonic", lambda: self.serial.now):
            return ps1_reader.read_card(port, image() if probe is None else probe)


class ReadCardTest(unittest.TestCase):
    def assert_restored(self, bench):
        bench.reset.assert_called_once_with(bench.esp, "hard-reset")
        self.assertTrue(bench.serial.closed)

    def fails(self, data, pattern, error=RuntimeError, serial=Serial, **options):
        bench = Bench(serial(data), **options)
        with self.assertRaisesRegex(error, pattern) as caught:
            bench.run()
        self.assertNotIn(payload(1)[:8].hex().upper(), str(caught.exception).upper())
        self.assert_restored(bench)
        return bench

    def test_split_reads_unpack_quietly_and_restore(self):
        bench = Bench(Serial(stream()))
        result = bench.run()
        self.assertTrue(result == IMAGE, "image differs")
        self.assertEqual((bench.out.getvalue(), bench.err.getvalue()), ("", ""))
        bench.connect.assert_called_once_with(port=PORT, chip="esp32s3", initial_baud=115200, connect_attempts=2)
        bench.load.assert_called_once_with(bench.esp, image())
        self.assert_restored(bench)

    def test_port_guard(self):
        for name, options, port in [
            ("other path", {}, "/dev/other"),
            ("prefix", {}, PORT[:-1]),
            ("other vendor", {"ids": (0x303A, 0x1001)}, PORT),
            ("no ids", {"ids": (None, None)}, PORT),
        ]:
            with self.subTest(name):
                bench = Bench(Serial(b""), **options)
                with self.assertRaisesRegex(ValueError, "10c4:ea60"):
                    bench.run(port=port)
                bench.connect.assert_not_called()

    def test_invalid_probe_never_connects(self):
        good = image()
        for name, probe in [
            ("empty", b""),
            ("truncated", good[:-1]),
            ("trailing", good + b"\0"),
            ("digest", good[:-1] + bytes([good[-1] ^ 1])),
            ("magic", b"\0" + good[1:]),
            ("chip", image(chip=2)),
            ("segments", image(segments=2)),
            ("address", image(addr=0x3FC88000, entry=0x3FC88000)),
            ("entry below", image(entry=BASE - 4)),
            ("entry past end", image(entry=BASE + 32)),
            ("too long", image(data=bytes(4100))),
            ("unaligned entry", image(entry=BASE + 1)),
        ]:
            with self.subTest(name):
                bench = Bench(Serial(b""))
                with self.assertRaisesRegex(ValueError, "probe image"):
                    bench.run(probe=probe)
                bench.connect.assert_not_called()

    def test_wrong_chip_or_stub_is_not_loaded(self):
        for name, options in [("chip", {"chip": "ESP32"}), ("stub", {"stub": True})]:
            with self.subTest(name):
                bench = self.fails(stream(), "ESP32-S3 ROM", **options)
                bench.load.assert_not_called()
                self.assertEqual(bench.serial.writes(), [])

    def test_one_go_byte_after_load_and_before_reading(self):
        bench = Bench(Serial(stream()))
        bench.load.side_effect = lambda *a: bench.serial.events.append("load")
        self.assertTrue(bench.run() == IMAGE, "image differs")
        self.assertEqual(bench.serial.events[:3], ["load", ("write", b"G", 1.0), "read"])
        self.assertEqual(len(bench.serial.writes()), 1)

    @unittest.skipUnless(find_spec("esptool"), "needs esptool's Python")
    def test_probe_output_survives_the_rom_loaders_read_ahead(self):
        from esptool.loader import slip_reader  # the real one; Bench fakes the rest

        for name, early in [("host", False), ("control: G before the last ROM read", True)]:
            with self.subTest(name):
                bench, replies = Bench(Queued()), []

                def last_rom_read(esp, probe):
                    if early:
                        esp._port.write(b"G")
                    replies.append(next(slip_reader(esp._port, lambda _: None)))

                bench.load.side_effect = last_rom_read
                if early:  # the reader takes the probe's output and drops it
                    with self.assertRaisesRegex(RuntimeError, "start marker: no data"):
                        bench.run()
                else:
                    self.assertTrue(bench.run() == IMAGE, "image differs")
                self.assertEqual(replies, [Queued.ROM])

    def test_failed_go_byte_is_not_retried_or_followed_by_a_read(self):
        for name, options, error, pattern in [
            ("short write", {"sent": 0}, RuntimeError, "start byte"),
            ("write timeout", {"write_error": OSError("Write timeout")}, OSError, "Write timeout"),
            ("interrupt", {"write_error": KeyboardInterrupt()}, KeyboardInterrupt, ""),
        ]:
            with self.subTest(name):
                bench = Bench(Serial(stream(), **options))
                with self.assertRaisesRegex(error, pattern):
                    bench.run()
                self.assertEqual(bench.serial.events, [("write", b"G", 1.0)])
                self.assert_restored(bench)

    def test_corrupt_wire_bytes(self):
        for index, pattern in [
            (2, "ID"), (3, "ID"), (6, "sync"), (7, "sync"), (8, "echo"), (9, "echo"),
            (10, "checksum"), (137, "checksum"), (138, "checksum"), (139, "end byte"),
        ]:
            with self.subTest(index=index):
                raw = reply(1)
                raw[index] ^= 1
                self.fails(stream([FRAMES[0], frame(1, raw)]), f"sector 1: .*{pattern}")

    def test_echo_of_another_sector_with_valid_checksum(self):
        self.fails(stream([FRAMES[0], frame(1, reply(2))]), "sector 1: .*echo")

    def test_probe_status_names_sector_and_failed_byte(self):
        for status, count, pattern in [
            (1, 4, r"Transfer .*byte 5 of 140"),
            (2, 7, r"AckTimeout .*after byte 7 of 140"),
            (3, 4, r"BadId .*bytes 3-4"),
            (7, 140, r"BadChecksum .*byte 139"),
            (6, 140, r"BadEnd .*byte 140"),
            (9, 1, r"unknown \(status 09\)"),
        ]:
            with self.subTest(status=status):
                text = reply(1)[:count].hex().upper().encode()
                line = b"S0001%02X%02X %s\n" % (status, count, text)
                self.fails(b"R\n" + FRAMES[0] + line + b"E\n", f"sector 1: .*{pattern}")

    def test_malformed_streams(self):
        one = FRAMES[1]
        for name, data, pattern in [
            ("setup failed", b"E\n", "setup.*serial handoff"),
            ("no start", stream(head=b""), "start marker"),
            ("boot noise", stream(head=b"ESP-ROM:x\nR\n"), "start marker"),
            ("abort", b"R\n" + FRAMES[0] + b"E\n", "sector 1: .*aborted"),
            ("skipped", stream([FRAMES[0], FRAMES[2]]), "sector 1: .*sequence"),
            ("count", stream([FRAMES[0], one.replace(b"008C ", b"008B ")]), "sector 1: .*malformed"),
            ("short", stream([FRAMES[0], one[:-3] + b"\n"]), "sector 1: .*malformed"),
            ("lowercase", stream([FRAMES[0], one[:10] + one[10:].lower()]), "sector 1: .*malformed"),
            ("separator", stream([FRAMES[0], one.replace(b" ", b"_")]), "sector 1: .*malformed"),
            ("crlf", stream([FRAMES[0], one[:-1] + b"\r\n"]), "sector 1: .*(malformed|too long)"),
            ("no newline", b"R\n" + b"0" * 1000, "sector 0: .*too long"),
            ("end marker", stream(tail=b"E\n"), "completion marker"),
            ("extra frame", stream(tail=FRAMES[0] + b"Z\n"), "completion marker"),
            ("trailing", stream(tail=b"Z\nx"), "after completion"),
        ]:
            with self.subTest(name):
                self.fails(data, pattern)

    def test_timeouts(self):
        for name, data, pattern in [
            ("silent", b"", "start marker: no data"),
            ("mid frame", b"R\n" + FRAMES[0] + FRAMES[1][:50], "sector 1: no data"),
            ("no completion", stream(tail=b""), "completion marker: no data"),
        ]:
            with self.subTest(name):
                bench = self.fails(data, pattern)
                self.assertLess(bench.serial.now, 5)

    def test_total_time_is_bounded(self):
        bench = self.fails(b"", "exceeded 110 s", serial=Trickle)
        self.assertLess(bench.serial.now, 115)

    def test_interrupt_and_serial_error_still_restore(self):
        for error in (KeyboardInterrupt(), OSError("device unplugged")):
            with self.subTest(type(error).__name__):
                bench = Bench(Serial(b"R\n", error=error))
                with self.assertRaises(type(error)):
                    bench.run()
                self.assert_restored(bench)

    def test_load_failure_still_restores(self):
        for error in (RuntimeError("Failed to write to target RAM"), KeyboardInterrupt()):
            with self.subTest(type(error).__name__):
                bench = Bench(Serial(b""))
                bench.load.side_effect = error
                with self.assertRaises(type(error)):
                    bench.run()
                self.assertEqual(bench.serial.events, [])
                self.assert_restored(bench)

    def test_connect_failure(self):
        bench = Bench(Serial(b""))
        bench.connect.side_effect = RuntimeError("No serial data received")
        with self.assertRaisesRegex(RuntimeError, "No serial data"):
            bench.run()
        bench.load.assert_not_called()
        bench.reset.assert_not_called()

    def test_failed_reset_after_good_read_returns_nothing(self):
        bench = Bench(Serial(stream()))
        bench.reset.side_effect = OSError("RTS failed")
        with self.assertRaisesRegex(RuntimeError, "RTS failed.*press RST"):
            bench.run()
        self.assertTrue(bench.serial.closed)

    def test_failed_reset_keeps_the_first_error(self):
        for first in (b"E\n", None):
            with self.subTest(first=first):
                bench = Bench(Serial(first or b"", error=None if first else KeyboardInterrupt()))
                bench.reset.side_effect = OSError("RTS failed")
                with self.assertRaises(RuntimeError if first else KeyboardInterrupt):
                    bench.run()
                self.assertIn("press RST", bench.err.getvalue())
                self.assertTrue(bench.serial.closed)


class BuildProbeTest(unittest.TestCase):
    @contextmanager
    def toolchain(self, modules, outputs=None, tools="/fake/tools"):
        """Fake the toolchain; `outputs` maps tool suffix to (code, text)."""
        self.commands = []

        def run(command, **kwargs):
            self.commands.append(command)
            tool = command[0].rsplit("-", 1)[1]
            if tool == "g++":
                (Path(kwargs["cwd"]) / "probe.elf").write_bytes(b"synthetic elf")
            code, text = (outputs or {}).get(tool, (0, ""))
            return subprocess.CompletedProcess(command, code, text, text)

        with mock.patch.dict(sys.modules, modules), mock.patch.dict("os.environ", {"ESP32_TOOLS": tools}), \
                mock.patch("subprocess.run", run):
            yield

    def build(self, outputs=None, built=None):
        """Run build_probe with the fake toolchain and a fake esptool."""
        convert = mock.Mock(return_value=image() if built is None else built)
        cmds = types.SimpleNamespace(elf2image=convert)
        modules = {"esptool": types.SimpleNamespace(cmds=cmds), "esptool.cmds": cmds}
        with self.toolchain(modules, outputs):
            result = ps1_reader.build_probe()
        convert.assert_called_once_with(b"synthetic elf", "esp32s3")
        return result

    def test_builds_from_checked_in_sources(self):
        self.assertEqual(self.build(), image())
        compile_, symbols = self.commands
        self.assertTrue(compile_[0].startswith("/fake/tools/esp-x32/2512/bin/xtensa-esp32s3-elf-"))
        root = Path(__file__).resolve().parent.parent / "firmware" / "ps1_probe"
        for part in ("-ffreestanding", "-nostdlib", "-mtext-section-literals", "-Werror",
                     str(root / "probe.cpp"), str(root / "ram.ld")):
            self.assertIn(part, compile_)
        self.assertTrue(symbols[0].endswith("-nm"))

    def test_compile_needs_no_esptool_and_still_checks_symbols(self):
        absent = dict.fromkeys(("esptool", "esptool.cmds", "serial"))  # None makes import fail
        with self.toolchain(absent):
            self.assertEqual(ps1_reader.compile_probe_elf(), b"synthetic elf")
        with self.toolchain(absent, {"nm": (0, "U memcpy")}):
            with self.assertRaisesRegex(RuntimeError, "undefined.*memcpy"):
                ps1_reader.compile_probe_elf()

    def test_build_failures(self):
        for name, kwargs, error, pattern in [
            ("compile", {"outputs": {"g++": (1, "probe.cpp: error: nope")}}, RuntimeError, "nope"),
            ("undefined", {"outputs": {"nm": (0, "U memcpy")}}, RuntimeError, "undefined.*memcpy"),
            ("bad image", {"built": image(addr=0x3FC88000)}, ValueError, "probe image"),
            ("split image", {"built": (None, image())}, RuntimeError, "single.*image"),
        ]:
            with self.subTest(name):
                with self.assertRaisesRegex(error, pattern):
                    self.build(**kwargs)

    def test_missing_toolchain_names_the_override(self):
        with mock.patch.dict("os.environ", {"ESP32_TOOLS": "/nonexistent"}):
            with self.assertRaisesRegex(RuntimeError, "ESP32_TOOLS"):
                ps1_reader.build_probe()


if __name__ == "__main__":
    unittest.main()
