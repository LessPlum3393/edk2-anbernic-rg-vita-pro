##
#  RGVitaPro.Modules.fdf.inc: FV_MAIN module list for Anbernic RG Vita Pro
#
#  Included by Silicon/Rockchip/RK3576/RK3576.fdf via
#  RK_PLATFORM_FVMAIN_MODULES define in RGVitaPro.dsc.
##

  # ACPI tables (Windows on Arm / ACPI OSes) alongside mainline DTB
  INF RuleOverride = ACPITABLE  $(PLATFORM_DIRECTORY)/AcpiTables/AcpiTables.inf

  # ACPI platform driver: runtime MCFG/IORT/NXPMX6 and PCIe/EHCI fixups
  INF Silicon/Rockchip/RK3576/Drivers/RK3576AcpiPlatformDxe/RK3576AcpiPlatformDxe.inf

  # Compiled mainline DTS (rk3576-anbernic-rg-vita-pro-uefi.dts)
  INF RuleOverride = DTB  $(PLATFORM_DIRECTORY)/DeviceTree/Mainline.inf

  # Boot splash logo
  INF $(VENDOR_DIRECTORY)/Drivers/LogoDxe/LogoDxe.inf

  # Controller-only UEFI navigation + OS TD4310 touch ACPI handoff
  INF $(VENDOR_DIRECTORY)/Drivers/RgVitaProTouchDxe/RgVitaProTouchDxe.inf
  INF $(VENDOR_DIRECTORY)/Drivers/RgVitaProGamepadDxe/RgVitaProGamepadDxe.inf
  INF $(VENDOR_DIRECTORY)/Drivers/UsbXbox360Dxe/UsbXbox360Dxe.inf
  INF $(VENDOR_DIRECTORY)/Drivers/RgVitaProInputTest/RgVitaProInputTest.inf

  # RK806 power-off via I2C1 at shutdown
  INF Silicon/Rockchip/RK3576/Drivers/Rk806I2cPowerOffDxe/Rk806I2cPowerOffDxe.inf
