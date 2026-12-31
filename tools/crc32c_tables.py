#!/usr/bin/env python3
"""Check or reproduce both CRC-32C tables in the C source. No build dependency."""

import argparse
from pathlib import Path


SOURCE = Path(__file__).resolve().parents[1] / "src/algorithms/crc32c.c"
BLOCK = 672


def advance(value):
    """Update an uncomplemented register with one zero octet."""
    for _ in range(8):
        value = (value >> 1) ^ (0x82F63B78 if value & 1 else 0)
    return value


def tables():
    row = [advance(i) for i in range(256)]
    slices = [row]
    for _ in range(7):
        slices.append([advance(x) for x in slices[-1]])
    # Work backwards from the highest register octet. Its first three
    # zero octets simply shift it into the low position.
    row = list(range(256))
    for _ in range(BLOCK - 3):
        row = [advance(x) for x in row]
    shifts = [row]
    for _ in range(3):
        shifts.insert(0, [advance(x) for x in shifts[0]])
    return (("crc32c_tables", slices), ("crc32c_shift_" + str(BLOCK), shifts))


def table_text(name, rows):
    blocks = []
    for row in rows:
        words = ["0x%08XUL" % item for item in row]
        lines = [", ".join(words[i:i+5]) for i in range(0, len(words), 5)]
        blocks.append("    {\n        " + ",\n        ".join(lines) + "\n    }")
    start = "static const crc32c_word_t %s[%d][256] = {\n" % (name, len(rows))
    return start + ",\n".join(blocks) + "\n};"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true", help="update the C initializers")
    args = parser.parse_args()
    original = text = SOURCE.read_text(encoding="utf-8")
    if "\n#define CRC32C_BLOCK %d\n" % BLOCK not in text or BLOCK % 16:
        parser.error("check the stream length and 16-octet loop stride")
    for name, rows in tables():
        start = "static const crc32c_word_t " + name + "["
        if text.count(start) != 1:
            parser.error("missing or duplicate declaration for " + name)
        first = text.index(start)
        end = text.index("\n};", first) + 3
        text = text[:first] + table_text(name, rows) + text[end:]
    if text != original:
        if not args.write:
            parser.error("table mismatch, use --write to regenerate")
        SOURCE.write_text(text, encoding="utf-8")
    print("CRC-32C tables match the reflected Castagnoli recurrence.")


if __name__ == "__main__":
    main()
