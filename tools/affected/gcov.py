"""Reads GCC's coverage files (GCC 12 and later): which functions there are, and
which of them ran. The gcov tool says the same a source at a time, far too
slowly for a thousand of them after every test program."""

import struct
from pathlib import Path
from typing import NamedTuple

FUNCTION = 0x01000000
ARCS = 0x01A10000


class Function(NamedTuple):
    ident: int
    source: str
    start: int  # lines, from 1
    end: int


def _records(data: bytes, start: int):
    at = start
    while at + 8 <= len(data):
        tag, length = struct.unpack_from("<Ii", data, at)
        if tag == 0:
            return
        yield tag, length, at + 8
        at += 8 + max(length, 0)


def _string(data: bytes, at: int) -> tuple[str, int]:
    (length,) = struct.unpack_from("<I", data, at)
    raw = data[at + 4:at + 4 + length]
    return raw.rstrip(b"\0").decode(), at + 4 + length


def functions(gcno: Path) -> list[Function]:
    data = gcno.read_bytes()
    if data[:4] != b"oncg":
        raise ValueError(f"{gcno} is no .gcno file")
    # magic, version, stamp, checksum; then the directory and a flag
    _, at = _string(data, 16)
    found = []
    for tag, length, at in _records(data, at + 4):
        if tag != FUNCTION or length <= 0:
            continue
        (ident,) = struct.unpack_from("<I", data, at)
        _, at = _string(data, at + 12)
        (artificial,) = struct.unpack_from("<I", data, at)
        source, at = _string(data, at + 4)
        start, _, end, _ = struct.unpack_from("<4I", data, at)
        if not artificial:
            found.append(Function(ident, source, start, end))
    return found


def ran(gcda: Path) -> set[int]:
    """The functions of which anything ran."""
    data = gcda.read_bytes()
    if data[:4] != b"adcg":
        raise ValueError(f"{gcda} is no .gcda file")
    found, ident = set(), None
    for tag, length, at in _records(data, 16):
        if tag == FUNCTION:
            ident = struct.unpack_from("<I", data, at)[0] if length > 0 else None
        # A negative length stands for that many zeros.
        elif tag == ARCS and length > 0 and ident is not None:
            if any(data[at:at + length]):
                found.add(ident)
    return found
