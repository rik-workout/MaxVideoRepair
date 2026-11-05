# Downloads the exact compiler and build tools into .tools. Every archive is checked against
# a fixed SHA-256, so the same inputs are used on a developer machine and on GitHub Actions.
#   powershell -ExecutionPolicy Bypass -File tools\fetch-tools.ps1 [-Dest <folder>]
param([string]$Dest = (Join-Path (Split-Path -Parent $PSScriptRoot) '.tools'))

$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$ProgressPreference = 'SilentlyContinue'
$bsdtar = Join-Path $env:SystemRoot 'System32\tar.exe'

$tools = @(
    @{ Name = 'mingw'; Probe = 'bin\x86_64-w64-mingw32-clang.exe'; Inner = 'llvm-mingw-20261020-ucrt-x86_64'
       Url = 'https://github.com/mstorsjo/llvm-mingw/releases/download/20261020/llvm-mingw-20261020-ucrt-x86_64.zip'
       Sha = 'fd5462b7f5d93b2ff981fcd3f9c7e427e47f3203c64ea91c27bcc444eebd74cd' },
    @{ Name = 'cmake'; Probe = 'bin\cmake.exe'; Inner = 'cmake-4.4.5-windows-x86_64'
       Url = 'https://github.com/Kitware/CMake/releases/download/v4.4.5/cmake-4.4.5-windows-x86_64.zip'
       Sha = '326c826486d46a23cf9d5a1c9ee3a567d427bdd02c4a34071937a2a675cff004' },
    @{ Name = 'ninja'; Probe = 'ninja.exe'; Inner = ''
       Url = 'https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip'
       Sha = '07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65' },
    @{ Name = 'nasm'; Probe = 'nasm.exe'; Inner = 'nasm-3.02'
       Url = 'https://www.nasm.us/pub/nasm/releasebuilds/3.02/win64/nasm-3.02-win64.zip'
       Sha = '161d0bfaff53c2f9e9f3e69fd0672323ebabafd1268976a5cec11be92a19aee7' }
)

New-Item -ItemType Directory -Force $Dest | Out-Null
foreach ($t in $tools) {
    $target = Join-Path $Dest $t.Name
    if (Test-Path (Join-Path $target $t.Probe)) { Write-Host "$($t.Name): already present"; continue }

    $zip = Join-Path $Dest "$($t.Name).download.zip"
    Write-Host "$($t.Name): downloading $($t.Url)"
    for ($try = 1; ; $try++) {
        try { Invoke-WebRequest -Uri $t.Url -OutFile $zip -UseBasicParsing; break }
        catch { if ($try -ge 5) { throw }; Start-Sleep -Seconds (10 * $try) }
    }
    $actual = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -ne $t.Sha) { Remove-Item $zip; throw "$($t.Name): SHA-256 mismatch, got $actual" }

    $unpack = Join-Path $Dest "$($t.Name).unpack"
    if (Test-Path $unpack) { Remove-Item -Recurse -Force $unpack }
    New-Item -ItemType Directory -Force $unpack | Out-Null
    & $bsdtar -xf $zip -C $unpack
    if ($LASTEXITCODE -ne 0) { throw "$($t.Name): unpack failed" }

    $from = if ($t.Inner) { Join-Path $unpack $t.Inner } else { $unpack }
    if (Test-Path $target) { Remove-Item -Recurse -Force $target }
    Move-Item $from $target
    if (Test-Path $unpack) { Remove-Item -Recurse -Force $unpack }
    Remove-Item $zip
    Write-Host "$($t.Name): ready"
}
