param([switch]$DebugBuild, [switch]$RttDebug, [switch]$AwakeDiagnostic, [switch]$Pristine, [string]$Workspace = '',
      [string]$ToolchainInstallDir = '', [string]$NrfUtil = '',
      [ValidateSet('OEM','MX1508')][string]$Backend = 'OEM')
$ErrorActionPreference = 'Stop'
# Backend selects hardware; the other flags select diagnostics. Keep them
# independent, but reject contradictory USB/RTT/awake combinations up front.
if ($DebugBuild -and $RttDebug) { throw 'Select -DebugBuild (USB) or -RttDebug, not both.' }
if ($AwakeDiagnostic -and (!$DebugBuild -or $RttDebug)) {
    throw 'The awake diagnostic requires the USB debug profile.'
}
$root = Split-Path $PSScriptRoot -Parent
$sdk = Join-Path $root '.sdk-nrf'
if (!$Workspace) { $Workspace = Join-Path $sdk 'frameworks\zigbee-r23-v1.4.0' }
if (!$ToolchainInstallDir) { $ToolchainInstallDir = Join-Path $sdk 'nordic' }
if (!$NrfUtil) { $NrfUtil = Join-Path $sdk 'tools\nrfutil.exe' }
if (!(Test-Path -LiteralPath "$Workspace\.west\config") -or !(Test-Path -LiteralPath $NrfUtil)) {
    throw 'R23 workspace/toolchain missing. Run scripts/setup-sdk.ps1 first.'
}
# Radio/flash behavior depends on the pinned SDK, not just an installed compiler.
# Fail early on a different workspace instead of producing an unverified image.
$addonCommit = & git -C "$Workspace\ncs-zigbee" rev-parse HEAD
if ($LASTEXITCODE -or $addonCommit -ne 'bc7863e99cbbe121d8755bc49586e977cd46d032') {
    throw 'Expected the pinned Zigbee R23 v1.4.0 workspace. Update it with scripts/setup-sdk.ps1.'
}
$versionFields = ConvertFrom-StringData (Get-Content -LiteralPath "$Workspace\nrf\VERSION" -Raw)
$ncsVersion = "$($versionFields.VERSION_MAJOR).$($versionFields.VERSION_MINOR).$($versionFields.PATCHLEVEL)"
if ($ncsVersion -ne '3.4.0') { throw "Expected nRF Connect SDK 3.4.0; found $ncsVersion" }
$env:ZEPHYR_BASE = Join-Path $Workspace 'zephyr'
# Each hardware/profile combination gets its own CMake cache. Reusing a cache
# could retain an old overlay or USB setting when switching build variants.
$buildDir = Join-Path $root $(if ($AwakeDiagnostic) {'build-r23-awake-debug'} elseif ($RttDebug) {'build-r23-rtt'} elseif ($DebugBuild) {'build-r23-debug'} else {'build-r23'})
if ($Backend -eq 'MX1508') { $buildDir += '-mx1508' }
$westArgs = @('west','build','--sysbuild','-b','xiao_ble/nrf52840',$root,'-d',$buildDir)
# A previous configure failure can leave a cache without Ninja files.
if ((Test-Path -LiteralPath "$buildDir\CMakeCache.txt") -and !(Test-Path -LiteralPath "$buildDir\build.ninja")) {
    $westArgs += '--cmake'
}
if ($Pristine) { $westArgs += @('-p','always') }
$extraConfigs = @()
# Kconfig fragments change options; overlays change pins/electrical properties.
# MX1508 overlay follows app.overlay, and USB is layered on independently.
$extraOverlays = @()
if ($Backend -eq 'MX1508') {
    $extraConfigs += "$root\mx1508.conf"
    $extraOverlays += "$root\mx1508.overlay"
}
if ($DebugBuild) {
    $extraConfigs += "$root\debug.conf"
    $extraOverlays += "$root\usb-debug.overlay"
    if ($AwakeDiagnostic) { $extraConfigs += "$root\awake-debug.conf" }
} elseif ($RttDebug) {
    $extraConfigs += "$root\debug-rtt.conf"
}
if ($extraConfigs.Count -or $extraOverlays.Count) {
    # With sysbuild, nrf52_ targets the application child rather than sysbuild's
    # own configuration. Semicolon lists must remain one native command argument.
    $westArgs += '--'
    if ($extraConfigs.Count) { $westArgs += "-Dnrf52_EXTRA_CONF_FILE=$($extraConfigs -join ';')" }
    if ($extraOverlays.Count) { $westArgs += "-Dnrf52_EXTRA_DTC_OVERLAY_FILE=$($extraOverlays -join ';')" }
}
# nRF Util otherwise stores command packages in the user's profile.
$previousNrfUtilHome = $env:NRFUTIL_HOME
try {
    if (!$env:NRFUTIL_HOME) { $env:NRFUTIL_HOME = Join-Path $sdk 'nrfutil-home' }
    & $NrfUtil sdk-manager toolchain launch --toolchain-bundle-id dcbdc366a1 --install-dir $ToolchainInstallDir --chdir $Workspace -- @westArgs
    if ($LASTEXITCODE) { throw 'Firmware build failed' }
} finally {
    $env:NRFUTIL_HOME = $previousNrfUtilHome
}
