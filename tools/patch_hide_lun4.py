#!/usr/bin/env python3
"""Hide firmware-only UFS LUN 4 (D33F1985-...) BlockIo before BDS ConnectAll.

Corrected version for the *real* build tree (/root/woa/uefi-tb128fu, WSL "ub"):

   target file : Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c
   hook        : DeviceBootManagerBeforeConsole()

What was wrong with the old scripts (v8-src/TB331FC_UEFI/patch_hide_lun4.py and
tb331fc_overlay/scripts/patch_hide_lun4.py):

  1. hard-coded root  /home/pluto/uefi_work/Mu-Silicium  (does not exist; real tree
     is /root/woa/uefi-tb128fu)
  2. they insert the function after "#include <Protocol/EFIScm.h>" -- that include
     does NOT exist in the real file, so str.replace() silently did nothing and
     only the CALL was inserted: the build would fail / the fix was never there
  3. they only touch the .c; the .inf lists neither the protocol GUIDs nor the
     libraries the original body used

This version therefore:
  * uses only symbols already available (gBS services + the GUID macros from
    <Protocol/BlockIo.h> / <Protocol/DevicePath.h>)  ->  NO .inf change needed
  * asserts both anchors match exactly once (no silent no-op)
  * is idempotent (second run reports "already applied" and exits 0)
  * has a --check mode that prints a unified diff and writes nothing

Usage:
    python3 hide_lun4_v2.py --check  [--root /root/woa/uefi-tb128fu]
    python3 hide_lun4_v2.py --apply  [--root /root/woa/uefi-tb128fu]
"""

import argparse
import difflib
import sys
from pathlib import Path

REL = "Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c"

INCLUDE_ANCHOR = "#include <Library/RfsProtectionLib.h>\n"

ADDED_INCLUDES = """#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
"""

FUNC_ANCHOR = (
    "DeviceBootManagerBeforeConsole (\n"
    "  OUT EFI_DEVICE_PATH_PROTOCOL  **DevicePath,\n"
    "  OUT BDS_CONSOLE_CONNECT_ENTRY **PlatformConsoles)\n"
    "{\n"
    "  return NULL;\n"
    "}\n"
)

FUNC_PATCHED = (
    "DeviceBootManagerBeforeConsole (\n"
    "  OUT EFI_DEVICE_PATH_PROTOCOL  **DevicePath,\n"
    "  OUT BDS_CONSOLE_CONNECT_ENTRY **PlatformConsoles)\n"
    "{\n"
    "  // Must run before the first EfiBootManagerConnectAll (MsBootPolicy/BDS\n"
    "  // menu): UFSDxe is a DXE_DRIVER, so the per-LUN BlockIo handles already\n"
    "  // exist here.\n"
    "  HideUfsLun4 ();\n"
    "\n"
    "  return NULL;\n"
    "}\n"
)

HELPERS = """
//
// Qualcomm UFS LUN 4: firmware-only partitions (logfs/rawdump/...).  Never a
// place Windows or the ESP lives, and home of two volumes that make
// EnhancedFatDxe spin inside BDS ConnectAll right after
// "Installed Fat filesystem" (a 64 MiB BPB inside a 1 MiB partition, and a
// FAT12 volume on 4 KiB sectors).  Dropping the LUN's BlockIo before the first
// ConnectAll keeps PartitionDxe from creating partition children for it, so
// the FAT driver never sees that LUN.  LUN 0 (Android + ESP) is untouched.
//
STATIC EFI_GUID  mUfsLun4Guid    = { 0xD33F1985, 0xF107, 0x4A85, { 0xBE, 0x38, 0x68, 0xDC, 0x7A, 0xD3, 0x2C, 0xEA } };
STATIC EFI_GUID  mBlockIoGuid    = EFI_BLOCK_IO_PROTOCOL_GUID;
STATIC EFI_GUID  mDevicePathGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;

STATIC
BOOLEAN
IsSameGuid (
  IN EFI_GUID  *A,
  IN EFI_GUID  *B
  )
{
  UINT8  *Pa;
  UINT8  *Pb;
  UINTN  Index;

  Pa = (UINT8 *)A;
  Pb = (UINT8 *)B;
  for (Index = 0; Index < sizeof (EFI_GUID); Index++) {
    if (Pa[Index] != Pb[Index]) {
      return FALSE;
    }
  }

  return TRUE;
}

STATIC
VOID
HideUfsLun4 (
  VOID
  )
{
  EFI_STATUS                Status;
  EFI_HANDLE                *Handles;
  UINTN                     HandleCount;
  UINTN                     Index;
  EFI_DEVICE_PATH_PROTOCOL  *DevicePath;
  VENDOR_DEVICE_PATH        *VendorNode;
  EFI_BLOCK_IO_PROTOCOL     *BlockIo;

  Handles = NULL;
  Status  = gBS->LocateHandleBuffer (ByProtocol, &mBlockIoGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR (Status) || (Handles == NULL)) {
    DEBUG ((DEBUG_WARN, "[TB331FC] HideUfsLun4: no BlockIo handle (%r)\\n", Status));
    return;
  }

  DEBUG ((DEBUG_WARN, "[TB331FC] HideUfsLun4: %u BlockIo handles\\n", (UINT32)HandleCount));

  for (Index = 0; Index < HandleCount; Index++) {
    DevicePath = NULL;
    Status     = gBS->HandleProtocol (Handles[Index], &mDevicePathGuid, (VOID **)&DevicePath);
    if (EFI_ERROR (Status) || (DevicePath == NULL)) {
      continue;
    }

    //
    // The UFS per-LUN device path is a bare VenHw(<per-LUN GUID>) node.
    //
    if ((DevicePath->Type != HARDWARE_DEVICE_PATH) || (DevicePath->SubType != HW_VENDOR_DP)) {
      continue;
    }

    VendorNode = (VENDOR_DEVICE_PATH *)DevicePath;
    if (!IsSameGuid (&VendorNode->Guid, &mUfsLun4Guid)) {
      continue;
    }

    BlockIo = NULL;
    Status  = gBS->HandleProtocol (Handles[Index], &mBlockIoGuid, (VOID **)&BlockIo);
    if (EFI_ERROR (Status) || (BlockIo == NULL)) {
      continue;
    }

    Status = gBS->UninstallProtocolInterface (Handles[Index], &mBlockIoGuid, BlockIo);
    DEBUG ((
      DEBUG_WARN,
      "[TB331FC] HideUfsLun4: handle %u BlockIo uninstalled -> %r\\n",
      (UINT32)Index,
      Status
      ));
  }

  gBS->FreePool (Handles);
}
"""


def patch_text(text: str) -> str:
    if "HideUfsLun4" in text:
        return text  # idempotent

    if text.count(INCLUDE_ANCHOR) != 1:
        sys.exit("ANCHOR-1 FAIL: %r appears %d times (expected 1)" % (INCLUDE_ANCHOR.strip(), text.count(INCLUDE_ANCHOR)))
    if text.count(FUNC_ANCHOR) != 1:
        sys.exit("ANCHOR-2 FAIL: DeviceBootManagerBeforeConsole body appears %d times (expected 1)" % text.count(FUNC_ANCHOR))

    text = text.replace(INCLUDE_ANCHOR, INCLUDE_ANCHOR + ADDED_INCLUDES, 1)
    text = text.replace(INCLUDE_ANCHOR + ADDED_INCLUDES, INCLUDE_ANCHOR + ADDED_INCLUDES + HELPERS, 1)
    text = text.replace(FUNC_ANCHOR, FUNC_PATCHED, 1)

    # self verification (count real code, not the DEBUG literal that also
    # mentions the function name)
    assert text.count("STATIC\nVOID\nHideUfsLun4 (\n  VOID\n  )") == 1, "definition missing"
    assert text.count("  HideUfsLun4 ();") == 1, "call missing"
    assert text.count("0xD33F1985") == 1, "LUN4 GUID missing/duplicated"
    assert "EFI_BLOCK_IO_PROTOCOL_GUID" in text and "EFI_DEVICE_PATH_PROTOCOL_GUID" in text
    return text


def load(path: Path):
    """Read without newline translation. The real tree's .c files are CRLF:
    using Path.read_text()/write_text() silently rewrites the WHOLE file to LF,
    which turns a 3-line patch into a 93-line rewrite in every diff/review."""
    raw = path.read_bytes().decode("utf-8")
    eol = "\r\n" if "\r\n" in raw else "\n"
    return raw.replace("\r\n", "\n"), eol


def store(raw: str, eol: str) -> str:
    return raw if eol == "\n" else raw.replace("\n", eol)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default="/root/woa/uefi-tb128fu")
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--check", action="store_true", help="print a unified diff, write nothing (default)")
    g.add_argument("--apply", action="store_true", help="write the file in place")
    args = ap.parse_args()

    path = Path(args.root) / REL
    if not path.is_file():
        sys.exit("target not found: %s" % path)

    lf_text, eol = load(path)
    patched_lf = patch_text(lf_text)
    patched = store(patched_lf, eol)
    original = store(lf_text, eol)

    if patched == original:
        print("already applied: %s (eol=%s)" % (path, "CRLF" if eol == "\r\n" else "LF"))
        return 0

    if args.apply:
        # write bytes so no text-mode translation can touch the line endings
        path.write_bytes(patched.encode("utf-8"))
        print("applied: %s (eol preserved: %s)" % (path, "CRLF" if eol == "\r\n" else "LF"))
        return 0

    sys.stdout.writelines(
        difflib.unified_diff(
            original.splitlines(keepends=True),
            patched.splitlines(keepends=True),
            fromfile="a/" + REL,
            tofile="b/" + REL,
            n=3,
        )
    )
    print("# --check only; nothing written (use --apply)", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
