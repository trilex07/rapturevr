<#
RaptureVR uninstaller (Phase 7, E040/D030): undoes exactly what tools/install.ps1 recorded in its receipt and
verifies the result by SHA-256.

  uninstall.ps1 [-Force]

- Removes the files the installer added (dinput8.dll, openxr_loader.dll, RaptureVR.ini) and RaptureVR.log if it
  did not exist before the install. A file whose hash differs from what was installed is kept in the receipt
  folder before removal (an edited RaptureVR.ini) or, for a replaced DLL, refused unless -Force.
- Restores game.cfg from its backup. The game re-generates game.cfg on every exit, so the current file is kept
  next to the backup as game.cfg.<time>.after-vr before the original comes back.
- Never touches any other file (the VR panel's own settings file, captures, other mods).
- Verifies: executable hash unchanged, added files absent, game.cfg equal to the original hash. Then closes the
  receipt (renamed receipt.closed.<time>.json).
#>
param([switch]$Force)
$ErrorActionPreference = 'Stop'
$state = Join-Path $env:LOCALAPPDATA 'RaptureVR\install'
$receiptPath = Join-Path $state 'receipt.json'
function Get-Sha([string]$path) { if (Test-Path -LiteralPath $path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash } else { $null } }

if (Get-Process Rapture_Release -ErrorAction SilentlyContinue) { throw 'Rapture_Release.exe is running; close the game first.' }
if (-not (Test-Path $receiptPath)) { throw "No open RaptureVR install receipt ($receiptPath); nothing to uninstall." }
$receipt = Get-Content -LiteralPath $receiptPath -Raw | ConvertFrom-Json
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'

foreach ($a in $receipt.added) {
    if (-not (Test-Path -LiteralPath $a.path)) { continue }   # interrupted install or already removed
    $now = Get-Sha $a.path
    if ($now -ne $a.sha256) {
        if ($a.role -eq 'ini') {
            $keep = Join-Path $state "RaptureVR.ini.$stamp.edited"
            Copy-Item -LiteralPath $a.path -Destination $keep
            "kept your edited RaptureVR.ini as $keep"
        } elseif (-not $Force) {
            throw "$($a.path) was replaced after the install (sha256 $now); not removing it. Re-run with -Force to remove it anyway."
        }
    }
    Remove-Item -LiteralPath $a.path -Confirm:$false
}
# E045: folders the installer created (panel art); removed only when empty after the files above.
foreach ($d in @($receipt.createdDirs)) {
    if ($d -and (Test-Path -LiteralPath $d)) {
        if (@(Get-ChildItem -LiteralPath $d -Force).Count) { "kept $d (it holds files the installer did not add)" } else { Remove-Item -LiteralPath $d -Confirm:$false }
    }
}
if ($receipt.runtimeLog -and -not $receipt.runtimeLog.existedBefore -and (Test-Path -LiteralPath $receipt.runtimeLog.path)) {
    # E059: keep a copy first (E058 lost the headset session's log this way); the newest 20 are kept.
    $logArchive = Join-Path $env:LOCALAPPDATA 'RaptureVR\logs'
    New-Item -ItemType Directory -Force $logArchive | Out-Null
    $stamp = (Get-Item -LiteralPath $receipt.runtimeLog.path).LastWriteTime.ToString('yyyyMMdd-HHmmss')
    Copy-Item -LiteralPath $receipt.runtimeLog.path -Destination (Join-Path $logArchive "RaptureVR-$stamp.log") -Force
    Get-ChildItem -LiteralPath $logArchive -Filter 'RaptureVR-*.log' | Sort-Object LastWriteTime -Descending | Select-Object -Skip 20 | Remove-Item -Confirm:$false
    "archived $($receipt.runtimeLog.path) -> $logArchive\RaptureVR-$stamp.log"
    Remove-Item -LiteralPath $receipt.runtimeLog.path -Confirm:$false
}
foreach ($m in $receipt.modified) {
    if ((Get-Sha $m.backup) -ne $m.sha256) { throw "Backup $($m.backup) does not match the recorded original hash; restore $($m.path) by hand." }
    if ((Test-Path -LiteralPath $m.path) -and (Get-Sha $m.path) -ne $m.sha256) {
        $after = Join-Path $state ("{0}.{1}.after-vr" -f (Split-Path $m.path -Leaf), $stamp)
        Copy-Item -LiteralPath $m.path -Destination $after
        if ($m.written -and (Get-Sha $m.path) -ne $m.written) { "note: $($m.path) was re-written by the game since the install; that version is kept as $after" }
    }
    Copy-Item -LiteralPath $m.backup -Destination $m.path -Force
}

if ($receipt.PSObject.Properties.Name -contains 'seededModBackup' -and $receipt.seededModBackup -and (Test-Path -LiteralPath $receipt.seededModBackup)) {
    Remove-Item -LiteralPath $receipt.seededModBackup -Confirm:$false   # E046: seeded by install.ps1
}
$bad = @()
if ((Get-Sha $receipt.exe.path) -ne $receipt.exe.sha256) { $bad += "$($receipt.exe.path) (executable hash changed)" }
foreach ($a in $receipt.added) { if (Test-Path -LiteralPath $a.path) { $bad += "$($a.path) still present" } }
foreach ($m in $receipt.modified) { if ((Get-Sha $m.path) -ne $m.sha256) { $bad += "$($m.path) does not match its original hash" } }
if ($receipt.runtimeLog -and -not $receipt.runtimeLog.existedBefore -and (Test-Path -LiteralPath $receipt.runtimeLog.path)) { $bad += "$($receipt.runtimeLog.path) still present" }
if ($bad.Count) { throw "Uninstall verification FAILED: $($bad -join '; '). Receipt kept: $receiptPath" }
Move-Item -LiteralPath $receiptPath -Destination (Join-Path $state "receipt.closed.$stamp.json")
"RaptureVR uninstalled and verified:"
"  executable sha256 unchanged: $($receipt.exe.sha256)"
foreach ($a in $receipt.added) { "  removed  $($a.path)" }
foreach ($m in $receipt.modified) { "  restored $($m.path)  sha256 $($m.sha256) (matches the original)" }
