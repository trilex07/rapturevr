<#
Guarded, reversible deployment into the Rapture install.

  deploy.ps1 deploy  [-Proxy [-Ini <file>]] [-SystemCfgAppend <file>] [-UserCfg <file>]
  deploy.ps1 restore
  deploy.ps1 status

deploy writes a receipt before touching anything; restore undoes exactly what the
receipt lists and verifies hashes. Refuses while the game runs, while a receipt is
already open, on an unknown executable, or when a target file already exists.
The receipt and backups live under test-output/ (ignored by git).
#>
param(
    [Parameter(Mandatory, Position = 0)][ValidateSet('deploy', 'restore', 'status')][string]$Action,
    [switch]$Proxy,
    [switch]$OpenXR,
    [string]$SystemCfgAppend,
    [string]$Ini,
    [string]$UserCfg,
    [string]$GameRoot = 'D:\SteamLibrary\steamapps\common\Rapture',
    [string]$Config = 'Release'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$state = Join-Path $repo 'test-output\deploy'
$receiptPath = Join-Path $state 'receipt.json'
$exe = Join-Path $GameRoot 'Bin64\Rapture_Release.exe'
$knownExe = '4B9E527DEA516E33C1C3C5EA10B99C3482B1B8BE20670F7F908C23C7FE4C1FEF'
$watched = @($exe, (Join-Path $GameRoot 'autoexec.cfg'), (Join-Path $GameRoot 'system.cfg'))

function Get-Sha([string]$path) { if (Test-Path $path) { (Get-FileHash $path -Algorithm SHA256).Hash } else { $null } }
function Assert-Stopped { if (Get-Process Rapture_Release -ErrorAction SilentlyContinue) { throw 'Rapture_Release.exe is running; close the game first.' } }

if ($Action -eq 'status') {
    "game running: $([bool](Get-Process Rapture_Release -ErrorAction SilentlyContinue))"
    "receipt open: $(Test-Path $receiptPath)"
    foreach ($f in $watched) { "$(Get-Sha $f)  $f" }
    foreach ($n in 'dinput8.dll', 'RaptureVR.ini', 'RaptureVR.log', 'openxr_loader.dll') { "$n present: $(Test-Path (Join-Path $GameRoot "Bin64\$n"))" }
    return
}

Assert-Stopped

if ($Action -eq 'deploy') {
    if (Test-Path $receiptPath) { throw "A deployment is already open ($receiptPath). Run restore first." }
    # E040: the user install (tools/install.ps1) owns the same Bin64 files; lab runs need tools/uninstall.ps1 first.
    if (Test-Path (Join-Path $env:LOCALAPPDATA 'RaptureVR\install\receipt.json')) { throw 'RaptureVR is installed (tools/install.ps1); run tools/uninstall.ps1 before a lab deployment.' }
    if (-not $Proxy -and -not $SystemCfgAppend -and -not $UserCfg) { throw 'Nothing to deploy: pass -Proxy, -SystemCfgAppend and/or -UserCfg.' }
    if ((Get-Sha $exe) -ne $knownExe) { throw 'Executable fingerprint is not the profiled build; refusing.' }
    New-Item -ItemType Directory -Force $state | Out-Null

    $receipt = [ordered]@{
        created  = (Get-Date).ToUniversalTime().ToString('s') + 'Z'
        gameRoot = $GameRoot
        before   = @($watched | ForEach-Object { [ordered]@{ path = $_; sha256 = Get-Sha $_ } })
        added    = @()
        modified = @()
    }

    $plan = @()
    if ($Proxy) {
        $dll = Join-Path $repo "build\$Config\dinput8.dll"
        if (-not (Test-Path $dll)) { throw "Build output missing: $dll" }
        $plan += , @($dll, (Join-Path $GameRoot 'Bin64\dinput8.dll'))
        $plan += , @($(if ($Ini) { (Resolve-Path $Ini).Path } else { Join-Path $repo 'config\RaptureVR.ini' }), (Join-Path $GameRoot 'Bin64\RaptureVR.ini'))
        $log = Join-Path $GameRoot 'Bin64\RaptureVR.log'
        if (Test-Path $log) { throw "Refusing to overwrite existing $log" }
        $receipt.added += $log   # written by the proxy at runtime; removed on restore
    }
    if ($OpenXR) {
        $loader = Join-Path $repo "build\$Config\openxr_loader.dll"
        if (-not (Test-Path $loader)) { throw 'OpenXR loader build output missing.' }
        $plan += , @($loader, (Join-Path $GameRoot 'Bin64\openxr_loader.dll'))
        $ngx = Join-Path $repo "build\$Config\nvngx_dlss.dll"
        if (Test-Path $ngx) { $plan += , @($ngx, (Join-Path $GameRoot 'Bin64\nvngx_dlss.dll')) }
    }
    # user.cfg in the game root is read by the engine before the renderer starts.
    if ($UserCfg) { $plan += , @((Resolve-Path $UserCfg).Path, (Join-Path $GameRoot 'user.cfg')) }
    foreach ($pair in $plan) { if (Test-Path $pair[1]) { throw "Refusing to overwrite existing $($pair[1])" } }

    $cfg = Join-Path $GameRoot 'system.cfg'
    if ($SystemCfgAppend) {
        if (-not (Test-Path $SystemCfgAppend)) { throw "Missing $SystemCfgAppend" }
        $backup = Join-Path $state 'system.cfg.orig'
        Copy-Item $cfg $backup -Force
        $receipt.modified += [ordered]@{ path = $cfg; backup = $backup; sha256 = Get-Sha $cfg }
    }

    # Receipt first, so an interrupted deploy is still restorable.
    foreach ($pair in $plan) { $receipt.added += $pair[1] }
    $receipt | ConvertTo-Json -Depth 5 | Set-Content $receiptPath -Encoding utf8

    foreach ($pair in $plan) { Copy-Item $pair[0] $pair[1] }
    if ($SystemCfgAppend) {
        $original = [IO.File]::ReadAllText($cfg)
        $extra = [IO.File]::ReadAllText((Resolve-Path $SystemCfgAppend))
        [IO.File]::WriteAllText($cfg, $original.TrimEnd() + "`r`n`r`n-- RaptureVR experiment, removed by tools/deploy.ps1 restore`r`n" + $extra.Trim() + "`r`n")
    }
    "deployed. added=$($receipt.added.Count) modified=$($receipt.modified.Count) receipt=$receiptPath"
    return
}

# restore
if (-not (Test-Path $receiptPath)) { throw 'No open deployment receipt; nothing to restore.' }
$receipt = Get-Content $receiptPath -Raw | ConvertFrom-Json
foreach ($m in $receipt.modified) {
    if ((Get-Sha $m.backup) -ne $m.sha256) { throw "Backup of $($m.path) does not match its recorded hash; restore by hand." }
    Copy-Item $m.backup $m.path -Force
}
foreach ($a in $receipt.added) { if (Test-Path $a) { Remove-Item $a -Confirm:$false } }
$bad = @()
foreach ($b in $receipt.before) { if ((Get-Sha $b.path) -ne $b.sha256) { $bad += $b.path } }
foreach ($a in $receipt.added) { if (Test-Path $a) { $bad += $a } }
if ($bad.Count) { throw "Restore verification FAILED for: $($bad -join ', ')" }
Move-Item $receiptPath (Join-Path $state ("receipt.closed.{0}.json" -f (Get-Date -Format 'yyyyMMdd-HHmmss')))
"restored and verified: $($receipt.before.Count) hashes match, $($receipt.added.Count) added files absent."
