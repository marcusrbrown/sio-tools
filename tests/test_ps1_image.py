import struct
import unittest
from functools import reduce
from operator import xor

from ps1_image import inventory


class Card:
    """Synthetic formatted card; block numbers are 1-based, as displayed."""

    def __init__(self):
        self.data = bytearray(128 * 1024)
        self.frame(0, b"MC")
        for block in range(1, 16):
            self.entry(block)
        for slot in range(16, 36):
            self.frame(slot, b"\xff" * 4 + bytes(4) + b"\xff\xff")

    def frame(self, number, body):
        body = body.ljust(127, b"\0")
        self.data[number * 128:(number + 1) * 128] = body + bytes([reduce(xor, body)])

    def entry(self, block, state=0xA0, size=0, link=None, name=b""):
        stored = 0xFFFF if link is None else link - 1
        self.frame(block, struct.pack("<IIH", state, size, stored) + name)

    def title(self, block, text):
        head = (b"SC\x11\x01" + text).ljust(128, b"\0")
        self.data[block * 8192:block * 8192 + 128] = head

    def file(self, *blocks, name=b"SYNTH-SAVE"):
        for index, block in enumerate(blocks):
            last = index == len(blocks) - 1
            state = 0x51 if index == 0 else 0x53 if last else 0x52
            self.entry(
                block, state, len(blocks) * 8192 if index == 0 else 0,
                None if last else blocks[index + 1], name if index == 0 else b"",
            )

    def show(self):
        return inventory(bytes(self.data))


class InventoryTest(unittest.TestCase):
    def test_formatted_card_is_entirely_free(self):
        lines = Card().show().splitlines()
        self.assertIn("Block 1: unused, free", lines)
        self.assertIn("Block 15: unused, free", lines)
        self.assertEqual(lines[-2:], ["Active files: 0", "Free blocks: 15 (120 KiB)"])

    def test_multi_block_file_follows_links_and_decodes_title(self):
        card = Card()
        card.file(1, 3, 2)
        card.title(1, "ＴＥＳＴ　ｾｰﾌﾞ".encode("shift_jis"))
        card.file(4, name=b"SECOND")
        lines = card.show().splitlines()
        self.assertEqual(
            lines[:2],
            [
                "Blocks 1,3,2: active, SYNTH-SAVE, title: TEST セーブ",
                "Block 4: active, SECOND, title: (no title)",
            ],
        )
        self.assertEqual(lines[-2:], ["Active files: 2", "Free blocks: 11 (88 KiB)"])

    def test_deleted_blocks_are_free_and_stale_links_are_ignored(self):
        card = Card()
        card.file(2, 5)
        card.entry(1, 0xA1, 3 * 8192, 2, b"GONE")  # stale link into live data
        card.title(1, b"OLD")
        card.entry(3, 0xA2, link=3)  # stale self-cycle
        card.entry(4, 0xA3)
        lines = card.show().splitlines()
        self.assertEqual(
            lines[:4],
            [
                "Block 1: deleted remnant (not proven recoverable), free, "
                "GONE, title: OLD",
                "Blocks 2,5: active, SYNTH-SAVE, title: (no title)",
                "Block 3: deleted continuation, free",
                "Block 4: deleted continuation, free",
            ],
        )
        self.assertEqual(lines[-2:], ["Active files: 1", "Free blocks: 13 (104 KiB)"])

    def test_one_file_can_fill_the_card(self):
        card = Card()
        card.file(*range(1, 16))
        self.assertEqual(
            card.show().splitlines()[-2:],
            ["Active files: 1", "Free blocks: 0 (0 KiB)"],
        )

    def test_garbage_in_unused_fields_is_accepted(self):
        card = Card()
        card.frame(0, b"MC" + b"\x5a" * 125)
        card.frame(1, struct.pack("<IIH", 0xA0, 7, 99) + b"\xee" * 117)
        card.frame(16, b"\xff" * 127)
        card.file(2, 3)
        card.frame(3, struct.pack("<IIH", 0x53, 12345, 0xFFFF) + b"\x1b" * 117)
        self.assertIn("Active files: 1", card.show())

    def test_outer_spaces_in_filenames_are_kept_and_quoted_unambiguously(self):
        card = Card()
        names = [b"SAVE", b"SAVE ", b" SAVE", b'"SAVE "', b'A "B" C']
        for block, name in enumerate(names, 1):
            card.file(block, name=name)
        card.title(1, b"  PADDED  ")
        card.entry(6, 0xA1, name=b"GONE ")
        lines = card.show().splitlines()
        self.assertEqual(
            lines[:6],
            [
                "Block 1: active, SAVE, title: PADDED",
                'Block 2: active, "SAVE ", title: (no title)',
                'Block 3: active, " SAVE", title: (no title)',
                r'Block 4: active, "\"SAVE \"", title: (no title)',
                'Block 5: active, A "B" C, title: (no title)',
                "Block 6: deleted remnant (not proven recoverable), free, "
                '"GONE ", title: (no title)',
            ],
        )

    def test_hostile_text_is_printable(self):
        card = Card()
        card.file(1, name=b"A\x1b[2J\x9b\n")
        card.title(1, b"\x07X\r\x1b]0;\x82")
        output = card.show()
        self.assertTrue(all(line.isprintable() for line in output.split("\n")))
        self.assertIn("A?[2J", output)
        self.assertIn("?X??]0;", output)

    def assert_titles(self, cases):
        for raw, expected in cases:
            with self.subTest(raw):
                card = Card()
                card.file(1)
                card.title(1, raw)
                self.assertEqual(
                    card.show().splitlines()[0],
                    f"Block 1: active, SYNTH-SAVE, title: {expected}",
                )

    def test_titles_decode_vendor_extensions_beside_standard_shift_jis(self):
        self.assert_titles([
            (b"\x82\x65\x82\x65\x87\x5a", "FFVII"),
            (b"\x87\x40", "1"),
            (b"\xfb\xfc", "\u9ad9"),
            # 81 60 stays WAVE DASH; cp932 would turn it into an ASCII tilde.
            (b"\x81\x60\x87\x5a\x81\x60\xfb\xfc", "\u301cVII\u301c\u9ad9"),
            (b"\x87\x5a\x81\x40\x00\x87\x40", "VII"),
        ])

    def test_malformed_title_bytes_are_still_replaced(self):
        self.assert_titles([
            (b"A\x87", "A\ufffd"),
            (b"A\x87\x00Z", "A\ufffd"),
            (b"\x80A", "\ufffdA"),
            (b"\x85\x40B", "\ufffd@B"),
            (b"\xf0\x40C", "\ufffd@C"),  # cp932 user-defined area
            (b"A" * 63 + b"\x87\x5a", "A" * 63 + "\ufffd"),  # cut by the field
        ])

    def test_filenames_stay_ascii(self):
        card = Card()
        card.file(1, name=b"A\x87\x5a")
        self.assertIn("active, A\ufffdZ, title:", card.show())

    def assert_invalid(self, message, change):
        card = Card()
        card.file(1, 2, 3, name=b"SECRETNAME")
        change(card)
        with self.assertRaisesRegex(ValueError, message) as caught:
            card.show()
        self.assertNotIn("SECRETNAME", str(caught.exception))

    def test_invalid_images_are_rejected(self):
        def poke(offset):
            return lambda c: c.data.__setitem__(offset, c.data[offset] ^ 1)

        def entry(*args):
            return lambda c: c.entry(*args)

        cases = [
            ("131072 bytes", lambda c: c.data.pop()),
            ("MC magic", lambda c: c.frame(0, b"XX")),
            ("frame 0.*checksum", poke(100)),
            ("frame 7.*checksum", poke(7 * 128 + 40)),
            ("frame 35.*checksum", poke(35 * 128 + 40)),
            ("block 9.*unknown allocation state", entry(9, 0x54)),
            ("slot 2 maps sector 64.*not supported", lambda c: c.frame(
                18, struct.pack("<I", 64)
            )),
            ("size 0 bytes", entry(1, 0x51, 0, 2)),
            ("size 24577 bytes", entry(1, 0x51, 3 * 8192 + 1, 2)),
            ("size 16384 bytes.*3-block", entry(1, 0x51, 2 * 8192, 2)),
            ("block 1 links out of range", entry(1, 0x51, 3 * 8192, 16)),
            ("block 1 links out of range", entry(1, 0x51, 3 * 8192, 0x101)),
            ("block 2.*state 0x52.*next link", entry(2, 0x52)),
            ("block 3.*state 0x53.*next link", entry(3, 0x53, 0, 4)),
            ("block 4.*state 0xa0 cannot continue", entry(2, 0x52, 0, 4)),
            ("block 2.*state 0xa2 cannot continue", entry(2, 0xA2, 0, 3)),
            ("block 4.*state 0x51 cannot continue", lambda c: (
                c.entry(4, 0x51, 8192), c.entry(2, 0x52, 0, 4)
            )),
            ("cycle at block 2", entry(3, 0x52, 0, 2)),
            ("cycle at block 1", entry(3, 0x52, 0, 1)),
            ("block 2 is shared", entry(4, 0x51, 3 * 8192, 2)),
            ("block 9 is orphaned", entry(9, 0x53)),
            ("block 8 is orphaned", entry(8, 0x52, 0, 8)),
        ]
        for message, change in cases:
            with self.subTest(message):
                self.assert_invalid(message, change)


if __name__ == "__main__":
    unittest.main()
