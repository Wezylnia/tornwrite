#!/usr/bin/env python3
"""Checks a flash image after a power cut, byte for byte, against the flash operations that the run traced.

Usage: check-flash-trace.py <qemu.log> <initial.bin> <after-cut.bin>

The run prints one line for each completed erase and program, in order:
  trace operation <n> erase sector <absolute sector number>
  trace operation <n> program address <absolute address> length <bytes> data <hex>
and then the line "power cut after operation <n>". The check replays those operations on the initial
image. An erase sets its sector to 0xff. A program ANDs its data into the bytes, as a NOR part does.
The check passes when the replayed image equals the file after the cut, byte for byte, the operations
are numbered 1 to n with no gap, and n is the operation of the cut. Otherwise it prints the first
byte that differs and exits with status 1.
"""

import re
import sys

FLASH_BYTES = 4 * 1024 * 1024
SECTOR_BYTES = 4096
ERASED_BYTE = 0xFF

ERASE_LINE = re.compile(r"^trace operation (\d+) erase sector (\d+)$")
PROGRAM_LINE = re.compile(r"^trace operation (\d+) program address (\d+) length (\d+) data ([0-9a-f]+)$")
CUT_LINE = re.compile(r"^power cut after operation (\d+)$")


def fail(message):
    print("flash trace check: FAIL " + message)
    sys.exit(1)


def read_lines(path):
    with open(path, "rb") as handle:
        return [raw.decode("ascii", errors="replace").rstrip("\r") for raw in handle.read().splitlines()]


def replay(lines, image):
    """Applies the traced operations to image and returns the operation count, the cut operation and the totals."""
    applied = 0
    programmed_bytes = 0
    erased_sectors = 0
    cut = None
    for line in lines:
        erase = ERASE_LINE.match(line)
        program = PROGRAM_LINE.match(line)
        cut_match = CUT_LINE.match(line)
        if erase is None and program is None and cut_match is None:
            continue
        if cut is not None:
            fail("a trace line follows the power cut: " + line)
        if cut_match is not None:
            cut = int(cut_match.group(1))
            continue
        if erase is not None:
            number, sector = int(erase.group(1)), int(erase.group(2))
            start = sector * SECTOR_BYTES
            if start + SECTOR_BYTES > FLASH_BYTES:
                fail("erase of a sector outside the flash: " + line)
            if number != applied + 1:
                fail("operation %d is numbered %d" % (applied + 1, number))
            image[start:start + SECTOR_BYTES] = bytes([ERASED_BYTE]) * SECTOR_BYTES
            erased_sectors += 1
        else:
            number, address, length = int(program.group(1)), int(program.group(2)), int(program.group(3))
            data = bytes.fromhex(program.group(4))
            if len(data) != length:
                fail("operation %d has %d data bytes for length %d" % (number, len(data), length))
            if number != applied + 1:
                fail("operation %d is numbered %d" % (applied + 1, number))
            if address + length > FLASH_BYTES:
                fail("program outside the flash: " + line)
            for index, byte in enumerate(data):
                image[address + index] &= byte
            programmed_bytes += length
        applied += 1
    return applied, cut, programmed_bytes, erased_sectors


def main(argv):
    if len(argv) != 4:
        raise SystemExit(__doc__)
    with open(argv[2], "rb") as handle:
        initial = bytearray(handle.read())
    with open(argv[3], "rb") as handle:
        after_cut = bytes(handle.read())
    if len(initial) != FLASH_BYTES or len(after_cut) != FLASH_BYTES:
        fail("the images are not %d bytes" % FLASH_BYTES)
    expected = bytearray(initial)
    applied, cut, programmed_bytes, erased_sectors = replay(read_lines(argv[1]), expected)
    if cut is None:
        fail("the run printed no power cut line")
    if cut != applied:
        fail("the cut is after operation %d, but %d operations were traced" % (cut, applied))
    if bytes(expected) != after_cut:
        first = next(index for index in range(FLASH_BYTES) if expected[index] != after_cut[index])
        fail("the file differs from the replay at byte 0x%06x: replay 0x%02x, file 0x%02x" %
             (first, expected[first], after_cut[first]))
    print("flash trace check: %d operations, %d erased sectors, %d programmed bytes; "
          "the file matches the replay byte for byte: PASS" % (applied, erased_sectors, programmed_bytes))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
