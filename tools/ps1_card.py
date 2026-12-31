#!/usr/bin/env python3
"""Read-only PS1 memory card tool: dump a card to a new .mcr file, or list one.

usage: ps1_card.py dump --port PORT OUTPUT.mcr
       ps1_card.py list IMAGE.mcr

Sibling modules are imported per command, so `list` never loads device code.
"""
import argparse
import functools
import hashlib
import operator
import os
import stat
import sys
import tempfile

CARD_SIZE = 131072
FRAME_SIZE = 128


def note(message):
    print(message, file=sys.stderr, flush=True)


def check_destination(path):
    """Fail before touching the device if the image could not be saved."""
    if os.path.lexists(path):
        raise ValueError("output already exists; choose a new filename")
    folder = os.path.dirname(path) or "."
    if not (os.path.basename(path) and os.path.isdir(folder) and os.access(folder, os.W_OK)):
        raise ValueError("output must be a new file in an existing, writable directory")
    check_hard_links(folder)


def check_hard_links(folder):
    """Test the link needed to publish a backup without overwriting a file."""
    with tempfile.NamedTemporaryFile(dir=folder, prefix=".ps1-") as source:
        link = source.name + ".link"
        try:
            os.link(source.name, link)
        except OSError as error:
            raise ValueError(f"cannot create a hard link ({error.strerror}). "
                             "Choose another output folder.") from None
        os.unlink(link)  # Only remove a link we successfully created.


def check_reads(first, second):
    if len(first) != CARD_SIZE or len(second) != CARD_SIZE:
        raise ValueError(f"reads returned {len(first)} and {len(second)} bytes, "
                         f"expected {CARD_SIZE} each; nothing saved")
    if first != second:
        differing = sum(first[at:at + FRAME_SIZE] != second[at:at + FRAME_SIZE]
                        for at in range(0, CARD_SIZE, FRAME_SIZE))
        raise ValueError(f"the two reads differ in {differing} sector(s); nothing saved")
    # The last header byte is the XOR of the other 127, so a good frame XORs to 0.
    if first[:2] != b"MC" or functools.reduce(operator.xor, first[:FRAME_SIZE]) != 0:
        raise ValueError("card header is not a valid 'MC' frame; nothing saved")


def publish(path, image):
    """Atomically create path (mode 0600); raises rather than replace anything."""
    fd, temp = tempfile.mkstemp(dir=os.path.dirname(path) or ".", prefix=".ps1_card-")
    try:
        with os.fdopen(fd, "wb") as stream:
            stream.write(image)
            stream.flush()
            os.fsync(stream.fileno())
        os.link(temp, path)  # fails if anything, even a symlink, is already at path
    finally:
        try:
            os.unlink(temp)
        except OSError as error:
            note(f"warning: could not remove temporary file {os.path.basename(temp)} "
                 f"next to the output: {error.strerror}")


def dump(args):
    check_destination(args.output)
    import ps1_reader

    note("building probe")
    probe = ps1_reader.build_probe()
    reads = []
    for number in (1, 2):
        note(f"reading card, pass {number} of 2")
        reads.append(ps1_reader.read_card(args.port, probe))
    check_reads(*reads)
    try:
        publish(args.output, reads[0])
    except FileExistsError:
        raise ValueError("output already exists; nothing overwritten") from None
    print(f"saved {CARD_SIZE} bytes, sha256 {hashlib.sha256(reads[0]).hexdigest()}")


def read_image(path):
    # stat before open: opening a device or FIFO can block or have side effects
    if not stat.S_ISREG(os.stat(path).st_mode):
        raise ValueError("image must be a regular file")
    with open(path, "rb") as stream:
        image = stream.read(CARD_SIZE + 1)  # one extra byte exposes oversize input
    if len(image) != CARD_SIZE:
        raise ValueError(f"image must be exactly {CARD_SIZE} bytes")
    return image


def list_image(args):
    image = read_image(args.image)
    import ps1_image

    print(ps1_image.inventory(image))


def build_parser():
    parser = argparse.ArgumentParser(description="Read-only PS1 memory card tool.")
    commands = parser.add_subparsers(required=True, metavar="COMMAND")

    command = commands.add_parser("dump", help="read a card twice and save a new image")
    command.add_argument("--port", required=True, help="serial port of the probe board")
    command.add_argument("output", metavar="OUTPUT.mcr", help="new file; never overwritten")
    command.set_defaults(run=dump)

    command = commands.add_parser("list", help="list the saves in an image (offline)")
    command.add_argument("image", metavar="IMAGE.mcr")
    command.set_defaults(run=list_image)
    return parser


def main(argv=None):
    args = build_parser().parse_args(argv)
    try:
        args.run(args)
    except KeyboardInterrupt:
        note("error: interrupted")
        return 130
    except ImportError as error:
        note(f"error: cannot load Python module '{error.name}'; is it installed?")
    except OSError as error:
        note(f"error: {error.strerror or error}")  # strerror omits the file path
    except (ValueError, RuntimeError) as error:
        note(f"error: {error}")
    else:
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
