"""Builds espeak-data.bin: the eSpeak NG English data Pocket's voice needs.

The pod reads it from flash at 0x1CB0000 (outside every partition, see
POCKET_CONTROLS_AND_BRAIN_BACKLOG.md, Phase 6). Flash it once with:

    python -m esptool --chip esp32s3 -p COM8 write-flash 0x1CB0000 tools/espeak-data.bin

Usage: python tools/make_espeak_blob.py <espeak-ng-data folder> [out]
The folder must come from the same eSpeak NG version as lib/espeak-ng (1.52),
e.g. the espeak-ng-data folder of pschatzmann/arduino-espeak-ng.

Layout (little endian):
    "PMMESPK1"                      8 bytes
    u32 count, u32 payload length, u32 CRC-32 of the payload, u32 0
    count x (name[40] zero padded, u32 offset in payload, u32 size)
    payload: the files, each starting on a 4-byte boundary
"""

import os
import struct
import sys
import zlib

# (name on the pod, file in espeak-ng-data)
FILES = [
    ("phontab", "phontab"),
    ("phonindex", "phonindex"),
    ("phondata", "phondata"),
    ("intonations", "intonations"),
    ("en_dict", "en_dict"),
    ("lang/en-us", "lang/gmw/en-US"),
]

FLASH_ADDR = 0x1CB0000
FLASH_END = 0x2000000


def main():
    src = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), "espeak-data.bin")
    payload = bytearray()
    entries = []
    for name, rel in FILES:
        data = open(os.path.join(src, rel), "rb").read()
        while len(payload) % 4:
            payload.append(0)
        entries.append((name, len(payload), len(data)))
        payload += data
    head = b"PMMESPK1" + struct.pack("<IIII", len(entries), len(payload), zlib.crc32(payload) & 0xFFFFFFFF, 0)
    for name, off, size in entries:
        nb = name.encode()
        assert len(nb) < 40
        head += nb.ljust(40, b"\0") + struct.pack("<II", off, size)
    blob = head + payload
    assert FLASH_ADDR + len(blob) <= FLASH_END, "does not fit in the free flash"
    open(out, "wb").write(blob)
    for name, off, size in entries:
        print(f"  {name:12} {size:8} bytes")
    print(f"{out}: {len(blob)} bytes, CRC {zlib.crc32(payload) & 0xFFFFFFFF:08x}")


if __name__ == "__main__":
    main()