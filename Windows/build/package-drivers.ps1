<#
.SYNOPSIS
    Test-sign and package the Windows ARM64 drivers for the RG Vita Pro.

.DESCRIPTION
    Stages each driver (the .sys and the .inf with a stamped DriverVer),
    builds its catalog with Inf2Cat, and signs the catalog and the driver
    with a freshly made self-signed code signing certificate.

    The certificate is a test certificate: Windows only accepts it with
    test signing on and Secure Boot off, which is what the RG Vita Pro
    firmware does (DEFINE SECURE_BOOT_ENABLE = TRUE in the DSC, disabled in
    UEFI Setup).

    The certificate file (signer.cer) is written next to the packages.  On
    the device, import it into "Trusted Root Certification Authorities" and
    "Trusted Publishers" before installing the drivers.

.PARAMETER Driver
    Driver directory names under Windows\drivers.  All of them by default.

.PARAMETER Build
    Build number stamped into the DriverVer.  Defaults to a timestamp.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File Windows\build\package-drivers.ps1
#>
[CmdletBinding()]
param(
    [string[]] $Driver,
    [string]   $Build
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$BinRoot  = Join-Path $RepoRoot 'Windows\build\bin'
$StageRoot = Join-Path $RepoRoot 'Windows\build\package'

if (-not $Build) {
    $Build = '{0}.{1}' -f [int](Get-Date -Format 'MMdd'), [int](Get-Date -Format 'HHmm')
}

# ---------------------------------------------------------------------------
# Locate the tools: signtool comes with the Windows Kits, Inf2Cat with the
# WDK.  The WDK is not always installed side by side with the Kits, so its
# payload is looked up as well.
# ---------------------------------------------------------------------------
function Find-Tool {
    param(
        [string]   $Name,
        [string[]] $Relative
    )

    $kits = 'C:\Program Files (x86)\Windows Kits\10'
    $roots = @($kits)

    if ($env:WDK_ROOT) {
        $roots += $env:WDK_ROOT
    }
    $roots += (Join-Path $RepoRoot 'third_party\wdk-arm64')

    foreach ($root in $roots) {
        if (-not (Test-Path $root)) { continue }
        foreach ($rel in $Relative) {
            $hit = Get-ChildItem -Path (Join-Path $root $rel) -Filter $Name `
                                 -File -Recurse -ErrorAction SilentlyContinue |
                   Sort-Object FullName -Descending | Select-Object -First 1
            if ($hit) {
                return $hit.FullName
            }
        }
    }

    throw "$Name not found (looked under: $($roots -join ', '))"
}

$SignTool = Find-Tool 'signtool.exe' @('bin')
$Inf2Cat  = Find-Tool 'Inf2Cat.exe'  @('bin')

Write-Host "signtool: $SignTool"
Write-Host "inf2cat:  $Inf2Cat"

# Inf2Cat is a .NET Framework program that loads its helper assemblies from
# its own directory.  The WDK payload can sit deep enough that the assembly
# paths run past the 260 character limit, and the program then fails with
# "Could not load file or assembly".  Run it from a short copy.
$ToolStage = Join-Path ([System.IO.Path]::GetTempPath()) 'rgvitapro-inf2cat'
if (Test-Path $ToolStage) { Remove-Item $ToolStage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $ToolStage | Out-Null
Copy-Item (Split-Path $Inf2Cat -Parent) (Join-Path $ToolStage 'tools') -Recurse -Force
$Inf2Cat = Join-Path $ToolStage 'tools\Inf2Cat.exe'

# ---------------------------------------------------------------------------
# The package layout of each driver.
#
# A driver without a driver.conf is packaged under its own name, with its
# .inf next to it.  A driver with one names its .sys and .inf, the operating
# systems Inf2Cat checks against, and the firmware it needs.
# ---------------------------------------------------------------------------
function Get-DriverManifest {
    param([string] $Dir)

    $manifest = @{
        sys           = Split-Path $Dir -Leaf
        inf           = (Split-Path $Dir -Leaf) + '.inf'
        os            = '10_RS3_ARM64'
        firmware      = $null
        firmware_url  = $null
        firmware_hash = $null
    }

    $conf = Join-Path $Dir 'driver.conf'
    if (Test-Path $conf) {
        foreach ($line in Get-Content -LiteralPath $conf) {
            $line = $line.Trim()
            if (-not $line -or $line.StartsWith('#')) { continue }
            $eq = $line.IndexOf('=')
            if ($eq -lt 0) { continue }
            $key = $line.Substring(0, $eq).Trim()
            $value = $line.Substring($eq + 1).Trim()
            switch ($key) {
                'sys'           { $manifest.sys           = $value }
                'inf'           { $manifest.inf           = $value }
                'os'            { $manifest.os            = $value }
                'firmware'      { $manifest.firmware      = $value }
                'firmware_url'  { $manifest.firmware_url  = $value }
                'firmware_sha256' { $manifest.firmware_hash = $value }
            }
        }
    }

    $manifest
}

# The firmware of a driver: already in the package, or fetched and checked.
function Get-DriverFirmware {
    param(
        [hashtable] $Manifest,
        [string]     $Package
    )

    if (-not $Manifest.firmware) { return }

    $target = Join-Path $Package $Manifest.firmware
    if (Test-Path $target) {
        $hash = (Get-FileHash $target -Algorithm SHA256).Hash.ToLower()
        if (-not $Manifest.firmware_hash -or $hash -eq $Manifest.firmware_hash.ToLower()) {
            Write-Host "   firmware: $($Manifest.firmware) (already there)"
            return
        }
    }

    if (-not $Manifest.firmware_url) {
        throw "the firmware $($Manifest.firmware) is missing and no url is given"
    }

    Write-Host "   firmware: fetching $($Manifest.firmware)"
    $tmp = Join-Path ([System.IO.Path]::GetTempPath()) $Manifest.firmware
    Invoke-WebRequest -Uri $Manifest.firmware_url -OutFile $tmp -UseBasicParsing

    if ($Manifest.firmware_hash) {
        $hash = (Get-FileHash $tmp -Algorithm SHA256).Hash.ToLower()
        if ($hash -ne $Manifest.firmware_hash.ToLower()) {
            Remove-Item $tmp -Force
            throw "the firmware has SHA256 $hash, expected $($Manifest.firmware_hash)"
        }
    }

    Move-Item -LiteralPath $tmp -Destination $target -Force
}

# ---------------------------------------------------------------------------
# The drivers to package.
# ---------------------------------------------------------------------------
if (-not $Driver) {
    $Driver = @(Get-ChildItem -Path (Join-Path $RepoRoot 'Windows\drivers') -Directory |
                    Sort-Object Name | ForEach-Object { $_.Name })
}

$Manifests = @{}
foreach ($d in $Driver) {
    $dir = Join-Path $RepoRoot "Windows\drivers\$d"
    $manifest = Get-DriverManifest $dir
    $Manifests[$d] = $manifest

    $sys = Join-Path $BinRoot "$d\$($manifest.sys).sys"
    $inf = Join-Path $dir $manifest.inf
    if (-not (Test-Path $sys)) { throw "${d}: $sys is missing, build the driver first" }
    if (-not (Test-Path $inf)) { throw "${d}: $inf is missing" }
}

# ---------------------------------------------------------------------------
# The test certificate.
# ---------------------------------------------------------------------------
$subject = 'CN=RG Vita Pro test signing'
$cert = Get-ChildItem Cert:\CurrentUser\My |
            Where-Object { $_.Subject -eq $subject } |
            Sort-Object NotAfter -Descending | Select-Object -First 1
if (-not $cert) {
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject `
                -CertStoreLocation Cert:\CurrentUser\My -HashAlgorithm SHA256 `
                -NotAfter (Get-Date).AddYears(5)
    Write-Host "certificate: created $($cert.Thumbprint)"
} else {
    Write-Host "certificate: reusing $($cert.Thumbprint)"
}

$password = [guid]::NewGuid().ToString()
$pfx = Join-Path ([System.IO.Path]::GetTempPath()) 'rgvitapro-test.pfx'
Export-PfxCertificate -Cert $cert -FilePath $pfx `
    -Password (ConvertTo-SecureString $password -Force -AsPlainText) | Out-Null

# The device has to trust the certificate before it accepts the drivers: the
# signer.cer next to the packages is what it imports into "Trusted Root
# Certification Authorities" and "Trusted Publishers".  Importing a root
# certificate into a Windows store asks the user to confirm it, which a
# non-interactive session cannot answer, so the import is not attempted here.
$cer = Join-Path ([System.IO.Path]::GetTempPath()) 'rgvitapro-signer.cer'
Export-Certificate -Cert $cert -FilePath $cer | Out-Null

# ---------------------------------------------------------------------------
# Package each driver.
# ---------------------------------------------------------------------------
foreach ($d in $Driver) {
    Write-Host "== $d"

    $manifest = $Manifests[$d]
    $pkg = Join-Path $StageRoot $d
    New-Item -ItemType Directory -Force -Path $pkg | Out-Null

    Copy-Item (Join-Path $BinRoot "$d\$($manifest.sys).sys") (Join-Path $pkg "$($manifest.sys).sys") -Force

    # Stamp the DriverVer.  The INF in the source tree keeps a placeholder so
    # that the build does not rewrite a tracked file.
    $ver = if ($Build -match '^\d+\.\d+$') { "1.0.$Build" } elseif ($Build -match '^\d+\.\d+\.\d+\.\d+$') { $Build } else { "1.0.$Build.0" }
    $stamped = Join-Path $pkg "$($manifest.sys).inf"
    (Get-Content -LiteralPath (Join-Path $RepoRoot "Windows\drivers\$d\$($manifest.inf)")) `
        -replace '^DriverVer\s*=.*$', ('DriverVer   = {0},{1}' -f (Get-Date -Format 'MM/dd/yyyy'), $ver) |
        Set-Content -Encoding ascii $stamped
    if (-not (Select-String -LiteralPath $stamped -Pattern '^DriverVer\s*=\s*\d')) {
        throw "${d}: no DriverVer line to stamp"
    }

    # The firmware the driver reads from the driver store.
    Get-DriverFirmware -Manifest $manifest -Package $pkg

    # The catalog must list the driver file, so Inf2Cat runs with the .sys
    # next to the .inf.
    Get-ChildItem $pkg -Filter *.cat -ErrorAction SilentlyContinue | Remove-Item -Force
    & $Inf2Cat /driver:"$pkg" "/os:$($manifest.os)"
    if ($LASTEXITCODE) { throw "${d}: Inf2Cat failed ($LASTEXITCODE)" }

    $files = @(Get-ChildItem (Join-Path $pkg '*') -File |
                   Where-Object { $_.Extension -in '.cat', '.sys' } |
                   Select-Object -ExpandProperty FullName)
    & $SignTool sign /fd sha256 /f $pfx /p $password $files
    if ($LASTEXITCODE) { throw "${d}: signtool failed ($LASTEXITCODE)" }

    foreach ($sig in Get-AuthenticodeSignature $files) {
        # A self signed test certificate that is not in the machine's trusted
        # root store reports UnknownError, not Valid.  The signature itself is
        # there, and that is what the device checks once it trusts the
        # certificate.
        $state = if ($sig.Status -eq 'Valid') {
            'valid'
        } elseif ($sig.SignerCertificate) {
            'signed'
        } else {
            'unsigned'
        }
        Write-Host ("   {0,-14} {1}" -f $state, (Split-Path $sig.Path -Leaf))
        if ($state -eq 'unsigned') {
            throw "$($sig.Path) came out unsigned"
        }
    }

    if (-not (Get-ChildItem $pkg -Filter *.cat)) { throw "${d}: no .cat" }
}

Remove-Item $pfx -Force

# The certificate the device has to trust, next to the packages.
Export-Certificate -Cert $cert -FilePath (Join-Path $StageRoot 'signer.cer') | Out-Null

Write-Host
Write-Host "packages:"
Get-ChildItem $StageRoot -Recurse -File |
    Select-Object @{n='File';e={$_.FullName.Substring($StageRoot.Length + 1)}}, Length |
    Format-Table -AutoSize | Out-String | Write-Host
