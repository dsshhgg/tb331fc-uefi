import struct, subprocess, sys
from pathlib import Path

TARGET = sys.argv[1] if len(sys.argv) > 1 else "DEBUG"
OUT_NAME = sys.argv[2] if len(sys.argv) > 2 else "uefi_boot_b_debug_v2.img"
BOOTSHIM = Path("/home/pluto/uefi_work/Mu-Silicium/BootShim/BootShim.bin")
FD = Path(f"/home/pluto/uefi_work/Mu-Silicium/Build/tb331fcPkg/{TARGET}_CLANGPDB/FV/SILICIUM_UEFI.fd")
RAW_IMG = Path(f"/home/pluto/uefi_work/uefi_kernel_{TARGET.lower()}.img")
OUT_IMG = Path(f"/mnt/d/TB331FC_UEFI/{OUT_NAME}")

shim = bytearray(BOOTSHIM.read_bytes())
fd = FD.read_bytes()

# Patch ARM64 Image header fields in BootShim so TB331FC GKI v4 ABL loads it identically to WORKING_boot_b.img:
# +0x08: text_offset = 0x0 (was FD_BASE=0x5FC00000!)
# +0x10: image_size  = len(shim) + len(fd) rounded up to 64K
# +0x18: flags       = 0xa (4K pages, place anywhere)
img_size = ((len(shim) + len(fd) + 0xFFFF) // 0x10000) * 0x10000
struct.pack_into("<QQQ", shim, 0x08, 0x0, img_size, 0xA)
assert shim[0x38:0x3C] == b"ARMd", f"Bad ARM64 magic: {shim[0x38:0x3C]!r}"

RAW_IMG.write_bytes(bytes(shim) + fd)
print(f"Created uncompressed kernel payload: {RAW_IMG.stat().st_size} bytes (text_offset=0x0, img_size={hex(img_size)}, flags=0xa)")

subprocess.run([
    sys.executable, "/mnt/d/TB331FCLinux/tools/mkv4.py",
    "--mode", "boot",
    "--kernel", str(RAW_IMG),
    "--out", str(OUT_IMG)
], check=True)
