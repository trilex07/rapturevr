# RaptureVR implementation plan

## Primary goal
Explore Everybody's Gone to the Rapture in genuine same-frame stereo VR with natural head movement, tracked controllers, comfortable movement, readable Polish subtitles, and usable world interactions and menus. Quality should match the interaction and configuration standards of the existing Tiny Tina and Borderlands projects, adapted to a narrative exploration game.

## Status — 2026-11-20
Mode: agentic | Gate: hard for camera/stereo acceptance | Stage 0 passed for keyboard/mouse; Stage 1 in progress, gate open

- Built and tested offline: read-only binary census; x64 diagnostic DirectInput proxy; native input forwarding smoke test.
- Tested in game (2026-11-19, `docs/playtests/PLAYTEST-0.md`): proxy loads in `Rapture_Release.exe`, diagnostic log written, game starts and exits cleanly, install restored with matching hashes.
- Also tested in game: with the proxy present, keyboard menu navigation, scene load, W movement, mouse look, pause menu and normal exit all work.
- Stage 0 gamepad check: game's XInput path confirmed with a synthetic pad (E029, L3); a physical pad has not been connected yet. Deploy/restore is now `tools/deploy.ps1` (receipt, backup, hash verification).
- Stage 1 history (E003–E011): stereo config files ineffective, early in-process variables reach the renderer, higher-quality runs render geometry but present stale/black output. E012 below establishes scene stereo on the low profile.
- Implemented: DX11 capture/census/dependency trace and native-eye identification. OpenXR hardware inventory tool built; no XR session/eye transport, 6DoF, stereo camera integration, controllers, hands, menus or packaging yet.
- Excluded by game scope: firearms, reloads and combat holsters. Physics grabbing/body IK remain feasibility questions, not promised native features.
- 2026-11-20, E014 (L3): the road marking missing from the right eye is lost in the second eye's G-buffer — one copy plus ten decal-style groups are issued in the first eye render only. Engine cause not identified; next step D012. Binocular-content part of the Stage 1 gate stays open.
- 2026-11-20, E015 (L3): cause read from live code — the deferred-decal list count is zeroed after the first eye. Opt-in repair D013 confirmed in game (E016, L3 capture): decals in both eye sources. Headset impression not yet recorded.
- 2026-11-20, E017 (L3 + L1, performance toward 90 FPS): mono and stereo both run at ~32 fps at the start view. Both engine threads mostly wait. Leading hypothesis: `Sleep(1)` granularity in the main thread's "Wait For Data". Next test is N2 in HANDOFF.
- 2026-11-20, E018 (L3, desktop stereo, headset off): `TimerPeriodMs=1` (in-process `timeBeginPeriod(1)`, D015) lifts the start view from ~32 to 167 fps stereo / 179 fps mono at 1080p per eye, low profile. Stereo is now bound by render-thread work plus GPU (~89% busy). 2560x2610 eyes and OpenXR/headset frame timing not measured.
- 2026-11-20, E019 (L1 + L3, desktop stereo, headset off): the decal repair runs on its own light hook path (CopyResource + OMSetRenderTargets*, no census, no draw hooks). In game it armed and repaired every scene frame at the start view; frame-time cost not resolved beyond run-to-run spread (+0.24 ms mean over two A/B pairs, range −0.07…+0.54 ms; hook overhead itself ≈ 3 µs/frame offline). Visual check of this path not done. One more first-eye-only group found (256x256 mip chain reused by eye 2), cause not read.
- 2026-11-20, N4 (D016, `docs/ROUTE_TO_90FPS.md`): route to 90 FPS written. Baseline timer + decal repair gives 164–180 fps stereo at 1080p per eye (L3, desktop stereo, headset off, start view). Cost at 2560x2610 not measured; a 720p scaling measurement failed because unattended START was ignored in four runs incl. a known-good control (E020). Next: attended headset run with timer + repair, then eye size independent of the desktop window.
- 2026-11-20, E023/D018 (Phase 3 started; Stage 1 stereo gate passed in the headset per E012/E016/E022): engine eye cameras located (main-thread stereo scene function → renderer SetCamera slot). Head rotation, OpenXR IPD and runtime asymmetric FOV now drive the engine's own two eye cameras; projection layer with render-matched pose/FOV. L3 desktop: hooks armed, 90 pairs/s, 100% render-thread matches, IPD 64 mm. **L4 headset check pending.** Open: culling with the centre camera (edges / head turns), eye render size vs ~1:1 FOV, 6DoF (stage 4).
- 2026-11-20, E024/D019 (Phase 3): **L4: user sees the world in VR around the head** (`e23-hmd1`, projection layer 898/899 frames per window in the scene). Reported: low resolution, slight stretching when turning the head. Projection matrix = submitted FOV (L3), so FOV mismatch is ruled out; 6DoF (`VrCameraPosition=1`) is the next candidate, L3 armed only. Render size above the desktop works (2560x2610 held, L3) but costs 13–14 ms; next headset run at 2048x2088 with 6DoF.
- 2026-11-20, E025/D020 (Phase 3, L4): culling/streaming camera follows the head (execute breakpoint), world-anchored 16:9 cinema screen for menus/videos, 2560x1440 + 6DoF + runtime FOV at 90 fps. Open: indoor shadows, double cursor icon, splash stereo, cutscene detection.
- 2026-11-20, E026 B1 (Phase 3, L4 + same-frame captures, `e25-shadow3`): plain engine stereo on the head-locked screen (no VR cameras), 2560x1440, attic room — no broken indoor shadows (user: "all seemed OK"; beam shadow identical in both eye captures). The wedge artefacts of `e25-shadow1` therefore come from the VR camera path (D018–D020), not from engine stereo. Next: isolate which part (asymmetric FOV, 6DoF eye offsets, head-following culling camera).
- 2026-11-20, E027/D021 (Phase 3, L3 same-frame eye captures at the attic, headset not worn): the indoor shadow wedges come only from the **asymmetric** eye FOV; symmetric cover FOV is clean in both eyes with 6DoF, culling follow and cl_fov 110 on; 6DoF/culling follow/cl_fov do not cause it. Code: engine shader constant case exe+0x10A7364 reconstructs screen→view from FOV+ratio only (ignores CCamera asymmetry). Fix: `VrCameraSymmetricFov=1` in the VR profile (opt-in key, fallback 0). L4 (`e27-hmd1`): user confirms shadows OK at 89–90 fps, projection layer every frame; GPU cost of the wider frustum not measured. New open item: the sun does not fuse (different position per eye).
- 2026-11-20, E028/D022 (Phase 3, L3 same-frame eye captures, headset not worn): the sun did not fuse because the HDR sky dome (radius-1 sphere) is placed at the centre camera once per frame (`C3DEngine::RenderSkyBox`, exe+0x1B33E0) → ~1 m parallax on the disc (VR profile +46 px). Fix `SkyDomeScale=1000` (opt-in, Dr1 execute breakpoint, bytes verified, in the VR profile): disc disparity 0.0–0.1 px in the VR profile (`e28-fix3`), plain stereo excess −13.4 → +0.2 px. **L4 (`e28-hmd1`): user confirms the sun fuses ("jest idealnie słońce"), 88–90 fps, projection layer every frame.**
- 2026-11-20, E029/D023 (Phase 3/4, L3 desktop eye captures, headset not worn, no physical pad present): the game polls XInput through its own `xinput1_3.dll` (IAT by ordinal); the proxy does not touch it. With a synthetic pad (verified IAT pass-through) in the VR camera profile, right stick turns the view (adds to head yaw via the body yaw), left stick walks, stick pitch zeroed (`PadNoPitch`). The doubled cursor icon is the engine's hardware-mouse cursor at screen depth; `HideHardwareCursor=1` (CHardwareMouse +0x51, bytes/vtables verified) removes it from all eye captures. Both in the VR profile. **L4 headset check pending; real pad untested (none connected).**
- 2026-11-20, E030/D024 (Phase 4 started, L3 desktop, headset not worn): PSVR2 Sense controllers mapped to the game's pad through OpenXR actions (`XrPad=1`, in the VR profile): left stick walk, right stick turn, right trigger interact, Cross walk faster, Triangle pause, Circle back, left trigger + right stick tilt. Action set attaches and stays neutral while unfocused; real controller input not yet seen. **L4 headset check pending.**
- 2026-11-20, E032/D026 (Phase 3/4, L3 desktop, headset not worn): `VrAimMode` 0 game / 1 head / 2 right controller built: the game's own view angles (Ang3, found live, checked every frame) are written each frame to body yaw + target; eye cameras keep an own body yaw that stick turning moves. L3: game camera follows the target one frame late, no body drift, walking follows the target. **The task's hypothesis (interaction follows the game camera) is refuted at L3:** in mode 0 with the game camera turned away, A opens the door the (synthetic) head looks at. The L4 interaction failure is still open (cause unknown). VR profile default now 1 (head, user's choice; 0 = fallback). **L4 (`e32-hmd1`): head mode located and held, panel switch live, user "tak działa"**; controller mode only L1. Interaction itself works at L4 with both triggers = A (`e31-hmd2`).
- 2026-11-20, E035/D027 (Phase 3 performance, L1 + L3 desktop, headset not worn): foveated rendering through NVAPI VRS on the light hook path, VR-panel choice Off / Fixed / Eye tracked (`FoveatedRendering`, opt-in, not in the VR profile yet). L3 in-run A/B at the start view, 2560x1440 per eye: GPU per frame 7.2–7.8 → 5.8–6.2 ms with 30°/45° rings, ~0.7–1.3 ms less with the default 40°/55°; centre pixels unchanged, periphery 2x2/4x4. Eye tracked: `XR_EXT_eye_gaze_interaction` requested and the gaze action attached (offered here only through PSVR2Toolkit); no gaze without the headset → fixed fallback. **L4 `e35-hmd1`: panel switching works, gaze delivered (~95–100 % tracked), user "działa"; pause text was blurry and the run ended in an NVIDIA driver crash → fixed at L3 (`e35-fov3`: no map in menu/pause frames, rate-map ring), gaze marker added. **L4 `e35-hmd2`: eye tracked confirmed by the user ("działa dobrze"), pause text sharp, no crash.** `docs/FOVEATED.md`.
- 2026-11-21, E036 (Phase 5, L1 + L3 desktop, headset not worn): the game's four-dot interaction prompt identified as 5 Scaleform vector draws per eye into the eye textures; `InteractionIcon=1` drives the own hand icon from them, `InteractionPromptHide=1` skips them (`e36-pd6`: `prompt shown` at the gatehouse door, `cleared` after walking back, no four dots in either eye capture). Opt-in, not in the VR profile. **L4 `e36-hmd1`: user "Rączka, bez kropek"** (run ended in a driver crash after vraim's value-scan fallback, separate session). `docs/INTERACTION_ICON.md`.
- 2026-11-21, E037/D028 (Phase 4/6, L1 + L3 desktop, headset not worn): VR panel rows "Walk speed" (slider 50–200 %) and "Snap turn" Off / 30° / 45° / 60°. Walk speed = the game's CVar `pl_movement.speedScale` × percent, enforced every frame (the game rewrites it); measured 2 s from standstill: 100 % 3.67 m, 150 % 5.55 m, 200 % 7.36 m, 250 % capped at the 200 % distance. Snap: right-stick X withheld, one step per flick into the own body yaw (mode 1: exactly ±45°/step in game camera and body) or, in mode 0 without a located view angle, a closed-loop stick turn (30.2° in 235 ms); left trigger (tilt) passes the stick. **L4 (2026-11-21, user verdict): walk-speed slider works; snap turn L4 pending.**
- 2026-11-21, E038/D029 (Phase 3/6, L1 + L3 desktop, headset not worn): the black headset image after changing in-game graphics (L4 `e35-hmd2`) is caused by **antialiasing**. `r_AntialiasingMode` ≠ 0 blacks out the engine's stereo eye textures, and after one AA switch the final compositor keeps writing an intermediate target, so xr_screen rejected every frame. `sys_spec_shadows/objectdetail/texture` = 2 are harmless in stereo. Fix in the VR profile: `VrHoldAntialiasingOff=1` (AA held at 0, logged) and `XrFollowCompositor=1` (eyes from the compositor's inputs). L3 `gfxopt4`: the user's combination (AA + sys_spec 2) keeps live stereo eyes at 89–90 fps. L4 check pending.
- 2026-11-21, E040/D030 (Phase 7 distribution + Phase 3 render size; L1 + L3, headset not powered): `tools/install.ps1` / `tools/uninstall.ps1` (receipt, backups, hash-verified restore) install the proxy, OpenXR loader and the full VR profile as `Bin64\RaptureVR.ini` plus the runner's game.cfg values; a plain Steam start (no arguments, L3 `e40-plain1`) runs the VR profile into the scene and uninstall restores every hash. Eye size from SteamVR (`RenderSizeFromRuntime=1`, 16:9 at the recommended pixel count × `RenderScale`², applied as a resize after XR init). L3 `e40-plain2` (headset on, not worn): XR session, SteamVR 2676x2728 → 3600x2024 eyes, projected 867–877 per 10 s window (86.7–87.7/s), both eyes every frame. Open: L4 headset check by the user.
- 2026-11-21, E041/D031 (Phase 3/6, L1 + L3 desktop, headset connected but not worn): start-up/menu/loading/video frames are 2D (eyes bit-identical); the level-load loading card had gone out as a full-view projection layer and the intro Track View sequence as head-tracked VR. `VrCutsceneScreen=1` (signal: game camera FOV leaves the forced cl_fov) puts sequences on the anchored cinema screen with the engine's own stereo, `XrScreenFlatMono=1` shows 2D frames mono; L3 `e41-cut4`: intro on the screen, zero projection frames before it ends, no false switch while walking/tilting/turning. Both in the VR profile. **L4 headset check pending** (command in HANDOFF 10:45).
- 2026-11-21, E043/D033 (Phase 3/5/7, L4 user play `play1` + L1/L3 fixes, headset on but not worn): first plain-Steam play ended in an NVIDIA TDR (`DXGI_ERROR_DEVICE_HUNG`) ~40 s after the user raised sys_spec to 4 (cause not proven); 73–87 fps at the SteamVR-100 % size 3600x2024; own interaction icon never shown (prompt detector alternated with a 0.4-scale pass, fixed, L3); foveation ring visible. Shipped profile now RenderScale 0.72, sys_spec cap 2, engine sharpening 0.5 (L3), foveation 26/42° / 45/60°. **L4 re-check pending.**
- 2026-11-21, E042/D032 (Phase 6, L1 + L3 desktop, headset on but not worn): VR panel choices persist in `%USERPROFILE%\Saved Games\Rapture\RaptureVR\settings.ini` (layered over the INI, bad values fall back, "Reset to defaults"); new rows smooth turn speed (`cl_sensitivityController`, L3: 50 % turns 94° vs 167° per second), cinema screen size, Recentre view; laser hover without a click through the game's own DirectInput mouse (L3 `e42-hover5`: 5/5 moves move the menu selection). L4 pending.
- 2026-11-20, E031/D025 (Phase 6 started, L1 + L3 desktop, headset not worn): own "Ustawienia VR" panel as an OpenXR quad under the world-anchored cinema screen (not injected into the game's Scaleform menu) with the walking direction Głowa / Kontroler / Jak gra → `VrAimMode` via `vr_settings`/`vraim::SetMode`; right-controller laser (aim pose action, ray + dot quads) drives the game's own menu mouse (verified `GetCursorPos` import hook + window messages), trigger withheld from A while the laser hits menu or panel. L3: hook verified, panel steps work, laser click on KONTYNUUJ resumes, a click on another item selects it (second click activates); hover from the laser alone not shown. Opt-in `XrLaser=1`, `XrVrPanel=1` (runner `-XrLaser -XrVrPanel`). **L4 (`e31-hmd1`, `e31-hmd2`): user confirms laser, panel (English), both triggers, L3+R3 recentre — "działa wszystko"; now in the VR profile.** Open: hover without a click unproven, panel choice not persisted, more settings.
- 2026-11-21, E056 (Phase 3/4/7, L4 play6 log + L1 + L3 desktop, headset not worn): play6 (55–80 fps, objects vanishing) traced to the 256x128 depth readback: E054's forced waits blocked the render thread 3–4 s per 10 s (never waiting: 89–90 fps at L3, 2560x1440); vanishing = occlusion against that eye-rendered depth (coverage-buffer / CheckOcclusion variables do not stop it). Default `ReadbackDepthMode=2` (no wait, constant far depth: nothing occluded by it; L3 83–89 fps), second readback no-wait, left eye scaled on the monitor, an old saved resolution back to Auto once, L2 hand tilt without yaw. **L4 check pending.**
- PSVR2 + SteamVR confirmed by user. Controllers and seated/standing preference remain for their implementation gate.
- Open bugs: no runtime bug census yet; absence of reports does not mean playable.
- Earlier Stage 1 result (E007): only menu/loading SBS, stale scene output, runtime toggles ineffective. Superseded for scene feasibility by E012; retained as evidence about the higher-quality configuration.
- Evidence tooling in place: Present counter, F9 back-buffer capture, `tools/stereo_compare.py`. Desktop screenshots are not accepted as evidence for this game.
- E008: anaglyph output and a late device write fail the same way; `user.cfg` is ignored like `system.cfg`. Its early-device hypothesis was subsequently tested in E009.
- E009 (proxy 0.0.7, L3): device=1/mode=1/output=4 placed during CVar registration (before any renderer read) — verified by census — and the level still presents a stale loading card or black. **Early-device hypothesis refuted; no two-eye scene shown; gate stays open.**
- E010 (proxy 0.0.8, L3): stereo scene work exists (representative 5082 draws/39 targets; mono 2496/60), with no deferred lists or lost census hook. Captured busy targets contain scene geometry, but no identified eye pair; the stereo back buffer stays black/stale. Multiple targets alone do not prove eyes because of MRT. Gate remains open.
- E011 (0.0.10 diagnostics, L3): actual `$StereoL`/`$StereoR` textures identified through owner/name/native-pointer chains; same-frame copy boundaries and final compositor captured. Both eyes are extractable, but comparable near/far patches show no measurable integer-pixel disparity. One run is very dim; another has visible scene pixels. Scene compositor writes an intermediate target instead of the real back buffer. Stage 1 remains open; names and changed pixels do not prove usable stereo.
- E012 (L3): low quality, AA off and anisotropy 1 enable visible scene SBS with depth-dependent disparity in multiple outdoor captures, corroborated by user. Native outdoor stereo feasibility demonstrated; full Phase 1 scene/temporal coverage remains open. Low-run timed dependency trace hit pause and is invalid, independently of the positive back-buffer evidence.
- Next: establish the working low baseline, isolate the setting responsible, measure rendering/probe/frame-pacing cost, and implement GPU-only OpenXR transport. Validate actual camera/view ownership before head tracking (D010/D011).
- User-confirmed target: PSVR2 through SteamVR, about 5120 pixels combined horizontal resolution and 90 actual rendered frames/s. Experimental GPU-only OpenXR stereo-screen submission now runs at 1920x1080 per eye; user confirms a cinema-like image with depth, and reports road STOP text visible only in the left eye. Full tracked VR, binocular scene completeness, actual 5K and 90 scene FPS remain unproven. See E013.
- Shared machine: take `C:/Users/Trilex/vr-test-coordination/20261110/lab-lock.py` before any game launch or desktop control, release right after.

Full conversion requires repeated engine and headset validation; this is a multi-session project, potentially weeks or months, not a completed VR mod after the bootstrap.

## Phase 0 — Documentation, fingerprint and reversible entry
**How this serves the primary goal:** establishes a stable base so future VR features can be evaluated without confusing loader faults with rendering faults.

Implement/read: `docs/REFERENCE_MAP.md`, `tools/recon.py`, `src/proxy.cpp`, `config/RaptureVR.ini`. Follow KCD1VR's system DirectInput forwarding method, but do not copy its camera addresses. Keep initialization outside DllMain and avoid modifying input/render state.

Verify: pin executable hash/build; compile x64 Release; native DirectInput create/release test; launch stock and diagnostic builds; inspect log and image; exit and restore original files with hash checks. Current status: runtime entry and keyboard/mouse input passed 2026-11-19.

Guards: no camera writes; no global OpenXR changes; do not overwrite existing proxies or a running game; keep private output outside commits.

## Phase 1 — Native stereo feasibility experiment
**How this serves the primary goal:** determines whether the engine can already produce correct depth, reducing the amount of custom rendering code.

Implement: a reversible, isolated startup profile using `config/stereo-probe.cfg`. The embedded help identifies device 1 as frame-compatible, mode 1 as dual rendering and output 4 as side-by-side. Verify startup configuration ordering before enabling it; device selection is startup-only. Trace CVar registration and stereo camera consumers if the profile does nothing.

References: `docs/ENGINE_NOTES.md`; KCD1VR `KCD1VR.cfg:5–9`, `src/Hooks.cpp:651` and `src/KcdCamera.cpp` as methods only.

Verify: same static outdoor scene in stock/probe runs; demonstrate actual near/far parallax in two eyes, not duplicated images; test indoors, foliage, shadows, fog, water, TAA and light effects. Capture evidence of native values and final pixels. Restore configs after the run.

Guards: no AFR, no depth-reprojection silently presented as native stereo, no guessed KCD signatures. Stage remains open on mono or unusable output.

## Phase 2 — DX11 and OpenXR transport
**How this serves the primary goal:** delivers an observable, reliable image to the headset before camera and interaction complexity is introduced.

Implement: `gfx/` interception of the real game DX11 device/swapchain; `xr/` lifecycle with adapter LUID validation, session states, reference spaces, swapchain ownership, bounded logs and reset/resize handling. Start with an explicitly labelled mono virtual screen diagnostic, then connect proven stereo images. Use OPENXR_SDK discovery rather than a developer-specific path; pin dependencies and retain licenses.

References: Tiny Tina `src/xr/mono_screen.cpp:431`, `:1663`, `:2696`; OpenXR official headers/specification verified at implementation time.

Verify: simulator READY/STOPPING/LOSS_PENDING, predicted frame timing, acquire/wait/release, shouldRender=false, resize and session recreation; no CPU readback in the hot path. Desktop screen is transport evidence only.

Guards: one frame owner; no waits under loader lock; no system-wide runtime edits; no declaration of stereoscopic VR from a mono quad.

## Phase 3 — Camera ownership and 6DoF stereo
**How this serves the primary goal:** lets the player look, lean and crouch naturally with correct world depth and scale.

Implement: find and byte-guard the actual Rapture camera consumer; derive CryEngine/OpenXR coordinate mapping and units from measurements. Head pose controls view, controller/body yaw controls locomotion. Apply current predicted pose, per-eye position and asymmetric FOV; preserve separate temporal histories. Recenter uses one yaw transform shared by head and both hands. Handle loading, scripted sequences, tracking loss and audio listener.

References: KCD1VR `src/KcdCamera.cpp`, Tiny Tina skill camera routing and `docs/REFERENCE_MAP.md`. All addresses are Rapture-specific.

Verify: head turn/lean/crouch without drift, IPD/scale, culling at view edges, lighting and temporal stability, load/reload/recenter; simulator first, physical headset gate next.

Guards: do not smooth tracked head motion; do not equate a successful memory write with downstream camera control; do not advance interaction work past a failed stereo gate.

## Phase 4 — Controllers, locomotion and comfort
**How this serves the primary goal:** makes exploration comfortable and playable without keyboard or gamepad.

Implement: actions for Move, Turn, Interact, Resonance/Tilt (after game-action confirmation), Menu, Back, Recenter and optional FasterWalk; dominant/off hand abstraction; PSVR2 Sense first if confirmed, generic action bindings alongside. Snap and smooth turn, seated height, head/controller-relative walking, tracking-loss input release, optional vignette. Teleport requires proven collision and narrative-trigger preservation before it ships.

References: Tiny Tina OpenXR action/lifecycle code and Singularity input policies from `docs/REFERENCE_MAP.md`; verify interaction profile paths against current Khronos definitions.

Verify: stick deadzones, no stuck inputs on focus loss, both handedness, one action per activation, smooth walking through doors and story triggers, seated/standing checks.

Guards: no hardcoded right-hand assumptions; no claim of Sense-specific features without hardware evidence; no unvalidated teleport bypass of narrative triggers.

## Phase 5 — Hands and narrative world interactions
**How this serves the primary goal:** supports believable interaction with the objects and light phenomena that define this game.

Implement: inventory all actual interactions first (doors, gates, radios, telephones, lights, story activations); tracked hands and pointer using the game's own interaction ray/state; haptic acknowledgment. Investigate reach-based physical operation only where object semantics support it; preserve a reliable action fallback. Assess player skeleton before choosing body IK or an explicitly documented hands-only mode.

References: Singularity UI pointer/recenter methods and Tiny Tina skill world-interaction routing. No combat systems are added solely because other mods have them.

Verify: each interaction through a representative story route, reach limits, left hand, reload of a save and no repeated/skipped narrative activation.

Guards: visual hand position is not proof of native interaction ray alignment; do not promise grabbing/throwing for static props.

## Phase 6 — Polish subtitles, menus and settings
**How this serves the primary goal:** keeps the narrative readable and all settings accessible inside VR.

Implement: UI inventory; readable subtitles at configurable depth; floating pause/settings panel with laser and selection debounce; controller prompts; comfortable loading/ending presentation. Preserve Polish localization. Settings expose handedness, recenter, movement/turning, seated height, render scale, subtitles and comfort with schema validation and reset.

References: Tiny Tina `docs/ARCHITECTURE.md`, Singularity UI pointer, KCD1VR dialogue-screen approach after target-specific UI discovery.

Verify: settings persist and malformed values fall back safely; subtitles in bright/dark scenes; menu input never also activates the world; load/save transitions and credits remain usable.

Guards: no zero-depth flat UI pasted over the eyes; no implementation diagnostics in normal product menus.

## Phase 7 — Performance, verification and distribution
**How this serves the primary goal:** makes the finished conversion consistently comfortable and recoverable for normal use.

Implement: CPU/GPU frame budgets from real captures; measure vegetation, volumetrics, shadows and temporal effects independently; render scale and measured optimizations. Consider foveation/upscaling only after the baseline is correct. Package only project-owned code/dependencies with notices, installer backups and verified uninstall.

References: Darkness diagnostics and Singularity deployment workflow in `docs/REFERENCE_MAP.md`.

Verify: matching-source builds, offline regression, simulator lifecycle, real game route including ending/transitions, physical headset comfort/performance, cold launch and uninstall/restore. Record L1 offline / L2 simulator / L3 game / L4 physical evidence separately.

Guards: no performance claims from one scene or compilation alone; no release with open severe stereo/input faults; no game assets or binary dumps committed.
