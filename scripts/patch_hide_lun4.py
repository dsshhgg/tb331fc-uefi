#!/usr/bin/env python3
"""Hide firmware-only UFS LUN 4 BlockIo before BDS ConnectAll on Lenovo TB331FC."""
import sys
from pathlib import Path

root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("/home/pluto/uefi_work/Mu-Silicium")
p = root / "Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c"
s = p.read_text()

if "HideUfsLun4" in s:
    print("HideUfsLun4 already applied")
    sys.exit(0)

s = s.replace(
    "#include <Protocol/EFIScm.h>",
    """#include <Protocol/EFIScm.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>

STATIC EFI_GUID gUfsLun4Guid = { 0xD33F1985, 0xF107, 0x4A85, { 0xBE, 0x38, 0x68, 0xDC, 0x7A, 0xD3, 0x2C, 0xEA } };

STATIC VOID
HideUfsLun4 (VOID)
{
  EFI_HANDLE *Handles = NULL;
  UINTN       Count   = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles))) {
    return;
  }
  for (UINTN i = 0; i < Count; i++) {
    EFI_DEVICE_PATH_PROTOCOL *Dp = DevicePathFromHandle (Handles[i]);
    if (Dp != NULL && DevicePathType (Dp) == HARDWARE_DEVICE_PATH && DevicePathSubType (Dp) == HW_VENDOR_DP) {
      VENDOR_DEVICE_PATH *Vdp = (VENDOR_DEVICE_PATH *)Dp;
      if (CompareGuid (&Vdp->Guid, &gUfsLun4Guid)) {
        VOID *BlkIo = NULL;
        if (!EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiBlockIoProtocolGuid, &BlkIo))) {
          gBS->UninstallProtocolInterface (Handles[i], &gEfiBlockIoProtocolGuid, BlkIo);
          DEBUG ((EFI_D_WARN, "[TB331FC] Hidden firmware-only UFS LUN 4 BlockIo\\n"));
        }
      }
    }
  }
  FreePool (Handles);
}""",
    1,
)
s = s.replace(
    "DeviceBootManagerBeforeConsole (\n  OUT EFI_DEVICE_PATH_PROTOCOL  **DevicePath,\n  OUT BDS_CONSOLE_CONNECT_ENTRY **PlatformConsoles)\n{\n  return NULL;\n}",
    "DeviceBootManagerBeforeConsole (\n  OUT EFI_DEVICE_PATH_PROTOCOL  **DevicePath,\n  OUT BDS_CONSOLE_CONNECT_ENTRY **PlatformConsoles)\n{\n  HideUfsLun4 ();\n  return NULL;\n}",
    1,
)
assert "HideUfsLun4 ();" in s, "Failed to insert HideUfsLun4 call!"
p.write_text(s)
print(f"Applied HideUfsLun4() to {p}")
