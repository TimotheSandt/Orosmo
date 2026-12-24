#!/usr/bin/env python3
"""Writes modules/film-grain/res/grain.png: 128 x 128 grey noise, the same bytes at each run (no random generator of the platform)."""

import pathlib
import struct
import zlib

SIZE = 128
OUT = pathlib.Path(__file__).resolve().parents[1] / "modules" / "film-grain" / "res" / "grain.png"


def noise(x: int, y: int) -> int:
    """Integer hash of a texel (PCG output function): 0 to 255."""
    state = ((y * SIZE + x) * 747796405 + 2891336453) & 0xFFFFFFFF
    word = (((state >> ((state >> 28) + 4)) ^ state) * 277803737) & 0xFFFFFFFF
    return ((word >> 22) ^ word) & 0xFF


def chunk(kind: bytes, data: bytes) -> bytes:
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def png() -> bytes:
    rows = b"".join(b"\0" + bytes(noise(x, y) for x in range(SIZE)) for y in range(SIZE))
    header = struct.pack(">IIBBBBB", SIZE, SIZE, 8, 0, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b"")


if __name__ == "__main__":
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_bytes(png())
    print(f"{OUT}: {OUT.stat().st_size} bytes")
