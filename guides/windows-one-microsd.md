# Install Windows 11 23H2 ARM64: One microSD card (Windows To Go)

Status: **Tested** on Anbernic RG Vita Pro.

This method puts the UEFI firmware, the Windows EFI System Partition (ESP), and the Windows 11 23H2 ARM64 installation on a single microSD card (64 GB or larger). You do not need to modify internal eMMC.

## Requirements

- Windows 11 23H2 ARM64 ISO (or Windows 10 19041 to 19045 ARM64). Do not use Windows 11 24H2 or newer (RK3576 is Armv8.0 and lacks Armv8.1 LSE atomics).
- One fast microSD card (64 GB or larger) and a card reader.
- A Windows PC with elevated PowerShell (`diskpart`, `dism`, `bcdboot`, `bcdedit`) and WSL or Linux (for `dd` and building firmware/drivers).
- Companion drivers from [woa-rk3576](https://github.com/gahingwoo/woa-rk3576) (required), [wddm-mali-g52](https://github.com/gahingwoo/wddm-mali-g52) (recommended for GPU/display), and [woa-rk3576-npu](https://github.com/gahingwoo/woa-rk3576-npu) (optional).

## Firmware image layout

`scripts/package.sh rgvitapro` outputs a `32 MiB` (`33554432` bytes, `65536` sectors) raw image at `out/RGVitaPro/RGVitaPro-sdcard.img`:

| Region | Sectors (512 B) | Byte offset | Contents |
| --- | --- | --- | --- |
| LBA 0..63 | `0..63` | `0x0..0x7FFF` | Zeros (no partition table in `-sdcard.img`) |
| `idbloader.img` | `64..` | `0x008000` (32 KiB) | Rockchip DDR init + U-Boot SPL |
| FIT image | `16384..65535` | `0x800000` (8 MiB) | TF-A BL31 + EDK2 (`BL33_AP_UEFI.Fv`) + DTB + NV variable store |

Because sectors `0..63` are zeroed in `RGVitaPro-sdcard.img`, writing the raw image at LBA 0 wipes any existing GPT. Conversely, running `diskpart clean` zeros the first 1 MiB and wipes `idbloader.img` at sector `64`. Create the GPT and partitions first, then write `RGVitaPro-sdcard.img` starting at sector `64` (`skip=64 seek=64`).

## 1. Build or download the firmware and drivers

Instead of building the UEFI firmware yourself, you can download the `RGVitaPro-UEFI` artifact from a successful **Build RG Vita Pro UEFI** run in the [GitHub Actions](https://github.com/LessPlum3393/edk2-anbernic-rg-vita-pro/actions) tab (GitHub requires an account to download Actions artifacts). Place `RGVitaPro-sdcard.img` in `out/RGVitaPro/` and skip the firmware build commands below.

To build from source in WSL or Linux:

```bash
scripts/setup-host.sh
scripts/build-spl.sh rgvitapro
scripts/build.sh rgvitapro
scripts/package.sh rgvitapro
```

Build the four Windows ARM64 drivers (`syna7500`, `rgvitapad`, `rtl8852be`, `rgvitabt`) in WSL (with WDK headers and libs under `WDK_ROOT` or `third_party/wdk-arm64`):

```bash
bash Windows/build/build-drivers.sh
```

Test-sign and package the drivers on Windows (this also downloads the Realtek Wi-Fi/BT firmware and checks its SHA256):

```powershell
powershell -ExecutionPolicy Bypass -File Windows\build\package-drivers.ps1
```

Outputs are written to `Windows\build\package\`, including `signer.cer`.

## 2. Partition the microSD card (leave sectors 64..131071 clear)

Identify the exact disk number of your microSD card first in elevated PowerShell so you do not erase the wrong drive:

```powershell
Get-Disk
```

Open `diskpart` and replace `N` with your microSD card disk number. `offset=65536` is in KiB (`65536 KiB = 64 MiB = sector 131072`), leaving double the 32 MiB space required by `RGVitaPro-sdcard.img`:

```text
select disk N
clean
convert gpt
create partition efi offset=65536 size=260
format quick fs=fat32 label="SYSTEM"
assign letter=S
create partition msr size=16
create partition primary
format quick fs=ntfs label="Windows"
assign letter=W
exit
```

Do not run `clean` again after Step 3.

## 3. Write the UEFI firmware at sector 64

Find the exact Linux device node for the microSD card (for example `/dev/sdX`, not a partition like `/dev/sdX1`), confirm it matches your card size, and copy sectors `64..65535` from `RGVitaPro-sdcard.img` without overwriting LBA `0..63`:

```bash
lsblk
sudo dd if=out/RGVitaPro/RGVitaPro-sdcard.img of=/dev/sdX bs=512 skip=64 seek=64 conv=notrunc status=progress
sync
```

Verify that LBA `0..63` still holds your GPT (`sudo sgdisk -v /dev/sdX`) and that `S:` and `W:` are still visible in Windows.

## 4. Deploy Windows 11 23H2 ARM64 to `W:` and create boot files on `S:`

Mount your Windows 11 23H2 ARM64 ISO (say as `I:`). Check which index you want in `I:\sources\install.wim` (or `install.esd`):

```powershell
dism /Get-WimInfo /WimFile:I:\sources\install.wim
```

Apply the image to `W:` (replace `1` with your chosen index):

```powershell
dism /Apply-Image /ImageFile:I:\sources\install.wim /Index:1 /ApplyDir:W:\
```

Write UEFI boot files to `S:` and turn on Test Mode on that BCD store (quote `"{default}"` in PowerShell so it is not parsed as a script block):

```powershell
bcdboot W:\Windows /s S: /f UEFI
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set "{default}" testsigning on
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set "{default}" nointegritychecks on
```

## 5. Inject drivers offline into `W:`

Run `install-drivers.ps1` with `-Target W:\` to import `signer.cer` and install `rgvitabt`, `rgvitapad`, `rtl8852be`, and `syna7500` into `W:` (offline mode does not modify the BCD, which is why Step 4 runs `bcdedit`):

```powershell
powershell -ExecutionPolicy Bypass -File Windows\build\install-drivers.ps1 -Target W:\
```

Then install the required `woa-rk3576` drivers (and optionally `wddm-mali-g52` and `woa-rk3576-npu`):

```powershell
dism /Image:W:\ /Add-Driver /Driver:C:\path\to\woa-rk3576\drivers /Recurse /ForceUnsigned
dism /Image:W:\ /Add-Driver /Driver:C:\path\to\wddm-mali-g52 /Recurse /ForceUnsigned
dism /Image:W:\ /Add-Driver /Driver:C:\path\to\woa-rk3576-npu /Recurse /ForceUnsigned
```

Optionally copy the custom gamepad config onto the ESP:

```powershell
New-Item -ItemType Directory -Force -Path S:\EFI\Xbox360 | Out-Null
Copy-Item -Force tools\winpe-rgvitapro\config.ini S:\EFI\Xbox360\config.ini
```

Safely eject the microSD card only after Step 6 below.

## 6. Create a local user and skip OOBE (before booting)

You cannot run `net user` from your host PC against `W:\` (host `net user` modifies your PC's accounts, not `W:\`). Instead, write `W:\Windows\Panther\unattend.xml` (must be named `unattend.xml`, not `autounattend.xml`). Windows reads it on first boot, creates your local Administrator account, skips OOBE, and logs straight into the desktop.

Run this in elevated PowerShell (edit `$User` and `$Pass` first; avoid the built-in name `Administrator`; leave `$Pass = ''` for no password):

```powershell
$User = 'VitaPro'
$Pass = ''

$escUser = [System.Security.SecurityElement]::Escape($User)
$escPass = [System.Security.SecurityElement]::Escape($Pass)
$xml = @"
<?xml version="1.0" encoding="utf-8"?>
<unattend xmlns="urn:schemas-microsoft-com:unattend">
  <settings pass="oobeSystem">
    <component name="Microsoft-Windows-International-Core" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <InputLocale>0409:00000409</InputLocale>
      <SystemLocale>en-US</SystemLocale>
      <UILanguage>en-US</UILanguage>
      <UserLocale>en-US</UserLocale>
    </component>
    <component name="Microsoft-Windows-Shell-Setup" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <OOBE>
        <HideEULAPage>true</HideEULAPage>
        <HideLocalAccountScreen>true</HideLocalAccountScreen>
        <HideOEMRegistrationScreen>true</HideOEMRegistrationScreen>
        <HideOnlineAccountScreens>true</HideOnlineAccountScreens>
        <HideWirelessSetupInOOBE>true</HideWirelessSetupInOOBE>
        <ProtectYourPC>3</ProtectYourPC>
      </OOBE>
      <UserAccounts>
        <LocalAccounts>
          <LocalAccount wcm:action="add">
            <Name>$escUser</Name>
            <DisplayName>$escUser</DisplayName>
            <Group>Administrators</Group>
            <Password>
              <Value>$escPass</Value>
              <PlainText>true</PlainText>
            </Password>
          </LocalAccount>
        </LocalAccounts>
      </UserAccounts>
      <AutoLogon>
        <Enabled>true</Enabled>
        <LogonCount>1</LogonCount>
        <Username>$escUser</Username>
        <Password>
          <Value>$escPass</Value>
          <PlainText>true</PlainText>
        </Password>
      </AutoLogon>
    </component>
  </settings>
</unattend>
"@

New-Item -ItemType Directory -Force -Path 'W:\Windows\Panther' | Out-Null
[System.IO.File]::WriteAllText('W:\Windows\Panther\unattend.xml', $xml, [System.Text.UTF8Encoding]::new($false))
```

Safely eject the microSD card in Windows before unplugging it.

## 7. First boot on RG Vita Pro

1. Insert the microSD card into the TF1 slot and power on. U-Boot SPL checks TF1 before internal eMMC.
2. Press `MENU` (`F2`) or `B` (`Escape`) on the controller to enter **UEFI Setup**.
3. Disable **Secure Boot** (required for test-signed ARM64 drivers).
4. Save (`R2` / `F10`, confirm Yes with `Y`) and boot Windows.
5. Windows will process `unattend.xml`, create your local Administrator account, skip OOBE, and log straight into the desktop. (Only if you skipped Step 6 and are stuck in offline OOBE, connect a USB keyboard, press `Shift+F10`, and run `OOBE\BYPASSNRO`.)

## Safety notes

- Never rewrite `RGVitaPro-sdcard.img` starting at LBA 0 on this card after partitioning, or you will overwrite the GPT. Always use `bs=512 skip=64 seek=64 conv=notrunc`.
- Never run `diskpart clean` on this card after writing the firmware, or you will erase `idbloader.img` at sector `64`.
- Back up `S:\EFI\Microsoft\Boot\BCD` and the first 32 MiB if you plan to experiment with firmware updates.

## Want an AI coding agent to do it for you?

If you are lazy and want an AI agent (on Windows with elevated PowerShell + WSL/Linux) to run this guide for you, fill in the values below and paste the prompt into your agent. Double-check your disk number and size before approving any disk write.

```text
Follow guides/windows-one-microsd.md in this repo to install Windows 11 23H2 ARM64 (Windows To Go) and the Anbernic RG Vita Pro UEFI firmware onto ONE microSD card.

My setup (edit these before sending):
- Repo path: C:\path\to\edk2-anbernic-rg-vita-pro
- Target microSD disk number (from Get-Disk): <DISK_NUMBER>
- Expected microSD card size (safety check): <SIZE_GB> GB
- Windows 11 23H2 ARM64 ISO path: C:\path\to\Win11_23H2_ARM64.iso
- Windows image index (or ask me after listing install.wim): <INDEX_OR_ASK>
- UEFI image path (RGVitaPro-sdcard.img, or "build it"): C:\path\to\RGVitaPro-sdcard.img
- RG Vita Pro driver package dir (Windows\build\package, or "build and package it"): C:\path\to\Windows\build\package
- woa-rk3576 drivers dir (required): C:\path\to\woa-rk3576\drivers
- wddm-mali-g52 driver dir (optional, or "skip"): C:\path\to\wddm-mali-g52
- woa-rk3576-npu driver dir (optional, or "skip"): C:\path\to\woa-rk3576-npu
- Local Windows username (not "Administrator"): <USERNAME>
- Local Windows password (empty for no password): <PASSWORD_OR_EMPTY>
- Temporary drive letters: ESP = S:, Windows = W: (use free letters if taken)

Strict rules:
1. Run Get-Disk first and confirm the target disk number, bus/media type, and size match my microSD card. Never touch any other disk or my OS drive. Show me the exact disk details and ask for confirmation before running diskpart clean or dd.
2. Verify the ISO is Windows 11 23H2 ARM64 (build 22631) or Windows 10 19041-19045 ARM64. Stop if it is Windows 11 24H2 or newer (RK3576 is Armv8.0 and will not boot 24H2+).
3. If the UEFI image or driver package is not ready, build/package it following Step 1 of guides/windows-one-microsd.md.
4. Partition the microSD card FIRST with GPT: EFI partition starting at offset=65536 KiB (64 MiB, sector 131072), size 260 MiB, FAT32 ("SYSTEM"); 16 MiB MSR; primary NTFS ("Windows") for the rest.
5. Write RGVitaPro-sdcard.img starting at sector 64 using:
   dd if=<UEFI_IMG> of=/dev/sdX bs=512 skip=64 seek=64 conv=notrunc status=progress && sync
   Never write to LBA 0 after partitioning and never run diskpart clean after writing the firmware. Confirm the GPT and drive letters still work afterwards (sgdisk -v /dev/sdX).
6. Apply install.wim (or install.esd) to W:\ with dism /Apply-Image, run:
   bcdboot W:\Windows /s S: /f UEFI
   and enable Test Mode on S:\EFI\Microsoft\Boot\BCD with "{default}" quoted in PowerShell:
   bcdedit /store S:\EFI\Microsoft\Boot\BCD /set "{default}" testsigning on
   bcdedit /store S:\EFI\Microsoft\Boot\BCD /set "{default}" nointegritychecks on
7. Run Windows\build\install-drivers.ps1 -Target W:\, then inject woa-rk3576 (and any optional GPU/NPU dirs I provided) with dism /Image:W:\ /Add-Driver /Driver:<dir> /Recurse /ForceUnsigned. Optionally copy tools\winpe-rgvitapro\config.ini to S:\EFI\Xbox360\config.ini.
8. Before ejecting, pre-create my local Administrator user and skip OOBE by writing W:\Windows\Panther\unattend.xml (UTF-8 without BOM, processorArchitecture="arm64", oobeSystem pass, LocalAccounts + OOBE skip flags + AutoLogon) exactly as shown in Step 6 of guides/windows-one-microsd.md. Do NOT run host `net user` (that modifies my PC instead of W:\). XML-escape the username and password.
9. Verify every command succeeds, stop immediately if anything is ambiguous, and at the end remind me to safely eject and disable Secure Boot in UEFI Setup (press MENU / F2 or B / Escape on the controller, save with R2 / F10, confirm Yes with Y).
```

- Return to [README.md](../README.md) for controls, overclocking profiles, and status notes.
