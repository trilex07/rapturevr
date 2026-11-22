<# E057: run a series of sim measurements one after another (each = one tools/sim-run.ps1 cycle with its own lab lock,
   install and hash-verified uninstall). Plan file lines:  <evidence-name> :: <EyeSize WxH> :: Key=Value | Key=Value ...
   '#' starts a comment. Every run: -Pace turbo, tools/sim-std-script.txt, VrRenderScale from the plan (default 100).
   A failed run is logged and the series continues. Output: test-output/matrix/<name>/ + <PlanFile>.log
#>
param([Parameter(Mandatory)][string]$PlanFile, [int]$SceneSeconds = 62)
$ErrorActionPreference = 'Continue'
$repo = Split-Path -Parent $PSScriptRoot
$log = "$PlanFile.log"
foreach ($line in Get-Content -LiteralPath $PlanFile) {
    if ($line -match '^\s*(#|$)') { continue }
    $parts = ($line -split '::') | ForEach-Object { $_.Trim() }
    $name = $parts[0]; $eye = $parts[1]
    $sets = @('VrRenderScale=100')
    if ($parts.Count -gt 2 -and $parts[2]) { $sets += @($parts[2].Split('|') | ForEach-Object { $_.Trim() } | Where-Object { $_ }) }
    if (Test-Path (Join-Path $repo "test-output\matrix\$name")) { "$(Get-Date -Format T) skip $name (exists)" | Add-Content $log; continue }
    # the previous game may still be exiting (crash reporting): wait up to 2 min for it
    for ($w = 0; $w -lt 60 -and (Get-Process Rapture_Release,WerFault -ErrorAction SilentlyContinue); ++$w) { Start-Sleep -Seconds 2 }
    "$(Get-Date -Format T) start $name eye=$eye set=$($sets -join ' ')" | Add-Content $log
    $script = Join-Path $PSScriptRoot 'sim-std-script.txt'; $seconds = $SceneSeconds
    if ($parts.Count -gt 3 -and ($parts[3] -like 'zones=*' -or $parts[3] -eq 'fovab')) {
        # E057 foveation zones A/B: the mod alternates its zones (A = INI zones, B = this list) every 20 s by GetTickCount.
        # Turbo 0-60 s (perf windows), then two 90 Hz static flicker sequences 20 s apart (one per phase).
        $sets += 'FoveationAbSeconds=20'
        if ($parts[3] -ne 'fovab') { $sets += ('FoveationAbZones=' + $parts[3].Substring(6)) }   # fovab = mode <-> off
        $script = Join-Path $repo "test-output\e57\$name.script.txt"
        @('62 pace free', '63 raw 768 only', '64 capture tag zab1', '65 capture next 24', '84 capture tag zab2', '85 capture next 24', '89 raw off') |
            Set-Content -LiteralPath $script -Encoding ascii
        $seconds = 90
    } elseif ($parts.Count -gt 3 -and $parts[3]) {
        # E057 in-run A/B: 4th field 'name:B:A,name2:B:A' (B = tested value, A = the game's value). Turbo phases of 20 s:
        # A 4-24, B 24-44, A 44-64, B 64-84 (tools/sim_ab_report.py reads the windows fully inside them); then 90 Hz
        # flicker sequences in state B (tag abB) and A (tag abA).
        $vars = @($parts[3].Split(',') | ForEach-Object { $_.Trim() } | Where-Object { $_ })
        $setB = foreach ($v in $vars) { $f = $v.Split(':'); "cvar $($f[0]) $($f[1])" }
        $setA = foreach ($v in $vars) { $f = $v.Split(':'); "cvar $($f[0]) $($f[2])" }
        $lines = @()
        foreach ($t in 24, 64) { $lines += $setB | ForEach-Object { "$t $_" } }
        foreach ($t in 44) { $lines += $setA | ForEach-Object { "$t $_" } }
        $lines += '85 pace free', '86 raw 768 only', '88 capture tag abB', '89 capture next 24'
        $lines += $setA | ForEach-Object { "92 $_" }
        $lines += '96 capture tag abA', '97 capture next 24', '101 raw off'
        $script = Join-Path $repo "test-output\e57\$name.script.txt"
        $lines | Set-Content -LiteralPath $script -Encoding ascii
        $sets += 'CvarAb=1', 'CvarAbCapture=0'
        $seconds = 103
    }
    for ($try = 0; $try -lt 40; ++$try) {   # the shared lab may be held by another session: wait and retry
        $out = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'sim-run.ps1') -EvidenceName $name -SceneSeconds $seconds `
            -Pace turbo -EyeSize ($eye.Trim()) -SetList ($sets -join '|') -ScriptFile $script 2>&1
        if (-not ($out | Select-String 'Lab acquisition refused|A game is already running')) { break }
        Remove-Item -Recurse -Force (Join-Path $repo "test-output\matrix\$name") -ErrorAction SilentlyContinue
        Start-Sleep -Seconds 30
    }
    $out | Set-Content (Join-Path $repo "test-output\matrix\$name.runner.txt") -ErrorAction SilentlyContinue
    "$(Get-Date -Format T) end $name exit=$LASTEXITCODE $((($out | Select-String 'not confirmed|not reached|exited|refused|Cleanup incomplete') | Select-Object -First 1))" | Add-Content $log
    if ($out | Select-String 'Cleanup incomplete') { "STOP: cleanup incomplete" | Add-Content $log; break }
}
"$(Get-Date -Format T) series done" | Add-Content $log
