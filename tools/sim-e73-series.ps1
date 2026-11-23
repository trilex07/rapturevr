<# E073: L2 series on tools/xrsim (waits for a free lab: no lease and no game process; never reclaims another lease).
     truth1   : Performance 120 % at 3312x3376, XrFrameGenTruth (ground truth of the synthesized frame), near-wall walk
     fovold*  : Quality + Synth, synthetic gaze, the pre-E073 eye foveation (head tangent, no filter, 150 ms hold,
                26/42 rings, guard without floor)
     fovnew*  : the same with the E073 defaults (canted centre, filter, 400 ms hold, 30:1x1,38:1x2,46:2x2, floor 26)
     *-t      : turbo (GPU cost per frame, PerfGuard=0), otherwise 90 Hz pacing
   Output: test-output/matrix/<name>/, fgt-*.bmp moved from %LOCALAPPDATA%\RaptureVR\captures into truth1.
#>
param([string[]]$Only = @(), [ValidatePattern('^[a-z0-9]+$')][string]$Prefix = 'e73')
$ErrorActionPreference = 'Continue'
$repo = Split-Path -Parent $PSScriptRoot
$log = Join-Path $repo "test-output\matrix\$Prefix-series.log"
$lockTool = 'C:\Users\Trilex\vr-test-coordination\20261110\lab-lock.py'
$walk = Join-Path $PSScriptRoot 'sim-walk-script.txt'
$turbo = Join-Path $PSScriptRoot 'sim-walk-turbo-script.txt'
$truth = Join-Path $PSScriptRoot 'sim-e73-truth-script.txt'
$old = 'FoveationGazeCant=0|FoveationGazeFilter=0|FoveationGazeHoldMs=150|FoveationGuardInnerMinDeg=0|FoveationEyeInnerDeg=26|FoveationEyeOuterDeg=42|FoveationEyeSoftEdge=0'
$q = 'VrRenderScale=1|XrFrameGen=1|FoveatedRendering=2|FoveationSimGaze=1'
$cases = @(
    @{ n = "$Prefix-truth1"; p = 'free'; s = $truth; sec = 75; set = 'VrRenderScale=120|XrFrameGenTruth=10|XrFrameGenTruthSeconds=5|VrAimMode=0|FoveatedRendering=0' },
    @{ n = "$Prefix-fovold-t"; p = 'turbo'; s = $turbo; sec = 90; set = "$q|PerfGuard=0|$old" },
    @{ n = "$Prefix-fovnew-t"; p = 'turbo'; s = $turbo; sec = 90; set = "$q|PerfGuard=0" },
    @{ n = "$Prefix-fovold"; p = 'free'; s = $walk; sec = 90; set = "$q|$old" },
    @{ n = "$Prefix-fovnew"; p = 'free'; s = $walk; sec = 90; set = "$q" }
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
    $before = @(Get-ChildItem $caps -Filter 'fgt-*' -ErrorAction SilentlyContinue | ForEach-Object Name)
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'sim-run.ps1') -EvidenceName $c.n -SceneSeconds $c.sec `
        -SetList $c.set -ScriptFile $c.s -Pace $c.p -EyeSize 3312x3376 *> (Join-Path $repo "test-output\matrix\$($c.n).runner.txt")
    "$(Get-Date -Format T) done $($c.n) exit=$LASTEXITCODE" | Add-Content $log
    $dst = Join-Path $repo "test-output\matrix\$($c.n)"
    if (Test-Path $dst) { Get-ChildItem $caps -Filter 'fgt-*' -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.Name } | Move-Item -Destination $dst }
}
"$(Get-Date -Format T) series finished" | Add-Content $log
