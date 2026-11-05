# A portable program often sits in a downloads folder, next to whatever else was downloaded. This puts junk files named
# like system libraries next to the program, one at a time, and checks that the program ignores them.
# Needs the test build (build.cmd test).
#   powershell -ExecutionPolicy Bypass -File tests\dll_planting_test.ps1
param([string]$Exe = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build\test\MaxVideoRepair.exe'))
$names = 'd3d11', 'dxgi', 'd3dcompiler_47', 'dwmapi', 'winhttp', 'version', 'wintrust', 'crypt32', 'bcrypt', 'ole32', 'shell32', 'gdi32',
    'uxtheme', 'dbghelp', 'cryptbase', 'wldp', 'profapi', 'winmm', 'dxcore', 'd3d10warp', 'comctl32', 'propsys', 'oleacc', 'kernel.appcore',
    'windows.storage', 'iphlpapi', 'dnsapi', 'mswsock', 'webio', 'sspicli', 'msctf', 'imm32', 'textinputframework', 'coremessaging'
$dir = Join-Path $env:TEMP 'mr_dll_planting_test'
$failed = 0
foreach ($name in $names) {
    Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $dir | Out-Null
    $env:MAXVIDEOREPAIR_SETTINGS_DIR = Join-Path $dir 'settings'
    Copy-Item $Exe (Join-Path $dir 'MaxVideoRepair.exe')
    Set-Content -Path (Join-Path $dir "$name.dll") -Value 'this is not a library' -Encoding ascii
    $shot = Join-Path $dir 'shot.bmp'
    $p = Start-Process -FilePath (Join-Path $dir 'MaxVideoRepair.exe') -ArgumentList "`"--test-shot=$shot`"" -PassThru
    if ($p.WaitForExit(15000) -and $p.ExitCode -eq 0 -and (Test-Path $shot)) { continue }
    if (-not $p.HasExited) { $p.Kill(); Start-Sleep -Milliseconds 300 }
    Write-Output "PICKED UP: $name.dll"
    $failed++
}
Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
if ($failed) { Write-Output "RESULT: $failed of $($names.Count) names were picked up"; exit 1 }
Write-Output "RESULT: OK, $($names.Count) names ignored"
