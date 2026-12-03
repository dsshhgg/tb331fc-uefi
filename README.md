# Lenovo Xiaoxin Pad 2024 (`TB331FC`) — Project Mu / Mu-Silicium UEFI

UEFI firmware overlay for **Lenovo Xiaoxin Pad 2024 (`TB331FC` / `p255`)** based on
[Project-Silicium/Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium)
(`DivarPkg` / Qualcomm Snapdragon 685 4G `SM6225-AD`).

## Status (2026-12-03)

**Windows 11 22H2 ARM64 WinPE boots on this tablet.**

Measured on real hardware — the chain runs end to end:

```
ABL -> BootShim -> SEC/DXE -> BDS -> ConnectAll -> bootmgfw.efi
    -> winload.efi -> ExitBootServices -> ntoskrnl -> WinPE
    -> X:\Windows\System32>
```

Two independent firmware bugs were found and fixed on the way:

1. **`ConnectAll` hung forever on the UFS LUN 4 handle.** The firmware-only LUN
   (VenHw `D33F1985-F107-4A85-BE38-68DC7AD32CEA`) has a malformed FAT and blocks
   the boot-manager device enumeration. Fixed by unloading its `BlockIo`
   protocol before BDS runs (`HideUfsLun4`, see `docs/root-cause.md`).
2. **The memory map handed secure-world memory to Windows.** Five Qualcomm
   carveouts were reported as `EfiConventionalMemory`; once the kernel started
   using them, boot stopped at the boot spinner and never progressed. Fixed in
   `MemoryMapLib.c` (see `docs/memory-map-fix.md`).

Result before/after, same boot chain, single variable:

| | exp21 (carveouts still conventional) | exp22 (carveouts reserved) |
|---|---|---|
| `conv 0x45D20000` (AOP/SecApps, 2944 KiB) | present | **gone** |
| `conv 0x60000000` (Removed/TZ Apps, 58368 KiB) | present | **gone** |
| `conv_total_kb` | 6,007,316 | **5,874,276** (predicted 5,874,324) |
| `conv 0x80000000 + 5242880 KiB` (5 GiB block) | present | **preserved** |
| Boot result | spinner forever | **WinPE command prompt** |

## Hardware Target

- **Device**: Lenovo Xiaoxin Pad 2024 (`TB331FC`)
- **SoC**: Qualcomm Snapdragon 685 4G (`SM6225-AD`, `DivarPkg`, `SOC_TYPE = 1`)
- **Display**: 1200x1920 32bpp via `SimpleFbDxe` (framebuffer at `0x5C000000`, 16 MiB)
- **Storage**: UFS (`UFSDxe` + `DiskIoDxe` + `PartitionDxe`) & SD (`SdccDxe`)
- **Input / USB**: `ButtonsDxe` (Volume Up/Down/Power), `UsbConfigDxe` + `XhciDxe`
- **Base of FD**: `0x5F400000` (3 MiB) — verified by `SEC: entry FD 0x5F400000+0x300000`

### Memory map (from stock `xbl.elf` / `uefiplat.cfg`)

Reserved regions that **must not** be handed to Windows:

| Region | Base | Length | Notes |
|---|---|---|---|
| `HYP` | `0x45700000` | `0x00600000` | |
| `AOP/SecApps` | `0x45D20000` | `0x002E0000` | secure world |
| `CDSP Secure` | `0x46200000` | `0x01E00000` | secure world |
| `PIL Reserved` | `0x4AB00000` | `0x0B800000` | firmware heaps |
| `DXE Heap` | `0x63900000` | `0x04500000` | conventional, but fixed |
| `Display Reserved` | `0x5C000000` | `0x01000000` | framebuffer |
| `LAST LOG` | `0x5D000000` | `0x00400000` | secure world |
| `Removed/TZ Apps` | `0x60000000` | `0x03900000` | TZ lives at `0x61800000` |

Hard rule: **do not add descriptors above `0x80000000`** — that is the 5 GiB
contiguous block the Windows ramdisk is allocated from. Without it, boot dies.

## Repository layout

| Path | Contents |
|---|---|
| `Platforms/` | `tb331fcPkg` — DSC/FDF, libraries, `Tb331fcLogDumpDxe` |
| `Binaries/` | extracted stock DXEs (`Binaries/tb331fc/...`) |
| `patches/` | standalone patches (`HideUfsLun4`, FAT guards) |
| `tools/` | `probe_lu4_in_fv.py`, `scan_fat_volumes.sh`, `patch_hide_lun4.py` |
| `docs/` | full investigation write-ups (see below) |
| `images/` | verified boot images, ready to flash to `boot_b` |
| `scripts/` | build/pack helpers (`pack_v4_uncompressed.py`) |

### Documents

- `docs/SUMMARY.md` — decision-level summary of the whole investigation
- `docs/root-cause.md` — how the `ConnectAll` hang was proven and fixed
- `docs/memory-map-fix.md` — the carveout patch, with the exact descriptors
- `docs/boot-chain.md` — BDS -> bootmgfw -> winload -> kernel, traced on device
- `docs/fat-hypothesis.md`, `docs/windows-side.md`, `docs/boot-cause-*.md` — supporting analysis

## Verified images

Both are uncompressed GKI v4 boot images (3,153,920 bytes) for `boot_b`.

| File | SHA-256 | Notes |
|---|---|---|
| `images/exp21_hidelu4.img` | `41c59fafd2156a86e03a199cd599da12d619c0b4236ab7347a639ee3aacbd29b` | `ConnectAll` fix only — still hangs at the spinner |
| `images/exp22_memmap.img` | `ea4f1abf0d2775a57856b9e0e8a0235c116a41153063bd553266269460128790` | **carveout fix — reaches WinPE** |

`exp22` self-identifies in the UEFI log as
`[TB331FC] image=exp22 build=2026-12-03 fix=hide-lu4+memmap-carveout`.

## Build

```bash
export CLANGPDB_AARCH64_PREFIX=aarch64-linux-gnu-
python3 build_uefi.py -d tb331fc -r DEBUG
python3 scripts/pack_v4_uncompressed.py DEBUG exp22.img "$PWD"
```

The overlay is copied over `Platforms/` before building. Debug prints go to the
on-screen console **and** to `\UEFILOG.TXT` on the FAT partition that carries
the boot payload (see `Tb331fcLogDumpDxe`), so failures can be diagnosed after
the fact.

## Safety warning — slot B only

> **NEVER flash UEFI to slot A (`boot_a` / `vendor_boot_a`).**
> Keep slot A strictly for stock Android.

```bash
fastboot flash boot_b images/exp22_memmap.img
fastboot --set-active=b
fastboot continue
```

Return to Android at any time:

```bash
fastboot --set-active=a
fastboot reboot
```

## Known limitations

Windows currently boots only to the WinPE shell. The ACPI tables are inherited
from the Xiaomi `tapas` device and describe only `UFS0` (`QCOM24A5`), `URS0`
(`QCOM0497`, `PNP0CA1`), the CPU containers and `ACPI0007` processors. There are
**no** ACPI nodes for touch, WiFi/BT, GPU or PMIC, so those devices cannot bind
any driver regardless of what drivers are installed. Fixing them means
extending the DSDT, not shipping driver packages.

## Credits

Built on [Project Mu](https://github.com/microsoft/mu) and
[Project-Silicium](https://github.com/Project-Silicium/Mu-Silicium).
