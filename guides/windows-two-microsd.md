# Install Windows 11 23H2 ARM64: Two microSD cards

Status: **Untested** on Anbernic RG Vita Pro. This guide has not been run on hardware in this repository.

In this layout, Card 1 holds only the UEFI firmware (`RGVitaPro-sdcard.img`) and stays in the TF1 slot, while Card 2 (in a USB card reader or secondary slot) holds the Windows 11 23H2 ARM64 installer or the Windows installation. Internal eMMC is not modified.

## Requirements

- Windows 11 23H2 ARM64 ISO (or Windows 10 19041 to 19045 ARM64). Do not use Windows 11 24H2 or newer (RK3576 is Armv8.0 and lacks Armv8.1 LSE atomics).
- Card 1: any small microSD card (at least 1 GB) for `RGVitaPro-sdcard.img` (32 MiB image).
- Card 2: a fast microSD card (64 GB or larger) plus a USB card reader if installing from WinPE or booting Windows over USB.
- A Windows PC with elevated PowerShell (`dism`, `bcdboot`, `bcdedit`) and WSL or Linux (for building firmware/drivers and `dd`).
- Companion drivers from [woa-rk3576](https://github.com/gahingwoo/woa-rk3576) (required), [wddm-mali-g52](https://github.com/gahingwoo/wddm-mali-g52) (recommended for GPU/display), and [woa-rk3576-npu](https://github.com/gahingwoo/woa-rk3576-npu) (optional).

## 1. Build the firmware and drivers

In WSL or Linux:

```bash
scripts/setup-host.sh
scripts/build-spl.sh rgvitapro
scripts/build.sh rgvitapro
scripts/package.sh rgvitapro
bash Windows/build/build-drivers.sh
```

On Windows, test-sign and package `syna7500`, `rgvitapad`, `rtl8852be`, and `rgvitabt`:

```powershell
powershell -ExecutionPolicy Bypass -File Windows\build\package-drivers.ps1
```

## 2. Flash Card 1 (UEFI only)

Identify Card 1 carefully (`lsblk`), then write `out/RGVitaPro/RGVitaPro-sdcard.img` at LBA 0. This erases Card 1:

```bash
sudo dd if=out/RGVitaPro/RGVitaPro-sdcard.img of=/dev/sdX bs=1M status=progress
sync
```

Layout written to Card 1 (`32 MiB`):

- Sectors `0..63`: zeros (no partition table)
- Sector `64` (`0x008000`): `idbloader.img` (DDR init + U-Boot SPL)
- Sector `16384` (`0x800000`): FIT (BL31 + EDK2 + DTB + NV variable store)

Do not add partitions overlapping sectors `64..65535` (`32 KiB..32 MiB`). The U-Boot SPL boots TF1 before internal eMMC.

## 3. Prepare Card 2

Standard Windows Setup normally blocks installing directly onto removable USB/SD media. You have two options for Card 2:

### Option A: Windows To Go on Card 2 (recommended for removable media)

This avoids Windows Setup refusing a removable target disk.

1. Partition Card 2 with GPT (`diskpart` with `N` = Card 2 disk number, not Card 1):
   ```text
   select disk N
   clean
   convert gpt
   create partition efi size=260
   format quick fs=fat32 label="SYSTEM"
   assign letter=S
   create partition msr size=16
   create partition primary
   format quick fs=ntfs label="Windows"
   assign letter=W
   exit
   ```
2. Mount your Windows 11 23H2 ARM64 ISO (say as `I:`), check the index, apply `install.wim`, create boot files, and enable Test Mode:
   ```powershell
   dism /Get-WimInfo /WimFile:I:\sources\install.wim
   dism /Apply-Image /ImageFile:I:\sources\install.wim /Index:1 /ApplyDir:W:\
   bcdboot W:\Windows /s S: /f UEFI
   bcdedit /store S:\EFI\Microsoft\Boot\BCD /set "{default}" testsigning on
   bcdedit /store S:\EFI\Microsoft\Boot\BCD /set "{default}" nointegritychecks on
   ```
3. Install this repo's four drivers offline (note `-Target W:\` skips `bcdedit`, which step 2 already ran):
   ```powershell
   powershell -ExecutionPolicy Bypass -File Windows\build\install-drivers.ps1 -Target W:\
   ```
4. Install `woa-rk3576` (and optionally `wddm-mali-g52` and `woa-rk3576-npu`):
   ```powershell
   dism /Image:W:\ /Add-Driver /Driver:C:\path\to\woa-rk3576\drivers /Recurse /ForceUnsigned
   dism /Image:W:\ /Add-Driver /Driver:C:\path\to\wddm-mali-g52 /Recurse /ForceUnsigned
   dism /Image:W:\ /Add-Driver /Driver:C:\path\to\woa-rk3576-npu /Recurse /ForceUnsigned
   ```

### Option B: Windows 11 23H2 ARM64 Setup media on Card 2

Use this if you want Card 2 to run WinPE Setup (for example, to install onto another drive rather than Card 2 itself).

1. Format Card 2 as a FAT32 Windows 11 23H2 ARM64 installer (copy the ISO contents; split `install.wim` with `dism /Split-Image` if it exceeds 4 GiB).
2. From an elevated PowerShell prompt on Windows, inject `woa-rk3576`, touch, and gamepad drivers into `sources\boot.wim` (index `2` by default) and copy `autounattend.xml` and `\EFI\Xbox360\config.ini`:
   ```powershell
   .\tools\winpe-rgvitapro\inject-winpe-touch.ps1 `
     -UsbDrive E: `
     -WoaDriversDir C:\path\to\woa-rk3576\drivers `
     -TouchDriverDir C:\path\to\Windows\build\package\syna7500 `
     -GamepadDriverDir C:\path\to\Windows\build\package\rgvitapad `
     -SignerCert C:\path\to\Windows\build\package\signer.cer `
     -ApplyAutoUnattend
   ```
   Optional flags supported by `inject-winpe-touch.ps1`: `-BootWimIndex` (default `2`), `-InjectIntoInstallWim`, `-InstallWimIndex` (default `1`), `-MountDir`.
3. On Linux or WSL, `tools/winpe-rgvitapro/inject-winpe-touch.sh` stages the same files under `\drivers` and copies `config.ini` and `autounattend.xml`, but it does not run DISM against `boot.wim`, so touchscreen inside WinPE still requires running `inject-winpe-touch.ps1` on Windows:
   ```bash
   tools/winpe-rgvitapro/inject-winpe-touch.sh /mnt/usb \
     /path/to/woa-rk3576/drivers \
     /path/to/Windows/build/package/syna7500 \
     /path/to/Windows/build/package/rgvitapad \
     /path/to/Windows/build/package/signer.cer \
     --autounattend
   ```

`tools/winpe-rgvitapro/autounattend.xml` bypasses TPM/Secure Boot/RAM/Storage checks, imports `rgvitapro-signer.cer` into Trusted Publishers, sets `testsigning on`, `nointegritychecks on`, and `BypassNRO`. `<DiskConfiguration>` and `<ImageInstall>` are commented out by default so you do not overwrite the wrong disk.

## 4. Boot on RG Vita Pro

1. Insert Card 1 (UEFI) into the TF1 slot and connect Card 2 (in a USB reader or secondary slot).
2. Power on and press `MENU` (`F2`) or tap with two fingers to enter **UEFI Setup**.
3. Disable **Secure Boot** (required for test-signed ARM64 drivers).
4. Save (`R2` / `F10`) and pick Card 2's Windows boot entry (or Setup media) in **Boot Manager**.
5. If you booted Option B and installed onto another target, do not select Card 1 or overwrite any firmware partition. After first boot, run `Windows\build\install-drivers.ps1` (online) and install `woa-rk3576`, `wddm-mali-g52`, and `woa-rk3576-npu` if not already injected.

Return to [README.md](../README.md) for controls, overclocking profiles, and status notes.
