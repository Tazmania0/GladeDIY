param([string]$Workspace = '', [string]$ToolchainInstallDir = '', [string]$NrfUtil = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
# Keep the SDK and toolchain in the checkout. The .sdk-nrf directory is ignored.
# This is developer setup; end users flashing a prebuilt UF2 need none of it.
$sdk = Join-Path $root '.sdk-nrf'
if (!$Workspace) { $Workspace = Join-Path $sdk 'frameworks\zigbee-r23-v1.4.0' }
if (!$ToolchainInstallDir) { $ToolchainInstallDir = Join-Path $sdk 'nordic' }
if (!$NrfUtil) { $NrfUtil = Join-Path $sdk 'tools\nrfutil.exe' }
if (!(Test-Path -LiteralPath $NrfUtil)) {
    New-Item -ItemType Directory -Force (Split-Path $NrfUtil -Parent) | Out-Null
    Invoke-WebRequest -Uri 'https://files.nordicsemi.com/artifactory/swtools/external/nrfutil/executables/x86_64-pc-windows-msvc/nrfutil.exe' -OutFile $NrfUtil
}
# nRF Util otherwise stores command packages in the user's profile.
$previousNrfUtilHome = $env:NRFUTIL_HOME
try {
    if (!$env:NRFUTIL_HOME) { $env:NRFUTIL_HOME = Join-Path $sdk 'nrfutil-home' }
    & $NrfUtil install sdk-manager
    if ($LASTEXITCODE) { throw 'Installing nrfutil sdk-manager failed' }
    & $NrfUtil sdk-manager toolchain install --toolchain-bundle-id dcbdc366a1 --for-ncs-version v3.4.0 --install-dir $ToolchainInstallDir --skip-cmake-registration
    if ($LASTEXITCODE) { throw 'Installing the Nordic 3.4.0 toolchain failed' }
    # A local west manifest pins the Zigbee add-on and its matching SDK modules.
    # Point an existing workspace at it, or initialize a fresh workspace once.
    $manifestDir = Join-Path $Workspace 'glade-manifest'
    New-Item -ItemType Directory -Force $manifestDir | Out-Null
    Copy-Item -LiteralPath "$root\west.yml" -Destination "$manifestDir\west.yml"
    if (Test-Path -LiteralPath "$Workspace\.west\config") {
        & $NrfUtil sdk-manager toolchain launch --toolchain-bundle-id dcbdc366a1 --install-dir $ToolchainInstallDir --chdir $Workspace -- west config manifest.path glade-manifest
    } else {
        & $NrfUtil sdk-manager toolchain launch --toolchain-bundle-id dcbdc366a1 --install-dir $ToolchainInstallDir --chdir $Workspace -- west init -l $manifestDir
    }
    if ($LASTEXITCODE) { throw 'Initializing the Glade west workspace failed' }
    # Fetch only the pinned revisions needed here instead of full repository history.
    & $NrfUtil sdk-manager toolchain launch --toolchain-bundle-id dcbdc366a1 --install-dir $ToolchainInstallDir --chdir $Workspace -- west update --narrow --fetch-opt=--depth=1
    if ($LASTEXITCODE) { throw 'Fetching the pinned SDK modules failed' }
} finally {
    $env:NRFUTIL_HOME = $previousNrfUtilHome
}
