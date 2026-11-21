<# E011: one reversible lab run, bounded game input and deterministic cleanup.
   Requires an existing Release build and an explicit trace profile in config/.
   Only Enter is sent, and only while the exact game window owns foreground.
#>
param([ValidateSet('trace-stereo','trace-mono','perf-stereo','perf-mono','xr-screen')][string]$Name = 'trace-stereo',
      [ValidatePattern('^[a-z0-9-]+$')][string]$EvidenceName,
      [switch]$LowestGraphics,
      [switch]$HighResolutionTimer,
      [switch]$DescribeTargets,
      [switch]$InProcessTiming,
      [switch]$SampleProfile,
      [switch]$CameraProbe,
      [switch]$VrCamera,
      [switch]$VrFov,
      [switch]$VrSymFov,
      [ValidateRange(0,170)][int]$VrCullFov = 0,
      [switch]$VrPosition,
      [switch]$VrCullFollowHead,
      [switch]$VrAbHotkeys,
      [ValidateRange(0,90)][int]$XrScreenFov = 0,
      [switch]$XrScreenAnchored,
      [switch]$XrFollowCompositor,
      [switch]$VrHoldAntialiasingOff,
      [switch]$CutsceneScreen,
      [switch]$FlatMono,
      [switch]$ForceRenderSize,
      [ValidatePattern('^[a-z0-9 ;A-F]*$')][string]$CameraProbeFollow = '',
      [ValidatePattern('^[A-Za-z0-9_ ;-]*$')][string]$CvarSteps = '',
      [ValidateRange(0,100000)][int]$SkyScale = 0,
      [switch]$SkyScaleFlag,
      [ValidatePattern('^[A-Za-z0-9_ ;-]*$')][string]$HudCvars = '',
      [switch]$PadLog,
      [switch]$PadNoPitch,
      [switch]$HudCursorProbe,
      [switch]$HideCursor,
      [switch]$PromptProbe,
      [switch]$InteractionIcon,
      [switch]$IconTest,
      [switch]$PromptTrace,
      [switch]$PromptWatch,
      [switch]$PromptHide,
      [ValidateRange(0,120)][int]$PromptDrawTrace = 0,
      [ValidateRange(0,120)][int]$HudCensus = 0,
      [switch]$XrPad,
      [switch]$XrLaser,
      [switch]$XrVrPanel,
      [ValidateRange(0,2)][int]$VrAimMode = 0,
      [ValidateRange(0,250)][int]$WalkSpeed = 0,
      [ValidateSet(-1,0,30,45,60)][int]$SnapTurn = -1,
      [ValidateRange(0,200)][int]$TurnSpeed = 0,
      [ValidateRange(0,100)][int]$SharpenPercent = -1,
      [ValidateRange(0,4)][int]$MaxSpec = 0,
      [string]$VrSettingsFile = '',
      [switch]$NoLaserMouseInject,
      [ValidateRange(-1,2)][int]$Foveation = -1,
      [ValidateRange(0,600)][int]$FoveationAb = 0,
      [switch]$FoveationGpuTiming,
      [switch]$FoveationGazeMarker,
      [switch]$AimProbe,
      [ValidateRange(0,15)][int]$TimerPeriod = 0,
      [switch]$InventoryXR,
      [switch]$CaptureEyes,
      [switch]$TraceScene,
      [string]$DumpFunctions,
      [switch]$DecalFix,
      [switch]$ReadbackNoWait,
      [switch]$Windowed,
      [ValidateRange(0,8192)][int]$RenderWidth = 0,
      [ValidateRange(0,8192)][int]$RenderHeight = 0)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$gameRoot = 'D:\SteamLibrary\steamapps\common\Rapture'
$lockTool = 'C:\Users\Trilex\vr-test-coordination\20261110\lab-lock.py'
$owner = "rapturevr-e011-$Name"
$receipt = Join-Path $repo 'test-output\deploy\receipt.json'
if (-not $EvidenceName) { $EvidenceName = $Name }
$output = Join-Path $repo "test-output\matrix\$EvidenceName"
$profile = Join-Path $repo "config\RaptureVR.$Name.ini"
if (($RenderWidth -eq 0) -ne ($RenderHeight -eq 0)) { throw 'Specify both render dimensions or neither.' }
$performanceRun = $Name -eq 'perf-stereo' -or $Name -eq 'perf-mono' -or $Name -eq 'xr-screen'
if ($Name -eq 'xr-screen') { $InProcessTiming = $true; $Windowed = $true }
if ($CaptureEyes -and $Name -ne 'xr-screen') { throw 'Eye readbacks require the XR screen diagnostic profile.' }
if ($TraceScene -and $Name -ne 'xr-screen') { throw 'TraceScene extends only the XR screen diagnostic profile.' }
if ($TraceScene) { $performanceRun=$false }
# E027: attended live A/B (Ctrl+F1..F4 in the game); the run ends on Ctrl+F12 or after 10 minutes.
if ($CvarSteps -and -not ($CaptureEyes -and $InProcessTiming)) { throw 'CvarSteps needs -CaptureEyes and -InProcessTiming (xr-screen).' }
if ($VrAbHotkeys) {
    if (-not $VrCamera -or -not $CaptureEyes) { throw 'VrAbHotkeys needs -VrCamera and -CaptureEyes.' }
    if ($TraceScene) { throw 'VrAbHotkeys and TraceScene are separate attended runs.' }
    $performanceRun=$false
}
if ($CameraProbe -and -not $VrAbHotkeys -and -not ($performanceRun -and $InProcessTiming)) { throw 'CameraProbe runs after the in-process timing window of a perf profile.' }
if ($SampleProfile -and -not ($performanceRun -and $InProcessTiming)) { throw 'Profile runs after the in-process timing window of a perf profile.' }
$presentMon = 'C:\Program Files\NVIDIA Corporation\FrameView\bin\PresentMon_x64.exe'
if ($performanceRun -and -not $InProcessTiming -and -not (Test-Path $presentMon)) { throw 'PresentMon missing.' }
if (-not (Test-Path $profile)) { throw "Profile missing: $profile" }
if (Test-Path $receipt) { throw 'An existing deployment must be handled by its owner.' }
if (Test-Path $output) { throw "Evidence already exists: $output; choose/archive intentionally before repeating." }
if (Get-Process Rapture_Release,BorderlandsPreSequel,Wonderlands,Borderlands3,DarknessII,Singularity -ErrorAction SilentlyContinue) {
    throw 'A game is already running; refusing the shared lab.'
}
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class RaptureTraceInput {
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
 [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
 [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
 [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr process);
 [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint process);
 [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
 [DllImport("kernel32.dll")] public static extern ulong GetTickCount64();
 [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint from, uint to, bool attach);
 [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
 [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
 [DllImport("user32.dll")] public static extern void mouse_event(uint flags, int dx, int dy, uint data, UIntPtr extra);
}
'@
function Focus-Game {
    $process = Get-Process Rapture_Release -ErrorAction SilentlyContinue
    if (-not $process -or $process.MainWindowHandle -eq 0) { throw 'Game window missing.' }
    if ([RaptureTraceInput]::IsIconic($process.MainWindowHandle)) {
        [RaptureTraceInput]::ShowWindow($process.MainWindowHandle, 9) | Out-Null
    }
    for ($focusAttempt = 0; $focusAttempt -lt 3; ++$focusAttempt) {
        $foreground = [RaptureTraceInput]::GetForegroundWindow()
        if ($foreground -eq $process.MainWindowHandle) { break }
        $foregroundThread = [RaptureTraceInput]::GetWindowThreadProcessId($foreground, [IntPtr]::Zero)
        $callingThread = [RaptureTraceInput]::GetCurrentThreadId()
        $attached = $false
        try {
            if ($foregroundThread -and $foregroundThread -ne $callingThread) {
                $attached = [RaptureTraceInput]::AttachThreadInput($callingThread, $foregroundThread, $true)
            }
            [RaptureTraceInput]::BringWindowToTop($process.MainWindowHandle) | Out-Null
            [RaptureTraceInput]::SetForegroundWindow($process.MainWindowHandle) | Out-Null
        } finally {
            if ($attached) { [RaptureTraceInput]::AttachThreadInput($callingThread, $foregroundThread, $false) | Out-Null }
        }
        Start-Sleep -Milliseconds 700
    }
    $foreground = [RaptureTraceInput]::GetForegroundWindow()
    if ($foreground -ne $process.MainWindowHandle) {
        # Name the window that holds the foreground: read-only, never touched.
        $holder = 'unknown'
        $holderPid = [uint32]0
        [RaptureTraceInput]::GetWindowThreadProcessId($foreground, [ref]$holderPid) | Out-Null
        if ($holderPid) {
            $holderProcess = Get-Process -Id $holderPid -ErrorAction SilentlyContinue
            if ($holderProcess) { $holder = "$($holderProcess.ProcessName) pid=$holderPid" }
        }
        throw "Game has no foreground ownership (held by $holder); input refused."
    }
}
function Press-Enter {
    Focus-Game
    # The game window can cover the whole desktop; a resting mouse cursor over a menu entry (e.g. WYJSCIE)
    # would take the Enter. Park it in the top-left corner, away from the menu entries.
    [void][RaptureTraceInput]::SetCursorPos(0, 0)
    Start-Sleep -Milliseconds 200
    try {
        [RaptureTraceInput]::keybd_event(0x0D, 0x1C, 0, [UIntPtr]::Zero)
        Start-Sleep -Milliseconds 400
    } finally { [RaptureTraceInput]::keybd_event(0x0D, 0x1C, 2, [UIntPtr]::Zero) }
}
function Read-ProbeLog([string]$path) {
    # The probe opens/closes its append stream for each record. A transient
    # sharing conflict must not abort a healthy capture in the render thread.
    try {
        $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
            ([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
        try { $reader = [IO.StreamReader]::new($stream); $reader.ReadToEnd() }
        finally { if ($reader) { $reader.Dispose() }; $stream.Dispose() }
    } catch [IO.IOException] { return '' }
}
$leaseText = & python $lockTool acquire --owner $owner
if ($LASTEXITCODE -ne 0) { throw "Lab acquisition refused: $leaseText" }
$lease = $leaseText | ConvertFrom-Json
$deployed = $false
$ownedPid = $null
$cleanupOK = $false
$profileChanged = $false
$captureProcess = $null
$gpuLog = $null
$stableSince = $null
$captureAttempt = 0
$timingStart = $null
$seenPauseCount = -1
$performanceComplete = $false
$gameProfile = Join-Path $env:USERPROFILE 'Saved Games\Rapture\game.cfg'
function Set-ProbeSetting([string]$key,[int]$value) {
    $path=Join-Path $output 'profile.ini'
    $lines=@([IO.File]::ReadAllLines($path) | Where-Object { $_ -notmatch ('^\s*'+[regex]::Escape($key)+'\s*=') })
    [IO.File]::WriteAllLines($path, @($lines + "$key=$value"), [Text.Encoding]::ASCII)
    $script:profile=$path
}
function Set-ProbeText([string]$key,[string]$value) {
    $path=Join-Path $output 'profile.ini'
    $lines=@([IO.File]::ReadAllLines($path) | Where-Object { $_ -notmatch ('^\s*'+[regex]::Escape($key)+'\s*=') })
    [IO.File]::WriteAllLines($path, @($lines + "$key=$value"), [Text.Encoding]::ASCII)
    $script:profile=$path
}
try {
    New-Item -ItemType Directory -Force $output | Out-Null
    Copy-Item $profile (Join-Path $output 'profile.ini')
    if ($CaptureEyes) {
        Set-ProbeSetting 'XrCaptureEverySeconds' 15
    }
    if ($TraceScene) {
        @('GfxProbe=1','GfxCensus=1','CensusEverySeconds=10','CensusFrames=2',
          'CensusCaptureMinWidth=1280','CensusCaptureMinHeight=720',
          'TraceMenuAfterSeconds=15','TraceAfterSeconds=0','TraceOnF9=1','TraceStacks=1','TraceMaxSnapshots=128') |
            ForEach-Object { $setting=$_ -split '=',2; Set-ProbeSetting $setting[0] ([int]$setting[1]) }
    }
    if ($DecalFix) {
        # With TraceScene the repair rides on the census hooks; without it (N3) the proxy uses
        # its light path: CopyResource + OMSetRenderTargets* only, no draw hooks, no census.
        Set-ProbeSetting 'StereoDecalFix' 1
    }
    if ($ReadbackNoWait) {
        if (-not $DecalFix -or $TraceScene) { throw 'ReadbackNoWait rides on the light hook path: use it with -DecalFix and without -TraceScene.' }
        Set-ProbeSetting 'ReadbackNoWait' 1
    }
    if ($DumpFunctions) {
        if (-not $TraceScene) { throw 'DumpFunctions needs the TraceScene profile.' }
        if ($DumpFunctions -notmatch '^[0-9A-Fa-f]+( [0-9A-Fa-f]+){0,7}$') { throw 'DumpFunctions takes up to 8 space-separated hexadecimal RVAs.' }
        Add-Content -LiteralPath (Join-Path $output 'profile.ini') -Value "TraceDumpFunctions=$DumpFunctions" -Encoding ascii
        $profile = Join-Path $output 'profile.ini'
    }
    if ($InventoryXR) {
        $inventoryExe = Join-Path $repo 'build\Release\xr_inventory.exe'
        if (-not (Test-Path $inventoryExe)) { throw 'Build optional xr_inventory before requesting inventory.' }
        $inventory = Start-Process -FilePath $inventoryExe -WindowStyle Hidden -PassThru `
            -RedirectStandardOutput (Join-Path $output 'xr-inventory.json') `
            -RedirectStandardError (Join-Path $output 'xr-inventory.stderr.txt')
        if (-not $inventory.WaitForExit(30000)) {
            Stop-Process -Id $inventory.Id
            $inventory.WaitForExit()
            'XR inventory timed out; own query process closed'
        } else { "XR inventory exit=$($inventory.ExitCode)" }
    }
    if ($DescribeTargets) {
        Set-ProbeSetting 'GfxDescribeEverySeconds' 10
    }
    if ($InProcessTiming) {
        Set-ProbeSetting 'GfxTimingEverySeconds' 10
    }
    if ($TimerPeriod) {
        # N2: opt-in in-process timeBeginPeriod; process-only, ends with the game process.
        Set-ProbeSetting 'TimerPeriodMs' $TimerPeriod
    }
    if ($SampleProfile) {
        # N1: read-only sampler, armed at input init, started by a request file only
        # after the timing window, so timing numbers are not perturbed by it.
        Set-ProbeSetting 'SampleProfile' 1
        Set-ProbeSetting 'PacingCensus' 1
    }
    if ($VrCamera) {
        # Phase 3 (D018): head-tracked eye cameras + projection layer; opt-in keys only.
        if ($Name -ne 'xr-screen') { throw 'VrCamera needs the xr-screen profile (OpenXR transport).' }
        Set-ProbeSetting 'VrCamera' 1
        Set-ProbeSetting 'XrProjectionLayer' 1
        if ($VrFov) { Set-ProbeSetting 'VrCameraFov' 1 }
        # E027: the engine's shader reconstruction constant ignores CCamera asymmetry; render the covering symmetric FOV.
        if ($VrSymFov) { if (-not $VrFov) { throw 'VrSymFov needs -VrFov.' }; Set-ProbeSetting 'VrCameraSymmetricFov' 1 }
        if ($VrCullFov) { Set-ProbeSetting 'VrCullFovDegrees' $VrCullFov }
        if ($VrPosition) { Set-ProbeSetting 'VrCameraPosition' 1 }
        if ($VrCullFollowHead) { Set-ProbeSetting 'VrCullFollowHead' 1; Set-ProbeSetting 'VrCullAnyCaller' 1 }
        if ($VrAbHotkeys) { Set-ProbeSetting 'VrAbHotkeys' 1 }
    }
    if ($XrScreenFov) { Set-ProbeSetting 'XrScreenFovDegrees' $XrScreenFov }
    if ($XrScreenAnchored) { Set-ProbeSetting 'XrScreenAnchored' 1 }
    # E038: follow the final compositor after an in-game graphics change (D029).
    if ($XrFollowCompositor) { Set-ProbeSetting 'XrFollowCompositor' 1 }
    if ($VrHoldAntialiasingOff) { if (-not $VrCamera) { throw 'VrHoldAntialiasingOff needs -VrCamera.' }; Set-ProbeSetting 'VrHoldAntialiasingOff' 1 }
    # E041/D031: cutscenes (Track View camera: game camera FOV leaves the forced cl_fov) go to the cinema screen with the
    # engine's own stereo eyes; frames without a 3D scene (menu, splash, loading card, video) show the left image in both eyes.
    if ($CutsceneScreen) { if (-not ($VrCamera -and $VrCullFov)) { throw 'CutsceneScreen needs -VrCamera and -VrCullFov (the signal is the camera FOV against the forced cl_fov).' }; Set-ProbeSetting 'VrCutsceneScreen' 1 }
    if ($FlatMono) { if (-not $VrCamera) { throw 'FlatMono needs -VrCamera (scene frames come from the eye-camera hook).' }; Set-ProbeSetting 'XrScreenFlatMono' 1 }
    if ($ForceRenderSize) {
        # E024: keep the windowed render size above the desktop size (window subclass + console re-request).
        if (-not $RenderWidth -or -not $Windowed) { throw 'ForceRenderSize needs -RenderWidth/-RenderHeight and -Windowed.' }
        Set-ProbeSetting 'ForceRenderWidth' $RenderWidth
        Set-ProbeSetting 'ForceRenderHeight' $RenderHeight
    }
    if ($SkyScale) {
        # E028: sun fusion - scale the HDR sky dome (unit sphere at the centre camera).
        Set-ProbeSetting 'SkyDomeScale' $SkyScale
        if ($SkyScaleFlag) { Set-ProbeSetting 'SkyDomeScaleFlag' 1 }
    }
    if ($CvarSteps) {
        # E028: live console-variable A/B with an eye capture after each step (diagnostic, desktop).
        Set-ProbeSetting 'CvarAb' 1
    }
    # E029: gamepad log / pitch lock; "pad <ms> <lx> <ly> <rx> <ry> [buttonsHex]" entries in -CvarSteps are synthetic pad steps.
    if ($PadLog -or $PadNoPitch -or $CvarSteps -match '(^|;)\s*pad ') { Set-ProbeSetting 'PadLog' 1 }
    if ($PadNoPitch) { Set-ProbeSetting 'PadNoPitch' 1 }
    if ($HudCursorProbe) { Set-ProbeSetting 'HudCursorProbe' 1 }
    if ($HideCursor) { Set-ProbeSetting 'HideHardwareCursor' 1 }
    if ($PromptProbe) { Set-ProbeSetting 'InteractionPromptProbe' 1 }
    # E034: own interaction icon (quad layer); IconTest shows it in every tracked frame.
    if ($InteractionIcon -or $IconTest) { if ($Name -ne 'xr-screen') { throw 'InteractionIcon needs the xr-screen profile.' }; Set-ProbeSetting 'InteractionIcon' 1 }
    if ($IconTest) { Set-ProbeSetting 'InteractionIconTest' 1 }
    if ($PromptTrace) { Set-ProbeSetting 'PromptTrace' 1 }
    if ($PromptWatch) { Set-ProbeSetting 'InteractionPromptWatch' 1 }
    # E036: diagnostic frames examining which draws change the prompt rectangle (synchronous readbacks, every N s).
    if ($PromptDrawTrace) { if (-not $DecalFix) { throw 'PromptDrawTrace rides on the light hook path: use it with -DecalFix.' }; Set-ProbeSetting 'InteractionPromptDrawTrace' $PromptDrawTrace }
    if ($HudCensus) { if (-not $DecalFix) { throw 'HudCensus rides on the light hook path: use it with -DecalFix.' }; Set-ProbeSetting 'InteractionHudCensus' $HudCensus }
    if ($PromptHide) { if (-not $InteractionIcon) { throw 'PromptHide needs -InteractionIcon.' }; Set-ProbeSetting 'InteractionPromptHide' 1 }
    if ($XrPad) { if ($Name -ne 'xr-screen') { throw 'XrPad needs the xr-screen profile.' }; Set-ProbeSetting 'XrPad' 1; Set-ProbeSetting 'PadLog' 1 }
    # VrAimMode: game camera follows the head (1) / right controller (2); AimProbe: 'aim ...' steps in -CvarSteps (needs -VrCamera).
    if ($VrAimMode -or $AimProbe) { if (-not $VrCamera) { throw 'VrAimMode/AimProbe need -VrCamera.' }; Set-ProbeSetting 'PadLog' 1 }
    if ($VrAimMode) { Set-ProbeSetting 'VrAimMode' $VrAimMode }
    # D028 locomotion start values (the VR panel changes them at runtime): walk speed in % (panel 50..200; up to 250 accepted for diagnostics), snap turn 0/30/45/60.
    if ($WalkSpeed) { Set-ProbeSetting 'VrWalkSpeed' $WalkSpeed }
    if ($SnapTurn -ge 0) { Set-ProbeSetting 'VrSnapTurnDeg' $SnapTurn }
    # E042 smooth turn speed in % of the game's controller sensitivity (panel 50..200).
    # E043: engine sharpening (INI VrSharpening = percent, r_Sharpening = percent/100), held by the AA-hold thread (needs -VrHoldAntialiasingOff).
    if ($MaxSpec) { if (-not $VrHoldAntialiasingOff) { throw "MaxSpec needs -VrHoldAntialiasingOff." }; Set-ProbeSetting "VrMaxGraphicsSpec" $MaxSpec }
    if ($SharpenPercent -ge 0) { if (-not $VrHoldAntialiasingOff) { throw "SharpenPercent needs -VrHoldAntialiasingOff." }; Set-ProbeSetting "VrSharpening" $SharpenPercent }
    if ($TurnSpeed) { if ($TurnSpeed -lt 50) { throw 'TurnSpeed is 50..200.' }; Set-ProbeSetting 'VrTurnSpeed' $TurnSpeed }
    # D032: the VR panel saves its choices to %USERPROFILE%\Saved Games\Rapture\RaptureVR\settings.ini and loads them over the INI.
    # Lab runs that change panel values should name their own file here so the user's real choices stay untouched.
    if ($VrSettingsFile) {
        if ($VrSettingsFile -notmatch '^[A-Za-z]:\\[A-Za-z0-9_ .\\-]+$') { throw 'VrSettingsFile must be an absolute path without special characters.' }
        Set-ProbeText 'VrSettingsFile' $VrSettingsFile
    }
    # E042: laser hover through the game's DirectInput mouse (default on with -XrLaser); off = the older SendInput nudges.
    if ($NoLaserMouseInject) { Set-ProbeSetting 'LaserMouseInject' 0 }
    # D027 foveated rendering (NVAPI VRS): 0 off (armed, panel can switch) / 1 fixed / 2 eye tracked. Needs -VrCamera.
    if ($Foveation -ge 0) { if (-not $VrCamera) { throw 'Foveation needs -VrCamera (eye identification).' }; Set-ProbeSetting 'FoveatedRendering' $Foveation }
    if ($FoveationAb -or $FoveationGpuTiming) { if ($Foveation -lt 0) { throw 'FoveationAb/FoveationGpuTiming need -Foveation.' } }
    if ($FoveationAb) { Set-ProbeSetting 'FoveationAbSeconds' $FoveationAb }
    if ($FoveationGpuTiming) { Set-ProbeSetting 'FoveationGpuTiming' 1 }
    if ($FoveationGazeMarker) { if ($Foveation -lt 0) { throw 'FoveationGazeMarker needs -Foveation.' }; Set-ProbeSetting 'FoveationGazeMarker' 1 }
    if ($AimProbe) { Set-ProbeSetting 'AimProbe' 1 }
    # E031 menu laser (right Sense controller) + own VR settings panel; 'laser <u> <v>'/'laser click'/'panel <u> <v>'/'panel click'
    # entries in -CvarSteps (u, v in thousandths) drive them without a headset.
    if ($XrLaser -or $XrVrPanel) { if (-not ($XrPad -and $XrScreenAnchored)) { throw 'XrLaser/XrVrPanel need -XrPad and -XrScreenAnchored.' }; Set-ProbeSetting 'XrLaser' 1 }
    if ($XrVrPanel) { Set-ProbeSetting 'XrVrPanel' 1 }
    if ($CvarSteps -match '(^|;)\s*(laser|panel) ') { Set-ProbeSetting 'LaserSteps' 1 }
    if ($CvarSteps -match '(^|;)\s*pad ') { Set-ProbeSetting 'PadSteps' 1 }
    if ($HudCvars) { Set-ProbeText 'HudCvars' $HudCvars.Trim() }
    if ($CameraProbe) {
        # E023: read-only camera discovery (watchpoints + function bytes), started by a request file after timing.
        Set-ProbeSetting 'CamProbe' 1
    }
    if ($LowestGraphics -or $RenderWidth -or $Windowed) {
        $profileBackup = Join-Path $output 'game.cfg.original'
        Copy-Item -LiteralPath $gameProfile -Destination $profileBackup
        $profileHash = (Get-FileHash -LiteralPath $profileBackup -Algorithm SHA256).Hash
        $profileHash | Set-Content (Join-Path $output 'game-profile-original-sha256.txt')
        $profileText = [IO.File]::ReadAllText($gameProfile)
        if ($LowestGraphics) {
            $profileText = [regex]::Replace($profileText, '(?m)^(sys_spec(?:_\w+)?\s*=\s*)\d+', '${1}1')
            $profileText = [regex]::Replace($profileText, '(?mi)^(r_antialiasingmode\s*=\s*)\d+', '${1}0')
            $profileText = [regex]::Replace($profileText, '(?mi)^(r_Tex(?:Min|Max)Anisotropy\s*=\s*)\d+', '${1}1')
        }
        if ($RenderWidth) {
            $profileText = [regex]::Replace($profileText, '(?mi)^(r_Width\s*=\s*)\d+', ('${1}' + $RenderWidth))
            $profileText = [regex]::Replace($profileText, '(?mi)^(r_Height\s*=\s*)\d+', ('${1}' + $RenderHeight))
        }
        if ($Windowed) { $profileText = [regex]::Replace($profileText, '(?mi)^(r_fullscreen\s*=\s*)\d+', '${1}0') }
        # Set before writing, so even a partial write is restored in finally.
        $profileChanged = $true
        [IO.File]::WriteAllText($gameProfile, $profileText)
        Copy-Item -LiteralPath $gameProfile -Destination (Join-Path $output 'game.cfg.test')
    }
    Get-FileHash (Join-Path $repo 'build\Release\dinput8.dll') -Algorithm SHA256 |
        ConvertTo-Json | Set-Content (Join-Path $output 'build-sha256.json')
    $deployArguments = @{ Proxy = $true; Ini = $profile }
    if ($Name -eq 'xr-screen') { $deployArguments.OpenXR = $true }
    if ($HighResolutionTimer) {
        $timerConfig = Join-Path $output 'timer-test.cfg'
        'sys_highrestimer = 1' | Set-Content -LiteralPath $timerConfig -Encoding ascii
        $deployArguments.SystemCfgAppend = $timerConfig
    }
    & "$PSScriptRoot\deploy.ps1" deploy @deployArguments
    $deployed = $true
    Start-Process 'steam://open/main'
    Start-Sleep -Seconds 3
    Start-Process 'steam://rungameid/417880'
    $deadline = (Get-Date).AddSeconds(95)
    do {
        Start-Sleep -Seconds 2
        $process = Get-Process Rapture_Release -ErrorAction SilentlyContinue
    } while (-not $process -and (Get-Date) -lt $deadline)
    if (-not $process) { throw 'Steam did not start Rapture.' }
    # Kept separately: archival and cleanup must use the exact owned PID even
    # after the game has exited, and must never pick up another process by name.
    $ownedPid = @($process)[0].Id
    "game pid=$ownedPid $(Get-Date -Format T)"
    Start-Sleep -Seconds 28  # leave time for the 15 s menu trace
    if ($DumpFunctions) {
        # Menu-only run: the code is readable once the menu is drawn; no level, no input.
        $dumpDeadline = (Get-Date).AddSeconds(60)
        do { Start-Sleep -Seconds 2; $dumpText = Read-ProbeLog (Join-Path $gameRoot 'Bin64\RaptureVR.log') }
        while ($dumpText -notmatch 'code: dump complete' -and (Get-Date) -lt $dumpDeadline)
        if ($dumpText -notmatch 'code: dump complete') { throw 'Function dump did not finish.' }
        'function dump complete at the menu'
        return
    }
    Focus-Game
    Start-Sleep -Seconds 9
    $gameLog = Join-Path $gameRoot 'Game.log'
    for ($attempt = 0; $attempt -lt 6; ++$attempt) {
        if (Select-String $gameLog -Pattern 'Loading level|Registering TPS Extensions|Serializing scenic route manager' -Quiet) { break }
        Press-Enter
        "START attempt=$attempt $(Get-Date -Format T)"
        Start-Sleep -Seconds 8
    }
    if (-not (Select-String $gameLog -Pattern 'Loading level|Registering TPS Extensions|Serializing scenic route manager' -Quiet)) { throw 'Level loading not confirmed.' }
    # Attended scene trace: the person presses F9 in the game once the view is in place.
    $deadline = (Get-Date).AddSeconds($(if ($TraceScene -or $VrAbHotkeys) { 600 } else { 290 }))
    $lastResume = (Get-Date).AddSeconds(-60)
    while ((Get-Date) -lt $deadline) {
        if (-not (Get-Process Rapture_Release -ErrorAction SilentlyContinue)) { throw 'Game exited before trace completion.' }
        $text = Get-Content $gameLog -Raw
        $mmrm = [Math]::Max($text.LastIndexOf('MMRM: done'), $text.LastIndexOf('Serializing scenic route manager'))   # E056: a save loads through Continue, no MMRM line
        $lastRender = [regex]::Matches($text, 'e_Render = ([01])') | Select-Object -Last 1
        $pauseCount = [regex]::Matches($text, 'e_Render = 0').Count
        if ($performanceRun -and $seenPauseCount -ge 0 -and $pauseCount -ne $seenPauseCount) {
            $stableSince = $null
            $timingStart = $null
            if ($captureProcess) {
                if (-not $captureProcess.HasExited) { Stop-Process -Id $captureProcess.Id; $captureProcess.WaitForExit() }
                $captureProcess = $null
                "capture invalidated by an intervening pause"
            }
        }
        $seenPauseCount = $pauseCount
        if ($performanceRun -and $mmrm -ge 0 -and $lastRender -and $lastRender.Groups[1].Value -eq '1') {
            if (-not $stableSince) { $stableSince = Get-Date }
            if ($InProcessTiming) {
                if (-not $timingStart -and ((Get-Date) - $stableSince).TotalSeconds -ge 30) {
                    $timingStart = [RaptureTraceInput]::GetTickCount64()
                    "in-process timing window started $(Get-Date -Format T)"
                    if ($CvarSteps) {
                        $cvarRequest = Join-Path $env:LOCALAPPDATA "RaptureVR\captures\cvarab-$ownedPid.req"
                        $padRequest = Join-Path $env:LOCALAPPDATA "RaptureVR\captures\pad-$ownedPid.req"
                        foreach ($step in ($CvarSteps -split ';' | Where-Object { $_.Trim() })) {
                            if ($step.Trim() -match '^mouse (-?\d+) (-?\d+)$') {
                                # E028: turn the view with a relative mouse move (game window in front), then let it settle.
                                Focus-Game
                                $dx=[int]$Matches[1]; $dy=[int]$Matches[2]
                                for ($k=0; $k -lt 10; ++$k) { [RaptureTraceInput]::mouse_event(1, [int]($dx/10), [int]($dy/10), 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 30 }
                                "mouse step: $dx $dy $(Get-Date -Format T)"
                                Start-Sleep -Seconds 1
                                continue
                            }
                            if ($step.Trim() -match '^wait (\d+)$') { Start-Sleep -Seconds ([int]$Matches[1]); "wait step: $($Matches[1]) s $(Get-Date -Format T)"; continue }
                            $aimRequest = Join-Path $env:LOCALAPPDATA "RaptureVR\captures\aim-$ownedPid.req"
                            $laserRequest = Join-Path (Join-Path $env:LOCALAPPDATA 'RaptureVR\captures') "laser-$ownedPid.req"
                            Set-Content -LiteralPath ($(if ($step.Trim() -like 'pad *') { $padRequest } elseif ($step.Trim() -like 'aim *') { $aimRequest } elseif ($step.Trim() -match '^(laser|panel) ') { $laserRequest } else { $cvarRequest })) -Value $step.Trim() -Encoding ascii
                            "cvar step: $($step.Trim()) $(Get-Date -Format T)"
                            Start-Sleep -Seconds 5
                        }
                    }
                    $smi = Join-Path $env:SystemRoot 'System32\nvidia-smi.exe'
                    if (-not $gpuLog -and (Test-Path $smi)) {
                        # Read-only GPU utilisation query for the timing and sampling windows.
                        $gpuLog = Start-Process -FilePath $smi -WindowStyle Hidden -PassThru -ArgumentList @(
                            '--query-gpu=timestamp,utilization.gpu,clocks.gr,power.draw', '--format=csv', '-lms', '250',
                            '-f', ('"' + (Join-Path $output 'gpu.csv') + '"'))
                    }
                }
                if ($timingStart -and [RaptureTraceInput]::GetTickCount64() - $timingStart -ge 45000) {
                    if ($Name -eq 'xr-screen' -and $CvarSteps) { 'cvar A/B diagnostic: XR submission continuity not required (desktop)' }
                    elseif ($Name -eq 'xr-screen') {
                        $xrText=Read-ProbeLog (Join-Path $gameRoot 'Bin64\RaptureVR.log')
                        $xrWindows=@([regex]::Matches($xrText,'xr-screen: submitted=(\d+) skipped=(\d+) inMs=(\d+)[^\r\n]* endTick=(\d+)') |
                            Where-Object { [long]$_.Groups[4].Value - [long]$_.Groups[3].Value -ge $timingStart })
                        if ($xrWindows.Count -lt 2 -or @($xrWindows | Where-Object {
                            [int]$_.Groups[1].Value -eq 0 -or [int]$_.Groups[2].Value -ne 0 }).Count) {
                            throw 'Game timing finished, but XR did not continuously submit scene images. Headset run invalid; inspect archived log.'
                        }
                    }
                    $instrumentation='Present timing only; no draw hooks/readbacks'
                    if ($Name -eq 'xr-screen') { $instrumentation='Present timing plus XR screen submission; no draw hooks' }
                    if ($CaptureEyes) { $instrumentation+='; diagnostic eye readbacks INVALIDATE performance comparison' }
                    [ordered]@{ startTick=$timingStart; endTick=[RaptureTraceInput]::GetTickCount64();
                        gamePid=$process.Id; noPauseCount=$pauseCount; instrumentation=$instrumentation } |
                        ConvertTo-Json | Set-Content (Join-Path $output 'timing-window.json')
                    $performanceComplete = $true
                    "in-process timing complete $(Get-Date -Format T)"
                    if ($SampleProfile) {
                        $request = Join-Path $env:LOCALAPPDATA "RaptureVR\captures\sample-$ownedPid.req"
                        $pauseBefore = [regex]::Matches((Get-Content $gameLog -Raw), 'e_Render = 0').Count
                        Set-Content -LiteralPath $request -Value '10' -Encoding ascii
                        "sampler requested $(Get-Date -Format T)"
                        $sampleDeadline = (Get-Date).AddSeconds(60)
                        do { Start-Sleep -Seconds 2; $sampleText = Read-ProbeLog (Join-Path $gameRoot 'Bin64\RaptureVR.log') }
                        while ($sampleText -notmatch 'sampler: done' -and (Get-Date) -lt $sampleDeadline -and
                               (Get-Process -Id $ownedPid -ErrorAction SilentlyContinue))
                        $pauseAfter = [regex]::Matches((Get-Content $gameLog -Raw), 'e_Render = 0').Count
                        if ($sampleText -notmatch 'sampler: done') { throw 'Sampler did not finish; timing result kept, profile missing.' }
                        if ($pauseAfter -ne $pauseBefore) { throw 'Game paused during the sampling window; profile invalid (timing result kept).' }
                        "sampler done in unpaused scene $(Get-Date -Format T)"
                    }
                    if ($CameraProbe) {
                        $request = Join-Path $env:LOCALAPPDATA "RaptureVR\captures\camprobe-$ownedPid.req"
                        $pauseBefore = [regex]::Matches((Get-Content $gameLog -Raw), 'e_Render = 0').Count
                        Set-Content -LiteralPath $request -Value '3000' -Encoding ascii
                        "camera probe requested $(Get-Date -Format T)"
                        $probeDeadline = (Get-Date).AddSeconds(90)
                        do { Start-Sleep -Seconds 2; $probeText = Read-ProbeLog (Join-Path $gameRoot 'Bin64\RaptureVR.log') }
                        while ($probeText -notmatch 'camprobe: done' -and (Get-Date) -lt $probeDeadline -and
                               (Get-Process -Id $ownedPid -ErrorAction SilentlyContinue))
                        $pauseAfter = [regex]::Matches((Get-Content $gameLog -Raw), 'e_Render = 0').Count
                        if ($probeText -notmatch 'camprobe: done') { throw 'Camera probe did not finish.' }
                        if ($pauseAfter -ne $pauseBefore) { throw 'Game paused during the camera probe; result invalid.' }
                        "camera probe done in unpaused scene $(Get-Date -Format T)"
                        if ($CameraProbeFollow) {
                            # Further requests in the same process: watch members of objects found by the previous one.
                            $doneCount = 1
                            foreach ($spec in ($CameraProbeFollow -split ';')) {
                                ++$doneCount
                                Set-Content -LiteralPath $request -Value "3000 $spec" -Encoding ascii
                                "camera probe follow requested: $spec $(Get-Date -Format T)"
                                $probeDeadline = (Get-Date).AddSeconds(90)
                                do { Start-Sleep -Seconds 2; $probeText = Read-ProbeLog (Join-Path $gameRoot 'Bin64\RaptureVR.log') }
                                while (([regex]::Matches($probeText, 'camprobe: done')).Count -lt $doneCount -and (Get-Date) -lt $probeDeadline -and
                                       (Get-Process -Id $ownedPid -ErrorAction SilentlyContinue))
                                if (([regex]::Matches($probeText, 'camprobe: done')).Count -lt $doneCount) { throw 'Camera probe follow did not finish.' }
                                if ([regex]::Matches((Get-Content $gameLog -Raw), 'e_Render = 0').Count -ne $pauseBefore) { throw 'Game paused during the camera probe follow; result invalid.' }
                                "camera probe follow done $(Get-Date -Format T)"
                            }
                        }
                    }
                    break
                }
            } elseif (-not $captureProcess -and ((Get-Date) - $stableSince).TotalSeconds -ge 30) {
                ++$captureAttempt
                $csv = Join-Path $output "presentmon-$captureAttempt.csv"
                $captureProcess = Start-Process -FilePath $presentMon -WindowStyle Hidden -PassThru -ArgumentList @(
                    '--process_id', $process.Id, '--session_name', "RaptureVR-$($process.Id)-$captureAttempt",
                    '--output_file', ('"' + $csv + '"'), '--timed', '45', '--terminate_after_timed', '--no_console_stats') `
                    -RedirectStandardOutput (Join-Path $output "presentmon-$captureAttempt.stdout.txt") `
                    -RedirectStandardError (Join-Path $output "presentmon-$captureAttempt.stderr.txt")
                "PresentMon capture $captureAttempt started $(Get-Date -Format T)"
            }
            if ($captureProcess -and $captureProcess.HasExited) {
                if ($captureProcess.ExitCode -ne 0 -or -not (Test-Path $csv)) {
                    throw "PresentMon failed; inspect presentmon-$captureAttempt.stderr.txt"
                }
                $rows = @(Import-Csv $csv)
                if ($rows.Count -lt 100) { throw 'Too few PresentMon samples.' }
                "performance capture complete: $($rows.Count) samples $(Get-Date -Format T)"
                $performanceComplete = $true
                break
            }
        } elseif ($performanceRun) {
            $stableSince = $null
            $timingStart = $null
            if ($captureProcess) {
                if (-not $captureProcess.HasExited) { Stop-Process -Id $captureProcess.Id; $captureProcess.WaitForExit() }
                "capture $captureAttempt invalidated by pause; restarting after stable scene"
                $captureProcess = $null
            }
        }
        if ($mmrm -ge 0 -and $lastRender -and $lastRender.Groups[1].Value -eq '0' -and
            ((Get-Date) - $lastResume).TotalSeconds -ge 30) {
            try {
                Focus-Game
                Start-Sleep -Seconds 5
                $latestRender = [regex]::Matches((Get-Content $gameLog -Raw), 'e_Render = ([01])') | Select-Object -Last 1
                if ($latestRender -and $latestRender.Groups[1].Value -eq '0') { Press-Enter }
                "resume after MMRM $(Get-Date -Format T)"
            } catch {
                # An attended scene trace has a person at the controls who can
                # give the game its focus back; unattended runs still stop here.
                if (-not $TraceScene) { throw }
                "resume refused, left to the person at the controls: $($_.Exception.Message) $(Get-Date -Format T)"
            }
            $lastResume = Get-Date
        }
        $probeLog = Join-Path $gameRoot 'Bin64\RaptureVR.log'
        if (-not $performanceRun -and (Test-Path $probeLog)) {
            $probeText = Read-ProbeLog $probeLog
            if ($VrAbHotkeys) {
                if ($probeText -match 'vrcam-ab: finished') { Start-Sleep -Seconds 3; "A/B finished by Ctrl+F12 $(Get-Date -Format T)"; break }
                Start-Sleep -Seconds 3; continue
            }
            if ($probeText -match 'trace: FINISH event=2 presents=(\d+) passes=(\d+)') {
                $tracedPresent = $Matches[1]
                $tracedGroups = [int]$Matches[2]
                # Latest e_Render can already be 1 again after a paused trace.
                # Validate the actual traced frame, not only the post-trace game state.
                $tracedFrame = [regex]::Match($probeText, "census: frame presents=$tracedPresent(?: CAPTURED)? draws=(\d+)")
                if (-not $tracedFrame.Success) { Start-Sleep -Seconds 1; continue }
                if ($tracedGroups -lt 20 -or [int]$tracedFrame.Groups[1].Value -lt 100) {
                    throw 'Trace captured a low-draw/loading/paused frame; archive retained, scene trace invalid.'
                }
                $text = Get-Content $gameLog -Raw
                $lastRender = [regex]::Matches($text, 'e_Render = ([01])') | Select-Object -Last 1
                if ($mmrm -lt 0 -or -not $lastRender -or $lastRender.Groups[1].Value -ne '1') {
                    throw 'Trace finished outside a confirmed running scene; result invalid.'
                }
                "trace complete in running scene $(Get-Date -Format T)"
                break
            }
        }
        Start-Sleep -Seconds 3
    }
    if ($performanceRun -and -not $performanceComplete) {
        throw 'Performance capture did not finish before deadline.'
    }
    if (-not $performanceRun -and (Read-ProbeLog (Join-Path $gameRoot 'Bin64\RaptureVR.log')) -notmatch $(if ($VrAbHotkeys) { 'vrcam-ab: finished' } else { 'trace: FINISH event=2' })) {
        throw 'Trace did not finish before deadline.'
    }
} finally {
    try {
        if ($gpuLog -and -not $gpuLog.HasExited) { Stop-Process -Id $gpuLog.Id; $gpuLog.WaitForExit() }
        if ($captureProcess -and -not $captureProcess.HasExited) {
            Stop-Process -Id $captureProcess.Id
            $captureProcess.WaitForExit()
        }
        $process = $null
        if ($ownedPid) {
            $process = Get-Process -Id $ownedPid -ErrorAction SilentlyContinue |
                Where-Object { $_.ProcessName -eq 'Rapture_Release' }
        }
        if ($process -and $deployed) {
            $process.CloseMainWindow() | Out-Null
            if (-not $process.WaitForExit(30000)) { throw 'Game did not close; keep lease and receipt for recovery.' }
        }
        if ($profileChanged) {
            Copy-Item -LiteralPath $gameProfile -Destination (Join-Path $output 'game.cfg.after-game')
            Copy-Item -LiteralPath $profileBackup -Destination $gameProfile -Force
            if ((Get-FileHash -LiteralPath $gameProfile -Algorithm SHA256).Hash -ne $profileHash) {
                throw 'User graphics profile restoration failed; keep lease for recovery.'
            }
            'user graphics profile restored and hash verified'
        }
        if ($deployed -or (Test-Path $receipt)) {
            foreach ($relative in 'Game.log','Bin64\RaptureVR.log') {
                $file = Join-Path $gameRoot $relative
                if (Test-Path $file) { Copy-Item $file (Join-Path $output (Split-Path $relative -Leaf)) -Force }
            }
            & "$PSScriptRoot\deploy.ps1" restore
        }
        $captureRoot = Join-Path $env:LOCALAPPDATA 'RaptureVR\captures'
        if ($ownedPid) {
            Get-ChildItem $captureRoot -Filter "*-$ownedPid-*.bmp" -ErrorAction SilentlyContinue |
                Move-Item -Destination $output
            Get-ChildItem $captureRoot -Filter "code-$ownedPid-*.bin" -ErrorAction SilentlyContinue |
                Move-Item -Destination $output
            Get-ChildItem $captureRoot -Filter "constants-$ownedPid-*.bin" -ErrorAction SilentlyContinue |
                Move-Item -Destination $output
            Get-ChildItem $captureRoot -Filter "profile-$ownedPid-*.txt" -ErrorAction SilentlyContinue |
                Move-Item -Destination $output
            Remove-Item -LiteralPath (Join-Path $captureRoot "sample-$ownedPid.req") -ErrorAction SilentlyContinue
            Remove-Item -LiteralPath (Join-Path $captureRoot "camprobe-$ownedPid.req") -ErrorAction SilentlyContinue
            Remove-Item -LiteralPath (Join-Path $captureRoot "cvarab-$ownedPid.req") -ErrorAction SilentlyContinue
            Remove-Item -LiteralPath (Join-Path $captureRoot "pad-$ownedPid.req") -ErrorAction SilentlyContinue
            Remove-Item -LiteralPath (Join-Path $captureRoot "laser-$ownedPid.req") -ErrorAction SilentlyContinue
            Remove-Item -LiteralPath (Join-Path $captureRoot "aim-$ownedPid.req") -ErrorAction SilentlyContinue
        }
        $cleanupOK = $true
    } finally {
        if ($cleanupOK) {
            & python $lockTool release --owner $owner --token $lease.token
            if ($LASTEXITCODE -ne 0) { throw 'Lab release failed; inspect the lease.' }
        } else { Write-Warning "Cleanup incomplete. Lab owner=$owner token=$($lease.token); do not take over." }
    }
}
