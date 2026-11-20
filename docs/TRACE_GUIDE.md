# Phase 1: composition trace (E011)

`config/RaptureVR.trace-stereo.ini` opts into an early-write stereo run with two traced immediate-context frames: menu at 15 seconds after the first Present, scene at 220 seconds. Normal profiles do not enable automatic tracing. Readbacks deliberately stall diagnostic frames and must not be used for performance measurements.

Build/test first, then run from the repository in PowerShell:

```powershell
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
tools/run-trace.ps1 -Name trace-stereo -EvidenceName trace-stereo2
python tools/trace_report.py test-output/matrix/trace-stereo2
```

The runner acquires its own shared lab lease, refuses existing games/deployment receipts/evidence folders, records the build hash, deploys with a receipt, opens Steam and sends guarded Enter presses to start/resume. It closes the game, archives PID-specific BMPs/logs, restores and hash-checks the installation, then releases the lease. If closing or restoration fails it keeps the lease/receipt for recovery. Do not take over another owner's lease. The desktop must be available for the game; Enter is refused without foreground ownership. Automatic focus/resume remains a practical runner limitation: inspect Game.log and the traced frame's draw count, not merely the script exit status.

`-LowestGraphics` backs up the user's exact `Saved Games/Rapture/game.cfg`, writes all existing `sys_spec*` levels to 1, disables AA and sets both anisotropy settings to 1. It keeps resolution, brightness and stereo mode fixed. After the game closes it archives the regenerated profile, restores the original bytes and verifies SHA256 before releasing the lease. Backup and hash are in the evidence folder for recovery after an interrupted runner. Confirm the effective values in Game.log. `perf:` records count non-test Present calls over timed intervals, including probe overhead; exclude loading, pause and synchronous trace/readback windows. This is neither a displayed-frame counter nor CPU/GPU timing.

The trace records, within one Present interval:

- Pixel-shader inputs (128 SRV slots), colour outputs (8 RTV slots), shader pointer identity and viewport for each state group with draws. Groups end on target/shader/resource changes, target clear, copies, ClearState or Present.
- Compute Dispatch input SRVs and the first eight CS UAV outputs, plus CopyResource/CopySubresourceRegion endpoints.
- Native texture identity, dimensions, format, mip/array/sample counts, bind flags and an existing D3D debug name, when present. It does not assign names to game resources.
- Bounded snapshots of single-output small-draw groups before reuse and final full-size resources at Present. Half the budget is reserved for final resources. A small draw is a vertex/index-count heuristic, not proof that a pass is a fullscreen effect. Multisampled textures are resolved; array/mipped snapshots are explicitly skipped rather than silently labelling one slice as an eye.

Version 0.0.10 tracks working render/depth/UAV textures and explicit copy endpoints. Pure material SRVs are represented as `r-1`, avoiding the 0.0.9 failure where material maps exhausted the 256-resource registry. `resourceDropped` must be zero to trust working-resource identity coverage; `snapshotsSkipped` reports the separate image budget. The trace does not cover deferred contexts, every ContextN extension, vertex-shader texture reads, or CPU camera objects. Check `execLists` and `hookLost` in the census. `geometry` in a group record means a draw exceeded the small-draw heuristic or had unknown indirect arguments; it is not an engine semantic name.

The later 0.0.10 diagnostic build also snapshots registered full-size resources immediately before full-size RGBA8 CopySubresourceRegion boundaries. It reads the bound VS constant buffers there and at the first two qualifying full-size MRT geometry draws (`main1`/`main2`). These are raw GPU data with no inferred matrix semantics. The MRT draw heuristic can select different objects; differing words alone do not prove different cameras. `python tools/trace_boundary_report.py <run-directory>` compares matching resource IDs at the two boundaries and lists changed constant-buffer float words. The runner archives the corresponding `constants-*.bin` files. All images and binaries remain ignored local diagnostic artifacts.

Resource IDs are local to a trace event, and pointers to a game process. Match pointers to follow a menu target into a scene trace, and compare shader identities only within the same process. Do not equate matching sizes, two MRT attachments or PS slots 0/1 with a proven eye pair. Require comparable same-frame scene images with depth-dependent parallax. HDR BMPs are clamped/square-root encoded for inspection and are not raw linear HDR values.

`tools/live_texture_owners.py PID POINTER... --output metadata.json` can read non-executable game data for pointer references and `$Stereo` name clues while the same lab lease is held. It requests only query/read permissions, refuses another executable, saves metadata rather than memory dumps, and does not prove structure offsets from proximity. No decrypted code or extracted game assets belong in commits.

## 5K/90 measurement and transport prerequisites

`config/RaptureVR.perf-stereo.ini` enables the verified early stereo values but disables Present/draw hooks and all image readbacks. Run under the same guarded harness:

```powershell
tools/run-trace.ps1 -Name perf-stereo -EvidenceName perf-low-1080b -LowestGraphics
python tools/presentmon_report.py test-output/matrix/perf-low-1080b/presentmon-1.csv
```

PresentMon targets only this game PID, with a unique ETW session name; it never stops another capture session. Recording begins after 30 seconds of confirmed unpaused scene and lasts 45 seconds. A pause invalidates that attempt. The report separates swapchains, application frame times, CPU wait/busy, GPU busy and display metrics when available. The first sample is excluded. Passing a desktop budget does not establish headset timing or correct head tracking.

N1 (E017): `-Name perf-mono` is the identical control without any stereo write. `-SampleProfile` (requires `-InProcessTiming`) arms the read-only sampler (D014) and the pacing-variable dump; after the 45 s timing window the runner requests one 10 s sampling window and archives `profile-<pid>-<tick>.txt` plus `gpu.csv` (a read-only `nvidia-smi` query, 250 ms). A pause during sampling invalidates the profile; the timing result stays valid. Do not use timing lines that overlap the sampling window: sampling shortens the game's sleeps.

```powershell
tools/run-trace.ps1 -Name perf-stereo -EvidenceName n1-stereo1 -LowestGraphics -InProcessTiming -SampleProfile
tools/run-trace.ps1 -Name perf-mono -EvidenceName n1-mono1 -LowestGraphics -InProcessTiming -SampleProfile
```

`-HighResolutionTimer` appends the game's own `sys_highrestimer=1` setting through the deployment receipt, then restores system.cfg. The shipped configuration defaults to 0. This is a separate pacing hypothesis, not an established fix. `-RenderWidth/-RenderHeight` changes only those profile dimensions, reversibly. `-DescribeTargets` adds a sparse Present descriptor query every ten seconds (no Draw hooks, readbacks or key thread); use it to verify actual source/back-buffer texture sizes rather than trusting a requested configuration value. Its overhead differs from the hook-free baseline and must be reported.

Optional OpenXR inventory build:

```powershell
cmake -S . -B build -DRAPTURE_XR_TOOLS=ON -DOPENXR_SDK="$env:OPENXR_SDK"
cmake --build build --config Release
# Hold our own lab lease before this call: the loader can start SteamVR.
build/Release/xr_inventory.exe
```

This tool creates no session or render layer. It queries HMD view recommendations and the required D3D11 adapter LUID; adapter matching follows the [Khronos D3D11 graphics-requirements contract](https://registry.khronos.org/OpenXR/specs/1.1/man/html/xrGetD3D11GraphicsRequirementsKHR.html). A combined 5120-pixel target means 2560-wide eyes, with height scaled from actual runtime recommendations. Report actual dimensions and sample count. No global OpenXR registry settings are changed.

`src/gpu_eye_copy.*` validates both current eye/destination textures before either GPU copy, rejects duplicate/aliased eyes, a different device, CPU-accessible or unsupported layouts, and changes no pipeline state. It requires matching per-eye dimensions; it performs no CPU readback, resampling, flush or wait. It is now used by the opt-in `xr_screen` diagnostic, whose frame owner supplies acquire/wait/release ownership. WARP pixel correctness and refusal tests do not measure RTX5070 copy throughput or prove headset visual correctness.

Experimental stereo screen (head-locked, no game camera tracking):

```powershell
tools/run-trace.ps1 -Name xr-screen -EvidenceName xr-eyes-stop -LowestGraphics -HighResolutionTimer -DescribeTargets -CaptureEyes
```

Use a fresh EvidenceName. The runner acquires the lab lease, deploys the app-local loader with a receipt, restores graphics profile/install hashes and releases the lease on exit. `-CaptureEyes` is optional: at most12 same-frame source-left/source-right/desktop triplets, at15-second intervals. It performs synchronous readbacks and invalidates performance comparison. Without it, transport uses GPU-only copies. Native input identity is validated against the learned compositor and dimensions. Neither 90-Hz runtime acceptance nor89.9-FPS menus demonstrate90-FPS scene rendering. `-RenderWidth 2560 -RenderHeight 2610` currently gets resized by the game/window to1920x1080; verify actual descriptors and do not label this5K. No global SteamVR/OpenXR settings are changed.

PresentMon currently exits1 without output on this machine. Use `-InProcessTiming` for bounded Present/CPU evidence; it does not measure GPU busy time. XR runs additionally require positive, skip-free XR submission reports within the scene timing window. Removing the headset can make shouldRender false while the desktop game continues; such a game timing window must not pass headset acceptance.

N2 (E018, D015): `-TimerPeriod 1` sets `TimerPeriodMs=1`; the proxy calls `timeBeginPeriod(1)` at input init (process-only) and logs `timer:` with the measured in-process `Sleep(1)` before/after. Every perf baseline from now on uses it; without it the scene is capped near 32 fps by the timer. `gpu.csv` (nvidia-smi, 250 ms) is now written for every `-InProcessTiming` run.

```
tools/run-trace.ps1 -Name perf-stereo -EvidenceName n2-stereo-t1 -LowestGraphics -InProcessTiming -SampleProfile -TimerPeriod 1
tools/run-trace.ps1 -Name perf-mono -EvidenceName n2-mono-t1 -LowestGraphics -InProcessTiming -SampleProfile -TimerPeriod 1
```

N3 (E019, D013): `-DecalFix` without `-TraceScene` sets only `StereoDecalFix=1`; the proxy then uses the light hook path (CopyResource + OMSetRenderTargets*, no census, no draw hooks). Log lines: `decalfix: light hooks installed`, `decalfix: code verified, armed (path=light)`, `decalfix: framesRepaired=...` and `decalfix: light hooked calls ...` every 10 s. A/B used tonight:

```
tools/run-trace.ps1 -Name perf-stereo -EvidenceName n3-stereo-base -LowestGraphics -InProcessTiming -TimerPeriod 1
tools/run-trace.ps1 -Name perf-stereo -EvidenceName n3-stereo-fix -LowestGraphics -InProcessTiming -TimerPeriod 1 -DecalFix
```
