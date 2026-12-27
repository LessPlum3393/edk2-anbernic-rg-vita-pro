<#
.SYNOPSIS
    Install the RG Vita Pro Windows ARM64 drivers on the device, or into an
    offline Windows image.

.DESCRIPTION
    Two modes:

      -Target online   (default) installs into the running Windows with
                       DISM, and turns test signing on.
      -Target W:\      installs into an offline Windows image mounted on W:,
                       the way the WinPE installer does, and does not touch
                       the boot configuration.

    The certificate the packages were signed with (signer.cer) is imported
    into "Trusted Publishers", and into "Trusted Root Certification
    Authorities" when the console can confirm that prompt.  The Trusted
    Publishers import is what lets the packages install without a prompt; the
    Trusted Root import is only needed for the catalog signature to verify,
    and the driver loads either way because with test signing on the kernel
    takes a driver whose image carries a signature from any certificate.
    Importing a root certificate asks for a confirmation, so run this from an
    elevated console.

    Test signing and the Secure Boot switch in the firmware are what make
    the driver load: the RG Vita Pro firmware has Secure Boot compiled in
    (DEFINE SECURE_BOOT_ENABLE = TRUE) and it is turned off in UEFI Setup.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File Windows\build\install-drivers.ps1

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File Windows\build\install-drivers.ps1 -Target W:\
#>
[CmdletBinding()]
param(
    [string] $Target = 'online',
    [string] $PackageDir = '',
    [switch] $NoTestSigning
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $PackageDir) {
    $PackageDir = Join-Path $RepoRoot 'Windows\build\package'
}
if (-not (Test-Path $PackageDir)) {
    throw "no driver packages at $PackageDir; run Windows\build\package-drivers.ps1 first"
}

$cer = Join-Path $PackageDir 'signer.cer'
if (-not (Test-Path $cer)) {
    throw "no signer.cer in $PackageDir; the packages were not signed with the test certificate"
}

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
$isAdmin = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Write-Warning 'This script needs an elevated console: the certificate import and DISM both do.'
}

# ---------------------------------------------------------------------------
# Trust the signer.
#
# The Trusted Publishers store takes the certificate without asking.  The
# Trusted Root store asks for a confirmation, because a certificate there
# decides the trust of everything signed with it, and a console that cannot
# answer that question gets nothing.  The kernel does not need it: with
# test signing on, it loads a driver whose image carries a signature from any
# certificate, as long as the driver image itself is signed, which it is.
# ---------------------------------------------------------------------------
Write-Host '==> Importing the test certificate into Trusted Publishers'
& certutil.exe -addstore -f TrustedPublisher $cer
if ($LASTEXITCODE) { throw "certutil could not add the certificate to Trusted Publishers ($LASTEXITCODE)" }

Write-Host '==> Importing the test certificate into Trusted Root'
Write-Host '   Windows asks to confirm this one. Answer yes to make the catalog'
Write-Host '   signature verify; the driver loads either way with test signing on.'
try {
    Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
} catch {
    Write-Warning "the Trusted Root import was not confirmed ($($_.Exception.Message))"
}

# ---------------------------------------------------------------------------
# Install the drivers.
#
# DISM checks the catalog signature against the Trusted Root store.  When the
# certificate is not there (the import above asks for a confirmation that a
# non-interactive console cannot give), /ForceUnsigned skips that check; the
# driver image still carries its own signature, and the kernel loads it with
# test signing on.
# ---------------------------------------------------------------------------
$thumb = ([System.Security.Cryptography.X509Certificates.X509Certificate2]::new($cer)).Thumbprint
$rooted = @(Get-ChildItem Cert:\LocalMachine\Root |
                Where-Object { $_.Thumbprint -eq $thumb }).Count -gt 0
if (-not $rooted) {
    Write-Host '==> The signer is not in the Trusted Root store, installing with /ForceUnsigned'
    $force = '/ForceUnsigned'
} else {
    $force = ''
}

$packages = @(Get-ChildItem $PackageDir -Directory | Sort-Object Name)
if ($packages.Count -eq 0) {
    throw "no driver packages under $PackageDir"
}

$offline = ($Target -ne 'online')
foreach ($p in $packages) {
    Write-Host "==> Installing $($p.Name)"
    if ($offline) {
        & dism /Image:$Target /Add-Driver /Driver:$p.FullName /Recurse $force
    } else {
        & dism /Online /Add-Driver /Driver:$p.FullName /Install $force
    }
    if ($LASTEXITCODE) {
        throw "dism /Add-Driver failed for $($p.Name) ($LASTEXITCODE)"
    }
}

# ---------------------------------------------------------------------------
# Test signing, so that Windows loads the drivers at all.
# ---------------------------------------------------------------------------
if (-not $offline -and -not $NoTestSigning) {
    Write-Host '==> Turning test signing on'
    & bcdedit /set testsigning on
    if ($LASTEXITCODE) { throw "bcdedit /set testsigning on failed ($LASTEXITCODE)" }
    & bcdedit /set nointegritychecks on
    if ($LASTEXITCODE) { throw "bcdedit /set nointegritychecks on failed ($LASTEXITCODE)" }
}

Write-Host ''
if ($offline) {
    Write-Host "The drivers are in the offline image on $Target. Reboot into it to use them."
} else {
    Write-Host 'Restart Windows to load the drivers.'
}
Write-Host 'Secure Boot must stay off in the firmware for a test signed driver to load.'
