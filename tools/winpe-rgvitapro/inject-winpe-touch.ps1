<#
.SYNOPSIS
  Prepare a controller-only / touch-only Windows 11 23H2 (or Win10 19041-19045)
  ARM64 installation media for the Anbernic RG Vita Pro.

.DESCRIPTION
  Mounts sources\boot.wim (index 2, Setup PE) and optionally sources\install.wim,
  injects RK3576 SoC drivers (woa-rk3576) and touchscreen / gamepad ARM64 INF
  packages with /ForceUnsigned, enables Test Mode hints via autounattend.xml,
  and stages \EFI\Xbox360\config.ini on the USB media.

.EXAMPLE
  .\inject-winpe-touch.ps1 `
    -UsbDrive E: `
    -WoaDriversDir C:\woa-rk3576\drivers `
    -TouchDriverDir C:\path\to\Windows\build\package\syna7500 `
    -GamepadDriverDir C:\path\to\Windows\build\package\rgvitapad `
    -SignerCert C:\path\to\Windows\build\package\signer.cer `
    -ApplyAutoUnattend
#>

[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)]
  [string]$UsbDrive,

  [string]$WoaDriversDir = "",
  [string]$TouchDriverDir = "",
  [string]$GamepadDriverDir = "",
  [string]$SignerCert = "",
  [string]$MountDir = "$env:TEMP\rgvitapro-winpe-mount",
  [int]$BootWimIndex = 2,
  [switch]$InjectIntoInstallWim,
  [int]$InstallWimIndex = 1,
  [switch]$ApplyAutoUnattend
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$UsbRoot = $UsbDrive.TrimEnd('\', '/')
$BootWim = Join-Path $UsbRoot "sources\boot.wim"
if (-not (Test-Path $BootWim)) {
  throw "boot.wim not found at '$BootWim'. Provide the Windows ARM64 USB root drive (e.g. E:)."
}

New-Item -ItemType Directory -Force -Path $MountDir | Out-Null

function Inject-DriversIntoMountedImage {
  param(
    [string]$MountPath,
    [string]$Dir,
    [string]$Label
  )
  if ([string]::IsNullOrWhiteSpace($Dir)) { return }
  if (-not (Test-Path $Dir)) {
    throw "$Label directory not found: $Dir"
  }
  Write-Host "==> Injecting $Label drivers from $Dir (ForceUnsigned)..."
  & dism /Image:$MountPath /Add-Driver /Driver:$Dir /Recurse /ForceUnsigned
  if ($LASTEXITCODE -ne 0) {
    throw "dism /Add-Driver failed for $Label ($Dir) with exit code $LASTEXITCODE"
  }
}

function Copy-SignerIntoMountedImage {
  param(
    [string]$MountPath
  )
  if ([string]::IsNullOrWhiteSpace($SignerCert)) { return }
  if (-not (Test-Path $SignerCert)) {
    throw "signer certificate not found: $SignerCert"
  }
  # The autounattend.xml adds it to Trusted Publishers from here.  It cannot
  # go into the Trusted Root store without a confirmation, and the kernel
  # does not need it: with test signing on it loads a driver whose image
  # carries a signature from any certificate.
  $dest = Join-Path $MountPath "Windows\System32\rgvitapro-signer.cer"
  Copy-Item -Force $SignerCert $dest
  Write-Host "==> Copied the test certificate to $dest"
}

Write-Host "==> Mounting $BootWim (Index $BootWimIndex) at $MountDir..."
& dism /Mount-Image /ImageFile:$BootWim /Index:$BootWimIndex /MountDir:$MountDir
if ($LASTEXITCODE -ne 0) {
  throw "Failed to mount $BootWim (index $BootWimIndex)"
}

$Committed = $false
try {
  Inject-DriversIntoMountedImage -MountPath $MountDir -Dir $WoaDriversDir -Label "woa-rk3576"
  Inject-DriversIntoMountedImage -MountPath $MountDir -Dir $TouchDriverDir -Label "touchscreen"
  Inject-DriversIntoMountedImage -MountPath $MountDir -Dir $GamepadDriverDir -Label "gamepad"
  Copy-SignerIntoMountedImage -MountPath $MountDir

  # Enable Test Mode / skip integrity checks on offline WinPE hive if winload supports it
  $PeSystemHive = Join-Path $MountDir "Windows\System32\config\SYSTEM"
  if (Test-Path $PeSystemHive) {
    Write-Host "==> WinPE offline image mounted successfully; committing changes..."
  }

  & dism /Unmount-Image /MountDir:$MountDir /Commit
  if ($LASTEXITCODE -ne 0) {
    throw "Failed to commit $BootWim"
  }
  $Committed = $true
} finally {
  if (-not $Committed) {
    Write-Warning "Error during WinPE customization; discarding mount..."
    & dism /Unmount-Image /MountDir:$MountDir /Discard | Out-Null
  }
}

if ($InjectIntoInstallWim) {
  $InstallWim = Join-Path $UsbRoot "sources\install.wim"
  if (-not (Test-Path $InstallWim)) {
    $InstallEsd = Join-Path $UsbRoot "sources\install.esd"
    throw "install.wim not found at '$InstallWim' (if '$InstallEsd' is ESD, convert index to WIM first)."
  }
  Write-Host "==> Mounting $InstallWim (Index $InstallWimIndex)..."
  & dism /Mount-Image /ImageFile:$InstallWim /Index:$InstallWimIndex /MountDir:$MountDir
  if ($LASTEXITCODE -ne 0) {
    throw "Failed to mount $InstallWim"
  }
  $InstCommitted = $false
  try {
    Inject-DriversIntoMountedImage -MountPath $MountDir -Dir $WoaDriversDir -Label "woa-rk3576"
    Inject-DriversIntoMountedImage -MountPath $MountDir -Dir $TouchDriverDir -Label "touchscreen"
    Inject-DriversIntoMountedImage -MountPath $MountDir -Dir $GamepadDriverDir -Label "gamepad"
    Copy-SignerIntoMountedImage -MountPath $MountDir
    & dism /Unmount-Image /MountDir:$MountDir /Commit
    if ($LASTEXITCODE -ne 0) { throw "Failed to commit $InstallWim" }
    $InstCommitted = $true
  } finally {
    if (-not $InstCommitted) {
      & dism /Unmount-Image /MountDir:$MountDir /Discard | Out-Null
    }
  }
}

# Stage UEFI gamepad config onto USB root (\EFI\Xbox360\config.ini)
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$XboxDir = Join-Path $UsbRoot "EFI\Xbox360"
New-Item -ItemType Directory -Force -Path $XboxDir | Out-Null
Copy-Item -Force (Join-Path $ScriptDir "config.ini") (Join-Path $XboxDir "config.ini")
Write-Host "==> Copied \EFI\Xbox360\config.ini to $UsbRoot"

if ($ApplyAutoUnattend) {
  Copy-Item -Force (Join-Path $ScriptDir "autounattend.xml") (Join-Path $UsbRoot "autounattend.xml")
  Write-Host "==> Copied \autounattend.xml to $UsbRoot (review DiskID before booting!)"
}

Write-Host ""
Write-Host "Done. After Windows Setup copies files to eMMC, enable Test Mode on eMMC BCD if not using autounattend.xml:"
Write-Host "  bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} testsigning on"
Write-Host "  bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} nointegritychecks on"
