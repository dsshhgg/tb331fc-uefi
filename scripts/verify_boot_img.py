#!/usr/bin/env python3
import gzip
import struct
import sys
from pathlib import Path

BOOT_B_LIMIT = 96 * 1024 * 1024  # 96 MiB boot_b partition on TB331FC


def verify(path: Path) -> None:
    data = path.read_bytes()
    size = len(data)
    print(f"File: {path} ({size} bytes / {size / (1024 * 1024):.2f} MiB)")
    assert size < BOOT_B_LIMIT, f"Image exceeds 96 MiB boot_b limit: {size}"

    # Android Boot Header v4 layout:
    # 0x00: magic[8] = b"ANDROID!"
    # 0x08: kernel_size (u32)
    # 0x0C: ramdisk_size (u32)
    # 0x10: os_version (u32)
    # 0x14: header_size (u32)
    # 0x18..0x27: reserved[4] (16 bytes)
    # 0x28: header_version (u32)
    magic = data[0:8]
    kernel_size, ramdisk_size, os_version, header_size = struct.unpack_from("<4I", data, 8)
    header_version = struct.unpack_from("<I", data, 40)[0]

    print(f"  magic          = {magic!r}")
    print(f"  header_version = {header_version}")
    print(f"  header_size    = {header_size}")
    print(f"  kernel_size    = {kernel_size} ({kernel_size / 1024:.1f} KiB)")
    print(f"  ramdisk_size   = {ramdisk_size}")

    assert magic == b"ANDROID!", f"Bad magic: {magic!r}"
    assert header_version == 4, f"Expected header_version 4, got {header_version}"
    assert kernel_size > 100 * 1024, f"Kernel payload suspiciously small: {kernel_size}"

    # v4 page size is fixed at 4096 bytes
    kernel_offset = 4096
    kernel_blob = data[kernel_offset : kernel_offset + kernel_size]
    assert kernel_blob[:2] == b"\x1f\x8b", f"Expected gzipped kernel payload, got {kernel_blob[:4].hex()}"

    decompressed = gzip.decompress(kernel_blob)
    arm64_magic = decompressed[0x38:0x3C]
    print(f"  decompressed   = {len(decompressed)} bytes ({len(decompressed) / 1024:.1f} KiB)")
    print(f"  ARM64 magic    = {arm64_magic!r} (at +0x38)")
    assert arm64_magic == b"ARMd", f"Missing ARM64 Linux/BootShim magic ARMd at +0x38: {arm64_magic!r}"

    # BootShim is prepended before SILICIUM_UEFI.fd (size 0x300000 = 3 MiB)
    assert len(decompressed) >= 0x300000, f"Decompressed payload smaller than 3 MiB UEFI FD: {len(decompressed)}"
    print("PASS: Valid TB331FC Slot B UEFI Android Boot Header v4 image!")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(f"Usage: {sys.argv[0]} <uefi_boot_b.img>")
        sys.exit(2)
    verify(Path(sys.argv[1]))
