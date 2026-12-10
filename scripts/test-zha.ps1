param([string]$Python = 'python')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$envPath = Join-Path $root '.test-tools\zha-env'
# Isolate the pinned HA/ZHA test stack from the host Python installation.
# The tests construct a simulated device; they never change a live HA registry.
$testPython = Join-Path $envPath 'Scripts\python.exe'
if (!(Test-Path -LiteralPath $testPython)) {
    & $Python -m venv $envPath
    if ($LASTEXITCODE) { throw 'Creating the ZHA test environment failed; use Python 3.14.' }
}
& $testPython -m pip install --disable-pip-version-check -r "$root\integration\native\requirements-test.txt"
if ($LASTEXITCODE) { throw 'Installing the pinned HA 2026.10 ZHA test libraries failed' }
& $testPython -m pytest "$root\tests\test_native_zha.py" -q
if ($LASTEXITCODE) { throw 'ZHA tests failed' }
