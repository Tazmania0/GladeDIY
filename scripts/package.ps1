param([switch]$Build, [string]$Python = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (!$Python) {
    $Python = Join-Path $root '.test-tools\zha-env\Scripts\python.exe'
    if (!(Test-Path -LiteralPath $Python)) { $Python = (Get-Command python -ErrorAction Stop).Source }
}
# Source metadata defines the requested release, not proof of what was built.
# Every profile must prove that same identity from its actual UF2 payload below.
$versionMatch = [regex]::Match((Get-Content "$root\src\firmware_info.h" -Raw), '#define GL_FIRMWARE_VERSION "([^"]+)"')
if (!$versionMatch.Success) { throw 'Missing firmware version' }
$version = $versionMatch.Groups[1].Value
$output = Join-Path $root "dist\$version"
$profiles = @(
    @{ Backend='OEM'; Debug=$false; Directory='build-r23'; Flavor='prod' },
    @{ Backend='OEM'; Debug=$true; Directory='build-r23-debug'; Flavor='usb-debug' },
    @{ Backend='MX1508'; Debug=$false; Directory='build-r23-mx1508'; Flavor='prod' },
    @{ Backend='MX1508'; Debug=$true; Directory='build-r23-debug-mx1508'; Flavor='usb-debug' }
)
# Verify every source artifact before replacing any packaged firmware.
# No output directory/copy is allowed until all four profiles pass. Without
# -Build, stale binaries must fail rather than acquire a new versioned filename.
foreach ($profile in $profiles) {
    if ($Build) {
        & "$PSScriptRoot\build.ps1" -Backend $profile.Backend -DebugBuild:$profile.Debug
        if (!$?) { throw 'Build failed' }
    }
    $verifyArgs = @("$PSScriptRoot\verify-build.py", "$root\$($profile.Directory)", '--backend', $profile.Backend.ToLowerInvariant(), '--expected-version', $version)
    if ($profile.Debug) { $verifyArgs += '--debug' }
    & $Python @verifyArgs
    if ($LASTEXITCODE) { throw "Verification failed: $($profile.Directory)" }
}
New-Item -ItemType Directory -Path $output -Force | Out-Null
$records = @()
# Include compiled .config files for reproducibility and per-image checksums for
# transfer integrity. This step never flashes a device or modifies NVS storage.
foreach ($profile in $profiles) {
    $name = "glade-$version-xiao-nrf52840-$($profile.Backend.ToLowerInvariant())-$($profile.Flavor).uf2"
    $destination = Join-Path $output $name
    Copy-Item -LiteralPath "$root\$($profile.Directory)\nrf52\zephyr\zephyr.uf2" -Destination $destination
    Copy-Item -LiteralPath "$root\$($profile.Directory)\nrf52\zephyr\.config" -Destination (Join-Path $output ($name -replace '\.uf2$', '.config'))
    $hash = (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash.ToLowerInvariant()
    $records += "$hash  $name"
}
Copy-Item -LiteralPath "$root\docs\mx1508.md" -Destination "$output\README.md"
Copy-Item -LiteralPath "$root\LICENSE", "$root\THIRD_PARTY_NOTICES.txt", "$root\glade-pins.h", "$root\mx1508.conf", "$root\sdk-manifest-lock.yml" -Destination $output
$records | Set-Content -LiteralPath "$output\SHA256SUMS.txt" -Encoding ASCII
$dist = Split-Path $output -Parent
$archiveName = "glade-$version-uf2.zip"
$archive = Join-Path $dist $archiveName
$stagedArchive = Join-Path $dist ".glade-$version-$([guid]::NewGuid()).zip"
Push-Location -LiteralPath $dist
try {
    & $Python -m zipfile -c $stagedArchive $version
    if ($LASTEXITCODE) { throw 'Creating the firmware bundle failed' }
    $hash = (Get-FileHash -LiteralPath $stagedArchive -Algorithm SHA256).Hash.ToLowerInvariant()
    Move-Item -LiteralPath $stagedArchive -Destination $archive -Force
    "$hash  $archiveName" | Set-Content -LiteralPath "$archive.sha256" -Encoding ASCII
} finally {
    Pop-Location
    if (Test-Path -LiteralPath $stagedArchive) { Remove-Item -LiteralPath $stagedArchive }
}
Write-Output "Packaged four verified UF2 images: $archive"
