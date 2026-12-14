#!/usr/bin/env python3
"""Writes the deterministic toy fixture used by test_fixture.py.

Image 100x100, one class. Six ground-truth boxes chosen to exercise:
  - the <8 / 8-16 / 16-32 / >32 boundaries (4, 7.9, 8, 10, 32, 40 px),
  - a duplicate detection (second box on the same object),
  - a pure false positive,
  - a box matched at IoU 0.4, just under 0.5,
  - a detection below the 0.4 confidence threshold.
The expected values are in expected.json and are hand-computable (see README).
"""

import os
import struct
import zlib


def write_png(path, width, height):
    raw = b"".join(b"\x00" + b"\x20\x40\x60" * width for _ in range(height))

    def chunk(kind, payload):
        return (struct.pack(">I", len(payload)) + kind + payload +
                struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    with open(path, "wb") as handle:
        handle.write(b"\x89PNG\r\n\x1a\n")
        handle.write(chunk(b"IHDR", header))
        handle.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        handle.write(chunk(b"IEND", b""))


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    images = os.path.join(here, "fixtures", "toy", "images")
    labels = os.path.join(here, "fixtures", "toy", "labels")
    os.makedirs(images, exist_ok=True)
    os.makedirs(labels, exist_ok=True)
    write_png(os.path.join(images, "frame.png"), 100, 100)

    def yolo(cls, x1, y1, x2, y2, size=100.0):
        cx = (x1 + x2) * 0.5 / size
        cy = (y1 + y2) * 0.5 / size
        width = (x2 - x1) / size
        height = (y2 - y1) / size
        return "%d %.6f %.6f %.6f %.6f" % (cls, cx, cy, width, height)

    rows = [
        yolo(0, 10, 10, 14, 14),        # size 4  -> <8
        yolo(0, 20, 20, 27.9, 27.9),    # size 7.9 -> <8 (just under the edge)
        yolo(0, 30, 30, 40, 40),        # size 10 -> 8-16
        yolo(0, 50, 50, 58, 58),        # size 8  -> 8-16 (edge belongs to 8-16)
        yolo(0, 60, 60, 92, 92),        # size 32 -> 16-32 (edge belongs to 16-32)
        yolo(0, 0, 0, 40, 40),          # size 40 -> >32
    ]
    with open(os.path.join(labels, "frame.txt"), "w", encoding="utf-8") as handle:
        handle.write("\n".join(rows) + "\n")

    print("fixture written to %s" % os.path.join(here, "fixtures", "toy"))


if __name__ == "__main__":
    main()
