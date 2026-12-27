# edk2-anbernic-rg-vita-pro

[![SoC](https://img.shields.io/badge/SoC-RK3576-blue)]()
[![Device](https://img.shields.io/badge/device-Anbernic%20RG%20Vita%20Pro-red)]()
[![License](https://img.shields.io/badge/license-BSD--2--Clause--Patent-lightgrey)](LICENSE)

EDK2 (TianoCore) UEFI firmware and Windows 11 23H2 ARM64 bring-up support for the **Anbernic RG Vita Pro** (`rk3576-anbernic-rg-vita-pro`). The files in this repository are based on [gahingwoo/edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576).

```text
BootROM -> U-Boot SPL -> TF-A BL31 -> EDK2 (BL33) -> Windows 11 23H2 ARM64 / Linux
```

![Windows 11 Home running on Anbernic RG Vita Pro](assets/windows11-rg-vita-pro.jpg)

Windows 11 Home (Build 22621, Test Mode) running on an Anbernic RG Vita Pro with CPU-Z ARM64 reporting `2501.22 MHz` (A53), `2606.18 MHz` (A72), and `702.00 MHz` (Mali-G52), and Task Manager showing `2.55 GHz`, `2.6/3.7 GB` memory, and `59 C` GPU.

> **AI authorship notice:** All code added or modified in this repository for the Anbernic RG Vita Pro (board port, UEFI drivers, ACPI tables, Windows ARM64 drivers, boot logo integration, CPU/GPU overclocking profiles, and this README) was written by AI. Upstream code from `gahingwoo/edk2-rk3576`, EDK2, Rockchip, U-Boot, and Linux retains its original authors, copyright notices, and licenses.

## What works and what does not

| Area | Status | Driver required? | Description |
| --- | --- | --- | --- |
| UEFI boot (microSD) | Works | No | Boots from `RGVitaPro-sdcard.img` with TD4310 1080x1920 panel (270 deg landscape), Setup, Boot Manager, and Shutdown option. |
| Windows 11 23H2 ARM64 | Works | Yes | Desktop boots with test signing enabled and Secure Boot disabled; install `woa-rk3576` plus the drivers in this repo. |
| Touchscreen | Works | Yes (Windows) | Works in UEFI via `RgVitaProTouchDxe` (no install); Windows requires `syna7500` (`Windows/drivers/syna7500`, Synaptics TD4310 RMI4 on I2C0). |
| Controls & joysticks | Untested | Yes (Windows) | Built into UEFI (`RgVitaProGamepadDxe`, `UsbXbox360Dxe`) and Windows (`rgvitapad` with Xbox 360/XInput support); not confirmed working here. |
| Audio | Works | Yes (Windows) | ES8388 + AW87391 speaker amp + SAI1_M0 setup; Windows requires matching audio drivers (such as `woa-rk3576`). |
| Wi-Fi & Bluetooth | Works | Yes (Windows) | Windows requires `rtl8852be` (`rtw89win`, PCIe0 RTL8852BE) and `rgvitabt` (Bluetooth H5 over UART6). |
| Battery | Works | Yes (Windows) | `Battery.asl` exposes `ACPI0003` and `PNP0C0A` over `I2C6` `GenericSerialBus`; Windows needs the `I2C6` controller driver (from `woa-rk3576`) alongside inbox ACPI battery support. |
| CPU | Works | No | RK3576 (4x Cortex-A53 + 4x Cortex-A72, 8 cores); verified in Windows Task Manager and CPU-Z (screenshot above). |
| GPU | Works | Yes (Windows) | Mali-G52 (`wddm-mali-g52`); reports `Rockchip RK3576 Mali-G52 (WDDM)` at `702.00 MHz` in CPU-Z. |
| NPU | Untested | Yes (Windows) | RK3576 NPU (`woa-rk3576-npu` driver available upstream; not tested on hardware here). |
| CPU overclocking | Works | No | Configured in UEFI; verified up to `OC MAX+` (`1050 mV`, measured `2539 MHz` on A53 via Windows Event ID 55) with 120 C `TSHUT` armed (`TSADC_CRU_EN=0x3F`). |
| GPU overclocking | Not working / unverified | No (UEFI) / Yes (Windows GPU) | Increasing GPU OC in UEFI did not increase reported frequency on device (CPU-Z reports `702.00 MHz` in the screenshot above). See [Why GPU overclock may not raise frequency](#why-gpu-overclock-may-not-raise-frequency). |
| Windows 11 24H2+ | Does not work | No | RK3576 is Armv8.0 and lacks Armv8.1 LSE atomics, so installing drivers will not make it boot. |
| eMMC flash | Untested here | No | Firmware image flash only; testing in this repo focused on microSD + Windows 11 23H2 ARM64. |
| Linux (Device Tree / Armbian) | Untested | Unknown | Not tested here; driver needs depend on the Linux kernel/distro (see [Linux (untested)](#linux-untested)). |

## How to install Windows 11 23H2 ARM64 on RG Vita Pro

Use Windows 11 23H2 ARM64 (or Windows 10 19041 to 19045 ARM64). Do not use Windows 11 24H2 or newer, because RK3576 is Armv8.0 and lacks Armv8.1 LSE atomics.

Each installation method has its own guide:

| Method | Status | Guide | Summary |
| --- | --- | --- | --- |
| One microSD card (Windows To Go) | Tested | [guides/windows-one-microsd.md](guides/windows-one-microsd.md) | One 64 GB+ microSD card holding the UEFI firmware (sectors `64..65535`), FAT32 ESP, and Windows To Go NTFS partition. |
| Internal eMMC | Untested | None yet | Untested. Try it yourself at your own risk. If it works, [open an issue](https://github.com/LessPlum3393/edk2-anbernic-rg-vita-pro/issues) with your steps for installing Windows on internal eMMC. |

The guide uses the firmware image from [Build](#build) (or download `RGVitaPro-UEFI` from [GitHub Actions](https://github.com/LessPlum3393/edk2-anbernic-rg-vita-pro/actions); requires a GitHub account) and the four test-signed ARM64 drivers (`syna7500`, `rgvitapad`, `rtl8852be`, `rgvitabt`) from `Windows/drivers/`, plus companion drivers from [woa-rk3576](https://github.com/gahingwoo/woa-rk3576), [wddm-mali-g52](https://github.com/gahingwoo/wddm-mali-g52), and [woa-rk3576-npu](https://github.com/gahingwoo/woa-rk3576-npu).

## Linux (untested)

Linux has not been tested on the Anbernic RG Vita Pro in this repository. The firmware includes the components below from upstream `gahingwoo/edk2-rk3576` and mainline Device Tree sources:

`Platform/Anbernic/RGVitaPro/RGVitaPro.dsc` sets `PcdConfigTableModeDefault` to `CONFIG_TABLE_MODE_ACPI_FDT` (`Both`). In UEFI Setup under ACPI / Device Tree -> Config Table Mode, you can select `Device Tree` or `Both` (Linux prefers Device Tree when both tables are present; Windows uses ACPI).

`Platform/Anbernic/RGVitaPro/DeviceTree/Mainline.inf` builds `devicetree/mainline/rk3576-anbernic-rg-vita-pro-uefi.dts` on top of `devicetree/mainline/rk3576-anbernic-rg-vita-pro.dts`. The `-uefi.dts` overlay keeps `&gpu` set to `disabled` under TF-A v2.14 SCMI clocks unless overridden and sets `&tsadc` to `okay`. The base DTS defines `anbernic,panel-vita-pro` / `anbernic,td4310`, `gpio-backlight`, Synaptics touch (`0x70` on I2C0), `gpio-keys`, `adc-keys` (`HOME` and `PLAY`), `everest,es8388` with `sai1`, `hynetek,husb311`, `sgmicro,sgm41542`, `sdhci`, `sdmmc`, `sdio`, `pcie0`, `uart6`, and `spi1` (`spi1m2_pins`).

`RGVitaPro.dsc` also sets `RK_ARMBIAN_ONCE_ENABLE = TRUE`, which adds an `Armbian (U-Boot)` entry in Boot Manager. Selecting it writes a one-shot request to eMMC sector `0x3FFF`; on the next boot the SPL erases that request and loads Armbian's own FIT (BL31, U-Boot, DTB, and kernel), then returns to UEFI on subsequent reboots. This path has not been tested on RG Vita Pro hardware.

## UEFI controls (no keyboard needed)

- D-Pad: arrow keys; `A` / `START`: Enter; `B` / `HOME`: Escape; `X`: Space; `Y`: `y`
- `SELECT`: `F1` (UEFI Shell); `MENU`: `F2` (UEFI Setup); `THUMBR`: `F4` (MaskROM)
- `L1` / `VOLUMEUP`: Page Up; `R1` / `VOLUMEDOWN`: Page Down; `L2`: Backspace; `R2`: `F10` (Save)
- `PLAY`: toggle mouse cursor mode (D-Pad moves cursor, `A`/`R2` left click, `B`/`L2` right click, `L1`/`R1` scroll, `Y` Tab)
- Touchscreen: tap = Enter, swipe = arrows (use `MENU` (`F2`) or `B` / `HOME` (`Escape`) on the controller to enter UEFI Setup)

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

### Why GPU overclock may not raise frequency

Three concrete things to check (this could be UEFI, the Windows driver, or both):

1. **Telemetry up to now showed fixed PLL mode:** every `\OC_STATUS.TXT` captured on device so far recorded `GPU_ClkSel165=0x00000005` (`BIT8=0`, fixed PLL) and `GPU_PvtpllLen=0x00000000`.
2. **UEFI precondition in `GpuRail.c`:** `StepRailToTarget ()` only raises `BUCK5` if `ON_VSEL` starts inside `0x28..0x54` (`750..1025 mV`), OTP reads as plain RK3576, and `TSHUT` is armed on TSADC channels 3 and 5. If `BUCK5` powers up below `750 mV` on a unit, `GpuRail.c` refuses to raise it and leaves `CRU_CLKSEL_CON165` on fixed PLL.
3. **Windows driver (`wddm-mali-g52`):** in PVTPLL mode (`BIT8=1`), the driver's clock counter reads `0 MHz`, and it manages `CRU_CLKSEL_CON165` for its fixed `594 / 702 MHz` modes (and documents `GPU_RAIL_FLAG_RAIL_VALID` for `550..900 mV`). It can also ignore or reset PVTPLL clock selection after Windows loads.

### Warnings

- The RG Vita Pro has passive cooling only (no fan). Windows has no CPU frequency scaling here, so CPU OC modes run at fixed high clock and voltage even at idle.
- RK3576 datasheet recommended maximum is `950 mV` CPU / `850 mV` GPU; absolute maximum rating is `1100 mV` (`1.10 V`). `OC MAX+` keeps `50 mV` margin on CPU (`1050 mV`) and `75 mV` margin on GPU (`1025 mV`).
- In GPU PVTPLL modes, `wddm-mali-g52` cannot drop back to `594 MHz` at `85 C` (only the `120 C` hardware `TSHUT` reset protects the chip).
- When `PcdCpuOcSupported` is enabled, `CpuMaxFreq.c` writes boot diagnostics to `\OC_STATUS.TXT` on the EFI System Partition.

## Build

### GitHub Actions (easiest)

Open the **Actions** tab, select **Build RG Vita Pro UEFI** (`.github/workflows/build-rgvitapro.yml`), and click **Run workflow**.

- Leave `release_tag` empty to download `RGVitaPro-UEFI` from the workflow run artifacts (requires signing in to a GitHub account).
- Enter a tag such as `v0.2` to create a GitHub Release with `RGVitaPro-sdcard.img`, `RGVitaPro-emmc.img`, `RGVitaPro-emmc.sfdisk`, and `SHA256SUMS.txt` (public download, no GitHub account required).

For Windows ARM64 drivers (`syna7500`, `rgvitapad`, `rtl8852be`, `rgvitabt`), run **Build RG Vita Pro Windows Drivers** (`.github/workflows/build-drivers.yml`). It uploads `RGVitaPro-Drivers-ARM64` as an artifact (requires signing in to a GitHub account) or publishes a public Release when `release_tag` is set.

### Local (Linux / WSL)

Firmware:

```bash
scripts/setup-host.sh
scripts/build-spl.sh rgvitapro
scripts/build.sh     rgvitapro
scripts/package.sh   rgvitapro   # outputs out/RGVitaPro/
```

Windows ARM64 drivers (`syna7500`, `rgvitapad`, `rtl8852be`, `rgvitabt`):

```bash
# In WSL (with WDK_ROOT or third_party/wdk-arm64) or Git Bash:
bash Windows/build/build-drivers.sh
```

```powershell
# On Windows, test-sign and package (outputs Windows\build\package\):
powershell -ExecutionPolicy Bypass -File Windows\build\package-drivers.ps1
```

Serial console runs at `1500000` 8N1.

## Issues

Found a bug, glitch, or other problem? Open an issue at [github.com/LessPlum3393/edk2-anbernic-rg-vita-pro/issues](https://github.com/LessPlum3393/edk2-anbernic-rg-vita-pro/issues) with what happened and how to reproduce it.

## License

Licensed under **BSD-2-Clause-Patent**, matching upstream `gahingwoo/edk2-rk3576`, TianoCore, and `edk2-rockchip`. Code derived from Linux, U-Boot, Rockchip, and third-party drivers retains its original license as listed in [LICENSE](LICENSE).
