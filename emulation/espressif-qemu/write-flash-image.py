#!/usr/bin/env python3
"""Writes a 4 MiB flash image that holds an ESP image of an ELF file at flash offset 0x1000.

Usage: write-flash-image.py <input.elf> <output.bin>

The ESP image has the header of the ESP32 boot format, one entry per loadable segment, and the XOR
checksum at the end. A loadable segment stores its file-backed bytes. A zero-filled tail (memory size
above file size, the .bss part) is not stored: the program clears it at start. The image must end
below the store of the board, at flash offset 0x100000.
"""

import struct
import sys
from functools import reduce

FLASH_BYTES = 4 * 1024 * 1024
IMAGE_OFFSET = 0x1000
STORE_BASE_OFFSET = 0x100000
ELF_MAGIC = b"\x7fELF"
ELF32 = 1
LITTLE_ENDIAN = 1
PT_LOAD = 1
IMAGE_MAGIC = 0xE9
CHECKSUM_SEED = 0xEF
ESP32_CHIP_ID = 0x0000
WP_PIN_DISABLED = 0xEE
MAX_CHIP_REV_FULL_UNLIMITED = 0xFFFF
SPI_MODE_DIO = 0x02
FLASH_SIZE_4MB_SPEED_40MHZ = 0x20
IMAGE_ALIGN_BYTES = 16
ELF_ENTRY_OFFSET = 0x18
ELF_PHOFF_OFFSET = 0x1C
ELF_PHENT_OFFSET = 0x2A


def read_load_segments(elf):
    """Returns the entry address and the (load address, file-backed data) pairs of the loadable segments."""
    if elf[:4] != ELF_MAGIC or elf[4] != ELF32 or elf[5] != LITTLE_ENDIAN:
        raise SystemExit("input is not a 32-bit little-endian ELF file")
    (entry,) = struct.unpack_from("<I", elf, ELF_ENTRY_OFFSET)
    (phoff,) = struct.unpack_from("<I", elf, ELF_PHOFF_OFFSET)
    phentsize, phnum = struct.unpack_from("<HH", elf, ELF_PHENT_OFFSET)
    segments = []
    for index in range(phnum):
        fields = struct.unpack_from("<8I", elf, phoff + index * phentsize)
        p_type, p_offset, p_vaddr, p_filesz, p_memsz = fields[0], fields[1], fields[2], fields[4], fields[5]
        if p_type != PT_LOAD or p_filesz == 0:
            continue
        if p_memsz < p_filesz:
            raise SystemExit("segment at 0x%08x is smaller in memory than in the file" % p_vaddr)
        segments.append((p_vaddr, elf[p_offset:p_offset + p_filesz]))
    return entry, segments


def esp_image(entry, segments):
    """Returns the ESP image bytes: header, segments, zero padding and the checksum byte at a 16-byte boundary."""
    header = bytes([IMAGE_MAGIC, len(segments), SPI_MODE_DIO, FLASH_SIZE_4MB_SPEED_40MHZ])
    header += struct.pack("<I", entry)
    header += bytes([WP_PIN_DISABLED, 0, 0, 0])
    header += struct.pack("<H", ESP32_CHIP_ID) + bytes([0])
    header += struct.pack("<HH", 0, MAX_CHIP_REV_FULL_UNLIMITED) + bytes(4) + bytes([0])
    body = b""
    checksum = CHECKSUM_SEED
    for load_address, data in segments:
        body += struct.pack("<II", load_address, len(data)) + data
        checksum = reduce(lambda accumulated, byte: accumulated ^ byte, data, checksum)
    image = header + body
    image += bytes((-(len(image) + 1)) % IMAGE_ALIGN_BYTES)
    return image + bytes([checksum])


def main(argv):
    if len(argv) != 3:
        raise SystemExit(__doc__)
    with open(argv[1], "rb") as handle:
        elf = handle.read()
    entry, segments = read_load_segments(elf)
    image = esp_image(entry, segments)
    if IMAGE_OFFSET + len(image) > STORE_BASE_OFFSET:
        raise SystemExit("the image does not fit below the store")
    flash = bytearray(b"\xff") * FLASH_BYTES
    flash[IMAGE_OFFSET:IMAGE_OFFSET + len(image)] = image
    with open(argv[2], "wb") as handle:
        handle.write(flash)
    print("entry 0x%08x, %d segments, image %d bytes" % (entry, len(segments), len(image)))
    for load_address, data in segments:
        print("segment 0x%08x, %d bytes" % (load_address, len(data)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
