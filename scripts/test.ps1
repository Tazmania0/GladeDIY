param([string]$Compiler = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (!$Compiler) {
    $bundled = Join-Path $root '.test-tools\ziglang\zig.exe'
    if (Test-Path -LiteralPath $bundled) { $Compiler = $bundled }
    elseif (Get-Command cc -ErrorAction SilentlyContinue) { $Compiler = (Get-Command cc).Source }
    else { throw 'Supply -Compiler gcc/clang/zig, or install ziglang==0.13.0 into nrf52/.test-tools with pip.' }
}
$out = Join-Path $root 'build-tests'
# These executables compile the real portable firmware sources on the host.
# They need no Nordic SDK, radio, board connection, or firmware flashing.
New-Item -ItemType Directory -Force $out | Out-Null
$compilerArgs = @()
if ([IO.Path]::GetFileNameWithoutExtension($Compiler) -eq 'zig') { $compilerArgs += 'cc' }
$compilerArgs += @('-std=c11','-O2','-Wall','-Wextra','-Werror',"-I$root\src", "$root\src\app\core.c", "$root\src\zigbee\native_protocol.c", "$root\tests\test_core.c", '-o', "$out\test_core.exe")
& $Compiler @compilerArgs
if ($LASTEXITCODE) { throw 'Host test compilation failed' }
& "$out\test_core.exe"
if ($LASTEXITCODE) { throw 'Host tests failed' }

$settingsArgs = @()
# The settings test replaces only Zephyr's NVS-facing API with an in-memory stub;
# record encoding/CRC and the production settings adapter remain real code.
if ([IO.Path]::GetFileNameWithoutExtension($Compiler) -eq 'zig') { $settingsArgs += 'cc' }
$settingsArgs += @('-std=c11','-O2','-Wall','-Wextra','-Werror',"-I$root\tests\stubs", "-I$root\src", "$root\src\app\core.c", "$root\src\app\settings_store.c", "$root\tests\test_settings.c", '-o', "$out\test_settings.exe")
& $Compiler @settingsArgs
if ($LASTEXITCODE) { throw 'Settings test compilation failed' }
& "$out\test_settings.exe"
if ($LASTEXITCODE) { throw 'Settings tests failed' }
