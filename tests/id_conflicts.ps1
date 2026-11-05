# Looks for interface items that share an ID, in every dialog and language: such a pair works badly,
# and Dear ImGui shows the user a red developer window when the pointer lands on it.
# Needs the test build (build.cmd test). The windows stay hidden, so the computer stays usable.
#   powershell -ExecutionPolicy Bypass -File tests\id_conflicts.ps1 [-Langs en,ru] [-Dialogs main,about] [-AppArgs "folder1|folder2"]
param(
    [string[]]$Langs = @('en', 'ru', 'de', 'fr', 'es', 'pt', 'nl', 'it', 'pl', 'uk', 'zh', 'ja'),
    [string[]]$Dialogs = @('main', 'settings', 'updates', 'report', 'about'),
    [string]$AppArgs = '',
    [string]$Exe = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build\test\MaxVideoRepair.exe')
)
# powershell -File passes "de,ja" as one string.
$Langs = @($Langs | ForEach-Object { $_ -split ',' })
$Dialogs = @($Dialogs | ForEach-Object { $_ -split ',' })
$work = Join-Path $env:TEMP "mr_id_conflicts_$PID"
$env:MAXVIDEOREPAIR_SETTINGS_DIR = Join-Path $work 'settings'
$extra = @($AppArgs -split '\|' | Where-Object { $_ } | ForEach-Object { '"' + $_ + '"' })
$failed = 0
$runs = 0

foreach ($lang in $Langs) {
    foreach ($dialog in $Dialogs) {
        Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
        New-Item -ItemType Directory -Force $env:MAXVIDEOREPAIR_SETTINGS_DIR | Out-Null
        $log = Join-Path $work 'sweep.log'
        $arguments = @("--lang=$lang", '--test-size=980x600', "`"--test-id-sweep=$log`"") + $extra
        if ($dialog -ne 'main') { $arguments += "--test-dialog=$dialog" }
        $p = Start-Process -FilePath $Exe -ArgumentList $arguments -WindowStyle Hidden -PassThru
        $runs++
        if (-not $p.WaitForExit(240000)) {
            $p.Kill()
            Write-Output "${lang}/${dialog}: FAILED, not finished in 240 s"
            $failed++
            continue
        }
        if (-not (Test-Path $log)) {
            Write-Output "${lang}/${dialog}: FAILED, no report, exit code $($p.ExitCode)"
            $failed++
            continue
        }
        $text = @(Get-Content $log)
        if ($text[-1] -notmatch ' conflicts=0$') {
            Write-Output "${lang}/${dialog}: FAILED"
            $text | ForEach-Object { Write-Output "  $_" }
            $failed++
        } else {
            Write-Output "${lang}/${dialog}: $($text[-1])"
        }
    }
}
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
Write-Output "RESULT: $($runs - $failed) of $runs clean"
if ($failed) { exit 1 }
