<# E074: L2 series on tools/xrsim for the game-motion frame generation (XrFrameGenMotion). Waits for a free lab (no
   lease and no game process; never reclaims another lease). sim-run.ps1 does install -> plain Steam start -> scene ->
   hash-verified uninstall; the caller backs up / restores the save (tools/save_guard.py).
     truth1 : the E073 ground truth (near walls / foliage, walk with the head to the side, strafes), Performance 120 %,
              now with XrFrameGenMotion=1: per set S (optical flow, as shipped) and M (game motion from the eye depth)
              from the same A, G, B; depth/motion dumps eyemv-*.bmp
     truth2 : the same script, second sample
     turn1  : ground truth while walking AND turning the head (35..100 deg/s) / stick turns: M must not lose to S
     q0-t / q1-t : Quality + Synth turbo without / with the motion (GPU cost: gpu-prof, xr-fg gpuMs, eye-depth GPU ms)
     q1     : Quality + Synth 90 Hz walk with the motion (counters: motion pushes, synthGameMv, switch resets, errors)
     pause1 : the same through two pause menus (depth lost -> optical flow with a reset -> motion again)
   Output: test-output/matrix/<name>/, fgt-*.bmp / eyemv-*.bmp moved from %LOCALAPPDATA%\RaptureVR\captures.
#>
param([string[]]$Only = @(), [ValidatePattern('^[a-z0-9]+$')][string]$Prefix = 'e74')
$ErrorActionPreference = 'Continue'
$repo = Split-Path -Parent $PSScriptRoot
$log = Join-Path $repo "test-output\matrix\$Prefix-series.log"
$lockTool = 'C:\Users\Trilex\vr-test-coordination\20261110\lab-lock.py'
$walk = Join-Path $PSScriptRoot 'sim-walk-script.txt'
$turbo = Join-Path $PSScriptRoot 'sim-walk-turbo-script.txt'
$truth = Join-Path $PSScriptRoot 'sim-e73-truth-script.txt'
$turn = Join-Path $PSScriptRoot 'sim-e74-truth-turn-script.txt'
$pause = Join-Path $PSScriptRoot 'sim-e74-pause-script.txt'
$t = 'VrRenderScale=120|XrFrameGenTruth=10|XrFrameGenTruthSeconds=5|VrAimMode=0|FoveatedRendering=0|XrFrameGenMotion=1|XrFrameGenMotionDump=6|XrFrameGenMotionDumpSeconds=5'
$q = 'VrRenderScale=1|XrFrameGen=1|FoveatedRendering=2|FoveationSimGaze=1'
$cases = @(
    @{ n = "$Prefix-truth1"; p = 'free'; s = $truth; sec = 75; set = $t },
    @{ n = "$Prefix-turn1"; p = 'free'; s = $turn; sec = 50; set = "$t|XrFrameGenTruthSeconds=3|XrFrameGenTruth=12" },
    @{ n = "$Prefix-q1-t"; p = 'turbo'; s = $turbo; sec = 90; set = "$q|PerfGuard=0|XrFrameGenMotion=1" },
    @{ n = "$Prefix-q0-t"; p = 'turbo'; s = $turbo; sec = 90; set = "$q|PerfGuard=0|XrFrameGenMotion=0" },
    @{ n = "$Prefix-q1"; p = 'free'; s = $walk; sec = 90; set = "$q|XrFrameGenMotion=1|XrFrameGenMotionDump=4|XrFrameGenMotionDumpSeconds=15" },
    @{ n = "$Prefix-truth2"; p = 'free'; s = $truth; sec = 75; set = $t },
    @{ n = "$Prefix-pause1"; p = 'free'; s = $pause; sec = 40; set = "$q|XrFrameGenMotion=1" }
)
$caps = Join-Path $env:LOCALAPPDATA 'RaptureVR\captures'
foreach ($c in $cases) {
    if ($Only.Count -and $Only -notcontains $c.n) { continue }
    if (Test-Path (Join-Path $repo "test-output\matrix\$($c.n)")) { "$(Get-Date -Format T) skip $($c.n) (exists)" | Add-Content $log; continue }
    for (;;) {
        $st = (& python $lockTool status) -join "`n" | ConvertFrom-Json
        $games = Get-Process Rapture_Release,WerFault,BorderlandsPreSequel,Wonderlands,Borderlands3,DarknessII,Singularity -ErrorAction SilentlyContinue
        if (-not $st.reserved -and -not $st.live_games -and -not $games) { break }
        Start-Sleep -Seconds 30
    }
    "$(Get-Date -Format T) start $($c.n) set=$($c.set)" | Add-Content $log
    $before = @(Get-ChildItem $caps -ErrorAction SilentlyContinue | Where-Object { $_.Name -like 'fgt-*' -or $_.Name -like 'eyemv-*' } | ForEach-Object Name)
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'sim-run.ps1') -EvidenceName $c.n -SceneSeconds $c.sec `
        -SetList $c.set -ScriptFile $c.s -Pace $c.p -EyeSize 3312x3376 *> (Join-Path $repo "test-output\matrix\$($c.n).runner.txt")
    "$(Get-Date -Format T) done $($c.n) exit=$LASTEXITCODE" | Add-Content $log
    $dst = Join-Path $repo "test-output\matrix\$($c.n)"
    if (Test-Path $dst) { Get-ChildItem $caps -ErrorAction SilentlyContinue | Where-Object { ($_.Name -like 'fgt-*' -or $_.Name -like 'eyemv-*') -and $before -notcontains $_.Name } | Move-Item -Destination $dst }
}
"$(Get-Date -Format T) series finished" | Add-Content $log
