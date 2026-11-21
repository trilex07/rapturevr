<# E040: L3 check of the installed mod with a plain Steam start (no runner, no arguments, no profile copy).
   Holds the shared lab lock for the whole cycle: install.ps1 -> steam://rungameid/417880 -> Enter at the start
   menu (the only input, game window in front) -> running scene for -SceneSeconds -> close the game ->
   archive Game.log / RaptureVR.log / game.cfg -> uninstall.ps1 (hash-verified) -> release the lock.
   RaptureVR.log is read only after the game has exited (a live reader blocks the proxy).
#>
param([Parameter(Mandatory)][ValidatePattern('^[a-z0-9-]+$')][string]$EvidenceName,
      [ValidateRange(20, 600)][int]$SceneSeconds = 60,
      # E046: like a TrilexModInstaller install: files in Bin64 only (install.ps1 -SkipGameCfg); the mod's GameCfgPreset
      # edits game.cfg itself. Afterwards game.cfg is restored from the pre-run copy (hash-checked) and the mod's
      # %LOCALAPPDATA%\RaptureVR\gamecfg folder is removed if this run created it.
      [switch]$FilesOnly)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$gameRoot = 'D:\SteamLibrary\steamapps\common\Rapture'
$lockTool = 'C:\Users\Trilex\vr-test-coordination\20261110\lab-lock.py'
$owner = 'rapturevr-e040-plain-launch'
$output = Join-Path $repo "test-output\matrix\$EvidenceName"
$gameCfg = Join-Path $env:USERPROFILE 'Saved Games\Rapture\game.cfg'
if (Test-Path $output) { throw "Evidence already exists: $output" }
if (Get-Process Rapture_Release,BorderlandsPreSequel,Wonderlands,Borderlands3,DarknessII,Singularity -ErrorAction SilentlyContinue) { throw 'A game is already running; refusing the shared lab.' }
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class PlainLaunchInput {
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
 [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
 [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
 [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr process);
 [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
 [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint from, uint to, bool attach);
 [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
 [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
}
'@
function Focus-Game {
    $p = Get-Process Rapture_Release -ErrorAction SilentlyContinue
    if (-not $p -or $p.MainWindowHandle -eq 0) { throw 'Game window missing.' }
    if ([PlainLaunchInput]::IsIconic($p.MainWindowHandle)) { [PlainLaunchInput]::ShowWindow($p.MainWindowHandle, 9) | Out-Null }
    for ($i = 0; $i -lt 3 -and [PlainLaunchInput]::GetForegroundWindow() -ne $p.MainWindowHandle; ++$i) {
        $fg = [PlainLaunchInput]::GetWindowThreadProcessId([PlainLaunchInput]::GetForegroundWindow(), [IntPtr]::Zero)
        $me = [PlainLaunchInput]::GetCurrentThreadId(); $att = $false
        try {
            if ($fg -and $fg -ne $me) { $att = [PlainLaunchInput]::AttachThreadInput($me, $fg, $true) }
            [PlainLaunchInput]::BringWindowToTop($p.MainWindowHandle) | Out-Null
            [PlainLaunchInput]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
        } finally { if ($att) { [PlainLaunchInput]::AttachThreadInput($me, $fg, $false) | Out-Null } }
        Start-Sleep -Milliseconds 700
    }
    if ([PlainLaunchInput]::GetForegroundWindow() -ne $p.MainWindowHandle) { throw 'Game has no foreground; input refused.' }
}
function Press-Enter {
    Focus-Game
    # E056: no SetCursorPos(0,0) any more: the window is larger than the monitor (client origin off-screen), so (0,0) lies
    # inside the game's menu; a manual Enter without moving the cursor started the level, the runner's 8 did not.
    Start-Sleep -Milliseconds 200
    try { [PlainLaunchInput]::keybd_event(0x0D, 0x1C, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 400 }
    finally { [PlainLaunchInput]::keybd_event(0x0D, 0x1C, 2, [UIntPtr]::Zero) }
}
$leaseText = & python $lockTool acquire --owner $owner
if ($LASTEXITCODE -ne 0) { throw "Lab acquisition refused: $leaseText" }
$lease = $leaseText | ConvertFrom-Json
$installed = $false; $ownedPid = $null; $cleanupOK = $false
New-Item -ItemType Directory -Force $output | Out-Null
try {
    (Get-FileHash -LiteralPath $gameCfg -Algorithm SHA256).Hash | Set-Content (Join-Path $output 'game-cfg-before-sha256.txt')
    $cfgDir = Join-Path $env:LOCALAPPDATA 'RaptureVR\gamecfg'
    $cfgDirExisted = Test-Path $cfgDir
    Copy-Item -LiteralPath $gameCfg -Destination (Join-Path $output 'game.cfg.before-run') -Force
    if ($FilesOnly) { & "$PSScriptRoot\install.ps1" -GameRoot $gameRoot -SkipGameCfg | Tee-Object -FilePath (Join-Path $output 'install.txt') }
    else { & "$PSScriptRoot\install.ps1" -GameRoot $gameRoot | Tee-Object -FilePath (Join-Path $output 'install.txt') }
    $installed = $true
    Copy-Item (Join-Path $gameRoot 'Bin64\RaptureVR.ini') (Join-Path $output 'installed-RaptureVR.ini')
    Copy-Item $gameCfg (Join-Path $output 'game.cfg.installed')
    $launched = Get-Date
    Start-Process 'steam://rungameid/417880'
    $deadline = (Get-Date).AddSeconds(120)
    do { Start-Sleep -Seconds 2; $process = Get-Process Rapture_Release -ErrorAction SilentlyContinue } while (-not $process -and (Get-Date) -lt $deadline)
    if (-not $process) { throw 'Steam did not start Rapture.' }
    $ownedPid = @($process)[0].Id
    $cmd = (Get-CimInstance Win32_Process -Filter "ProcessId=$ownedPid").CommandLine
    "game pid=$ownedPid started $(Get-Date -Format T) commandLine=$cmd" | Tee-Object -FilePath (Join-Path $output 'launch.txt')
    Start-Sleep -Seconds 37
    $gameLog = Join-Path $gameRoot 'Game.log'
    for ($a = 0; $a -lt 8; ++$a) {
        if ((Get-Item $gameLog).LastWriteTime -gt $launched -and (Select-String $gameLog -Pattern 'Loading level|Registering TPS Extensions|Serializing scenic route manager' -Quiet)) { break }
        Press-Enter; "START attempt=$a $(Get-Date -Format T)"; Start-Sleep -Seconds 8
    }
    if (-not (Select-String $gameLog -Pattern 'Loading level|Registering TPS Extensions|Serializing scenic route manager' -Quiet)) { throw 'Level loading not confirmed.' }
    $deadline = (Get-Date).AddSeconds(240 + $SceneSeconds); $stable = $null; $lastResume = (Get-Date).AddSeconds(-60)
    while ((Get-Date) -lt $deadline) {
        if (-not (Get-Process -Id $ownedPid -ErrorAction SilentlyContinue)) { throw 'Game exited before the scene window completed.' }
        $text = Get-Content $gameLog -Raw
        $mmrm = [Math]::Max($text.LastIndexOf('MMRM: done'), $text.LastIndexOf('Serializing scenic route manager'))   # E056: a save loads through Continue, no MMRM line
        $last = [regex]::Matches($text, 'e_Render = ([01])') | Select-Object -Last 1
        if ($mmrm -ge 0 -and $last -and $last.Groups[1].Value -eq '1') {
            if (-not $stable) { $stable = Get-Date; "running scene from $(Get-Date -Format T)" }
            if (((Get-Date) - $stable).TotalSeconds -ge $SceneSeconds) { "scene window of $SceneSeconds s complete $(Get-Date -Format T)"; break }
        } else {
            $stable = $null
            if ($mmrm -ge 0 -and $last -and ((Get-Date) - $lastResume).TotalSeconds -ge 30) { Press-Enter; $lastResume = Get-Date; "resume after MMRM $(Get-Date -Format T)" }
        }
        Start-Sleep -Seconds 3
    }
    if (-not $stable -or ((Get-Date) - $stable).TotalSeconds -lt $SceneSeconds) { throw 'Running scene window not reached.' }
} finally {
    try {
        $p = $null
        if ($ownedPid) { $p = Get-Process -Id $ownedPid -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -eq 'Rapture_Release' } }
        if ($p) { $p.CloseMainWindow() | Out-Null; if (-not $p.WaitForExit(30000)) { throw 'Game did not close; keep lease and install for recovery.' } }
        foreach ($rel in 'Game.log', 'Bin64\RaptureVR.log') { $f = Join-Path $gameRoot $rel; if (Test-Path $f) { Copy-Item $f (Join-Path $output (Split-Path $rel -Leaf)) -Force } }
        if (Test-Path $gameCfg) { Copy-Item $gameCfg (Join-Path $output 'game.cfg.after-game') -Force }
        if ($installed -or (Test-Path (Join-Path $env:LOCALAPPDATA 'RaptureVR\install\receipt.json'))) {
            & "$PSScriptRoot\uninstall.ps1" | Tee-Object -FilePath (Join-Path $output 'uninstall.txt')
        }
        if ($FilesOnly) {
            $before = Join-Path $output 'game.cfg.before-run'
            Copy-Item -LiteralPath $before -Destination $gameCfg -Force
            if ((Get-FileHash -LiteralPath $gameCfg -Algorithm SHA256).Hash -ne (Get-FileHash -LiteralPath $before -Algorithm SHA256).Hash) { throw 'game.cfg restore mismatch' }
            if (-not $cfgDirExisted -and (Test-Path $cfgDir)) { Copy-Item $cfgDir (Join-Path $output 'mod-gamecfg-backup') -Recurse -Force; Remove-Item -LiteralPath $cfgDir -Recurse -Force -Confirm:$false }
            'game.cfg restored from the pre-run copy (FilesOnly)'
        }
        (Get-FileHash -LiteralPath $gameCfg -Algorithm SHA256).Hash | Set-Content (Join-Path $output 'game-cfg-after-uninstall-sha256.txt')
        $cleanupOK = $true
    } finally {
        if ($cleanupOK) { & python $lockTool release --owner $owner --token $lease.token; if ($LASTEXITCODE -ne 0) { throw 'Lab release failed.' } }
        else { Write-Warning "Cleanup incomplete. Lab owner=$owner token=$($lease.token); do not take over." }
    }
}
$log = Join-Path $output 'RaptureVR.log'
if (Test-Path $log) {
    "--- RaptureVR.log summary"
    Select-String $log -Pattern 'game-cfg:|render-size:|winsize:|runtime recommends|xr-screen: ready|eye images resized|focus:|timer:|decalfix|aa-hold|fovea: |xr-icon|prompt-draw: (armed|prompt shown)' |
        Select-Object -First 40 | ForEach-Object { $_.Line }
    Select-String $log -Pattern 'xr-projection: projected=' | Select-Object -Last 6 | ForEach-Object { $_.Line }
}
