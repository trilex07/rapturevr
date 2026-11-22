<# E058: one stereo check run on the simulator (90 Hz pace, 2672x2728, tools/sim-stereo-script.txt) with optional INI
   keys, retried while the shared lab is busy; then tools/stereo_missing.py on every captured pose.
   Usage: tools/sim-stereo.ps1 -Name st-cur [-SetList "Key=Value|..."] #>
param([Parameter(Mandatory)][ValidatePattern('^[a-z0-9-]+$')][string]$Name, [string]$SetList = '', [string]$Script = 'sim-stereo-script.txt', [int]$Seconds = 78)
$repo = Split-Path -Parent $PSScriptRoot
$sets = 'VrRenderScale=100' + $(if ($SetList) { '|' + $SetList } else { '' })
for ($try = 0; $try -lt 60; ++$try) {
    $out = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'sim-run.ps1') -EvidenceName $Name -SceneSeconds $Seconds `
        -Pace free -EyeSize 2672x2728 -SetList $sets -ScriptFile (Join-Path $PSScriptRoot $Script) 2>&1
    if (-not ($out | Select-String 'Lab acquisition refused|A game is already running')) { break }
    Remove-Item -Recurse -Force (Join-Path $repo "test-output\matrix\$Name") -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 20
}
$out | Set-Content (Join-Path $repo "test-output\matrix\$Name.runner.txt")
$cap = Join-Path $repo "test-output\matrix\$Name\sim\capture"
if (-not (Test-Path $cap)) { "no captures: $(($out | Select-String 'throw|not confirmed|not reached|refused') | Select-Object -First 1)"; exit 1 }
Get-ChildItem $cap -Filter '*_left.png' | Where-Object { $_.Name -notlike '*_raw_*' } | ForEach-Object {
    $tag = $_.Name -replace '_left\.png$', ''
    & python (Join-Path $PSScriptRoot 'stereo_missing.py') (Join-Path $repo "test-output\matrix\$Name") $tag
}
