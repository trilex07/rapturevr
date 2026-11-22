<# E066: L2 series Quality Repeat vs Synth (txfg frame generation) on tools/xrsim. Waits until the shared lab lock is free
   (never takes over a lease), then runs each case as one tools/sim-run.ps1 cycle (own lock, install, hash-verified
   uninstall). Quality = VrRenderScale=1 at the E062 start size 140 % (3744x3824).
     rep*/syn* : 90 Hz pacing, tools/sim-walk-script.txt (walk + head swings + stick turns) - pacing, latency, counters
     rept/synt : turbo, tools/sim-walk-turbo-script.txt - GPU cost per engine frame
     cap       : 90 Hz, synth with XrFrameGenCapture (synchronous S/N/N-1 eye captures; stalls, no timing)
   E068 (-Prefix e68x): ext* = XrFrameGen=2 (extrapolation t = 1.5, no added latency); cap1/extcap set
     XrFrameGenVerifyCopy=1 (private copy of N kept only to compare it with txfg_copy_newest's N).
   Output: test-output/matrix/<Prefix>-*/ and test-output/matrix/<Prefix>-series.log
#>
param([string[]]$Only = @(), [int]$SceneSeconds = 120, [ValidatePattern('^[a-z0-9]+$')][string]$Prefix = 'e66')
$ErrorActionPreference = 'Continue'
$repo = Split-Path -Parent $PSScriptRoot
$log = Join-Path $repo "test-output\matrix\$Prefix-series.log"
$lockTool = 'C:\Users\Trilex\vr-test-coordination\20261110\lab-lock.py'
$walk = Join-Path $PSScriptRoot 'sim-walk-script.txt'
$turbo = Join-Path $PSScriptRoot 'sim-walk-turbo-script.txt'
$cases = @(
    @{ n = "$Prefix-rep1"; p = 'free'; s = $walk;  set = 'VrRenderScale=1|XrFrameGen=0' },
    @{ n = "$Prefix-syn1"; p = 'free'; s = $walk;  set = 'VrRenderScale=1|XrFrameGen=1' },
    @{ n = "$Prefix-rept"; p = 'turbo'; s = $turbo; set = 'VrRenderScale=1|XrFrameGen=0' },
    @{ n = "$Prefix-synt"; p = 'turbo'; s = $turbo; set = 'VrRenderScale=1|XrFrameGen=1' },
    @{ n = "$Prefix-cap1"; p = 'free'; s = $walk;  set = 'VrRenderScale=1|XrFrameGen=1|XrFrameGenCapture=10|XrFrameGenCaptureSeconds=8|XrFrameGenVerifyCopy=1' },
    @{ n = "$Prefix-ext1"; p = 'free'; s = $walk;  set = 'VrRenderScale=1|XrFrameGen=2' },
    @{ n = "$Prefix-extt"; p = 'turbo'; s = $turbo; set = 'VrRenderScale=1|XrFrameGen=2' },
    @{ n = "$Prefix-extcap"; p = 'free'; s = $walk; set = 'VrRenderScale=1|XrFrameGen=2|XrFrameGenCapture=10|XrFrameGenCaptureSeconds=8|XrFrameGenVerifyCopy=1' }
)
foreach ($c in $cases) {
    if ($Only.Count -and $Only -notcontains $c.n) { continue }
    if (Test-Path (Join-Path $repo "test-output\matrix\$($c.n)")) { "$(Get-Date -Format T) skip $($c.n) (exists)" | Add-Content $log; continue }
    for (;;) {   # wait for a free lab (another mod's lease is never reclaimed)
        $st = (& python $lockTool status) -join "`n" | ConvertFrom-Json
        if (-not $st.reserved -and -not $st.live_games -and -not (Get-Process Rapture_Release,WerFault -ErrorAction SilentlyContinue)) { break }
        Start-Sleep -Seconds 30
    }
    "$(Get-Date -Format T) start $($c.n) set=$($c.set)" | Add-Content $log
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'sim-run.ps1') -EvidenceName $c.n -SceneSeconds $SceneSeconds `
        -SetList $c.set -ScriptFile $c.s -Pace $c.p -EyeSize 3744x3824 *> (Join-Path $repo "test-output\matrix\$($c.n).runner.txt")
    "$(Get-Date -Format T) done $($c.n) exit=$LASTEXITCODE" | Add-Content $log
}
"$(Get-Date -Format T) series finished" | Add-Content $log
