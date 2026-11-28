#!/usr/bin/env python3
"""Package BootShim.bin + SILICIUM_UEFI.fd into an uncompressed Android Boot Header v4 boot_b.img."""
import struct
import sys
from pathlib import Path

PAGE = 4096


def pad(buf: bytes) -> bytes:
    rem = len(buf) % PAGE
    return buf if rem == 0 else buf + b"\x00" * (PAGE - rem)


def main() -> None:
    target = sys.argv[1] if len(sys.argv) > 1 else "RELEASE"
    out_path = Path(sys.argv[2]) if len(sys.argv) > 2 else Path("uefi_boot_b.img")
    root = Path(sys.argv[3]) if len(sys.argv) > 3 else Path("/home/pluto/uefi_work/Mu-Silicium")

    shim = bytearray((root / "BootShim/BootShim.bin").read_bytes())
    fd = (root / f"Build/tb331fcPkg/{target}_CLANGPDB/FV/SILICIUM_UEFI.fd").read_bytes()

    # Patch ARM64 Image header for TB331FC GKI v4 ABL: text_offset=0x0, flags=0xa
    img_size = ((len(shim) + len(fd) + 0xFFFF) // 0x10000) * 0x10000
    struct.pack_into("<QQQ", shim, 0x08, 0x0, img_size, 0xA)
    assert shim[0x38:0x3C] == b"ARMd", f"Bad ARM64 magic: {shim[0x38:0x3C]!r}"

    kernel = bytes(shim) + fd
    hdr = bytearray(1584)
    hdr[0:8] = b"ANDROID!"
    struct.pack_into("<I", hdr, 0x008, len(kernel))
    struct.pack_into("<I", hdr, 0x00C, 0)  # ramdisk_size = 0
    struct.pack_into("<I", hdr, 0x010, 0)  # os_version = 0
    struct.pack_into("<I", hdr, 0x014, 1584)
    struct.pack_into("<I", hdr, 0x028, 4)  # header_version = 4

    out_path.write_bytes(pad(bytes(hdr)) + pad(kernel))
    print(f"Wrote {out_path} ({out_path.stat().st_size} bytes, uncompressed v4, text_offset=0x0, flags=0xa)")


if __name__ == "__main__":
    main()
