# Foveated rendering — feasibility and recommendation

Written 2026-11-20 by the `foveated` side session. Serves the performance side of Phase 3 (VR camera path at 90 fps) and the open "eye size is a GPU question" item in [ROUTE_TO_90FPS.md](ROUTE_TO_90FPS.md). The feasibility study below is **L1**; the implementation that followed (D027, E035, section "Implementation") has an **L3** result (desktop, headset not worn). Nothing here is L4.

**Correction (after the first L3 run, E035):** the study first read the FOV in the `vrcam: recentred …` log line as tangents. They are **angles in radians**. The real PSVR2 tangents are L −1.842 / R +0.947 / U,D ±1.329 (61.5° / 43.4° / ±53°). All numbers below are the corrected ones.

## Recommendation

1. **Fixed foveated rendering with NVAPI variable rate shading (VRS) inside the proxy**, opt-in (`FoveatedRendering`, absent = today's behaviour). It is the only route that is possible in D3D11 on this engine without touching the engine's frustum, camera or shaders. It does not change geometry or depth, so stereo disparity and the D021 symmetric-FOV shadow fix are untouched. **Built (D027); L3 A/B: 7.2–7.8 ms → 5.8–6.2 ms GPU per frame with 30/45° rings (E035).**
2. **Always shade the ~24 % of each eye that lies outside the lens FOV at 4x4.** That area exists only because D021 renders the symmetric covering FOV; it is waste today (D021's "about a quarter" was right).
3. **Spend the saving on resolution, not on headroom.** The VR profile renders 2560x1440: 695 px per tangent unit horizontally, 542 vertically, against SteamVR's 100 % recommendation of ~960 / ~1030. The user's "low resolution" (E024) matches this.
4. **Eye-tracked foveation** is built as the third panel option: this PC's SteamVR exposes `XR_EXT_eye_gaze_interaction` with `supportsEyeGaze=1`, but only because the third-party **PSVR2Toolkit** driver is installed. Without a fresh gaze it runs the fixed pattern. Gaze data itself is unverified until L4.
5. **Do not pursue** quad views, OpenXR Toolkit, PimaxXR, engine CVars or multi-resolution / lens-matched shading (reasons below).

## Inventory (L1, this PC, 2026-11-20)

| item | result | source |
|---|---|---|
| GPU | NVIDIA GeForce RTX 5070, driver 621.14, 12 GB, 250 W | `nvidia-smi` |
| D3D11 VRS via NVAPI | `NvAPI_D3D1x_GetGraphicsCapabilities`: `bVariablePixelRateShadingSupported=1` (bits 0x7); a 160x90 `R8_UINT` shading-rate texture (16x16 tiles of a 2560x1440 eye) and `NvAPI_D3D11_CreateShadingRateResourceView` succeed on a feature-level 11_0 device | `tools/foveation_nvapi_vrs_probe.cpp`, `test-output/foveation-l1/nvapi_vrs_probe.txt` |
| OpenXR runtime | SteamVR/OpenXR 2.18.4, system `playstation_vr2`, recommended 2676x2728 per eye | `tools/foveation_xr_ext_probe.cpp`, `test-output/foveation-l1/xr_ext_probe.txt` |
| Eye gaze | `XR_EXT_eye_gaze_interaction` v2 listed; instance created with it; `XrSystemEyeGazeInteractionPropertiesEXT.supportsEyeGazeInteraction = 1`. Gaze samples not read (needs a session and the headset worn) | same |
| Where gaze comes from | `PlayStation VR2 App\SteamVR_Plug-In\bin\win64\driver_playstation_vr2.dll` is the PSVR2Toolkit proxy (`driver_playstation_vr2_orig.dll` next to it, backup folder dated 2025-09-19); strings `Enabling PSVR2 gaze tracking...`, `/eyetracking`, `gaze_calibration_blob.bin`; its C API (`psvr2_toolkit_gaze_status`) also exists | binary strings |
| View configurations | only `PRIMARY_STEREO` — no `XR_VARJO_quad_views` | probe |
| Other useful extension | `XR_KHR_visibility_mask` v2 (hidden-area mesh) | probe |
| Runtime eye FOV | logged as angles (rad) L −1.073, R 0.758, ±0.926 = tangents L −1.842, R 0.947, ±1.329; R mirrored; IPD 64 mm | `test-output/matrix/e32-hmd1/RaptureVR.log` (L4 run) |
| Engine CVars | no foveation / shading-rate CVar in `Rapture_Release.exe`. Uniform half-res knobs exist (`r_SSAODownscale`, `r_ParticlesHalfRes`, `r_SSReflHalfRes`, `r_ssdoHalfRes`, `r_ShadowsMaskDownScale`), plus `r_Supersampling` (up only). `r_DeferredShadingTiled` exists; only the console configs set it (=2), PC value not read | exe strings, `engine/engine.pak` `Config/*` |
| Implicit API layers | only Virtual Desktop's `openxr-oculus-compatibility` registered (HKLM); no OpenXR Toolkit / quad-views layer installed | registry |

## Where the pixels go (L1 arithmetic, corrected)

Symmetric cover (D021) spans tangent −1.842…+1.842 horizontally; the left eye sees only up to +0.947, so **24.4 %** of every eye's pixels lie outside the lens FOV (pixels are linear in tangent). Corners outside the lens circle add more; the visibility mask would give the exact figure but needs a session.

Shaded work relative to full rate, 2560x1440 eye, rings centred at tangent 0 (optical axis), outside-lens area always 4x4 (`tests/fovea_smoke.cpp` uses the same model):

| pattern (full rate ≤ inner, 2x2 ≤ outer, 4x4 beyond) | shaded work |
|---|---|
| outside-lens block only | 77 % |
| fixed 40°/55° (default) | 34 % |
| fixed 35°/50° | 26 % |
| fixed 30°/45° (first L3 run) | 20 % |
| gaze-centred 20°/35° (eye default) | 12 % |

**Measured (L3, E035 `e35-fov1`, fixed 30°/45°, start view, headset not worn):** GPU span from the first scene target to Present 7.24–7.76 ms off vs 5.77–6.21 ms fixed in alternating 8 s phases — about 1.5 ms (≈20 %) saved for an 80 % cut in shaded work, i.e. roughly a quarter of the scene GPU time is VRS-reducible pixel shading at this view. The earlier inference (1.3–2.9 ms) was in range. The default 40°/55° pattern shades more and will save less (not measured yet).

## Routes, one by one

### 1a. VRS through NVAPI in D3D11 (fixed foveation) — **recommended**

- **Possible?** Yes on this machine (L1 probe above). D3D11 has no core VRS; NVAPI provides it on Turing and later (`NvAPI_D3D11_CreateShadingRateResourceView`, `NvAPI_D3D11_RSSetShadingRateResourceView`, `NvAPI_D3D11_RSSetViewportsPixelShadingRates`). NVIDIA only: AMD/Intel have no D3D11 VRS, so the option must stay opt-in with a clean fallback. OpenXR Toolkit used exactly this method for D3D11 games (method reference only).
- **How in our proxy.** We already hook `OMSetRenderTargets*` on the light decal path (D013/E019) and know the eye targets (`src/gfx_probe.cpp`) and which eye the render thread is on (`src/vr_camera.cpp` SetCamera order). When a render target of the eye size (ForceRender size) is bound during an eye's scene passes: bind that eye's shading-rate view and enable viewport rates; when any other size is bound (shadow maps, half-res buffers, the cinema-screen / UI path, copies into the OpenXR swapchain): disable. Two 160x90 rate images (left/right mirror of the outside-lens block). Optional: rebuild them from `XR_KHR_visibility_mask` once per session.
- **Stereo risk: low.** Geometry, depth and both eye frustums are unchanged, so disparity is unchanged. Both eyes get the same rate at the same visual angle, so no rivalry at the centre; the periphery differs only by the inner block that is outside the lens anyway.
- **Shadow risk: low.** No change to the frustum, so the D021/E027 problem (exe+0x10A7364 ignoring asymmetry) is not touched; symmetric FOV stays. Shadow-map passes use other target sizes and are excluded by the size filter. The screen-space shadow-mask pass (eye-sized, fullscreen) would be coarse in the periphery → blockier shadow edges there, by design.
- **Other risks.** (a) If PC lighting runs as a tiled compute pass (`r_DeferredShadingTiled`), that part gets no saving — read the live value in the first L3 run. (b) Coarse G-buffer shading duplicates normals over 2x2 → slightly blocky lighting at the edges; screen-space effects read neighbours and may shimmer at rate borders. (c) Whether the engine's own `RSSetViewports` resets NVAPI's per-viewport rate state is unknown → re-apply after each eye-target bind. (d) Must run on the render thread's immediate context.
- **Cost.** One new module (~300–500 lines, `src/vrs_foveation.cpp`), NVAPI by `nvapi_QueryInterface` (no SDK dependency needed, IDs as in the probe), INI keys + runner switch, one refuse/smoke test offline. Then L3 A/B (same-frame eye captures for artefacts + timing) and an L4 look.

### 1b. Engine CVars — **no foveation available**

No shading-rate, lens or foveation variable exists in this build. The uniform half-res knobs above are ordinary quality/cost settings (could be tuned like any low-profile item), not foveation. Engine config files are ignored in this build anyway (E008); values would go through the in-process write route.

### 1c. Render the periphery into a smaller target — **not viable**

- Multi-view (inset + periphery): CryEngine 3.6's stereo path renders exactly two scene views; more views means more full scene passes. The render thread is already ~5 ms per frame (ROUTE_TO_90FPS), so two extra passes cost more than they save, and the engine has no hook for it.
- NVIDIA Multi-Res / Lens-Matched Shading (VRWorks, NVAPI): need every screen-space shader (deferred lighting, post) to understand the warped space — engine shaders would have to be rewritten. Not realistic, also legacy tech.
- Lowering the whole eye size is the existing render-scale knob, not foveation.

### 2. Eye-tracked foveation — **possible later, PSVR2Toolkit-only**

- **Possible?** The runtime path exists here (L1). Implementation = add `XR_EXT_eye_gaze_interaction` to instance creation in `src/xr_screen.cpp`, a gaze pose action bound to `/interaction_profiles/ext/eye_gaze_interaction` → `/user/eyes_ext/input/gaze_ext/pose` in `src/xr_input.cpp` (action set exists), locate it at the predicted display time, project into each eye's tangent space, and shift the VRS pattern (update the 160x90 rate image per frame, or pick from precomputed offsets).
- **Gain.** Gaze-centred rings allow ~15 % shaded work vs ~38–51 % fixed → a further ~0.8–1.5 ms at 2560x1440 by the same inference, more at higher eye sizes.
- **Risks.** Only users with PSVR2Toolkit (third-party driver replacement) get gaze; the stock driver does not expose it, so fixed foveation must remain the default. Gaze quality, latency and calibration are unknown until an L4 read; a late or noisy gaze makes coarse shading visible where the user looks — needs a fallback to the fixed pattern when gaze is invalid or stale. Stereo/shadow risks are the same as 1a.
- **Cost.** Small once 1a exists (~150 lines + headset validation).

### 3. Runtime / tool solutions — **not compatible or not needed**

- **Quad views (`XR_VARJO_quad_views`).** SteamVR does not offer it (only `PRIMARY_STEREO`). The Quad-Views-Foveated API layer can add it on any runtime, but the application must then render four views — same multi-view problem as 1c — and the layer is unmaintained.
- **OpenXR Toolkit.** Unmaintained, not installed; would inject a third-party layer and its own D3D11 hooks next to ours; its VRS heuristic guesses eye targets from the swapchain size, while our eyes are engine targets copied into the swapchain. Conflicts with a native, reversible mod. Useful only as a method reference for the NVAPI calls.
- **PimaxXR.** A runtime for Pimax headsets; irrelevant to PSVR2 on SteamVR.
- **`XR_KHR_visibility_mask`.** Not foveation, but gives the exact invisible area per eye; best used to shape the 4x4 region of the VRS image (stencil injection into the engine's own deferred stencil use is riskier and not proposed).

## Implementation (D027, E035) — built 2026-11-20

Requested by the user after this study: "like Tiny Tina and Borderlands 3, with a VR-settings choice off / fixed / eye tracked".

- **Reference read:** Borderlands 3 VR `src/foveated_vrs.cpp` (D3D11, NVAPI VRS through MinHook detours on OMSetRenderTargets / OMSetRenderTargetsAndUAVs / RSSetViewports, one rate map for a double-wide frame, palette 1x1 / 2x2 / 4x4, gaze from the PSVR2Toolkit C API with fixed fallback after 250 ms, panel row "Off / Fixed / Eye tracked" + status line). Tiny Tina VR `src/gfx/foveated_vrs.cpp` + `fovea_math.h` (D3D12 VRS tier 2, same palette, gaze provider, 300 ms fallback, gaze axis remap "-x,y,-z" for the toolkit data). Both: method only.
- **Rapture:** `src/foveation.{h,cpp}` + pure `src/fovea_math.h`; hooks = the existing light shadow table (`gfx::EnableLightClient`); eye from vr_camera's render-thread match; per-eye maps with the outside-lens block; gaze via `XR_EXT_eye_gaze_interaction` (`xrinput::LocateGaze`, VIEW space — no axis remap needed); mode from `vrsettings::FoveationMode()`; status `fovea::StatusLabel()`.
- **Keys:** `FoveatedRendering` (presence arms; 0/1/2 start mode), `FoveationFixedInnerDeg`=40, `FoveationFixedOuterDeg`=55, `FoveationEyeInnerDeg`=20, `FoveationEyeOuterDeg`=35 (defaults after E035), diagnostics `FoveationGpuTiming=1` (D3D11 timestamp span from the first scene target to Present, per mode) and `FoveationAbSeconds=N` (alternate the start mode with off every N s for an in-run A/B). Runner `-Foveation N -FoveationGpuTiming -FoveationAb N` (needs `-VrCamera`).
- **Tests (L1):** `fovea_smoke` (maps with the e32-hmd1 FOV: outside-lens block 24.4 % all 4x4, right eye mirrors left, fixed 40/55 share 0.34, gaze moves the full-rate area, bad gaze rejected, mode fallback, NVAPI install on this RTX 5070 logged as installed); `decalfix_light_client` (client gets install / target binds after the runtime call, KEEP skipped / viewports / present; decal repair not armed).

## Next steps (if accepted)

1. L3: read live `r_DeferredShadingTiled` and the per-pass target sizes in the VR profile (existing `-DescribeTargets`).
2. Implement 1a behind `VrsFoveation` with presets 0 off / 1 inner-only / 2 conservative / 3 balanced; offline refuse test.
3. L3 A/B with `tools/run-trace.ps1` (in-process timing, same-frame eye captures), preset 0 vs 1 vs 3 at 2560x1440, then at a larger eye size.
4. L4: user look at the periphery and the rate borders; pick the preset.
5. Only then 2 (gaze) as `VrsGaze=1`.
