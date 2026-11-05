# Collects the release folder from a finished Release build.
#   powershell -ExecutionPolicy Bypass -File tools\package.ps1 -Ffmpeg <folder with ffmpeg.exe and ffmpeg-LICENSE.txt> -Out <folder>
param(
    [Parameter(Mandatory = $true)][string]$Ffmpeg,
    [Parameter(Mandatory = $true)][string]$Out
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
New-Item -ItemType Directory -Force $Out | Out-Null

$files = @(
    (Join-Path $root 'build\release\MaxVideoRepair.exe'),
    (Join-Path $root 'build\release\maxvideorepair-cli.exe'),
    (Join-Path $Ffmpeg 'ffmpeg.exe'),
    (Join-Path $Ffmpeg 'ffmpeg-LICENSE.txt'),
    (Join-Path $Ffmpeg 'dav1d-LICENSE.txt'),
    (Join-Path $root 'LICENSE'),
    (Join-Path $root 'THIRD-PARTY-NOTICES.md'),
    (Join-Path $root 'README.md')
)
foreach ($f in $files) { Copy-Item -LiteralPath $f -Destination $Out -ErrorAction Stop }
Get-ChildItem $Out | Select-Object Name, Length | Format-Table -AutoSize
