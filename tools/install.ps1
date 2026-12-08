<#
RaptureVR installer (Phase 7, E040/D030). After it, starting Everybody's Gone to the Rapture normally from Steam
(no runner, no arguments) starts in VR with the shipped profile.

  install.ps1 [-GameRoot <dir>] [-Profile <ini>] [-BuildDir <dir>] [-GameCfg <file>] [-SkipGameCfg]
  install.ps1 -Status
  uninstall.ps1                     (separate script; restores everything listed in the receipt, hash-verified)

What it does, in this order:
  1. Refuses while the game runs, while an install or a dev deployment (tools/deploy.ps1) is open, on an unknown
     Rapture_Release.exe build (addresses are pinned to it), or when a target file already exists (it never
     overwrites a file it did not create).
  2. Writes the receipt (%LOCALAPPDATA%\RaptureVR\install\receipt.json) BEFORE touching anything, with the
     SHA-256 of every file it will change, so an interrupted install is still undone by uninstall.ps1.
  3. Copies into <game>\Bin64: dinput8.dll (the proxy), openxr_loader.dll, RaptureVR.ini (= the VR profile), and the
     VR panel art (assets/ui/*.png, E045) into <game>\Bin64\RaptureVR-ui\ (folder created and removed by uninstall).
  4. Backs up the game's user settings (Saved Games\Rapture\game.cfg) and sets what the headset runner set there:
     windowed (r_fullscreen=0), render size start value, antialiasing 0, anisotropy 1 (B007: the sys_spec groups stay as saved by the user).
Diagnostics stay off (they are keys in the profile). The focus pause, timer, AA hold etc. are profile keys too.
Files created later by the mod or the VR panel (settings files, logs) are not listed and never deleted, except
RaptureVR.log when it did not exist before the install.
#>
param(
    [string]$GameRoot,
    [string]$Profile,
    [string]$BuildDir,
    [string]$GameCfg = (Join-Path $env:USERPROFILE 'Saved Games\Rapture\game.cfg'),
    [switch]$SkipGameCfg,
    [ValidateRange(640, 8192)][int]$StartWidth = 2560,
    [ValidateRange(360, 8192)][int]$StartHeight = 1440,
    [switch]$Status
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$state = Join-Path $env:LOCALAPPDATA 'RaptureVR\install'
$receiptPath = Join-Path $state 'receipt.json'
$devReceipt = Join-Path $repo 'test-output\deploy\receipt.json'
$knownExe = '4B9E527DEA516E33C1C3C5EA10B99C3482B1B8BE20670F7F908C23C7FE4C1FEF'
if (-not $Profile) { $Profile = Join-Path $repo 'config\RaptureVR.vr-camera.ini' }
if (-not $BuildDir) { $BuildDir = Join-Path $repo 'build\Release' }

function Get-Sha([string]$path) { if (Test-Path -LiteralPath $path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash } else { $null } }

function Find-GameRoot {
    # Steam library folders from the registry + libraryfolders.vdf; first one that holds the game.
    $roots = @()
    foreach ($key in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam') {
        $p = Get-ItemProperty -Path $key -ErrorAction SilentlyContinue
        if ($p -and $p.SteamPath) { $roots += $p.SteamPath }
        if ($p -and $p.InstallPath) { $roots += $p.InstallPath }
    }
    $libraries = @()
    foreach ($r in ($roots | Select-Object -Unique)) {
        $libraries += $r
        $vdf = Join-Path $r 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $vdf) {
            foreach ($m in [regex]::Matches([IO.File]::ReadAllText($vdf), '"path"\s+"([^"]+)"')) { $libraries += ($m.Groups[1].Value -replace '\\\\', '\') }
        }
    }
    $libraries += 'D:\SteamLibrary'
    foreach ($l in ($libraries | Select-Object -Unique)) {
        $candidate = Join-Path $l 'steamapps\common\Rapture'
        if (Test-Path -LiteralPath (Join-Path $candidate 'Bin64\Rapture_Release.exe')) { return $candidate }
    }
    return $null
}

if (-not $GameRoot) { $GameRoot = Find-GameRoot }
if (-not $GameRoot) { throw 'Everybody''s Gone to the Rapture not found in the Steam libraries; pass -GameRoot.' }
$bin = Join-Path $GameRoot 'Bin64'
$exe = Join-Path $bin 'Rapture_Release.exe'
$targets = [ordered]@{
    dll    = Join-Path $bin 'dinput8.dll'
    loader = Join-Path $bin 'openxr_loader.dll'
    ini    = Join-Path $bin 'RaptureVR.ini'
}
$ngxDll = Join-Path $BuildDir 'nvngx_dlss.dll'
if (Test-Path -LiteralPath $ngxDll) { $targets['ngx'] = Join-Path $bin 'nvngx_dlss.dll' }
$log = Join-Path $bin 'RaptureVR.log'
# E045: VR panel art (optional; the panel keeps its plain look without it).
$uiDir = Join-Path $bin 'RaptureVR-ui'
$uiArt = @(Get-ChildItem -LiteralPath (Join-Path (Split-Path -Parent $PSScriptRoot) 'assets\ui') -Filter '*.png' -File -ErrorAction SilentlyContinue)
foreach ($f in $uiArt) { $targets["ui:$($f.Name)"] = Join-Path $uiDir $f.Name }

if ($Status) {
    "game root:      $GameRoot"
    "game running:   $([bool](Get-Process Rapture_Release -ErrorAction SilentlyContinue))"
    "install open:   $(Test-Path $receiptPath)  ($receiptPath)"
    "dev deploy open: $(Test-Path $devReceipt)"
    "exe sha256:     $(Get-Sha $exe) (known build: $((Get-Sha $exe) -eq $knownExe))"
    foreach ($k in $targets.Keys) { "{0,-15} present={1} {2}" -f $k, (Test-Path -LiteralPath $targets[$k]), (Get-Sha $targets[$k]) }
    "game.cfg sha256: $(Get-Sha $GameCfg)"
    return
}

if (Get-Process Rapture_Release -ErrorAction SilentlyContinue) { throw 'Rapture_Release.exe is running; close the game first.' }
if (Test-Path $receiptPath) { throw "RaptureVR is already installed (receipt $receiptPath). Run tools\uninstall.ps1 first." }
if (Test-Path $devReceipt) { throw "A dev deployment (tools\deploy.ps1) is open: $devReceipt. Let its owner restore it first." }
if ((Get-Sha $exe) -ne $knownExe) { throw "Rapture_Release.exe is not the build RaptureVR was made for (sha256 $(Get-Sha $exe)); refusing." }
$sources = [ordered]@{
    dll    = Join-Path $BuildDir 'dinput8.dll'
    loader = Join-Path $BuildDir 'openxr_loader.dll'
    ini    = (Resolve-Path -LiteralPath $Profile).Path
}
if (Test-Path -LiteralPath $ngxDll) { $sources['ngx'] = $ngxDll }
foreach ($f in $uiArt) { $sources["ui:$($f.Name)"] = $f.FullName }
if ($uiArt.Count -and (Test-Path -LiteralPath $uiDir)) { throw "Refusing to use existing $uiDir (not created by this installer)." }
foreach ($k in $sources.Keys) { if (-not (Test-Path -LiteralPath $sources[$k])) { throw "Missing $k source: $($sources[$k])" } }
foreach ($k in $targets.Keys) { if (Test-Path -LiteralPath $targets[$k]) { throw "Refusing to overwrite existing $($targets[$k]) (not created by this installer)." } }
$iniText = [IO.File]::ReadAllText($sources.ini)
if ($iniText -notmatch '(?m)^\s*VrCamera\s*=\s*1' -or $iniText -notmatch '(?m)^\s*SafeMode\s*=\s*0') { throw "Profile $($sources.ini) is not a VR profile (needs SafeMode=0, VrCamera=1)." }
if (-not $SkipGameCfg -and -not (Test-Path -LiteralPath $GameCfg)) {
    throw "Game settings $GameCfg not found. Start the game once without the mod (it creates the file), or pass -SkipGameCfg."
}

New-Item -ItemType Directory -Force $state | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$receipt = [ordered]@{
    tool       = 'RaptureVR tools/install.ps1'
    created    = (Get-Date).ToUniversalTime().ToString('s') + 'Z'
    gameRoot   = $GameRoot
    exe        = [ordered]@{ path = $exe; sha256 = Get-Sha $exe }
    added      = @()
    runtimeLog = [ordered]@{ path = $log; existedBefore = (Test-Path -LiteralPath $log) }
    modified   = @()
    createdDirs = @()
}
if ($uiArt.Count) { $receipt.createdDirs += $uiDir }
foreach ($k in $targets.Keys) { $receipt.added += [ordered]@{ role = $k; path = $targets[$k]; source = $sources[$k]; sha256 = Get-Sha $sources[$k] } }
$cfgBackup = Join-Path $state "game.cfg.$stamp.orig"
if (-not $SkipGameCfg) {
    Copy-Item -LiteralPath $GameCfg -Destination $cfgBackup
    if ((Get-Sha $cfgBackup) -ne (Get-Sha $GameCfg)) { throw 'game.cfg backup does not match; nothing changed.' }
    $receipt.modified += [ordered]@{ role = 'game.cfg'; path = $GameCfg; backup = $cfgBackup; sha256 = Get-Sha $GameCfg; written = $null }
    # E046: the mod's GameCfgPreset keeps the original in %LOCALAPPDATA%\RaptureVR\gamecfg; seed it with the real original.
    $modCfgDir = Join-Path $env:LOCALAPPDATA 'RaptureVR\gamecfg'; $modCfg = Join-Path $modCfgDir 'game.cfg.before-vr'
    if (-not (Test-Path -LiteralPath $modCfg)) { New-Item -ItemType Directory -Force $modCfgDir | Out-Null; Copy-Item -LiteralPath $GameCfg -Destination $modCfg; $receipt.seededModBackup = $modCfg }
}
# Receipt first: an interrupted install is still undone by uninstall.ps1.
$receipt | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $receiptPath -Encoding utf8

if ($uiArt.Count) { New-Item -ItemType Directory -Path $uiDir | Out-Null }
foreach ($k in $targets.Keys) {
    Copy-Item -LiteralPath $sources[$k] -Destination $targets[$k]
    if ((Get-Sha $targets[$k]) -ne (Get-Sha $sources[$k])) { throw "Copy of $k does not match its source; run tools\uninstall.ps1." }
}

if (-not $SkipGameCfg) {
    # The values tools/run-trace.ps1 sets for the headset runs (-LowestGraphics -Windowed -RenderWidth/-RenderHeight).
    # The game re-generates game.cfg on exit and keeps them; the mod resizes to the SteamVR-derived size at runtime.
    $text = [IO.File]::ReadAllText($GameCfg)
    $set = {
        param([string]$pattern, [string]$name, [string]$value)
        if ([regex]::IsMatch($text, "(?mi)^($pattern)\s*=\s*\S+")) {
            $script:text = [regex]::Replace($text, "(?mi)^($pattern)(\s*=\s*)\S+", ('${1}${2}' + $value))
        } else { $script:text = $text.TrimEnd() + "`r`n$name = $value`r`n" }
    }
    # B007 (2026-11-25): sys_spec* are no longer set to 1; the graphics quality saved by the user stays.
    & $set 'r_antialiasingmode' 'r_antialiasingmode' '0'
    & $set 'r_TexMinAnisotropy' 'r_TexMinAnisotropy' '1'
    & $set 'r_TexMaxAnisotropy' 'r_TexMaxAnisotropy' '1'
    & $set 'r_fullscreen' 'r_fullscreen' '0'
    & $set 'r_Width' 'r_Width' "$StartWidth"
    & $set 'r_Height' 'r_Height' "$StartHeight"
    [IO.File]::WriteAllText($GameCfg, $text)
    $receipt.modified[0].written = Get-Sha $GameCfg
    $receipt | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $receiptPath -Encoding utf8
}
"RaptureVR installed into $bin"
foreach ($a in $receipt.added) { "  added    $($a.path)  $($a.sha256)" }
foreach ($m in $receipt.modified) { "  modified $($m.path)  (backup $($m.backup), original $($m.sha256))" }
"receipt: $receiptPath"
"Start the game from Steam as usual (SteamVR running, headset on). Undo with: tools\uninstall.ps1"
