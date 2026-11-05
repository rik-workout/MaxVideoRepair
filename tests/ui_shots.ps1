# Takes pictures of the window in every language and dialog, at any window size, to look for clipped text.
# Needs the test build (build.cmd test). Writes <lang>_<dialog>.png to the output folder.
#   powershell -ExecutionPolicy Bypass -File tests\ui_shots.ps1 -OutDir shots [-Langs en,de] [-Dialogs main,settings] [-Width 980] [-Height 600] [-AppArgs "folder1|folder2"]
param(
    [string]$OutDir,
    [string[]]$Langs = @('en', 'ru', 'de', 'fr', 'es', 'pt', 'nl', 'it', 'pl', 'uk', 'zh', 'ja'),
    [string[]]$Dialogs = @('main', 'settings', 'updates', 'report', 'about'),
    [int]$Width = 980,
    [int]$Height = 600,
    [string]$AppArgs = '',
    [string]$Exe = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build\test\MaxVideoRepair.exe')
)
Add-Type -AssemblyName System.Drawing
# powershell -File passes "de,ja" as one string.
$Langs = @($Langs | ForEach-Object { $_ -split ',' })
$Dialogs = @($Dialogs | ForEach-Object { $_ -split ',' })
New-Item -ItemType Directory -Force $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
$env:MAXVIDEOREPAIR_SETTINGS_DIR = Join-Path $env:TEMP 'mr_ui_shots_settings'
$extra = @($AppArgs -split '\|' | Where-Object { $_ } | ForEach-Object { '"' + $_ + '"' })

foreach ($lang in $Langs) {
    foreach ($dialog in $Dialogs) {
        Remove-Item -Recurse -Force $env:MAXVIDEOREPAIR_SETTINGS_DIR -ErrorAction SilentlyContinue
        New-Item -ItemType Directory -Force $env:MAXVIDEOREPAIR_SETTINGS_DIR | Out-Null
        $bmp = Join-Path $OutDir "${lang}_$dialog.bmp"
        $arguments = @("--lang=$lang", "--test-size=${Width}x$Height", "`"--test-shot=$bmp`"") + $extra
        if ($dialog -ne 'main') { $arguments += "--test-dialog=$dialog" }
        $p = Start-Process -FilePath $Exe -ArgumentList $arguments -PassThru
        if (-not $p.WaitForExit(60000)) { $p.Kill(); Write-Output "${lang}/${dialog}: no picture in 60 s"; continue }
        if (-not (Test-Path $bmp)) { Write-Output "${lang}/${dialog}: no picture, exit code $($p.ExitCode)"; continue }
        $img = [System.Drawing.Image]::FromFile($bmp)
        $img.Save((Join-Path $OutDir "${lang}_$dialog.png"), [System.Drawing.Imaging.ImageFormat]::Png)
        $img.Dispose()
        Remove-Item $bmp
    }
}
Write-Output "Pictures: $OutDir"
