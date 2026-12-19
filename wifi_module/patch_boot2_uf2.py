#!/usr/bin/env python3
"""Patch the boot2 inside a WiFi-module UF2 to jump to PicoDeck recovery.

The Pico SDK UF2 includes a standard boot2 at 0x10000000 that jumps to
0x10000100. Dragging that UF2 onto RPI-RP2 would replace the launcher's boot2
and bypass recovery/launcher. Patch it to the launcher's recovery target and
recompute the boot2 CRC so BOOTSEL drag-and-drop is safe too. The launcher's
flasher ignores this block when preserve_launcher is set.
"""
import argparse
import struct
import sys
from pathlib import Path

UF2_MAGIC_START_0 = 0x0A324655
UF2_MAGIC_START_1 = 0x9E5D5157
UF2_MAGIC_END = 0x0AB16F30


def crc32_mpeg2(data: bytes) -> int:
    crc = 0xFFFFFFFF
    for byte in data:
        crc ^= byte << 24
        for _ in range(8):
            if crc & 0x80000000:
                crc = ((crc << 1) ^ 0x04C11DB7) & 0xFFFFFFFF
            else:
                crc = (crc << 1) & 0xFFFFFFFF
    return crc


def patch_uf2(path: Path, target: int) -> None:
    data = bytearray(path.read_bytes())
    if len(data) % 512:
        sys.exit("ERROR: UF2 length is not a multiple of 512")
    patched = False
    for off in range(0, len(data), 512):
        if struct.unpack_from("<I", data, off)[0] != UF2_MAGIC_START_0:
            continue
        if struct.unpack_from("<I", data, off + 4)[0] != UF2_MAGIC_START_1:
            continue
        if struct.unpack_from("<I", data, off + 508)[0] != UF2_MAGIC_END:
            continue
        addr = struct.unpack_from("<I", data, off + 12)[0]
        size = struct.unpack_from("<I", data, off + 16)[0]
        if addr != 0x10000000 or size != 256:
            continue
        payload = bytearray(data[off + 32 : off + 32 + 256])
        old = struct.pack("<I", 0x10000100)
        hits = [i for i in range(0, 252, 4) if payload[i : i + 4] == old]
        if len(hits) != 1:
            sys.exit(f"ERROR: expected one boot2 jump target, found {hits}")
        payload[hits[0] : hits[0] + 4] = struct.pack("<I", target)
        payload[252:256] = struct.pack("<I", crc32_mpeg2(bytes(payload[:252])))
        data[off + 32 : off + 32 + 256] = payload
        patched = True
    if not patched:
        sys.exit("ERROR: UF2 has no boot2 block at 0x10000000")
    path.write_bytes(bytes(data))


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("uf2", type=Path)
    ap.add_argument("--target", type=lambda s: int(s, 0), default=0x100FC000)
    args = ap.parse_args()
    patch_uf2(args.uf2, args.target)
    print(f"Patched module boot2 target to {args.target:#x}: {args.uf2}")


if __name__ == "__main__":
    main()
