"""Read-only inventory of a raw 128 KiB PS1 memory card image."""

import struct
import unicodedata
from functools import reduce
from operator import xor

FRAME_SIZE = 128
BLOCK_SIZE = 8192
IMAGE_SIZE = 16 * BLOCK_SIZE
FIRST, MIDDLE, LAST = 0x51, 0x52, 0x53
FREE_STATES = {
    0xA0: "unused",
    0xA1: "deleted remnant (not proven recoverable)",
    0xA2: "deleted continuation",
    0xA3: "deleted continuation",
}
END_OF_CHAIN = 0xFFFF
NO_BROKEN_SECTOR = 0xFFFFFFFF


def _frame(image: bytes, number: int, label: str) -> bytes:
    frame = image[number * FRAME_SIZE:(number + 1) * FRAME_SIZE]
    if reduce(xor, frame):
        raise ValueError(f"{label} (frame {number}) has a bad XOR checksum")
    return frame


def _shift_jis(raw: bytes) -> str:
    """Use CP932 only for extensions. It remaps some standard characters, including 〜."""
    parts = []
    while True:
        try:
            parts.append(raw.decode("shift_jis"))
            return "".join(parts)
        except UnicodeDecodeError as error:
            parts.append(raw[:error.start].decode("shift_jis"))
            pair = raw[error.start:error.start + 2]
            char = pair.decode("cp932", "replace")
            # One printable character from two bytes; this excludes user-defined ones.
            if len(pair) == 2 and len(char) == 1 and char.isprintable():
                parts.append(char)
                raw = raw[error.start + 2:]
            else:
                parts.append("\ufffd")
                raw = raw[error.end:]


def _text(raw: bytes, encoding: str) -> str:
    """Decode NUL-terminated card text, never passing control codes through."""
    raw = raw.split(b"\0", 1)[0]
    if encoding == "shift_jis":
        text = _shift_jis(raw)
    else:
        text = raw.decode(encoding, "replace")
    text = unicodedata.normalize("NFKC", text)
    return "".join(c if c.isprintable() else "?" for c in text)


def _name(name: str) -> str:
    """Format a filename, quoting it where outer spaces would be ambiguous."""
    # A leading quote is also quoted, so no plain name can mimic a quoted one.
    if name != name.strip() or name.startswith('"'):
        escaped = name.replace("\\", "\\\\").replace('"', '\\"')
        return f'"{escaped}"'
    return name or "(no name)"


def _title(image: bytes, block: int) -> str:
    head = image[block * BLOCK_SIZE:block * BLOCK_SIZE + FRAME_SIZE]
    title = _text(head[4:68], "shift_jis").strip() if head[:2] == b"SC" else ""
    return title or "(no title)"


def _directory(image: bytes) -> dict[int, tuple[int, int, int, str]]:
    """Return {block: (state, size, next link, filename)} for blocks 1..15."""
    if len(image) != IMAGE_SIZE:
        raise ValueError(f"card image must be {IMAGE_SIZE} bytes, got {len(image)}")
    if image[:2] != b"MC":
        raise ValueError("card image is missing the MC magic (not a raw image?)")
    _frame(image, 0, "header")
    entries = {}
    for block in range(1, 16):
        frame = _frame(image, block, f"directory entry for block {block}")
        state, size, link = struct.unpack_from("<IIH", frame)
        if state not in (FIRST, MIDDLE, LAST, *FREE_STATES):
            raise ValueError(f"block {block} has unknown allocation state {state:#x}")
        entries[block] = (state, size, link, _text(frame[10:31], "ascii"))
    # Remapped sectors are refused: reading them in place would misreport the card.
    for slot in range(20):
        frame = _frame(image, 16 + slot, f"broken-sector slot {slot}")
        (sector,) = struct.unpack_from("<I", frame)
        if sector != NO_BROKEN_SECTOR:
            raise ValueError(
                f"broken-sector slot {slot} maps sector {sector}; "
                "remapped cards are not supported"
            )
    return entries


def _chain(entries: dict, head: int, owned: set[int]) -> list[int]:
    """Follow an active file's links, returning its blocks in file order."""
    chain = [head]
    _, size, link, _ = entries[head]
    while link != END_OF_CHAIN:
        if link > 14:
            raise ValueError(f"block {chain[-1]} links out of range ({link})")
        block = link + 1  # stored links are 0-based
        if block in chain:
            raise ValueError(f"file at block {head} has a cycle at block {block}")
        if block in owned:
            raise ValueError(f"block {block} is shared by two active files")
        state, _, link, _ = entries[block]
        if state not in (MIDDLE, LAST):
            raise ValueError(
                f"block {block} in state {state:#x} cannot continue "
                f"the file at block {head}"
            )
        if (state == LAST) != (link == END_OF_CHAIN):
            raise ValueError(
                f"block {block} state {state:#x} does not match its next link"
            )
        chain.append(block)
    if size != len(chain) * BLOCK_SIZE:
        raise ValueError(
            f"file at block {head}: size {size} bytes does not match "
            f"its {len(chain)}-block chain"
        )
    return chain


def inventory(image: bytes) -> str:
    """Describe the card's blocks; raise ValueError if its structure is invalid."""
    entries = _directory(image)
    chains: dict[int, list[int]] = {}
    owned: set[int] = set()
    for block, (state, *_) in entries.items():
        if state == FIRST:
            chains[block] = _chain(entries, block, owned)
            owned.update(chains[block])

    lines = []
    free = 0
    for block, (state, _, _, name) in entries.items():
        name = _name(name)
        if block in chains:
            numbers = ",".join(map(str, chains[block]))
            label = "Blocks" if len(chains[block]) > 1 else "Block"
            title = _title(image, block)
            lines.append(f"{label} {numbers}: active, {name}, title: {title}")
        elif state in FREE_STATES:
            free += 1
            line = f"Block {block}: {FREE_STATES[state]}, free"
            if state == 0xA1:  # stale links are deliberately not followed
                line += f", {name}, title: {_title(image, block)}"
            lines.append(line)
        elif block not in owned:
            raise ValueError(f"block {block} is orphaned: no active file links to it")
    lines.append(f"Active files: {len(chains)}")
    lines.append(f"Free blocks: {free} ({free * BLOCK_SIZE // 1024} KiB)")
    return "\n".join(lines)
