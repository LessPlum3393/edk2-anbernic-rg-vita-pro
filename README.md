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

| Area | Status | Notes |
| --- | --- | --- |
| UEFI boot (microSD) | Works | Boots from `RGVitaPro-sdcard.img` with TD4310 1080x1920 panel (270 deg landscape), Setup, Boot Manager, and Shutdown option. |
| ANBERNIC boot logo | Works | `Platform/Anbernic/Drivers/LogoDxe/Logo.bmp` (640x96 24-bit RGB on black) replaces the pixel logo. |
| About page link | Works | Points to `https://github.com/LessPlum3393/edk2-anbernic-rg-vita-pro` (`en-US` and `zh-Hans`). |
| Windows 11 23H2 ARM64 | Works | Desktop boots with test signing enabled and Secure Boot disabled. |
| Touchscreen | Works | UEFI (`RgVitaProTouchDxe`) and Windows (`syna7500`, Synaptics TD4310 RMI4 on I2C0). |
| Controls & joysticks | Works | UEFI (`RgVitaProGamepadDxe`, `UsbXbox360Dxe`) and Windows (`rgvitapad` with Xbox 360/XInput support). |
| Audio | Works | ES8388 + AW87391 speaker amp + SAI1_M0 setup. |
| Wi-Fi & Bluetooth | Works | `rtl8852be` (`rtw89win`, PCIe0 RTL8852BE) and `rgvitabt` (Bluetooth H5 over UART6). |
| Battery | Works | Battery ACPI reporting (`Battery.asl`). |
| CPU overclocking | Works | Verified up to `OC MAX+` (`1050 mV`, measured `2539 MHz` on A53 via Windows Event ID 55) with 120 C `TSHUT` armed (`TSADC_CRU_EN=0x3F`). |
| GPU overclocking | Not working / unverified | Increasing GPU OC in UEFI did not increase reported frequency on device (CPU-Z reports `702.00 MHz` in the screenshot above). See [Why GPU overclock may not raise frequency](#why-gpu-overclock-may-not-raise-frequency). |
| Windows 11 24H2+ | Does not work | RK3576 is Armv8.0 and lacks Armv8.1 LSE atomics. |
| Secure Boot with unsigned/test-signed drivers | Does not work | Must be disabled in UEFI Setup with Test Mode enabled in Windows. |
| Windows CPU DVFS | Does not work | CPU runs at fixed voltage and clock all session, idle included. |
| Active cooling / fan | Hardware absent | RG Vita Pro uses passive cooling only; only 120 C hardware `TSHUT` protects the chip in PVTPLL modes. |
| UEFI `PMCCNTR_EL0` meter | Reads `0` | Returns `0` at EL2 (`el=0x8 mdcr2=0x6`); use Windows Event ID 55 for A53 clock readout. |
| CPU 2.8 to 3.0 GHz / GPU 1.3 GHz | Not safely possible | RK3576 datasheet absolute maximum is `1.10 V`; A53 plateaued at `2539 MHz` (`OC MAX+`) and `2561 MHz` (`0x13`) at `1050 mV`. |
| eMMC flash | Untested here | Testing in this repo focused on microSD + Windows 11 23H2 ARM64. |
| Linux (Device Tree / Armbian) | Untested | Mainline DTS and one-shot `Armbian (U-Boot)` support are included in the firmware build, but Linux has not been tested on an Anbernic RG Vita Pro here. See [Linux (untested)](#linux-untested). |

## How to install Windows 11 23H2 ARM64 on RG Vita Pro

### Installation methods

| Method | Status | Summary |
| --- | --- | --- |
| One microSD card (Windows To Go) | Tested | Flash `RGVitaPro-sdcard.img` to a single microSD card (64 GB or larger), leave the UEFI region intact (LBA 64..32 MiB), and place the Windows ESP and NTFS Windows To Go partition after it on the same card. |
| Two microSD cards | Untested | Keep `RGVitaPro-sdcard.img` on one microSD card and run the Windows installer or Windows installation from a second microSD card (for example via a USB card reader). |
| Internal eMMC | Untested | Flash `RGVitaPro-emmc.img` to eMMC via MaskROM mode and install Windows 11 23H2 ARM64 to internal storage. |

### Requirements

- A Windows 11 23H2 ARM64 ISO (or Windows 10 19041 to 19045 ARM64). Do **not** use Windows 11 24H2 or newer (Armv8.1 required).
- A fast microSD card (64 GB or larger) or MaskROM USB-C flashing setup.
- A PC running Windows (for `dism` and driver packaging/signing) and optionally WSL (to build UEFI and drivers from source).
- Drivers from this repo (`Windows/drivers/`) plus companion drivers from [woa-rk3576](https://github.com/gahingwoo/woa-rk3576), [wddm-mali-g52](https://github.com/gahingwoo/wddm-mali-g52), and [woa-rk3576-npu](https://github.com/gahingwoo/woa-rk3576-npu).

### Step 1: Flash the UEFI image

Build `RGVitaPro-sdcard.img` (or `RGVitaPro-emmc.img`) following [Build](#build) below.

- **Non-destructive microSD test:** write `out/RGVitaPro/RGVitaPro-sdcard.img` to a microSD card starting at LBA 0 (keep a backup if writing over an existing card). The U-Boot SPL checks TF1 microSD before internal eMMC.
- **Internal eMMC (optional):** enter MaskROM mode and flash with `rkdeveloptool`:
  ```bash
  rkdeveloptool db rk3576_spl_loader.bin
  rkdeveloptool wl 0 out/RGVitaPro/RGVitaPro-emmc.img
  rkdeveloptool rd
  ```

### Step 2: Build and package the ARM64 drivers in this repo

In WSL (with WDK headers/libs reachable via `WDK_ROOT` or `third_party/wdk-arm64`):

```bash
bash Windows/build/build-drivers.sh
```

On Windows, test-sign and package the four drivers (`syna7500`, `rgvitapad`, `rtl8852be`, `rgvitabt`):

```powershell
powershell -ExecutionPolicy Bypass -File Windows\build\package-drivers.ps1
```

Realtek Wi-Fi/BT firmware binaries are not stored in this repo; `package-drivers.ps1` downloads them and verifies their SHA256.

### Step 3: Prepare the Windows 11 23H2 ARM64 installer (touch + gamepad)

Create a standard Windows 11 23H2 ARM64 USB installer, then run from an elevated PowerShell prompt to inject `woa-rk3576`, touch, and gamepad drivers into `boot.wim` index 2 along with `autounattend.xml`:

```powershell
.\tools\winpe-rgvitapro\inject-winpe-touch.ps1 `
  -UsbDrive E: `
  -WoaDriversDir C:\path\to\woa-rk3576\drivers `
  -TouchDriverDir C:\path\to\Windows\build\package\syna7500 `
  -GamepadDriverDir C:\path\to\Windows\build\package\rgvitapad `
  -SignerCert C:\path\to\Windows\build\package\signer.cer `
  -ApplyAutoUnattend
```

On Linux or WSL, `tools/winpe-rgvitapro/inject-winpe-touch.sh` stages the same files under `\drivers` on the installer media (it does not run DISM against `boot.wim`, so touch in WinPE still needs the PowerShell step).

`autounattend.xml` bypasses TPM/Secure Boot/RAM checks, adds `BypassNRO` for offline OOBE, trusts `rgvitapro-signer.cer`, and turns on `testsigning` and `nointegritychecks`.

### Step 4: Boot, disable Secure Boot, and install

For the tested one microSD card (Windows To Go) method, deploy the Windows 11 23H2 ARM64 `install.wim` to an NTFS partition placed after the UEFI region on the same microSD card (do not overwrite LBA 64..32 MiB), add UEFI boot files to its FAT32 ESP with `bcdboot`, run Step 5 offline against that Windows partition (`-Target W:\`), then insert the card, enter UEFI Setup (`MENU` / `F2` or two-finger tap), disable Secure Boot, save (`R2` / `F10`), and boot Windows.

For the untested two microSD cards or internal eMMC methods:

1. Insert the UEFI microSD card (two-card method) or use eMMC (internal eMMC method), and connect the Windows USB installer or second microSD card.
2. Power on the RG Vita Pro and press `MENU` (`F2`) or tap with two fingers to enter **UEFI Setup**.
3. **Disable Secure Boot** (required for test-signed ARM64 drivers).
4. Save (`R2` / `F10`) and boot the installer via **Boot Manager**.
5. Install Windows 11 23H2 ARM64 to the second microSD card or internal eMMC storage.

### Step 5: Install drivers offline or on first boot

From an elevated PowerShell prompt on the device (or pass `-Target W:\` to install into an offline mounted Windows partition):

```powershell
powershell -ExecutionPolicy Bypass -File Windows\build\install-drivers.ps1 -Target W:\
```

Install `wddm-mali-g52` and `woa-rk3576-npu` from their upstream repositories as well if you want GPU and NPU acceleration.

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

Firmware (Linux / WSL):

```bash
scripts/setup-host.sh
scripts/build.sh   rgvitapro   # also supports cm5io, rock4d, tspi3m
scripts/package.sh rgvitapro   # outputs out/RGVitaPro/
```

Serial console runs at `1500000` 8N1.

## Upstream and related projects

| Repository | Purpose |
| --- | --- |
| [gahingwoo/edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576) | Upstream EDK2 RK3576 codebase these files are based on |
| [woa-rk3576](https://github.com/gahingwoo/woa-rk3576) | Windows drivers and WinPE install image |
| [wddm-mali-g52](https://github.com/gahingwoo/wddm-mali-g52) | Windows GPU and display driver for Mali-G52 |
| [woa-rk3576-npu](https://github.com/gahingwoo/woa-rk3576-npu) | Windows NPU driver |

## License

Licensed under **BSD-2-Clause-Patent**, matching upstream `gahingwoo/edk2-rk3576`, TianoCore, and `edk2-rockchip`. Code derived from Linux, U-Boot, Rockchip, and third-party drivers retains its original license as listed in [LICENSE](LICENSE).
