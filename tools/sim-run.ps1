<# E057: L2 lab run against the simulated PSVR2 OpenXR runtime (tools/xrsim, rapture_xrsim64.dll) - no headset needed.
   Same cycle as plain-launch-check.ps1 (lab lock -> install.ps1 -> plain Steam start -> START -> scene -> close ->
   archive logs -> uninstall.ps1 hash-verified -> release), plus:
     * the installed Bin64\RaptureVR.ini gets XrRuntimeJson=<sim manifest> (the mod sets XR_RUNTIME_JSON for its own
       process, so a Steam start reaches the simulator), GpuProfile=1, FoveationGpuTiming=1, an evidence-local
       VrSettingsFile (the user's panel file is not read or written) and every -Set Key=Value;
     * the simulator's state dir is test-output\matrix\<name>\sim (startup.txt: recommended size, refresh; xrsim.log;
       capture\*.png);
     * -Script lines "<seconds after the scene is stable> <xrsim command>" are written to sim\command.txt on time.
   The simulator paces xrWaitFrame at 90 Hz, keeps the session FOCUSED and composites only on capture frames, so
   the SteamVR compositor's own GPU cost is NOT in these numbers (L2).
   RaptureVR.log is read only after the game has exited.
#>
param([Parameter(Mandatory)][ValidatePattern('^[a-z0-9-]+$')][string]$EvidenceName,
      [ValidateRange(20, 900)][int]$SceneSeconds = 60,
      [string[]]$Set = @(),
      [string]$SetList = '',   # 'Key=Value|Key=Value' (for callers that start this script with powershell -File)
      [string[]]$Script = @(),
      [string]$ScriptFile = '',
      [string]$RecommendedSize = '2676x2728',
      [double]$RefreshHz = 90,
      # E057/E059: the engine keeps its eye targets at the game.cfg size; WxH = eye-size cache for this run (the mod
      # writes it into game.cfg at start), 'first' = no cache (EyeSizeFirstStart), empty = keep the current cache.
      [string]$EyeSize = '',
      # free = 90 Hz pacing like a headset; turbo = no pacing (frame time = real cost at full GPU clocks).
      [ValidateSet('free','turbo')][string]$Pace = 'free',
      # E060: 'fx,fy' = park the cursor at this fraction of the game's client area before START (e.g. 0.32,0.10 =
      # KONTYNUUJ); at eye sizes >= 3208 px the hovered item overrode the keyboard selection. Empty = cursor to (0,0).
      [string]$StartHover = '',
      # E067 (lab): 1 = NOWA GRA (Up x4 to the top item, then Down x StartDown, Enter, then Right + Enter = Potwierdz in the
      # confirmation dialog), so the user's save must be backed up and restored by the caller (New Game autosaves).
      [ValidateRange(0, 3)][int]$StartDown = 0,
      # E078: 1 = once the scene is running, a pause menu opened by the run itself is left alone (the resume step below would
      # press Enter on the menu - with StartDown 1 that starts a New Game again).
      [ValidateRange(0, 1)][int]$NoAutoResume = 0)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$gameRoot = 'D:\SteamLibrary\steamapps\common\Rapture'
$lockTool = 'C:\Users\Trilex\vr-test-coordination\20261110\lab-lock.py'
$owner = 'rapturevr-e057-sim'
$output = Join-Path $repo "test-output\matrix\$EvidenceName"
$simDir = Join-Path $output 'sim'
$simDll = Join-Path $repo 'build-xrsim\Release\rapture_xrsim64.dll'
$gameCfg = Join-Path $env:USERPROFILE 'Saved Games\Rapture\game.cfg'
if (Test-Path $output) { throw "Evidence already exists: $output" }
if (-not (Test-Path $simDll)) { throw "Simulator not built: $simDll (cmake -S tools/xrsim -B build-xrsim ...)" }
if (Get-Process Rapture_Release,BorderlandsPreSequel,Wonderlands,Borderlands3,DarknessII,Singularity -ErrorAction SilentlyContinue) { throw 'A game is already running; refusing the shared lab.' }
if ($RecommendedSize -notmatch '^(\d+)x(\d+)$') { throw 'RecommendedSize must be WxH' }
$rec = "recsize $($Matches[1]) $($Matches[2])"
if ($ScriptFile) { $Script = @($Script) + @(Get-Content -LiteralPath $ScriptFile | Where-Object { $_ -match '\S' -and $_ -notmatch '^\s*#' }) }
$steps = foreach ($line in $Script) {
    if ($line -notmatch '^\s*(\d+(\.\d+)?)\s+(.+)$') { throw "Script line must be '<seconds> <command>': $line" }
    [pscustomobject]@{ At = [double]$Matches[1]; Command = $Matches[3] }
}
$steps = @($steps | Sort-Object At)
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class SimLaunchInput {
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
 [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
 [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
 [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr process);
 [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
 [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint from, uint to, bool attach);
 [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
 [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
 [DllImport("kernel32.dll")] public static extern ulong GetTickCount64();
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
 [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
 [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
 [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
 [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
}
'@
function Focus-Game {
    $p = Get-Process Rapture_Release -ErrorAction SilentlyContinue
    if (-not $p -or $p.MainWindowHandle -eq 0) { throw 'Game window missing.' }
    if ([SimLaunchInput]::IsIconic($p.MainWindowHandle)) { [SimLaunchInput]::ShowWindow($p.MainWindowHandle, 9) | Out-Null }
    for ($i = 0; $i -lt 3 -and [SimLaunchInput]::GetForegroundWindow() -ne $p.MainWindowHandle; ++$i) {
        $fg = [SimLaunchInput]::GetWindowThreadProcessId([SimLaunchInput]::GetForegroundWindow(), [IntPtr]::Zero)
        $me = [SimLaunchInput]::GetCurrentThreadId(); $att = $false
        try {
            if ($fg -and $fg -ne $me) { $att = [SimLaunchInput]::AttachThreadInput($me, $fg, $true) }
            [SimLaunchInput]::BringWindowToTop($p.MainWindowHandle) | Out-Null
            [SimLaunchInput]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
        } finally { if ($att) { [SimLaunchInput]::AttachThreadInput($me, $fg, $false) | Out-Null } }
        Start-Sleep -Milliseconds 700
    }
    if ([SimLaunchInput]::GetForegroundWindow() -ne $p.MainWindowHandle) { throw 'Game has no foreground; input refused.' }
}
function Press-Enter {
    # With a FOCUSED (simulated) session XrPad connects the controller pad and the menu follows the pad: the
    # simulated right controller's A (= pad A while the laser is off the menu) starts/continues as well as Enter.
    if (Test-Path $simDir) {
        # The real mouse cursor hovers a menu item (WYJSCIE in e57-sim3): move the selection to the top item
        # (KONTYNUUJ) with the simulated left stick, then A. No keyboard Enter here (it could confirm WYJSCIE).
        # e57-sim4: the stick did not move it, A confirmed the hovered item. Keyboard Up x4 (to KONTYNUUJ), then Enter.
        Focus-Game
        # E060: with eyes >= ~3200 px the hovered item under the cursor overrode the keyboard selection (e60-q120/-f120:
        # NOWA GRA stayed selected). The scaled left-eye mirror keeps (0,0) in the black margin, away from menu items.
        if ($StartHover -match '^([\d.]+),([\d.]+)$') {
            $h = (Get-Process Rapture_Release).MainWindowHandle; $rc = New-Object SimLaunchInput+RECT; $pt = New-Object SimLaunchInput+POINT
            [SimLaunchInput]::GetClientRect($h, [ref]$rc) | Out-Null; [SimLaunchInput]::ClientToScreen($h, [ref]$pt) | Out-Null
            [SimLaunchInput]::SetCursorPos([int]($pt.X + [double]$Matches[1] * $rc.Right), [int]($pt.Y + [double]$Matches[2] * $rc.Bottom)) | Out-Null
        } else { [SimLaunchInput]::SetCursorPos(0, 0) | Out-Null }
        Start-Sleep -Milliseconds 150
        for ($i = 0; $i -lt 4; ++$i) {
            [SimLaunchInput]::keybd_event(0x26, 0x48, 1, [UIntPtr]::Zero); Start-Sleep -Milliseconds 120
            [SimLaunchInput]::keybd_event(0x26, 0x48, 3, [UIntPtr]::Zero); Start-Sleep -Milliseconds 350
        }
        for ($i = 0; $i -lt $StartDown; ++$i) {
            [SimLaunchInput]::keybd_event(0x28, 0x50, 1, [UIntPtr]::Zero); Start-Sleep -Milliseconds 120
            [SimLaunchInput]::keybd_event(0x28, 0x50, 3, [UIntPtr]::Zero); Start-Sleep -Milliseconds 350
        }
        $script:startPresses++
        Save-Screen "start-selected-$(Get-Date -Format HHmmss)"
        try { [SimLaunchInput]::keybd_event(0x0D, 0x1C, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 400 }
        finally { [SimLaunchInput]::keybd_event(0x0D, 0x1C, 2, [UIntPtr]::Zero) }
        if ($StartDown -gt 0) {
            # E067: "Na pewno chcesz rozpoczac nowa gre?" opens with Wstecz selected: Right -> Potwierdz, Enter.
            Start-Sleep -Milliseconds 1800
            [SimLaunchInput]::keybd_event(0x27, 0x4D, 1, [UIntPtr]::Zero); Start-Sleep -Milliseconds 120
            [SimLaunchInput]::keybd_event(0x27, 0x4D, 3, [UIntPtr]::Zero); Start-Sleep -Milliseconds 400
            Save-Screen "start-confirm-$(Get-Date -Format HHmmss)"
            try { [SimLaunchInput]::keybd_event(0x0D, 0x1C, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 400 }
            finally { [SimLaunchInput]::keybd_event(0x0D, 0x1C, 2, [UIntPtr]::Zero) }
        }
        return
    }
    Focus-Game
    Start-Sleep -Milliseconds 200
    try { [SimLaunchInput]::keybd_event(0x0D, 0x1C, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 400 }
    finally { [SimLaunchInput]::keybd_event(0x0D, 0x1C, 2, [UIntPtr]::Zero) }
}
function Save-Screen([string]$name) {
    # Desktop screenshot (the monitor shows the left eye through XrMirrorLeftEye) - START diagnostics.
    try {
        Add-Type -AssemblyName System.Windows.Forms, System.Drawing
        $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
        $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
        $g = [System.Drawing.Graphics]::FromImage($bmp); $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size)
        $bmp.Save((Join-Path $output "screen-$name.png"), [System.Drawing.Imaging.ImageFormat]::Png); $g.Dispose(); $bmp.Dispose()
    } catch { "screenshot failed: $_" }
}
function Set-IniKey([string]$path, [string]$key, [string]$value) {
    $lines = [System.Collections.Generic.List[string]](Get-Content -LiteralPath $path)
    $done = $false
    for ($i = 0; $i -lt $lines.Count; ++$i) { if ($lines[$i] -match "^\s*$([regex]::Escape($key))\s*=") { $lines[$i] = "$key=$value"; $done = $true } }
    if (-not $done) { $lines.Add("$key=$value") }
    [System.IO.File]::WriteAllLines($path, $lines, [System.Text.Encoding]::ASCII)
}
function Send-CvarStep([string]$name, [string]$value) {
    # E057 in-run A/B: the mod's CvarAb poller (INI CvarAb=1, CvarAbCapture=0) reads one 'name intvalue' per request file.
    $dir = Join-Path $env:LOCALAPPDATA 'RaptureVR\captures'
    New-Item -ItemType Directory -Force $dir | Out-Null
    $req = Join-Path $dir "cvarab-$ownedPid.req"
    for ($i = 0; $i -lt 20 -and (Test-Path $req); ++$i) { Start-Sleep -Milliseconds 100 }
    Set-Content -LiteralPath $req -Value "$name $value" -Encoding ascii
    "cvar-step $(Get-Date -Format 'HH:mm:ss.fff') tick=$([SimLaunchInput]::GetTickCount64()) $name $value"
    for ($i = 0; $i -lt 20 -and (Test-Path $req); ++$i) { Start-Sleep -Milliseconds 100 }
}
function Send-SimCommand([string]$text) {
    # xrsim reacts to a new write time of command.txt; one batch per write, applied atomically at the next frame.
    [System.IO.File]::WriteAllText((Join-Path $simDir 'command.txt'), "$text`r`n", [System.Text.Encoding]::ASCII)
    "sim-cmd $(Get-Date -Format 'HH:mm:ss.fff') tick=$([SimLaunchInput]::GetTickCount64()) $text"
    Start-Sleep -Milliseconds 120
}

$leaseText = & python $lockTool acquire --owner $owner
if ($LASTEXITCODE -ne 0) { throw "Lab acquisition refused: $leaseText" }
$lease = $leaseText | ConvertFrom-Json
$installed = $false; $ownedPid = $null; $cleanupOK = $false; $script:startPresses = 0
New-Item -ItemType Directory -Force $output, $simDir | Out-Null
try {
    # Simulator: own copy of the dll next to its manifest (absolute library_path), startup values.
    Copy-Item $simDll (Join-Path $simDir 'rapture_xrsim64.dll')
    $manifest = Join-Path $simDir 'rapture_xrsim64.json'
    $escaped = (Join-Path $simDir 'rapture_xrsim64.dll').Replace('\', '\\')
    [System.IO.File]::WriteAllText($manifest, '{"file_format_version":"1.0.0","runtime":{"name":"rapture-xrsim","library_path":"' + $escaped + '"}}', (New-Object System.Text.UTF8Encoding($false)))
    [System.IO.File]::WriteAllText((Join-Path $simDir 'startup.txt'), "$rec`r`nrefresh $RefreshHz`r`npace $Pace`r`n", [System.Text.Encoding]::ASCII)
    (Get-FileHash -LiteralPath $gameCfg -Algorithm SHA256).Hash | Set-Content (Join-Path $output 'game-cfg-before-sha256.txt')
    $eyeCache = Join-Path $env:LOCALAPPDATA 'RaptureVR\eye-size.txt'
    $eyeCacheBefore = if (Test-Path $eyeCache) { Get-Content -LiteralPath $eyeCache -Raw } else { $null }
    Copy-Item -LiteralPath $gameCfg -Destination (Join-Path $output 'game.cfg.before-run') -Force
    & "$PSScriptRoot\install.ps1" -GameRoot $gameRoot | Tee-Object -FilePath (Join-Path $output 'install.txt')
    $installed = $true
    # E059: the mod itself writes the eye size into game.cfg at process start (EyeSizeAtStart=1) from
    # %LOCALAPPDATA%\RaptureVR\eye-size.txt (last session's wanted size), else EyeSizeFirstStart. -EyeSize WxH writes that
    # cache for this run (the mod's own path is measured); 'first' removes it (first start after install); '' keeps it.
    # The cache is restored after the run.
    if ($EyeSize -eq 'first') { Remove-Item -LiteralPath $eyeCache -ErrorAction SilentlyContinue; 'eye-size cache removed (first-start path)' }
    elseif ($EyeSize -and $EyeSize -ne 'keep') {
        if ($EyeSize -notmatch '^(\d+)x(\d+)$') { throw 'EyeSize must be WxH, first or keep' }
        New-Item -ItemType Directory -Force (Split-Path $eyeCache) | Out-Null
        [System.IO.File]::WriteAllText($eyeCache, "$($Matches[1])x$($Matches[2])`r`nprofile=1000`r`n", [System.Text.Encoding]::ASCII)   # E061: newer than any EyeSizeCacheProfile
        "eye-size cache set to $EyeSize (mod writes it into game.cfg at start)"
    }
    $ini = Join-Path $gameRoot 'Bin64\RaptureVR.ini'
    Set-IniKey $ini 'XrRuntimeJson' $manifest
    Set-IniKey $ini 'GpuProfile' '1'
    Set-IniKey $ini 'FoveationGpuTiming' '1'
    Set-IniKey $ini 'VrSettingsFile' (Join-Path $output 'vr-settings.ini')
    if ($SetList) { $Set = @($Set) + @($SetList.Split('|') | ForEach-Object { $_.Trim() } | Where-Object { $_ }) }
    foreach ($kv in $Set) {
        if ($kv -notmatch '^([A-Za-z0-9_]+)=(.*)$') { throw "-Set needs Key=Value: $kv" }
        Set-IniKey $ini $Matches[1] $Matches[2]
    }
    Copy-Item $ini (Join-Path $output 'installed-RaptureVR.ini')
    $launched = Get-Date
    Start-Process 'steam://rungameid/417880'
    $deadline = (Get-Date).AddSeconds(120)
    do { Start-Sleep -Seconds 2; $process = Get-Process Rapture_Release -ErrorAction SilentlyContinue } while (-not $process -and (Get-Date) -lt $deadline)
    if (-not $process) { throw 'Steam did not start Rapture.' }
    $ownedPid = @($process)[0].Id
    "game pid=$ownedPid started $(Get-Date -Format T)" | Tee-Object -FilePath (Join-Path $output 'launch.txt')
    Start-Sleep -Seconds 37
    $gameLog = Join-Path $gameRoot 'Game.log'
    for ($a = 0; $a -lt 8; ++$a) {
        if ((Get-Item $gameLog).LastWriteTime -gt $launched -and (Select-String $gameLog -Pattern 'Loading level|Registering TPS Extensions|Serializing scenic route manager' -Quiet)) { break }
        Save-Screen "start-$a-before"; Press-Enter; "START attempt=$a $(Get-Date -Format T)"; Start-Sleep -Seconds 3; Save-Screen "start-$a-after"; Start-Sleep -Seconds 5
    }
    if (-not (Select-String $gameLog -Pattern 'Loading level|Registering TPS Extensions|Serializing scenic route manager' -Quiet)) { throw 'Level loading not confirmed.' }
    $deadline = (Get-Date).AddSeconds(240 + $SceneSeconds); $stable = $null; $lastResume = (Get-Date).AddSeconds(-60); $next = 0
    while ((Get-Date) -lt $deadline) {
        if (-not (Get-Process -Id $ownedPid -ErrorAction SilentlyContinue)) { throw 'Game exited before the scene window completed.' }
        $text = [string](Get-Content $gameLog -Raw -ErrorAction SilentlyContinue)
        if (-not $text) { $text = '' }   # Game.log can be momentarily empty/locked (s2-sharp25)
        $mmrm = [Math]::Max($text.LastIndexOf('MMRM: done'), $text.LastIndexOf('Serializing scenic route manager'))
        $last = [regex]::Matches($text, 'e_Render = ([01])') | Select-Object -Last 1
        if ($mmrm -ge 0 -and $last -and $last.Groups[1].Value -eq '1') {
            if (-not $stable) { $stable = Get-Date; "running scene from $(Get-Date -Format T)"; "$([SimLaunchInput]::GetTickCount64())" | Set-Content (Join-Path $output 'scene-tick.txt') }
            $t = ((Get-Date) - $stable).TotalSeconds
            while ($next -lt $steps.Count -and $steps[$next].At -le $t) {
                $c = $steps[$next].Command
                if ($c -match '^cvar (\S+) (-?\d+)$') { Send-CvarStep $Matches[1] $Matches[2] } else { Send-SimCommand $c }
                ++$next
            }
            if ($t -ge $SceneSeconds -and $next -ge $steps.Count) { "scene window of $SceneSeconds s complete $(Get-Date -Format T)"; break }
        } else {
            if ($NoAutoResume -and $stable) { Start-Sleep -Milliseconds 250; continue }
            $stable = $null
            if ($mmrm -ge 0 -and $last -and ((Get-Date) - $lastResume).TotalSeconds -ge 30) { Press-Enter; $lastResume = Get-Date; "resume after MMRM $(Get-Date -Format T)" }
        }
        Start-Sleep -Milliseconds 250
    }
    if (-not $stable -or ((Get-Date) - $stable).TotalSeconds -lt $SceneSeconds) { throw 'Running scene window not reached.' }
    Start-Sleep -Seconds 3   # let queued captures finish encoding
} finally {
    try {
        $p = $null
        if ($ownedPid) { $p = Get-Process -Id $ownedPid -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -eq 'Rapture_Release' } }
        if ($p) { $p.CloseMainWindow() | Out-Null; if (-not $p.WaitForExit(30000)) { throw 'Game did not close; keep lease and install for recovery.' } }
        foreach ($rel in 'Game.log', 'Bin64\RaptureVR.log') { $f = Join-Path $gameRoot $rel; if (Test-Path $f) { Copy-Item $f (Join-Path $output (Split-Path $rel -Leaf)) -Force } }
        if (Test-Path $gameCfg) { Copy-Item $gameCfg (Join-Path $output 'game.cfg.after-game') -Force }
        if ($eyeCache) {
            if (Test-Path $eyeCache) { Copy-Item $eyeCache (Join-Path $output 'eye-size.after-game.txt') -Force }
            if ($null -ne $eyeCacheBefore) { [System.IO.File]::WriteAllText($eyeCache, $eyeCacheBefore, [System.Text.Encoding]::ASCII) }
            else { Remove-Item -LiteralPath $eyeCache -ErrorAction SilentlyContinue }
        }
        if ($installed -or (Test-Path (Join-Path $env:LOCALAPPDATA 'RaptureVR\install\receipt.json'))) {
            & "$PSScriptRoot\uninstall.ps1" | Tee-Object -FilePath (Join-Path $output 'uninstall.txt')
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
    Select-String $log -Pattern 'XrRuntimeJson|runtime recommends|render-size:|eye-size:|game-cfg:|eye images resized|gpu-prof: armed' | Select-Object -First 12 | ForEach-Object { $_.Line }
    Select-String $log -Pattern 'xr-projection: projected=|gpu-prof: frames|fovea-gpu:|xr-timing:' | Select-Object -Last 12 | ForEach-Object { $_.Line }
}
$simLog = Join-Path $simDir 'xrsim.log'
if (Test-Path $simLog) { "--- xrsim.log head"; Get-Content $simLog -TotalCount 12 }
