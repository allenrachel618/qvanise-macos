##
#  Copyright (c) 2011 - 2022, ARM Limited. All rights reserved.
#  Copyright (c) 2014, Linaro Limited. All rights reserved.
#  Copyright (c) 2015 - 2020, Intel Corporation. All rights reserved.
#  Copyright (c) 2018, Bingxing Wang. All rights reserved.
#  Copyright (c) Microsoft Corporation.
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##
#
#  nubia Pad Pro (NT01 / PQ83P02 / qvanise), Qualcomm SM8650 "Lanai".
#
#  Derived from Platforms/ZTE/nx729jPkg and nx769jPkg (same ZTE/nubia vendor tree
#  and Mu-Silicium LanaiPkg SoC package) with unique GUIDs, nubia Pad Pro SMBIOS
#  identity, tablet display dimensions (confirm orientation via card0-DSI-1 on the
#  target unit before first boot), and the full UniXNU + DarwinBoot boot chain.
##

[Defines]
  PLATFORM_NAME                  = nt01
  PLATFORM_GUID                  = 9BA94B63-BC87-44F2-B7AA-92A0505BE08A
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/nt01Pkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = nt01Pkg/nt01.fdf
  USE_CUSTOM_DISPLAY_DRIVER      = 0

  #
  # 0 = Mu/Silicium drivers only. The previous stage's display keeps scanning
  #     out on 0xE3940000 so the UEFI log and UniXNU boot menu stay visible.
  # 1 = also load stock NT01 vendor DXEs (currently blanks the panel on NT01).
  #
  NT01_VENDOR_HW                 = 0

  #
  # LanaiPkg SOC_TYPE mapping:
  #   0 = SM8650-AA   (3.00 GHz, 8 cores)
  #   1 = SM8650-Q-AA (6 cores)
  #   2 = SM8650-AB   (3.30 GHz, 8 cores)  <- verified on NT01 (cpu7=3302400 kHz, soc_id=577 rev 2.0 PINEAPPLEP)
  #
  SOC_TYPE                       = 2

!include LanaiPkg/LanaiPkg.dsc.inc

!if ($(USE_CUSTOM_DISPLAY_DRIVER) == 1) && ($(NT01_VENDOR_HW) == 0)
  !error The stock DisplayDxe chain needs NT01_VENDOR_HW = 1
!endif

[PcdsFixedAtBuild]
  # DDR base (verify against live /proc/iomem before first boot).
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000

  # UEFI stack sits above FD (0xA7100000 + 0x300000). Reconcile against NT01
  # vendor_boot.img reserved-memory map before first boot.
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0xA760D000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  # SMBIOS
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"ZTE"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"nubia Pad Pro"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"nt01"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"nubia_Pad_Pro_nt01"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"nubia Pad Pro"

  # Simple Frame Buffer (verified native DSI portrait geometry via card0-DSI-1/modes:
  # 1800x2880@60/90/120/144vid; Panel_zte_hx8394d_10p99_dsc_144hz_video_dphy).
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|1800
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2880
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferFontScale|3
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferDelay|0

  # Platform PEI
  gQcomPkgTokenSpaceGuid.PcdPlatformType|"LA"
!if $(NT01_VENDOR_HW) == 0
  # Skip scanning the stock UEFI leftover FD window when vendor DXEs are disabled.
  gQcomPkgTokenSpaceGuid.PcdBuildXblHobs|FALSE
!endif

  # AdvancedLogDxe QR export label.
  gUniXNUPkgTokenSpaceGuid.PcdUniXNUDeviceModel|"nt01"

[LibraryClasses]
  MemoryMapLib|nt01Pkg/Library/MemoryMapLib/MemoryMapLib.inf
  ConfigurationMapLib|nt01Pkg/Library/ConfigurationMapLib/ConfigurationMapLib.inf

  # Required by UniXNURamDiskDxe.
  HobLib|MdePkg/Library/DxeHobLib/DxeHobLib.inf
  FdtLib|MdePkg/Library/BaseFdtLib/BaseFdtLib.inf

  # Required by UniXNU.inf.
  UniXNULib|UniXNUPkg/Library/UniXNULib/UniXNULib.inf

  # Required by AdvancedLogDxe.
  AdvancedLoggerAccessLib|AdvLoggerPkg/Library/AdvancedLoggerAccessLib/AdvancedLoggerAccessLib.inf
  QrEncoderLib|MsGraphicsPkg/Library/QrEncoderLib/QrEncoderLib.inf

[Components]
  # UniXNU boots macOS from DeviceTree; Windows ACPI tables (nt01/AcpiTables.inf)
  # are intentionally omitted, matching shengPkg.

  # UniXNU boot chain embedded in the firmware volume.
  UniXNUPkg/Application/UniXNU/UniXNU.inf
  UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf
  UniXNUPkg/Driver/UniXNURamDiskDxe/UniXNURamDiskDxe.inf
  DarwinBootPkg/Driver/DarwinBoot.inf

  # Firmware log QR exporter.
  UniXNUPkg/Driver/AdvancedLogDxe/AdvancedLogDxe.inf

  # Open-source SPMI physical button input for the UniXNU boot menu.
  nt01Pkg/Drivers/Nt01KeyInputDxe/Nt01KeyInputDxe.inf
