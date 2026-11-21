# Route to 90 real scene frames per second (N4)

Written 2026-11-20 05:50 by the 05:31 scheduled session. Serves Phase 1 (stereo baseline) and the performance target in D011: PSVR2 through SteamVR, about 5120 px combined (2560x2610 per eye), 90 application-rendered scene frames/s = 11.1 ms per frame.

**Scope of every number here:** the game's own desktop stereo, headset not worn (OpenXR does not render), low profile, automatic start view, 1920x1080 per eye, one machine (RTX 5070). Evidence level L3 unless marked. Nothing here is a headset (L4) result.

## Recommendation

1. **Play/perf baseline: `TimerPeriodMs=1` + `StereoDecalFix=1` + low profile.** With these the start view runs at 164–180 Presents/s (5.5–6.1 ms) in stereo at 1080p per eye. That is half of the 11.1 ms budget, so at 1080p per eye 90 FPS is no longer the problem.
2. **The open question is the eye size, and it is a GPU question.** 2560x2610 is 3.22x the pixels of 1920x1080. Whether that fits is not measured. Do not promise full-resolution 90 FPS before step B below.
3. **Plan for a per-eye render scale below 100%** and expose it as a setting. If GPU time scales mostly with pixels (likely for a deferred renderer, not shown here), about 1850–2060 px wide eyes fit; full 2560 does not.
4. **Next two actions, in order:** (A) one attended headset run of the existing stereo screen with the timer and the decal repair to confirm 90 scene submissions/s at 1080p per eye; (B) make the eye size independent of the desktop window and measure at 2560x2610.

## What is measured

| run (stereo, 1080p/eye, timer 1 ms) | Presents/s | mean frame | p99 | render-thread CPU/frame | GPU util | GPU ms (util x frame) | GPU power |
|---|---|---|---|---|---|---|---|
| `n2-stereo-t1` | 167.1 | 5.98 ms | 8.8 | 5.50 ms | 89% | 5.3 | 136 W |
| `n3-stereo-base` | 174.3 | 5.74 ms | 7.8 | 5.02 ms | 92% | 5.3 | 140 W |
| `n3-stereo-base2` | 180.5 | 5.54 ms | 7.7 | 5.06 ms | 90% | 5.0 | 143 W |
| `n3-stereo-fix` (decal repair) | 176.4 | 5.67 ms | 8.1 | 5.51 ms | 83% | 4.7 | 142 W |
| `n3-stereo-fix2` (decal repair) | 164.4 | 6.08 ms | 6.6 | 3.90 ms | 96% | 5.9 | 135 W |
| `n2-mono-t1` (mono reference) | 179.1 | 5.58 ms | 7.4 | 5.52 ms | 47% | 2.6 | 87 W |

- Before the timer change the same view ran at 32 fps in mono and stereo alike (E017). The cause was `Sleep(1)` rounding to the 15.6 ms tick in the engine's queue waits (E018).
- Stereo adds about 0.4 ms of frame time over mono. GPU work roughly doubles (2.6 → 5.3 ms): almost all GPU work is per eye.
- Stereo limiter now: render-thread work (about 4.9 ms real work per frame, sampler) and GPU (about 5 ms) together.
- Decal repair cost: +0.24 ms mean over two A/B pairs, range −0.07…+0.54 ms, inside run-to-run spread (E019).
- "GPU ms" is `nvidia-smi` utilisation times frame time. Utilisation is the share of time any GPU work ran, so this is an upper bound, not GPU busy time. The card drew 135–143 W at "83–96%" (nominal board power 250 W), which suggests real headroom above what utilisation shows. That is an inference.

## What this means for 2560x2610 (inference, not measured)

GPU time at 1080p per eye ≈ 5.3 ms. Let *f* be the share of it that scales with pixel count.

| assumption | GPU time at 2560x2610 | fits 11.1 ms? |
|---|---|---|
| nothing scales (*f* = 0) | 5.3 ms | yes |
| half scales (*f* = 0.5) | 11.2 ms | borderline, no margin |
| everything scales (*f* = 1) | 17.1 ms (58 fps) | no |

Break-even is *f* ≈ 0.49. Largest eye that fits if everything scales with pixels:

| GPU budget | eye size (same aspect as 2560x2610) | linear scale |
|---|---|---|
| 11.1 ms (no margin) | about 2060x2100 | 81% |
| 9 ms (2 ms left for eye copy, SteamVR compositor; assumed, not measured) | about 1860x1890 | 73% |

The render thread's ~5 ms is assumed not to grow with resolution. Also not measured.

## Route, in order

**A. Headset confirmation at 1080p per eye (needs the user and the headset, ~5 min).**
`powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName xr-t1-fix1 -LowestGraphics -DescribeTargets -DecalFix`
(`config/RaptureVR.xr-screen.ini` already has `TimerPeriodMs=1`; this combination has never run.) Accept only if the XR reports show about 90 scene submissions/s with zero skips while the headset is worn, and the user sees both eyes without flicker. Earlier headset runs gave 32–39/s, before the timer fix. Also check the `timer:` effect survives when the desktop window is hidden (D015 note).

**B. Eye size independent of the desktop window (code, then one measurement).**
In `xr-screen-5k/` the engine did create 2560x2610 eye textures and back buffer; afterwards the window was resized to the 1920x1080 desktop and the engine followed. So the engine can render that size; the window size is what pulls it back. Candidates, cheapest first, none tested:
1. stop the window resize from reaching the engine (proxy subclasses the game window and keeps the client size / swallows the size change), game stays windowed and partly off-screen — the headset is the display;
2. an engine variable that separates render size from window size (look in the live CVar registry for supersampling / native-resolution names; config files are ignored in this build, so it needs the in-process write route);
3. measurement aid only: NVIDIA DSR to offer a 2880x1620 desktop mode (global driver setting, affects the shared lab — user decision).

Then repeat the perf pair at 2560x2610 and read *f* directly.

**C. Tune against the measured number.** Per-eye scale first (setting), then individual low-profile items. Raising quality above the low profile is a separate problem: higher profiles currently break stereo output (E011/E012). E038 isolated the setting: `r_AntialiasingMode` ≠ 0 blacks out the eye textures; `sys_spec_shadows/objectdetail/texture` = 2 are fine in stereo. AA is held at 0 on the VR path (D029).

**D. Measure more than the start view.** Every number here is one static outdoor view. Heavier places (villages, interiors, light effects) are unmeasured and need walking, so an attended session.

**E. Real VR path.** The transport is still a head-locked stereo screen. Projection layers with the runtime's per-eye FOV and the game camera driven by `xrLocateViews` change the rendered FOV and therefore the cost; frame pacing then comes from `xrWaitFrame`. Re-measure after that step.

## Tried, with result

| what | result |
|---|---|
| Mono vs stereo at the same view (E017) | same 32 fps: a wait, not stereo cost |
| Frame-cap variables (`sys_MaxFPS`, `r_VSync`, ...) (E017) | none set; Present sync 0 |
| Read-only sampling profiler (D014) | found the `Sleep(1)` waits; now shows render work 81% of the render thread |
| `TimerPeriodMs=1` (D015) | 32 → 167 fps stereo. Keep |
| `sys_highrestimer=1` via `system.cfg` | no effect (file is ignored, E008). Dropped |
| Decal repair on a light hook path (E019) | cost ≤ 0.5 ms. Keep |
| 2560x2610 via window size (`xr-screen-5k`) | resized back to 1080p. Unsolved |
| PresentMon / FrameView | exit 1 without output in this shell. Not pursued |
| 05:31 session: 1280x720 per eye to measure GPU scaling | **failed, no data** — see below |

Not recommended: alternate-frame or reprojected stereo (excluded by the project goal), patching the engine's `Sleep(1)`, chasing the "Wait For Data" producer (no longer the stereo limiter), optimising the decal hooks further.

## Failed tonight (05:32–05:38)

Goal: measure *f* from below with 1280x720 eyes (0.44x pixels). Four guarded runs, all stopped with `Level loading not confirmed`: `n4-stereo-720`, `n4-stereo-720b` (fullscreen 720p), `n4-stereo-720w` (windowed 720p), `n4-stereo-1080-ctl` (the exact configuration that worked at 02:07). The menu rendered (2500–3600 Presents/s), the runner's foreground guard passed, Enter was sent three times per run, the game never logged `Loading level`. Each run: install restored and hash-verified, lab released.

Because the known-good control failed too, the fault is the unattended START input at this hour, not the resolution. Checked: desktop not locked, console session active, synthetic keys do register system-wide (F15 test). Not found: why the game ignores Enter (a Steam/SteamVR overlay or notice on top of the menu is one guess; no capture was taken). No further runs were made. **Unattended perf runs should be treated as broken until one passes again**; with a person present, pressing Enter by hand is enough.

## Needs the user

- Headset run A (wear the headset, start the level, stand still 1 minute).
- Decision on B.3 (DSR) if the code routes B.1/B.2 stall.
- Walking through heavier scenes for D.
- Visual check of the light-path decal repair at the SLOW road marking (open since E019).
- A look at the screen during one launch to see what sits on the menu when START is ignored.
