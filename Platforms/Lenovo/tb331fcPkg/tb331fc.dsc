##
#  Copyright (c) 2011 - 2022, ARM Limited. All rights reserved.
#  Copyright (c) 2014, Linaro Limited. All rights reserved.
#  Copyright (c) 2015 - 2020, Intel Corporation. All rights reserved.
#  Copyright (c) 2018, Bingxing Wang. All rights reserved.
#  Copyright (c) Microsoft Corporation.
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

################################################################################
#
# Defines Section - statements that will be processed to create a Makefile.
#
################################################################################
[Defines]
  PLATFORM_NAME                  = tb331fc
  PLATFORM_GUID                  = 7D4A1E92-6B83-4C5E-9F14-3B2E8A9C5D71
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/tb331fcPkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = tb331fcPkg/tb331fc.fdf
  USE_CUSTOM_DISPLAY_DRIVER      = 0

  #
  # 0 = SM6225
  # 1 = SM6225-AD (Snapdragon 685 4G)
  #
  SOC_TYPE                       = 1

!include DivarPkg/DivarPkg.dsc.inc

[PcdsFixedAtBuild]
  #
  # DDR Memory
  #
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x40000000

  #
  # UEFI Stack
  #
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0x5FF90000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  #
  # SMBIOS
  #
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"Lenovo"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Xiaoxin Pad 2024"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"TB331FC"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"Lenovo_Xiaoxin_Pad_2024_TB331FC"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"TB331FC"

  #
  # Simple Frame Buffer (1200x2000 @ 0x5C000000)
  #
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|1200
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2000
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  #
  # Platform PEI
  #
  gQcomPkgTokenSpaceGuid.PcdPlatformType|"LA"

[LibraryClasses]
  #
  # Memory Libraries
  #
  MemoryMapLib|tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.inf

  #
  # QCOM Libraries
  #
  ConfigurationMapLib|tb331fcPkg/Library/ConfigurationMapLib/ConfigurationMapLib.inf

[Components]
  #
  # UEFI debug log -> \UEFILOG.TXT (see FrameBufferSerialPortLib mirror)
  #
  tb331fcPkg/Drivers/Tb331fcLogDumpDxe/Tb331fcLogDumpDxe.inf

  #
  # ACPI Tables (Divar SM6225-AD baseline)
  #
  tapas/AcpiTables.inf
