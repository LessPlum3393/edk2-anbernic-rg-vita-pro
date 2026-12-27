# edk2-anbernic-rg-vita-pro

[![SoC](https://img.shields.io/badge/SoC-RK3576-blue)]()
[![Device](https://img.shields.io/badge/device-Anbernic%20RG%20Vita%20Pro-red)]()
[![License](https://img.shields.io/badge/license-BSD--2--Clause--Patent-lightgrey)](LICENSE)

EDK2 (TianoCore) UEFI firmware and Windows 11 23H2 ARM64 bring-up support for the **Anbernic RG Vita Pro** (`rk3576-anbernic-rg-vita-pro`). The files in this repository are based on [gahingwoo/edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576).

```text
BootROM -> U-Boot SPL -> TF-A BL31 -> EDK2 (BL33) -> Windows 11 23H2 ARM64 / Linux
```

> **AI authorship notice:** All code added or modified in this repository for the Anbernic RG Vita Pro (board port, UEFI drivers, ACPI tables, Windows ARM64 drivers, boot logo integration, CPU/GPU overclocking profiles, and this README) was written by AI. Upstream code from `gahingwoo/edk2-rk3576`, EDK2, Rockchip, U-Boot, and Linux retains its original authors, copyright notices, and licenses.

## What is included

- **Anbernic RG Vita Pro board port** (`Platform/Anbernic/RGVitaPro`, `boards/rgvitapro.conf`, `devicetree/mainline/rk3576-anbernic-rg-vita-pro.dts`, `uboot/v2026.10/rgvitapro`): 5.5-inch 1080x1920 TD4310 MIPI DSI panel (rotated 270 deg landscape), micro-HDMI, RK806 PMIC, HYM8563 RTC, GPIO3 status LEDs, PCIe0 RTL8852BE Wi-Fi 6, UART6_M1 Bluetooth, ES8388 + SAI1_M0 audio, and HUSB311/SGM41542 USB-C.
- **ANBERNIC boot logo** (`Platform/Anbernic/Drivers/LogoDxe/Logo.bmp`): 640x96 24-bit RGB red wordmark on a black background.
- **Controller and touch UEFI navigation**:
  - `RgVitaProTouchDxe` (Synaptics TD4310 RMI4 on I2C0)
  - `RgVitaProGamepadDxe` (19 GPIO3 buttons plus SARADC HOME/PLAY with toggleable mouse cursor mode)
  - `UsbXbox360Dxe` (external XInput controllers, configured via `\EFI\Xbox360\config.ini`)
- **Windows ARM64 KMDF drivers** (`Windows/drivers/`):
  - `syna7500` (`ACPI\SYNA7500`): Synaptics TD4310 touch via Virtual HID Framework
  - `rgvitapad` (`ACPI\RKCP0B70`): onboard gamepad via Virtual HID Framework
  - `rtl8852be` (`PCI\VEN_10EC&DEV_B852`): Realtek RTL8852BE Wi-Fi 6 (WiFiCx, based on `rtw89-win`)
  - `rgvitabt` (`ACPI\RKCP8852`): Realtek 8852B Bluetooth H5 over UART6
- **Direct PVTPLL CPU/GPU overclocking** (`Silicon/Rockchip/RK3576/Drivers/RK3576Dxe/CpuMaxFreq.c`, `GpuRail.c`): opt-in UEFI Setup profiles strictly below the RK3576 1.10 V datasheet absolute maximum rating, gated on plain RK3576 OTP and armed 120 C hardware `TSHUT` (`Rk3576TsadcInit ()` runs before `RK3576SetupCpuPerf ()`).
- **WinPE bring-up helpers** (`tools/winpe-rgvitapro/`): `inject-winpe-touch.ps1`, `inject-winpe-touch.sh`, `autounattend.xml`, and `config.ini`.
- **About page repository link** (`Silicon/Rockchip/RK3576/Library/AboutUiLib/AboutUiLibStrings.uni`): points to `https://github.com/LessPlum3393/edk2-anbernic-rg-vita-pro`.

## UEFI controls (no keyboard needed)

- D-Pad: arrow keys; `A` / `START`: Enter; `B` / `HOME`: Escape; `X`: Space; `Y`: `y`
- `SELECT`: `F1` (UEFI Shell); `MENU`: `F2` (UEFI Setup); `THUMBR`: `F4` (MaskROM)
- `L1` / `VOLUMEUP`: Page Up; `R1` / `VOLUMEDOWN`: Page Down; `L2`: Backspace; `R2`: `F10` (Save)
- `PLAY`: toggle mouse cursor mode (D-Pad moves cursor, `A`/`R2` left click, `B`/`L2` right click, `L1`/`R1` scroll, `Y` Tab)
- Touchscreen: tap = Enter, swipe = arrows, two-finger tap = Escape

Copy `tools/winpe-rgvitapro/config.ini` to `\EFI\Xbox360\config.ini` on your ESP to customize mappings.

## Overclocking profiles

Factory defaults stay at **1608 MHz** CPU and **775 mV (702 MHz)** GPU. All overclock profiles require plain RK3576 OTP and armed 120 C hardware thermal shutdown (`TSADC_CRU_EN=0x3F`).

### CPU (`CPU Maximum Frequency`)

| Profile | Value | Rail voltage (BUCK1 / BUCK3) | PVTPLL `GCK_LEN` (A72 / A53) | Measured A53 clock (`Event ID 55`) |
| --- | --- | --- | --- | --- |
| `1608 MHz` | `0` | `850 mV` power-on | `0x14` / `0x19` | `1929` to `2083 MHz` (temp dependent) |
| `Max (2208 / 2016 MHz)` | `1` | `925` / `900 mV` | BL31 top OPP | Not measured |
| `OC (925 / 925 mV PVTPLL)` | `2` | `925` / `925 mV` | `0x13` / `0x18` | Not measured |
| `OC+ (2304 / 2208 MHz, 1000 mV)` | `3` | `1000 mV` | `0x12` / `0x16` | `2357 MHz` |
| `OC MAX (2448 / 2304 MHz, 1050 mV)` | `4` | `1050 mV` | `0x11` / `0x15` | `2504 MHz` |
| `OC MAX+ (2616 / 2400 MHz, 1050 mV)` | `5` | `1050 mV` | `0x10` / `0x14` | `2539 MHz` |

### GPU (`GPU voltage`, separate menu option)

| Profile | Value | Rail voltage (BUCK5) | Mode / `GCK_LEN` | Target clock |
| --- | --- | --- | --- | --- |
| `750 mV (594 MHz)` | `0` | `750 mV` | Fixed PLL (`85 C` guard on) | `594 MHz` |
| `775 mV (702 MHz)` | `1` | `775 mV` | Fixed PLL (`85 C` guard on) | `702 MHz` |
| `875 mV (900 MHz PVTPLL)` | `2` | `875 mV` | BL31 PVTPLL `0x50` | `900 MHz` |
| `950 mV (1000 MHz PVTPLL)` | `3` | `950 mV` | Direct PVTPLL `0x48` | `~1000 MHz` |
| `975 mV (1100 MHz PVTPLL OC+)` | `4` | `975 mV` | Direct PVTPLL `0x42` | `~1100 MHz` |
| `1025 mV (1200 MHz PVTPLL OC MAX)` | `5` | `1025 mV` | Direct PVTPLL `0x3C` | `~1200 MHz` |

Warnings:
- The RG Vita Pro has passive cooling only (no fan). Windows has no CPU frequency scaling here, so CPU OC modes run at fixed high clock and voltage even at idle.
- RK3576 datasheet recommended maximum is `950 mV` CPU / `850 mV` GPU; absolute maximum rating is `1100 mV` (`1.10 V`). `OC MAX+` keeps `50 mV` margin on CPU (`1050 mV`) and `75 mV` margin on GPU (`1025 mV`).
- In GPU PVTPLL modes, `wddm-mali-g52` cannot drop back to `594 MHz` at `85 C` (only the `120 C` hardware `TSHUT` reset protects the chip) and its Clock MHz counter reports `0`.
- When `PcdCpuOcSupported` is enabled, `CpuMaxFreq.c` writes boot diagnostics to `\OC_STATUS.TXT` on the EFI System Partition.
- GPU PVTPLL profiles above `775 mV` have not been tested on RG Vita Pro hardware yet.

## Windows requirements

- **Windows 11 23H2 ARM64** or Windows 10 (19041 to 19045) ARM64. RK3576 is Armv8.0, so Windows 11 24H2+ (Armv8.1 LSE atomics) will not boot.
- Disable **Secure Boot** in UEFI Setup and enable Test Mode (`bcdedit /set testsigning on`) for community and self-signed ARM64 drivers.

## Build

Firmware (Linux / WSL):

```bash
scripts/setup-host.sh
scripts/build.sh   rgvitapro   # also supports cm5io, rock4d, tspi3m
scripts/package.sh rgvitapro   # outputs out/RGVitaPro/
```

Windows ARM64 drivers:

```bash
# In WSL, with WDK headers/libs reachable (set WDK_ROOT or place under third_party/wdk-arm64):
bash Windows/build/build-drivers.sh
```

```powershell
# On Windows, test-sign and package:
powershell -ExecutionPolicy Bypass -File Windows\build\package-drivers.ps1
```

Install drivers into a running system or offline Windows partition (`W:\`):

```powershell
powershell -ExecutionPolicy Bypass -File Windows\build\install-drivers.ps1 -Target W:\
```

Flash `out/RGVitaPro/RGVitaPro-sdcard.img` to a microSD card to test without modifying internal eMMC, or flash `out/RGVitaPro/RGVitaPro-emmc.img` in MaskROM mode with `rkdeveloptool`. Serial console runs at `1500000` 8N1.

## Upstream and related projects

| Repository | Purpose |
| --- | --- |
| [gahingwoo/edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576) | Upstream EDK2 RK3576 codebase these files are based on |
| [woa-rk3576](https://github.com/gahingwoo/woa-rk3576) | Windows drivers and WinPE install image |
| [wddm-mali-g52](https://github.com/gahingwoo/wddm-mali-g52) | Windows GPU and display driver for Mali-G52 |
| [woa-rk3576-npu](https://github.com/gahingwoo/woa-rk3576-npu) | Windows NPU driver |
| [maskrom-studio](https://github.com/gahingwoo/maskrom-studio) | Desktop flashing and install tool |
| [edk2-webflash](https://github.com/gahingwoo/edk2-webflash) | Browser flasher |

## License

Licensed under **BSD-2-Clause-Patent**, matching upstream `gahingwoo/edk2-rk3576`, TianoCore, and `edk2-rockchip`. Code derived from Linux, U-Boot, Rockchip, and third-party drivers retains its original license as listed in [LICENSE](LICENSE).
