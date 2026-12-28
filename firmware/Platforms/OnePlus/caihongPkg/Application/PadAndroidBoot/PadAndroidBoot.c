/** @file
  QVANISE (caihong) single-slot Android direct chainloader.

  Loads the stock Android ARM64 Linux kernel (raw Image or Android boot.img v3/v4)
  from the UniXNU FAT volume, disarms any Gunyah watchdog, preserves the intact
  ABL-prepared FDT (with vendor_boot_a + init_boot_a + bootconfig initrd in the
  reserved Kernel aperture), exits UEFI Boot Services, and enters the Linux
  kernel using the standard ARM64 boot protocol.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <PiDxe.h>
#include <Guid/FileInfo.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>

#define ARM64_IMAGE_MAGIC        0x644D5241U  /* "ARM\x64" */
#define ANDROID_KERNEL_MAX_SIZE  SIZE_128MB
#define ANDROID_ALLOC_MAX_ADDR   0xCEFFFFFFULL
#define DEFAULT_ANDROID_PATH     L"\\EFI\\UniXNU\\Payloads\\android\\Image"

#define PAD_WDT_CONTROL          0x86000005U
#define PAD_WDT_STATUS           0x86000006U

// Same handoff log event GUID as PadProbeResetDxe so qvanise-uefi.log can be flushed.
STATIC CONST EFI_GUID  mPadHandoffEventGuid =
  { 0x8b8b01e2, 0xd703, 0x4884, { 0xa4, 0x34, 0x62, 0xa6, 0x52, 0xdb, 0xc1, 0x83 } };

VOID
EFIAPI
AndroidEnter (
  IN UINT64  AblFdt,
  IN UINT64  KernelEntry,
  IN UINT64  KernelBase,
  IN UINT64  KernelSize,
  IN UINT64  FdtBase,
  IN UINT64  FdtSize
  );

STATIC
UINT64
ReadFdtAddress (
  IN CONST VOID  *Data,
  IN INT32       Size
  )
{
  if (Size == 8) {
    return Fdt64ToCpu (ReadUnaligned64 (Data));
  }

  return Fdt32ToCpu (ReadUnaligned32 (Data));
}

STATIC
BOOLEAN
RangesOverlap (
  IN UINT64  StartA,
  IN UINT64  SizeA,
  IN UINT64  StartB,
  IN UINT64  SizeB
  )
{
  if ((SizeA == 0) || (SizeB == 0)) {
    return FALSE;
  }

  return (StartA < StartB + SizeB) && (StartB < StartA + SizeA);
}

STATIC
VOID
DisarmGunyahWatchdog (
  VOID
  )
{
  UINTN  State   = 0;
  UINTN  Control = 2;

  if (((INT32)ArmCallSmc3 (PAD_WDT_STATUS, &State, NULL, NULL) == 0) && ((State & BIT0) != 0)) {
    INT32  Rc = (INT32)ArmCallSmc3 (PAD_WDT_CONTROL, &Control, NULL, NULL);
    DEBUG ((DEBUG_WARN, "QVANISE android: disarmed Gunyah watchdog (was 0x%lx, rc=%d)\n", (UINT64)State, Rc));
  }
}

STATIC
VOID
FlushHandoffLog (
  VOID
  )
{
  EFI_EVENT  Event;

  if (!EFI_ERROR (gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, EfiEventEmptyFunction, NULL, &mPadHandoffEventGuid, &Event))) {
    gBS->SignalEvent (Event);
    gBS->CloseEvent (Event);
  }
}

STATIC
VOID
BuildKernelPath (
  IN  EFI_HANDLE  ImageHandle,
  OUT CHAR16      *OutPath,
  IN  UINTN       OutChars
  )
{
  EFI_LOADED_IMAGE_PROTOCOL  *Loaded;
  CONST CHAR16               *Raw;
  UINTN                      RawChars;
  UINTN                      Start;
  UINTN                      End;
  UINTN                      OutIdx;
  UINTN                      Index;

  StrCpyS (OutPath, OutChars, DEFAULT_ANDROID_PATH);

  if (EFI_ERROR (gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded)) ||
      (Loaded->LoadOptions == NULL) || (Loaded->LoadOptionsSize < sizeof (CHAR16)))
  {
    return;
  }

  Raw      = (CONST CHAR16 *)Loaded->LoadOptions;
  RawChars = Loaded->LoadOptionsSize / sizeof (CHAR16);
  while ((RawChars > 0) && (Raw[RawChars - 1] == L'\0')) {
    RawChars--;
  }

  Start = 0;
  while ((Start < RawChars) && ((Raw[Start] == L' ') || (Raw[Start] == L'\t'))) {
    Start++;
  }

  End = RawChars;
  while ((End > Start) && ((Raw[End - 1] == L' ') || (Raw[End - 1] == L'\t'))) {
    End--;
  }

  if (Start >= End) {
    return;
  }

  OutIdx = 0;
  // Relative paths like "Payloads/android/Image" are relative to \EFI\UniXNU.
  if ((Raw[Start] != L'\\') && (Raw[Start] != L'/')) {
    CONST CHAR16  *Prefix = L"\\EFI\\UniXNU\\";
    while ((*Prefix != L'\0') && (OutIdx + 1 < OutChars)) {
      OutPath[OutIdx++] = *Prefix++;
    }
  }

  for (Index = Start; (Index < End) && (OutIdx + 1 < OutChars); Index++) {
    CHAR16  Ch = Raw[Index];
    OutPath[OutIdx++] = (Ch == L'/') ? L'\\' : Ch;
  }

  OutPath[OutIdx] = L'\0';
}

STATIC
EFI_STATUS
ReadFileFromRoot (
  IN  EFI_FILE_PROTOCOL  *Root,
  IN  CONST CHAR16       *Path,
  OUT VOID               **Data,
  OUT UINTN              *Size
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *File;
  EFI_FILE_INFO      *Info;
  UINTN              InfoSize;
  UINTN              Actual;

  *Data = NULL;
  *Size = 0;

  Status = Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Info     = NULL;
  InfoSize = 0;
  Status   = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    goto Done;
  }

  Info = AllocatePool (InfoSize);
  if (Info == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Done;
  }

  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (EFI_ERROR (Status)) {
    goto Done;
  }

  if (((Info->Attribute & EFI_FILE_DIRECTORY) != 0) || (Info->FileSize < 64) || (Info->FileSize > ANDROID_KERNEL_MAX_SIZE)) {
    Status = EFI_BAD_BUFFER_SIZE;
    goto Done;
  }

  *Size = (UINTN)Info->FileSize;
  *Data = AllocatePool (*Size);
  if (*Data == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Done;
  }

  Actual = *Size;
  Status = File->Read (File, &Actual, *Data);
  if (!EFI_ERROR (Status) && (Actual != *Size)) {
    Status = EFI_DEVICE_ERROR;
  }

Done:
  if (Info != NULL) {
    FreePool (Info);
  }

  File->Close (File);
  if (EFI_ERROR (Status) && (*Data != NULL)) {
    FreePool (*Data);
    *Data = NULL;
    *Size = 0;
  }

  return Status;
}

STATIC
EFI_STATUS
LoadKernelFromAnyVolume (
  IN  CONST CHAR16  *Path,
  OUT VOID          **Data,
  OUT UINTN         *Size
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            Pass;
  UINTN                            Index;

  *Data = NULL;
  *Size = 0;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  // Pass 0: prefer the volume containing \EFI\UniXNU\unixnu.toml; Pass 1: any FAT volume.
  for (Pass = 0; Pass < 2; Pass++) {
    for (Index = 0; Index < Count; Index++) {
      EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
      EFI_FILE_PROTOCOL                *Root;
      EFI_FILE_PROTOCOL                *Marker;

      if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
        continue;
      }

      if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
        continue;
      }

      if (Pass == 0) {
        if (EFI_ERROR (Root->Open (Root, &Marker, L"\\EFI\\UniXNU\\unixnu.toml", EFI_FILE_MODE_READ, 0))) {
          Root->Close (Root);
          continue;
        }

        Marker->Close (Marker);
      }

      Status = ReadFileFromRoot (Root, Path, Data, Size);
      Root->Close (Root);
      if (!EFI_ERROR (Status)) {
        FreePool (Handles);
        return EFI_SUCCESS;
      }
    }
  }

  FreePool (Handles);
  return EFI_NOT_FOUND;
}

EFI_STATUS
EFIAPI
PadAndroidBootEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS            Status;
  EFI_HOB_GUID_TYPE     *Hob;
  UINT64                AblFdt;
  UINT64                FdtSize;
  INT32                 Chosen;
  CONST VOID            *StartProp;
  CONST VOID            *EndProp;
  INT32                 StartSize;
  INT32                 EndSize;
  UINT64                InitrdStart;
  UINT64                InitrdEnd;
  CHAR16                KernelPath[256];
  VOID                  *FileData;
  UINTN                 FileSize;
  CONST UINT8           *KernelSrc;
  UINTN                 KernelFileSize;
  UINT64                TextOffset;
  UINT64                ImageSize;
  UINT64                Flags;
  UINT32                Magic;
  UINTN                 AllocBytes;
  UINTN                 AllocPages;
  EFI_PHYSICAL_ADDRESS  RawBase;
  UINT64                KernelBase;
  UINTN                 MapSize;
  UINTN                 MapKey;
  UINTN                 DescSize;
  UINT32                DescVersion;
  EFI_MEMORY_DESCRIPTOR *MemoryMap;
  UINTN                 Attempt;

  (VOID)SystemTable;

  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  BuildKernelPath (ImageHandle, KernelPath, ARRAY_SIZE (KernelPath));
  DEBUG ((DEBUG_WARN, "QVANISE android: starting direct Android boot (%s)\n", KernelPath));

  // 1. Validate ABL-provided FDT preserved by Silicium Sec.c.
  Hob = GetFirstGuidHob (&gSiliciumEntryArgHobGuid);
  if ((Hob == NULL) || (GET_GUID_HOB_DATA_SIZE (Hob) < sizeof (UINT64))) {
    DEBUG ((DEBUG_ERROR, "QVANISE android: missing ABL FDT HOB\n"));
    return EFI_NOT_FOUND;
  }

  AblFdt = ReadUnaligned64 (GET_GUID_HOB_DATA (Hob));
  if ((AblFdt == 0) || ((AblFdt & 7ULL) != 0) || (FdtCheckHeader ((CONST VOID *)(UINTN)AblFdt) != 0)) {
    DEBUG ((DEBUG_ERROR, "QVANISE android: invalid ABL FDT at 0x%lx\n", AblFdt));
    return EFI_COMPROMISED_DATA;
  }

  FdtSize     = FdtTotalSize ((CONST VOID *)(UINTN)AblFdt);
  InitrdStart = 0;
  InitrdEnd   = 0;
  Chosen      = FdtPathOffset ((CONST VOID *)(UINTN)AblFdt, "/chosen");
  if (Chosen >= 0) {
    StartProp = FdtGetProp ((CONST VOID *)(UINTN)AblFdt, Chosen, "linux,initrd-start", &StartSize);
    EndProp   = FdtGetProp ((CONST VOID *)(UINTN)AblFdt, Chosen, "linux,initrd-end", &EndSize);
    if ((StartProp != NULL) && (EndProp != NULL) &&
        ((StartSize == 4) || (StartSize == 8)) && ((EndSize == 4) || (EndSize == 8)))
    {
      InitrdStart = ReadFdtAddress (StartProp, StartSize);
      InitrdEnd   = ReadFdtAddress (EndProp, EndSize);
    }
  }

  DEBUG ((DEBUG_WARN, "QVANISE android: ABL FDT=0x%lx size=0x%lx initrd=0x%lx..0x%lx\n",
          AblFdt, FdtSize, InitrdStart, InitrdEnd));

  // 2. Load the stock Android ARM64 Linux kernel Image from sda15 FAT32.
  FileData = NULL;
  FileSize = 0;
  Status   = LoadKernelFromAnyVolume (KernelPath, &FileData, &FileSize);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "QVANISE android: failed to load %s: %r\n", KernelPath, Status));
    return Status;
  }

  KernelSrc      = (CONST UINT8 *)FileData;
  KernelFileSize = FileSize;

  // Also accept a raw Android v3/v4 boot.img if provided.
  if ((FileSize > 4096 + 64) && (CompareMem (KernelSrc, "ANDROID!", 8) == 0)) {
    UINT32  HdrVer = ReadUnaligned32 ((CONST UINT32 *)(KernelSrc + 40));
    UINT32  KSize  = ReadUnaligned32 ((CONST UINT32 *)(KernelSrc + 8));
    if (((HdrVer == 3) || (HdrVer == 4)) && (KSize >= 64) && ((UINTN)KSize <= FileSize - 4096)) {
      KernelSrc      += 4096;
      KernelFileSize  = KSize;
      DEBUG ((DEBUG_WARN, "QVANISE android: unwrapped boot.img v%u kernel (%u bytes)\n", HdrVer, KSize));
    }
  }

  if (KernelFileSize < 64) {
    FreePool (FileData);
    return EFI_LOAD_ERROR;
  }

  Magic      = ReadUnaligned32 ((CONST UINT32 *)(KernelSrc + 0x38));
  TextOffset = ReadUnaligned64 ((CONST UINT64 *)(KernelSrc + 0x08));
  ImageSize  = ReadUnaligned64 ((CONST UINT64 *)(KernelSrc + 0x10));
  Flags      = ReadUnaligned64 ((CONST UINT64 *)(KernelSrc + 0x18));
  if (Magic != ARM64_IMAGE_MAGIC) {
    DEBUG ((DEBUG_ERROR, "QVANISE android: bad ARM64 Image magic 0x%08x\n", Magic));
    FreePool (FileData);
    return EFI_UNSUPPORTED;
  }

  if (ImageSize < KernelFileSize) {
    ImageSize = KernelFileSize;
  }

  if (((TextOffset & 0xFFFULL) != 0) || (TextOffset > SIZE_16MB) || (ImageSize > ANDROID_KERNEL_MAX_SIZE)) {
    DEBUG ((DEBUG_ERROR, "QVANISE android: invalid kernel header text_offset=0x%lx image_size=0x%lx\n",
            TextOffset, ImageSize));
    FreePool (FileData);
    return EFI_LOAD_ERROR;
  }

  // 3. Allocate a 2 MiB-aligned 32-bit physical buffer below 0xCEFFFFFF (DXE_Heap),
  //    strictly outside the reserved Kernel aperture (0xA8000000..0xB7FFFFFF) where
  //    ABL FDT and initrd reside.
  AllocBytes = ALIGN_VALUE ((UINTN)(TextOffset + ImageSize), SIZE_2MB) + SIZE_2MB;
  AllocPages = EFI_SIZE_TO_PAGES (AllocBytes);
  RawBase    = ANDROID_ALLOC_MAX_ADDR;
  Status     = gBS->AllocatePages (AllocateMaxAddress, EfiLoaderData, AllocPages, &RawBase);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "QVANISE android: AllocatePages (%u pages) failed: %r\n", (UINT32)AllocPages, Status));
    FreePool (FileData);
    return Status;
  }

  KernelBase = ALIGN_VALUE ((UINT64)RawBase, (UINT64)SIZE_2MB) + TextOffset;
  if (RangesOverlap (KernelBase, ImageSize, AblFdt, FdtSize) ||
      ((InitrdEnd > InitrdStart) && RangesOverlap (KernelBase, ImageSize, InitrdStart, InitrdEnd - InitrdStart)))
  {
    DEBUG ((DEBUG_ERROR, "QVANISE android: kernel placement 0x%lx+0x%lx overlaps FDT/initrd\n", KernelBase, ImageSize));
    gBS->FreePages (RawBase, AllocPages);
    FreePool (FileData);
    return EFI_OUT_OF_RESOURCES;
  }

  CopyMem ((VOID *)(UINTN)KernelBase, KernelSrc, KernelFileSize);
  if (ImageSize > KernelFileSize) {
    ZeroMem ((VOID *)(UINTN)(KernelBase + KernelFileSize), (UINTN)(ImageSize - KernelFileSize));
  }

  FreePool (FileData);
  FileData = NULL;

  DEBUG ((DEBUG_WARN, "QVANISE android: kernel ready pa=0x%lx file=0x%lx image=0x%lx flags=0x%lx\n",
          KernelBase, (UINT64)KernelFileSize, ImageSize, Flags));

  // 4. Disarm Gunyah WDT (Android manages its own watchdogs) and flush UEFI log.
  DisarmGunyahWatchdog ();
  FlushHandoffLog ();

  // 5. Exit Boot Services and jump directly to ARM64 Linux Image entry.
  MemoryMap = NULL;
  MapSize   = 0;
  for (Attempt = 0; Attempt < 3; Attempt++) {
    Status = gBS->GetMemoryMap (&MapSize, MemoryMap, &MapKey, &DescSize, &DescVersion);
    if (Status == EFI_BUFFER_TOO_SMALL) {
      if (MemoryMap != NULL) {
        FreePool (MemoryMap);
      }

      MapSize  += 4 * DescSize + EFI_PAGE_SIZE;
      MemoryMap = AllocatePool (MapSize);
      if (MemoryMap == NULL) {
        gBS->FreePages (RawBase, AllocPages);
        return EFI_OUT_OF_RESOURCES;
      }

      Status = gBS->GetMemoryMap (&MapSize, MemoryMap, &MapKey, &DescSize, &DescVersion);
    }

    if (EFI_ERROR (Status)) {
      break;
    }

    Status = gBS->ExitBootServices (ImageHandle, MapKey);
    if (!EFI_ERROR (Status)) {
      AndroidEnter (AblFdt, KernelBase, KernelBase, ImageSize, AblFdt, FdtSize);
      CpuDeadLoop ();
    }
  }

  if (MemoryMap != NULL) {
    FreePool (MemoryMap);
  }

  gBS->FreePages (RawBase, AllocPages);
  DEBUG ((DEBUG_ERROR, "QVANISE android: ExitBootServices failed: %r\n", Status));
  return Status;
}
