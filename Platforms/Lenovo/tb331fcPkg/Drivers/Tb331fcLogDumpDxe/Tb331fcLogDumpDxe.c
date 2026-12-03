/** @file
  Tb331fcLogDumpDxe -- write the in-memory UEFI debug log to \UEFILOG.TXT on
  every readable FAT volume, so it can be pulled from the device afterwards.

  The log itself is filled by FrameBufferSerialPortLib, which mirrors every byte
  it draws on screen into the reserved "Log Buffer" region at 0x5CFF0000
  (32 KiB, inside the mapped "Display Reserved" window).

  Timing measured on hardware (2026-12-02):
    gEfiEventReadyToBootGuid fires BEFORE BdsDxe connects the UFS stack, so at
    that moment self LocateHandleBuffer(ByProtocol, SimpleFileSystem) returns
    EFI_NOT_FOUND -- "Installed Fat filesystem on ..." only appears later, while
    BdsDxe processes the boot option.  Therefore three triggers are armed:

      1. ReadyToBoot  : connect the whole device tree, then try once.
      2. ProtocolNotify(SimpleFileSystem) : try the instant a volume appears.
      3. 1 s periodic timer             : retry until the dump lands, then stop.

    Whichever fires first wins; the others become no-ops (mDumped).
**/

#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/DebugLib.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/BlockIo.h>
#include <Guid/FileInfo.h>
#include <Guid/EventGroup.h>

//
// Lives inside the already-mapped "Display Reserved" window (0x5C000000, 16 MiB).
// The visible framebuffer only uses 1200*2000*4 = 9.6 MiB, so this 32 KiB tail
// is free padding and is guaranteed to be mapped from the earliest phase.
//
// NOTE: MemoryMapLib also declares a "Log Buffer" region at 0x5FFF7000, but that
// entry is not the one FrameBufferSerialPortLib writes to.  The writer uses
// 0x5CFF0000 and so does this reader -- keep the two in sync.
//
#define LOG_BUF_BASE  0x5CFF0000ULL
#define LOG_BUF_SIZE  0x8000U
#define LOG_MAGIC     0x474C4254U   /* "TBLG" */

#define RETRY_PERIOD_100NS  (10000000ULL)   /* 1 second */

//
// Auto-return-to-fastboot.  SWITCHED OFF on 2026-12-02 after measuring that it
// cannot work while the boot hangs where it does today: the host stops
// processing events right after MsBootPolicy.efi is loaded / the first FAT
// volume appears.  The 1 s retry timer never ticked a second time either -- the
// dumped log ends exactly at "Installed Fat filesystem on ..." -- so no
// timer-driven reset can ever run.  The code is kept behind this switch for the
// day the hang itself is fixed.
//
// For the record, a plain ResetSystem() would not help anyway: PSCI
// SYSTEM_RESET carries no reason on this platform, so the machine would just
// restart boot_b and land in this firmware again.  Entering fastboot needs the
// Android BCB ("bootloader control block") in the misc GPT partition: writing
// "bootonce-bootloader" into its command[] field makes ABL enter fastboot on
// the next boot and clear the field itself.  That path remains untested.
//
#define ENABLE_AUTO_FASTBOOT     0

#define BCB_COMMAND_LEN          32
#define AUTO_FASTBOOT_SECONDS    45
#define FASTBOOT_BCB_COMMAND     "bootonce-bootloader"

typedef struct {
  UINT32 Magic;
  UINT32 WriteOff;
  UINT32 Total;
  UINT32 Lost;
  UINT8  Data[LOG_BUF_SIZE - 16];
} TB331FC_LOG_BUFFER;

STATIC CONST CHAR16  mLogPath[]  = L"\\UEFILOG.TXT";
STATIC CONST CHAR16  mBootPath[] = L"\\EFI\\BOOT\\BOOTAA64.EFI";

STATIC EFI_EVENT  mFsNotifyEvent = NULL;
STATIC VOID      *mFsRegistration = NULL;
STATIC EFI_EVENT  mRetryTimer     = NULL;
STATIC BOOLEAN    mDumped         = FALSE;
STATIC UINTN      mLastOutLen     = 0;

#if ENABLE_AUTO_FASTBOOT
STATIC BOOLEAN    mAutoFbArmed    = FALSE;   /* reset armed at ReadyToBoot  */
STATIC BOOLEAN    mAutoFbDone     = FALSE;   /* reset already performed     */
STATIC BOOLEAN    mAutoFbBlocked  = FALSE;   /* ABL ignored BCB last boot   */
STATIC UINTN      mTickSeconds    = 0;

/**
  Locate the Block I/O of the GPT partition whose name is exactly "misc".
**/
STATIC
EFI_STATUS
FindMiscBlockIo (
  OUT EFI_BLOCK_IO_PROTOCOL  **BlockIo
  )
{
  EFI_STATUS                   Status;
  EFI_HANDLE                  *Handles;
  UINTN                        HandleCount;
  UINTN                        Index;
  EFI_PARTITION_INFO_PROTOCOL *PartInfo;

  *BlockIo = NULL;

  Handles     = NULL;
  HandleCount = 0;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid,
                                    NULL, &HandleCount, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (Index = 0; Index < HandleCount; Index++) {
    PartInfo = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index],
                                        &gEfiPartitionInfoProtocolGuid,
                                        (VOID **)&PartInfo)) || (PartInfo == NULL)) {
      continue;
    }
    if (PartInfo->Type != PARTITION_TYPE_GPT) {
      continue;
    }
    if (StrCmp (PartInfo->Info.Gpt.PartitionName, L"misc") != 0) {
      continue;
    }
    if (!EFI_ERROR (gBS->HandleProtocol (Handles[Index],
                                         &gEfiBlockIoProtocolGuid,
                                         (VOID **)BlockIo)) && (*BlockIo != NULL)) {
      FreePool (Handles);
      return EFI_SUCCESS;
    }
  }

  FreePool (Handles);
  return EFI_NOT_FOUND;
}

/**
  Read BCB command[] into Cmd (BCB_COMMAND_LEN bytes, always NUL terminated).
**/
STATIC
EFI_STATUS
ReadBcbCommand (
  OUT CHAR8  *Cmd
  )
{
  EFI_STATUS             Status;
  EFI_BLOCK_IO_PROTOCOL *BlockIo;
  UINTN                  BlockSize;
  UINT8                 *Buf;

  Cmd[0] = '\0';
  Status = FindMiscBlockIo (&BlockIo);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  BlockSize = BlockIo->Media->BlockSize;
  if ((BlockSize == 0) || (BlockSize > 64 * 1024)) {
    return EFI_DEVICE_ERROR;
  }

  Buf = AllocatePool (BlockSize);
  if (Buf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  Status = BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, 0, BlockSize, Buf);
  if (!EFI_ERROR (Status)) {
    CopyMem (Cmd, Buf, BCB_COMMAND_LEN - 1);
    Cmd[BCB_COMMAND_LEN - 1] = '\0';
  }
  FreePool (Buf);
  return Status;
}

/**
  Write "bootonce-bootloader" into the BCB command[] field and flush it.

  Only the first block of misc is touched, and within it only command[0..31];
  the Android slot metadata living at offset 2048 is preserved byte for byte.
**/
STATIC
EFI_STATUS
WriteBcbCommand (
  IN CONST CHAR8  *Cmd   OPTIONAL   /* NULL or "" clears the field */
  )
{
  EFI_STATUS             Status;
  EFI_BLOCK_IO_PROTOCOL *BlockIo;
  UINTN                  BlockSize;
  UINT8                 *Buf;

  Status = FindMiscBlockIo (&BlockIo);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  BlockSize = BlockIo->Media->BlockSize;
  if ((BlockSize == 0) || (BlockSize > 64 * 1024)) {
    return EFI_DEVICE_ERROR;
  }

  Buf = AllocatePool (BlockSize);
  if (Buf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, 0, BlockSize, Buf);
  if (EFI_ERROR (Status)) {
    FreePool (Buf);
    return Status;
  }

  ZeroMem (Buf, BCB_COMMAND_LEN);
  if ((Cmd != NULL) && (Cmd[0] != '\0')) {
    AsciiStrCpyS ((CHAR8 *)Buf, BCB_COMMAND_LEN, Cmd);
  }

  Status = BlockIo->WriteBlocks (BlockIo, BlockIo->Media->MediaId, 0, BlockSize, Buf);
  if (!EFI_ERROR (Status)) {
    BlockIo->FlushBlocks (BlockIo);
  }
  FreePool (Buf);
  return Status;
}

STATIC
EFI_STATUS
WriteBcbFastbootCommand (
  VOID
  )
{
  return WriteBcbCommand (FASTBOOT_BCB_COMMAND);
}

STATIC
EFI_STATUS
WriteBcbClearCommand (
  VOID
  )
{
  return WriteBcbCommand (NULL);
}
#endif /* ENABLE_AUTO_FASTBOOT */

STATIC
EFI_STATUS
WriteFileOnVolume (
  IN EFI_FILE_PROTOCOL  *Root,
  IN CONST CHAR16       *Path,
  IN VOID               *Data,
  IN UINTN               Size
  )
{
  EFI_STATUS        Status;
  EFI_FILE_PROTOCOL *File;
  UINT8             InfoBuf[sizeof (EFI_FILE_INFO) + 64];
  EFI_FILE_INFO    *Info;
  UINTN             InfoSize;

  File = NULL;
  Status = Root->Open (Root, &File, (CHAR16 *)Path,
                       EFI_FILE_MODE_CREATE | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status) || (File == NULL)) {
    return Status;
  }

  //
  // Truncate an existing file: Open() does not, so a previous longer log would
  // leave a stale tail that makes the new log look corrupt.
  //
  // EFI_FILE_INFO is a variable-length structure: Size must be exactly
  // sizeof(EFI_FILE_INFO) + the FileName[] in characters (NUL included), and
  // FileName must be at least an empty string.  Passing a zeroed struct whose
  // Size covers a stale stack buffer makes the FAT driver reject it with
  // EFI_INVALID_PARAMETER, which is what we saw on hardware.
  //
  Info       = (EFI_FILE_INFO *)InfoBuf;
  InfoSize   = sizeof (EFI_FILE_INFO) + sizeof (CHAR16);
  ZeroMem (Info, InfoSize);
  Info->Size     = InfoSize;
  Info->FileSize = 0;
  Status = File->SetInfo (File, &gEfiFileInfoGuid, InfoSize, Info);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "LogDump: truncate %r (continuing)\n", Status));
  }

  if (Size != 0) {
    Status = File->Write (File, &Size, Data);
  }
  File->Flush (File);
  File->Close (File);
  return Status;
}

STATIC
BOOLEAN
VolumeHasBootFile (
  IN EFI_FILE_PROTOCOL  *Root
  )
{
  EFI_STATUS        Status;
  EFI_FILE_PROTOCOL *File;

  File = NULL;
  Status = Root->Open (Root, &File, (CHAR16 *)mBootPath, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status) || (File == NULL)) {
    return FALSE;
  }
  File->Close (File);
  return TRUE;
}

/**
  Summarise the UEFI memory map into a few text lines appended to the log.

  This answers the open question from the project notes: whether the firmware
  really hands Windows only ~69 MiB of EfiConventionalMemory, while the Android
  /proc/iomem shows ~403 MiB of System RAM in the same window.
**/
STATIC
UINTN
AppendMemoryMapSummary (
  IN  UINT8  *Out,
  IN  UINTN   Offset,
  IN  UINTN   Capacity
  )
{
  EFI_STATUS             Status;
  UINT8                 *Map;
  UINTN                  MapSize;
  UINTN                  MapKey;
  UINTN                  DescSize;
  UINT32                 DescVer;
  UINTN                  Index;
  EFI_MEMORY_DESCRIPTOR *Desc;
  UINT64                 ConvTotal;
  UINT64                 Largest;
  UINT64                 LargestBase;
  UINTN                  ConvCount;
  UINTN                  Written;

  MapSize = 64 * 1024;
  Map     = AllocatePool (MapSize);
  if (Map == NULL) {
    return Offset;
  }

  Retry:
  Status = gBS->GetMemoryMap (&MapSize, (EFI_MEMORY_DESCRIPTOR *)Map,
                              &MapKey, &DescSize, &DescVer);
  if (Status == EFI_BUFFER_TOO_SMALL) {
    FreePool (Map);
    MapSize += 64 * 1024;
    Map = AllocatePool (MapSize);
    if (Map == NULL) {
      return Offset;
    }
    goto Retry;
  }
  if (EFI_ERROR (Status)) {
    FreePool (Map);
    return Offset;
  }

  ConvTotal  = 0;
  Largest    = 0;
  LargestBase = 0;
  ConvCount  = 0;

  Desc = (EFI_MEMORY_DESCRIPTOR *)Map;
  for (Index = 0; Index < MapSize / DescSize; Index++) {
    if (Desc->Type == EfiConventionalMemory) {
      UINT64 Pages = (UINT64)Desc->NumberOfPages;
      UINT64 Bytes = Pages * 4096ULL;

      ConvTotal += Bytes;
      ConvCount++;
      if (Bytes > Largest) {
        Largest     = Bytes;
        LargestBase = Desc->PhysicalStart;
      }
    }
    Desc = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Desc + DescSize);
  }

  Written = AsciiSPrint ((CHAR8 *)Out + Offset, Capacity - Offset,
                         "MEMMAP: descriptors=%u conventional_blocks=%u "
                         "conv_total_kb=%u conv_max_kb=%u conv_max_at=0x%lx "
                         "desc_size=%u\r\n",
                         (UINT32)(MapSize / DescSize), (UINT32)ConvCount,
                         (UINT32)(ConvTotal / 1024), (UINT32)(Largest / 1024),
                         LargestBase, (UINT32)DescSize);

  //
  // Same summary on screen.  DEBUG_WARN is the lowest level this firmware
  // actually prints (DEBUG_INFO is compiled out), and getting this number
  // without a trip through Android saves a whole boot cycle.
  //
  DEBUG ((DEBUG_WARN,
          "MEMMAP: conv_blocks=%u conv_total_kb=%u conv_max_kb=%u at=0x%lx\n",
          (UINT32)ConvCount, (UINT32)(ConvTotal / 1024),
          (UINT32)(Largest / 1024), LargestBase));

  //
  // Detail: the first few conventional blocks, largest first would need a sort;
  // listing in address order is enough to compare against /proc/iomem.
  //
  Desc = (EFI_MEMORY_DESCRIPTOR *)Map;
  for (Index = 0; (Index < MapSize / DescSize) && (Offset + Written + 96 < Capacity); Index++) {
    if (Desc->Type == EfiConventionalMemory) {
      Written += AsciiSPrint ((CHAR8 *)Out + Offset + Written, Capacity - Offset - Written,
                              "MEMMAP:   conv 0x%lx + 0x%lx (%u KiB)\r\n",
                              Desc->PhysicalStart,
                              (UINT64)Desc->NumberOfPages * 4096ULL,
                              (UINT32)((UINT64)Desc->NumberOfPages * 4096ULL / 1024));
      DEBUG ((DEBUG_WARN, "MEMMAP:  conv 0x%lx + %u KiB\n",
              Desc->PhysicalStart,
              (UINT32)((UINT64)Desc->NumberOfPages * 4096ULL / 1024)));
    }
    Desc = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Desc + DescSize);
  }

  FreePool (Map);
  return Offset + Written;
}

STATIC
EFI_STATUS
BuildLogImage (
  OUT UINT8  **OutBuffer,
  OUT UINTN   *OutLength
  )
{
  TB331FC_LOG_BUFFER  *Log;
  UINTN                CopyLen;
  UINTN                TotalLen;
  UINT8               *Out;

  Log = (TB331FC_LOG_BUFFER *)(UINTN)LOG_BUF_BASE;
  if (Log->Magic != LOG_MAGIC) {
    DEBUG ((DEBUG_WARN, "LogDump: no log buffer magic (0x%08x)\n", Log->Magic));
    return EFI_NOT_FOUND;
  }

  CopyLen = Log->WriteOff;
  if (CopyLen > sizeof (Log->Data)) {
    CopyLen = sizeof (Log->Data);
  }

  Out = AllocatePool (CopyLen + 4096);
  if (Out == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  /* header line: "TB331FC-UEFILOG total=<n> dumped=<n> lost=<n>\r\n" */
  TotalLen = AsciiSPrint ((CHAR8 *)Out, 128,
                          "TB331FC-UEFILOG total=%u dumped=%u lost=%u\r\n",
                          Log->Total, (UINT32)CopyLen, Log->Lost);
  CopyMem (Out + TotalLen, Log->Data, CopyLen);
  TotalLen += CopyLen;

  TotalLen = AppendMemoryMapSummary (Out, TotalLen, CopyLen + 4096);

  *OutBuffer = Out;
  *OutLength = TotalLen;
  return EFI_SUCCESS;
}

/**
  Write the log onto every FAT volume that opens.  Deliberately NOT gated on
  \EFI\BOOT\BOOTAA64.EFI: the volume BdsDxe enumerates first is not necessarily
  the one we want, and skipping it silently was losing the dump.
**/
STATIC
BOOLEAN
TryDumpLog (
  VOID
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE *Handles;
  UINTN       HandleCount;
  UINTN       Index;
  UINT8      *Out;
  UINTN       OutLen;
  BOOLEAN     Wrote;

  if (EFI_ERROR (BuildLogImage (&Out, &OutLen))) {
    return FALSE;
  }
  //
  // Nothing new since the last successful write: skip the FAT traffic.
  //
  if (mDumped && (OutLen == mLastOutLen)) {
    FreePool (Out);
    return TRUE;
  }

  Handles     = NULL;
  HandleCount = 0;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid,
                                    NULL, &HandleCount, &Handles);
  if (EFI_ERROR (Status) || (HandleCount == 0)) {
    DEBUG ((DEBUG_WARN, "LogDump: no SimpleFileSystem yet (%r)\n", Status));
    FreePool (Out);
    return FALSE;
  }

  Wrote = FALSE;
  for (Index = 0; Index < HandleCount; Index++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
    EFI_FILE_PROTOCOL               *Root;
    EFI_STATUS                       WriteStatus;

    Fs = NULL;
    Status = gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
    if (EFI_ERROR (Status) || (Fs == NULL)) {
      continue;
    }
    Root = NULL;
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root)) || (Root == NULL)) {
      continue;
    }

    DEBUG ((DEBUG_INFO, "LogDump: vol[%d] bootfile=%d\n",
            (UINT32)Index, (UINT32)VolumeHasBootFile (Root)));

    WriteStatus = WriteFileOnVolume (Root, mLogPath, Out, OutLen);
    DEBUG ((DEBUG_INFO, "LogDump: vol[%d] write -> %r\n", (UINT32)Index, WriteStatus));
    Root->Close (Root);

    if (!EFI_ERROR (WriteStatus)) {
      Wrote = TRUE;
      break;
    }
  }

  FreePool (Handles);
  FreePool (Out);
  if (Wrote) {
    mDumped     = TRUE;
    mLastOutLen = OutLen;
  }
  return Wrote;
}

STATIC
VOID
EFIAPI
OnFsNotify (
  IN EFI_EVENT  Event,
  IN VOID      *Context
  )
{
  DEBUG ((DEBUG_INFO, "LogDump: FS notify fired (dumped=%d)\n", (UINT32)mDumped));
  TryDumpLog ();
}

STATIC
VOID
EFIAPI
OnTimer (
  IN EFI_EVENT  Event,
  IN VOID      *Context
  )
{
  EFI_STATUS  Status;

  //
  // Keep refreshing the file until the machine leaves Boot Services: the boot
  // of Windows keeps appending to the console, and we want the tail of it.
  //
  TryDumpLog ();

#if ENABLE_AUTO_FASTBOOT
  if (mAutoFbArmed && !mAutoFbDone) {
    mTickSeconds++;
    if (mTickSeconds >= AUTO_FASTBOOT_SECONDS) {
      mAutoFbDone = TRUE;
      DEBUG ((DEBUG_INFO, "LogDump: %u s elapsed, returning to fastboot via BCB\n",
              (UINT32)mTickSeconds));
      Status = WriteBcbFastbootCommand ();
      DEBUG ((DEBUG_INFO, "LogDump: BCB write -> %r\n", Status));
      if (!EFI_ERROR (Status)) {
        //
        // Flush the log one last time so the file holds the reason for the reset.
        //
        TryDumpLog ();
        gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
      } else {
        DEBUG ((DEBUG_WARN, "LogDump: BCB write failed, staying in firmware\n"));
      }
    }
  }
#else
  (VOID)Status;
#endif
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID      *Context
  )
{
  DEBUG ((DEBUG_INFO, "LogDump: ReadyToBoot enter\n"));
  TryDumpLog ();

  //
  // Do NOT call ConnectController() over the whole handle database here: BdsDxe
  // owns that sequencing, and forcing a recursive connect from a ReadyToBoot
  // notification was measured to hang the machine right after the FAT volumes
  // appear.  Just arm the retry timer; BDS installs the volumes moments from now.
  //
  if (mRetryTimer != NULL) {
    gBS->SetTimer (mRetryTimer, TimerPeriodic, RETRY_PERIOD_100NS);
    DEBUG ((DEBUG_INFO, "LogDump: retry timer armed\n"));
  }

  //
  // Arm the auto-return-to-fastboot, unless a previous attempt proved that ABL
  // ignores the BCB command on this device.
  //
#if ENABLE_AUTO_FASTBOOT
  if (!mAutoFbArmed && !mAutoFbBlocked) {
    mAutoFbArmed  = TRUE;
    mTickSeconds  = 0;
    DEBUG ((DEBUG_INFO, "LogDump: auto-fastboot armed (%u s)\n", (UINT32)AUTO_FASTBOOT_SECONDS));
  }
#endif
}

EFI_STATUS
EFIAPI
Tb331fcLogDumpEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Event;
#if ENABLE_AUTO_FASTBOOT
  CHAR8       BcbCmd[BCB_COMMAND_LEN];

  //
  // Bootloop guard: if "bootonce-bootloader" is still sitting in the BCB, the
  // previous reset was NOT honoured by ABL, so do not try again this boot.
  //
  BcbCmd[0] = '\0';
  if (!EFI_ERROR (ReadBcbCommand (BcbCmd)) &&
      (AsciiStrnCmp (BcbCmd, FASTBOOT_BCB_COMMAND, AsciiStrLen (FASTBOOT_BCB_COMMAND)) == 0)) {
    mAutoFbBlocked = TRUE;
    DEBUG ((DEBUG_WARN, "LogDump: BCB still holds '%a' -> ABL ignored it, auto-fastboot disabled\n",
            BcbCmd));
    //
    // Clear it so it cannot affect the next real boot.
    //
    if (EFI_ERROR (WriteBcbClearCommand ())) {
      DEBUG ((DEBUG_WARN, "LogDump: could not clear stale BCB command\n"));
    }
  }
#endif

  //
  // Trigger 3: periodic retry, created up front but left disarmed until
  // ReadyToBoot, so we never poll the device tree during normal DXE dispatch.
  //
  mRetryTimer = NULL;
  Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK,
                             OnTimer, NULL, &mRetryTimer);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "LogDump: retry timer CreateEvent %r\n", Status));
    mRetryTimer = NULL;
  }

  //
  // Trigger 2: fires the moment a SimpleFileSystem instance is installed,
  // which is when BDS connects the UFS/FAT stack.
  //
  mFsNotifyEvent = NULL;
  Status = gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnFsNotify, NULL, &mFsNotifyEvent);
  if (!EFI_ERROR (Status)) {
    Status = gBS->RegisterProtocolNotify (&gEfiSimpleFileSystemProtocolGuid,
                                          mFsNotifyEvent, &mFsRegistration);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_WARN, "LogDump: RegisterProtocolNotify %r\n", Status));
    }
  } else {
    DEBUG ((DEBUG_WARN, "LogDump: FS notify CreateEvent %r\n", Status));
    mFsNotifyEvent = NULL;
  }

  //
  // Trigger 1: ReadyToBoot.
  //
  Event  = NULL;
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK,
                               OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &Event);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "LogDump: CreateEventEx %r\n", Status));
    return Status;
  }

  DEBUG ((DEBUG_INFO, "LogDump: armed ReadyToBoot + FS notify + retry timer\n"));
  return EFI_SUCCESS;
}
