"""CLI routing tests with stand-in sibling modules; no hardware or serial access."""
import contextlib
import errno
import hashlib
import io
import os
import subprocess
import stat
import sys
import tempfile
import types
import unittest
from unittest import mock

import ps1_card

SIZE = 131072
CARD = b"MC" + bytes(125) + bytes([ord("M") ^ ord("C")]) + bytes(SIZE - 128)


def fake_reader(*reads):
    return types.SimpleNamespace(build_probe=mock.Mock(return_value=b"probe"),
                                 read_card=mock.Mock(side_effect=list(reads)))


class Cli(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = scratch.name
        self.out = os.path.join(self.root, "new.mcr")

    def run_cli(self, *argv, reader=None, image=None):
        """Run main(); a None module stands for one that cannot be imported."""
        stdout, stderr = io.StringIO(), io.StringIO()
        modules = {"ps1_reader": reader, "ps1_image": image}
        with mock.patch.dict(sys.modules, modules), \
                contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            try:
                code = ps1_card.main(list(argv))
            except SystemExit as stop:
                code = stop.code
        return code, stdout.getvalue(), stderr.getvalue()

    def dump(self, reader, out=None):
        return self.run_cli("dump", "--port", "FAKE", out or self.out, reader=reader)

    def assert_failed(self, result, text, code=1):
        self.assertEqual(result[0], code, result)
        self.assertIn(text, result[2])
        self.assertNotIn("Traceback", result[2])
        self.assertNotIn(self.root, result[2])

    def put(self, name, data):
        path = os.path.join(self.root, name)
        with open(path, "wb") as stream:
            stream.write(data)
        return path

    def get(self, path):
        with open(path, "rb") as stream:
            return stream.read()

    def test_dump_saves_two_matching_reads_privately(self):
        reader = fake_reader(CARD, CARD)
        code, stdout, stderr = self.dump(reader)
        self.assertEqual(code, 0, stderr)
        self.assertEqual(self.get(self.out), CARD)
        self.assertEqual(stat.S_IMODE(os.stat(self.out).st_mode), 0o600)
        self.assertEqual(os.listdir(self.root), ["new.mcr"])
        reader.build_probe.assert_called_once_with()
        self.assertEqual(reader.read_card.call_args_list, [mock.call("FAKE", b"probe")] * 2)
        self.assertIn(f"{SIZE} bytes", stdout)
        self.assertIn(hashlib.sha256(CARD).hexdigest(), stdout)
        self.assertIn("2 of 2", stderr)

    def test_dump_refuses_existing_destination_before_device(self):
        kept = self.put("kept.mcr", b"old")
        dangling = os.path.join(self.root, "link.mcr")
        os.symlink(os.path.join(self.root, "absent"), dangling)
        nowhere = os.path.join(self.root, "no-dir", "x.mcr")
        for out, text in ((kept, "exists"), (dangling, "exists"), (nowhere, "directory")):
            reader = fake_reader()
            self.assert_failed(self.dump(reader, out), text)
            reader.build_probe.assert_not_called()
        self.assertEqual(self.get(kept), b"old")
        self.assertFalse(os.path.exists(dangling))

    def test_dump_requires_hard_links_in_the_output_folder_before_the_device(self):
        folder = os.path.join(self.root, "card folder")
        os.mkdir(folder)
        out = os.path.join(folder, "new.mcr")
        attempts = []

        def unsupported(source, target):
            attempts.append((source, target, os.path.getsize(source)))
            raise OSError(errno.ENOTSUP, "Operation not supported", source, None, target)

        reader = fake_reader(CARD, CARD)
        for module in (reader, None):  # None: fails differently if the reader is loaded
            with mock.patch("os.link", side_effect=unsupported):
                result = self.dump(module, out)
            self.assert_failed(result, "hard link")
            self.assertIn("Operation not supported", result[2])
            self.assertEqual(os.listdir(folder), [])
        reader.build_probe.assert_not_called()
        reader.read_card.assert_not_called()
        self.assertEqual(len(attempts), 2)
        for source, target, size in attempts:
            self.assertEqual(size, 0)
            for path in (source, target):  # the output's filesystem, never the output
                self.assertEqual(os.path.dirname(path), folder)
                self.assertNotEqual(path, out)

    def test_dump_removes_the_hard_link_check_before_building_the_probe(self):
        folder = os.path.join(self.root, "card folder")
        os.mkdir(folder)
        seen = []

        def build():
            seen.append((link.call_count, os.listdir(folder)))
            return b"probe"

        reader = fake_reader(CARD, CARD)
        reader.build_probe.side_effect = build
        # Creating files and hard links need not imply permission to create folders.
        with mock.patch("os.mkdir", side_effect=PermissionError(13, "denied")), \
                mock.patch("os.link", wraps=os.link) as link:
            code, _, stderr = self.dump(reader, os.path.join(folder, "new.mcr"))
        self.assertEqual(code, 0, stderr)
        self.assertEqual(seen, [(1, [])])
        self.assertEqual(os.listdir(folder), ["new.mcr"])
        preflight, publication = [call.args for call in link.call_args_list]
        for path in preflight:  # the check must not need a longer path than publication
            self.assertLessEqual(len(os.fsencode(path)), len(os.fsencode(publication[0])))

    def test_dump_never_overwrites_a_destination_created_during_the_read(self):
        def read(port, probe):
            self.put("new.mcr", b"racer")
            return CARD

        reader = fake_reader()
        reader.read_card.side_effect = read
        self.assert_failed(self.dump(reader), "exists")
        self.assertEqual(self.get(self.out), b"racer")
        self.assertEqual(os.listdir(self.root), ["new.mcr"])

    def test_dump_saves_nothing_from_bad_reads(self):
        changed = CARD[:-1] + b"\x01"
        no_magic = b"CM" + CARD[2:]  # header XOR still valid
        bad_xor = CARD[:127] + b"\x00" + CARD[128:]
        cases = ((CARD, changed, "differ"), (CARD[:-1], CARD[:-1], "131072"),
                 (CARD + b"\0", CARD + b"\0", "131072"),
                 (no_magic, no_magic, "header"), (bad_xor, bad_xor, "header"))
        for first, second, text in cases:
            with self.subTest(text=text):
                self.assert_failed(self.dump(fake_reader(first, second)), text)
                self.assertEqual(os.listdir(self.root), [])

    def test_dump_reports_reader_failures_concisely(self):
        denied = PermissionError(13, "Permission denied", os.path.join(self.root, "port"))
        cases = ((RuntimeError("probe did not answer"), "probe did not answer", 1),
                 (ValueError("bad checksum"), "bad checksum", 1),
                 (denied, "Permission denied", 1),
                 (KeyboardInterrupt(), "interrupted", 130))
        for error, text, code in cases:
            with self.subTest(text=text):
                self.assert_failed(self.dump(fake_reader(CARD, error)), text, code)
                self.assertEqual(os.listdir(self.root), [])
        self.assert_failed(self.dump(None), "ps1_reader")

    def test_temporary_file_cleanup_failure_is_only_a_warning(self):
        unlink = os.unlink

        def fail_publish_cleanup(path, *args, **kwargs):
            if os.path.exists(self.out):  # fail only after publication
                raise PermissionError(1, "denied")
            unlink(path, *args, **kwargs)

        with mock.patch("os.unlink", side_effect=fail_publish_cleanup):
            code, _, stderr = self.dump(fake_reader(CARD, CARD))
        self.assertEqual(code, 0, stderr)
        self.assertEqual(self.get(self.out), CARD)
        self.assertIn("could not remove temporary file", stderr)
        self.assertNotIn(self.root, stderr)

    def test_missing_arguments_never_reach_the_device(self):
        for argv in ((), ("dump", self.out), ("dump", "--port", "FAKE"), ("list",)):
            reader = fake_reader()
            self.assertEqual(self.run_cli(*argv, reader=reader)[0], 2, argv)
            reader.build_probe.assert_not_called()

    def test_offline_listing_uses_real_parser_without_site_packages(self):
        card = bytearray(CARD)
        for block in range(1, 16):
            card[128 * block] = card[128 * block + 127] = 0xA0
        for slot in range(16, 36):
            card[128 * slot:128 * slot + 4] = b"\xff" * 4
        path = self.put("empty card.mcr", card)
        run = subprocess.run([sys.executable, "-B", "-S", ps1_card.__file__, "list", path],
                             cwd=self.root, capture_output=True, text=True, timeout=10)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertIn("Active files: 0\nFree blocks: 15 (120 KiB)", run.stdout)

    def test_list_prints_inventory_without_the_reader(self):
        image = types.SimpleNamespace(inventory=mock.Mock(return_value="1 save"))
        result = self.run_cli("list", self.put("card.mcr", CARD), image=image)
        self.assertEqual(result, (0, "1 save\n", ""))
        image.inventory.assert_called_once_with(CARD)

    def test_list_rejects_unusable_input(self):
        fifo = os.path.join(self.root, "fifo")
        os.mkfifo(fifo)
        cases = ((self.root, "regular file"), (fifo, "regular file"),
                 (os.devnull, "regular file"),
                 (self.put("big.mcr", CARD + b"\0"), "131072"),
                 (self.put("short.mcr", CARD[:-1]), "131072"),
                 (os.path.join(self.root, "absent.mcr"), "No such file"))
        image = types.SimpleNamespace(inventory=mock.Mock())
        for path, text in cases:
            with self.subTest(text=text):
                self.assert_failed(self.run_cli("list", path, image=image), text)
        image.inventory.assert_not_called()
        image.inventory.side_effect = ValueError("broken directory frame")
        result = self.run_cli("list", self.put("card.mcr", CARD), image=image)
        self.assert_failed(result, "broken directory frame")


if __name__ == "__main__":
    unittest.main()
