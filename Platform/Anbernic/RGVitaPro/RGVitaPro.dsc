## @file
#
#  UEFI Platform Description for Anbernic RG Vita Pro (RK3576)
#
#  Target: Windows 11 23H2 / Windows 10 (19041-19045) ARM64 bring-up with
#  controller-only navigation in UEFI (RgVitaProGamepadDxe, UsbXbox360Dxe;
#  RgVitaProTouchDxe probes TD4310 I2C0 and patches ACPI only for OSes).
#
#  Copyright (c) 2023-2025, Mario Balanica <mariobalanica02@gmail.com>
#  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
#
##

################################################################################
[Defines]
  PLATFORM_NAME                  = RGVitaPro
  PLATFORM_VENDOR                = Anbernic
  PLATFORM_GUID                  = e9a1c348-6d7f-4a22-9b14-3c8e501f7420
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010019
  OUTPUT_DIRECTORY               = Build/$(PLATFORM_NAME)
  VENDOR_DIRECTORY               = Platform/$(PLATFORM_VENDOR)
  PLATFORM_DIRECTORY             = $(VENDOR_DIRECTORY)/$(PLATFORM_NAME)
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = DEBUG|RELEASE
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = Silicon/Rockchip/RK3576/RK3576.fdf
  RK_PLATFORM_FVMAIN_MODULES     = $(PLATFORM_DIRECTORY)/RGVitaPro.Modules.fdf.inc
  FIRMWARE_VER                   = "0.1"

  # Storage devices
  DEFINE RK_SD_ENABLE            = TRUE
  DEFINE RK_EMMC_ENABLE          = TRUE
  DEFINE RK_NOR_FLASH_ENABLE     = TRUE
  DEFINE RK_FVB_ENABLE           = TRUE

  # Battery-backed RTC: HYM8563 @ 0x51 on I2C6
  DEFINE RK_RTC8563_ENABLE       = TRUE
  DEFINE RK_I2C_ENABLE           = TRUE
  DEFINE RK_860X_REGULATOR_ENABLE = FALSE

  # GPIO3 status LEDs (PA4 amber, PA5 green, PA6 red)
  DEFINE RK_STATUS_LED_ENABLE    = TRUE

  # Networking (no onboard GMAC; PCIe0 carries RTL8852BE Wi-Fi 6)
  DEFINE RK3576_GMAC_ENABLE      = FALSE
  DEFINE RK3576_PCIE_ENABLE      = TRUE
  DEFINE RK_AHCI_ENABLE          = FALSE

  # Display: 5.5-inch 1080x1920 TD4310 MIPI DSI panel (rotated 270 -> 1920x1080) + micro-HDMI
  DEFINE RK_DW_HDMI_QP_ENABLE    = TRUE
  DEFINE RK_DW_MIPI_DSI2_ENABLE  = TRUE
  DEFINE RK_DISPLAY_ENABLE       = TRUE
  DEFINE RK_AMD_GOP_ENABLE       = FALSE
  DEFINE RK_OSK_ENABLE           = FALSE

  # Secure Boot (must disable in Setup when booting Windows Test Mode / unsigned builds)
  DEFINE SECURE_BOOT_ENABLE      = TRUE

  # Network stack (for USB Ethernet / PXE / NTP time sync)
  DEFINE NETWORK_ENABLE          = TRUE
  DEFINE NETWORK_SNP_ENABLE      = TRUE
  DEFINE NETWORK_IP4_ENABLE      = TRUE
  DEFINE NETWORK_IP6_ENABLE      = TRUE
  DEFINE NETWORK_PXE_BOOT_ENABLE = TRUE
  DEFINE NETWORK_HTTP_BOOT_ENABLE = TRUE
  DEFINE NETWORK_TLS_ENABLE      = TRUE
  DEFINE RK_REALTEK_UNDI_ENABLE  = FALSE
  DEFINE RK_X86_EMULATOR_ENABLE  = FALSE

  # SMBIOS / USB / Armbian U-Boot recovery boot option
  DEFINE RK_PLATFORM_SMBIOS_ENABLE = TRUE
  DEFINE RK_USB_ENABLE           = TRUE
  DEFINE RK_ARMBIAN_ONCE_ENABLE  = TRUE

!include Silicon/Rockchip/RK3576/RK3576Base.dsc.inc

################################################################################
[LibraryClasses.common]
  RockchipPlatformLib|$(PLATFORM_DIRECTORY)/Library/RockchipPlatformLib/RockchipPlatformLib.inf

################################################################################
[PcdsFixedAtBuild.common]
  # SMBIOS identification
  gRockchipTokenSpaceGuid.PcdPlatformName|"RG Vita Pro"
  gRockchipTokenSpaceGuid.PcdPlatformVendorName|"Anbernic"
  gRockchipTokenSpaceGuid.PcdFamilyName|"RG Vita"
  gRockchipTokenSpaceGuid.PcdProductUrl|"https://anbernic.com/"
  gRockchipTokenSpaceGuid.PcdDeviceTreeName|"rk3576-anbernic-rg-vita-pro"

  # Wait briefly for USB-C thumbdrive / external controller settle at boot
  gRK3576TokenSpaceGuid.PcdUsbCDeviceWaitMs|3000

  # eMMC: 52 MHz HighSpeed non-DLL timing (HS200/HS400 disabled safely in UEFI)
  gRockchipTokenSpaceGuid.PcdDwcSdhciForceDefaultSpeed|FALSE
  gRockchipTokenSpaceGuid.PcdDwcSdhciForceHighSpeed|TRUE
  gRockchipTokenSpaceGuid.PcdDwcSdhciNonDllStrbinDelay|0xa
  gRockchipTokenSpaceGuid.PcdDwcSdhciDisableSdma|FALSE

  # NV variable store in boot medium (no SPI NOR fitted)
  gRockchipTokenSpaceGuid.PcdRkFvbNvStorageSpiOffset|0x1600000
  gRockchipTokenSpaceGuid.PcdNvStoragePreferSpiFlash|FALSE
  gRockchipTokenSpaceGuid.PcdFitImageFlashAddress|0x800000

  # Dual config tables (FDT + ACPI); switchable in Setup
  gRK3576TokenSpaceGuid.PcdConfigTableModeDefault|$(CONFIG_TABLE_MODE_ACPI_FDT)

  # PCIe0 (RTL8852BE) + ComboPHY defaults (PCIe0 on PHY0, USB3 DRD1 unused)
  gRK3576TokenSpaceGuid.PcdAcpiPcieRequireRootBridge|TRUE
  gRK3576TokenSpaceGuid.PcdComboPhy0ModeDefault|$(COMBO_PHY_MODE_PCIE)
  gRK3576TokenSpaceGuid.PcdComboPhy1ModeDefault|$(COMBO_PHY_MODE_USB3)
  gRK3576TokenSpaceGuid.PcdAcpiPcieEcamCompatModeDefault|$(ACPI_PCIE_ECAM_COMPAT_MODE_AUTO)

  # Display: MIPI DSI TD4310 primary (rotated 270 deg landscape 1920x1080), micro-HDMI secondary
  gRK3588TokenSpaceGuid.PcdDisplayModePresetDefault|{ 0x00, 0x00, 0x00, 0x80 }
  gRK3588TokenSpaceGuid.PcdDisplayConnectors|{CODE({
    VOP_OUTPUT_IF_MIPI0,
    VOP_OUTPUT_IF_HDMI0
  })}
  gRK3588TokenSpaceGuid.PcdDisplayRotationDefault|270
  gRK3588TokenSpaceGuid.PcdDisplayUiScale|2
  gRK3576TokenSpaceGuid.PcdDisplayBrightnessDefault|80
  gRockchipTokenSpaceGuid.PcdOskTouchAndPanel|FALSE

  # Audio presets
  gRK3588TokenSpaceGuid.PcdHdmiAudioPreset|TRUE
  gRK3576TokenSpaceGuid.PcdAnalogAudioPreset|TRUE

  # I2C buses: I2C0 0x70 (TD4310 touch), I2C1 0x23 (RK806 PMIC), I2C6 0x51 (HYM8563 RTC)
  gRockchipTokenSpaceGuid.PcdI2cSlaveAddresses|{ 0x70, 0x23, 0x51 }
  gRockchipTokenSpaceGuid.PcdI2cSlaveBuses|{ 0x0, 0x1, 0x6 }
  gRockchipTokenSpaceGuid.PcdI2cSlaveBusesRuntimeSupport|{ FALSE, TRUE, TRUE }
  gRockchipTokenSpaceGuid.PcdRtc8563Bus|6
  gRockchipTokenSpaceGuid.PcdRtc8563Address|0x51
  gRockchipTokenSpaceGuid.PcdRtc8563ClkoutEnable|FALSE

  # RK806 PMIC
  gRK3576TokenSpaceGuid.PcdRk806I2cBase|0x2AC40000
  gRK3576TokenSpaceGuid.PcdRk806I2cAddress|0x23
  gRK3576TokenSpaceGuid.PcdRk806I2cBus|1

  # Power, thermal, SARADC, and GPU rails
  gRK3576TokenSpaceGuid.PcdCpuMaxFreqSupported|TRUE
  gRK3576TokenSpaceGuid.PcdCpuMaxFreqDefault|0
  gRK3576TokenSpaceGuid.PcdCpuOcSupported|TRUE
  gRK3576TokenSpaceGuid.PcdGpuRailReport|TRUE
  gRK3576TokenSpaceGuid.PcdGpuRail775Supported|TRUE
  gRK3576TokenSpaceGuid.PcdGpuRail775Default|1
  gRK3576TokenSpaceGuid.PcdGpuOcSupported|TRUE
  gRK3576TokenSpaceGuid.PcdTsadcEnable|TRUE
  gRK3576TokenSpaceGuid.PcdAcpiPwrKeySupported|TRUE
  gRK3576TokenSpaceGuid.PcdAcpiPwrKeyDefault|1
  gRK3576TokenSpaceGuid.PcdRk3576SaradcClockInit|TRUE
  # The SARADC has no separate ACPI device on this board: the gamepad driver
  # (ACPI\RKCP0B70) owns the converter and reads both the HOME button
  # (channel 1) and the PLAY button (channel 3) from it.  A second owner
  # would reset the converter underneath the first one.
  gRK3576TokenSpaceGuid.PcdAcpiSaradcSupported|FALSE
  gRK3576TokenSpaceGuid.PcdAcpiSaradcDefault|0
  gRK3576TokenSpaceGuid.PcdAcpiSdioWifiSupported|FALSE
  gRK3576TokenSpaceGuid.PcdAcpiFanControlSupported|FALSE
  gRK3576TokenSpaceGuid.PcdPin40Supported|FALSE
  gRK3576TokenSpaceGuid.PcdAcpiLedsSupported|TRUE
  gRK3576TokenSpaceGuid.PcdAcpiLedsDefault|1
  gRK3576TokenSpaceGuid.PcdUsbcDpSupported|FALSE

  # Boot timeout & OS picker defaults (keep loading bar visible long enough to enter Setup)
  gRockchipTokenSpaceGuid.PcdOsPickerTimeoutDefault|8

[PcdsDynamicDefault.common]
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutRow|26
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutRow|26

[PcdsDynamicHii.common.DEFAULT]
  gEfiMdePkgTokenSpaceGuid.PcdPlatformBootTimeOut|L"Timeout"|gEfiGlobalVariableGuid|0x0|10

################################################################################
[PcdsFeatureFlag.common]
  # Keep USB Xbox 360 default HII keyboard layout enabled for UsbXbox360Dxe
  gEfiMdeModulePkgTokenSpaceGuid.PcdDisableDefaultKeyboardLayoutInUsbKbDriver|FALSE

################################################################################
[Components.common]
  $(PLATFORM_DIRECTORY)/AcpiTables/AcpiTables.inf
  $(PLATFORM_DIRECTORY)/DeviceTree/Mainline.inf
  $(VENDOR_DIRECTORY)/Drivers/LogoDxe/LogoDxe.inf

  # Handheld input / OS touch handoff (Touch ACPI init + Gamepad + USB Gamepad + Test App)
  $(VENDOR_DIRECTORY)/Drivers/RgVitaProTouchDxe/RgVitaProTouchDxe.inf
  $(VENDOR_DIRECTORY)/Drivers/RgVitaProGamepadDxe/RgVitaProGamepadDxe.inf
  $(VENDOR_DIRECTORY)/Drivers/UsbXbox360Dxe/UsbXbox360Dxe.inf
  $(VENDOR_DIRECTORY)/Drivers/RgVitaProInputTest/RgVitaProInputTest.inf

  Silicon/Rockchip/RK3576/Drivers/RK3576AcpiPlatformDxe/RK3576AcpiPlatformDxe.inf
  Silicon/Rockchip/RK3576/Drivers/Rk806I2cPowerOffDxe/Rk806I2cPowerOffDxe.inf
