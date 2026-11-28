# Lenovo Xiaoxin Pad 2024 (`TB331FC`) — Project Mu / Mu-Silicium UEFI

UEFI firmware overlay for **Lenovo Xiaoxin Pad 2024 (`TB331FC` / `p255`)** based on [Project-Silicium/Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) (`DivarPkg` / Qualcomm Snapdragon 685 4G `SM6225-AD`).

## Hardware Target
- **Device**: Lenovo Xiaoxin Pad 2024 (`TB331FC`)
- **SoC**: Qualcomm Snapdragon 685 4G (`SM6225-AD`, `DivarPkg`, `SOC_TYPE = 1`)
- **Display**: 1200×1920 32bpp via `SimpleFbDxe` at `0x5C000000` (`Display Reserved`, 16 MiB)
- **Storage**: UFS (`UFSDxe` + stock `DiskIoDxe` + `PartitionDxe`) & SD (`SdccDxe`)
- **Input / USB**: `ButtonsDxe` (Volume Up/Down/Power), `UsbConfigDxe` + `XhciDxe` (USB Host / Keyboard / Mass Storage)
- **Memory Map**: Extracted directly from TB331FC stock `xbl.elf` (`uefiplat.cfg`):
  - `PIL Reserved`: `0x4AB00000` (`0x09400000`)
  - `DXE Heap`: `0x53F00000` (`0x02800000`)
  - `Display Reserved`: `0x5C000000` (`0x01000000`)
  - `UEFI FD`: `0x5FC00000` (`0x00300000`)
  - `UEFI Stack`: `0x5FF90000` (`0x00040000`)
  - `APSS_GIC500_GICR`: `0x0F300000` (`0x00100000`)

## Safety Warning — Slot B Only!
> **NEVER flash UEFI to Slot A (`boot_a` / `vendor_boot_a`).** Keep Slot A strictly for stock Android recovery/fallback.

## Flashing Instructions (Slot B Only)
1. Download `tb331fc-uefi-slot-b` from GitHub Actions Artifacts (contains `uefi_boot_b.img` and `uefi_boot_b_patched_clock.img`).
2. Reboot tablet to Fastboot (`fastboot devices`).
3. Flash to **Slot B** only and boot:
   ```bash
   fastboot flash boot_b uefi_boot_b.img
   fastboot --set-active=b
   fastboot reboot
   ```
4. If the display goes black with backlight on during DXE init, try the patched `ClockDxe` variant:
   ```bash
   fastboot flash boot_b uefi_boot_b_patched_clock.img
   fastboot reboot
   ```
5. To return to stock Android on Slot A at any time:
   ```bash
   fastboot --set-active=a
   fastboot reboot
   ```
