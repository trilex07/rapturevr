# RaptureVR implementation plan

## Primary goal
Explore Everybody's Gone to the Rapture in genuine same-frame stereo VR with natural head movement, tracked controllers, comfortable movement, readable Polish subtitles, and usable world interactions and menus. Quality should match the interaction and configuration standards of the existing Tiny Tina and Borderlands projects, adapted to a narrative exploration game.

## Status — 2026-11-19
Mode: agentic | Gate: hard for camera/stereo acceptance | Stage 0 passed for keyboard/mouse; Stage 1 in progress, gate open

- Built and tested offline: read-only binary census; x64 diagnostic DirectInput proxy; native input forwarding smoke test.
- Tested in game (2026-11-19, `docs/playtests/PLAYTEST-0.md`): proxy loads in `Rapture_Release.exe`, diagnostic log written, game starts and exits cleanly, install restored with matching hashes.
- Also tested in game: with the proxy present, keyboard menu navigation, scene load, W movement, mouse look, pause menu and normal exit all work.
- Still open from Stage 0: gamepad check. Deploy/restore is now `tools/deploy.ps1` (receipt, backup, hash verification).
- Stage 1 so far (`docs/ENGINE_NOTES.md` E003–E005): stereo config in `system.cfg` has no effect; engine stereo variables are registered and located at runtime; writing mode=1/output=4 in memory produces side-by-side output in the menu, but the picture stays on the loading card after a level load. Real two-eye scene rendering is NOT yet shown.
- Not started: DX11 capture, OpenXR, 6DoF, stereo camera integration, controllers, hands, menus, packaging.
- Excluded by game scope: firearms, reloads and combat holsters. Physics grabbing/body IK remain feasibility questions, not promised native features.
- Need from user: confirm PSVR2 + SteamVR as the target (a PSVR2 audio device was seen at launch); controllers and seated/standing preference.
- Open bugs: no runtime bug census yet; absence of reports does not mean playable.
- Stage 1 result so far (E007, in-process captures): engine stereo composes menu and loading card side by side when set at startup, but in a level the back buffer receives no scene image (stale loading card or black). Changing the variables during a level has no effect. **Native dual rendering of the scene is not demonstrated; gate stays open.**
- Evidence tooling in place: Present counter, F9 back-buffer capture, `tools/stereo_compare.py`. Desktop screenshots are not accepted as evidence for this game.
- E008: anaglyph output and a late device write fail the same way; `user.cfg` is ignored like `system.cfg`. Leading hypothesis (from KCD1VR): the stereo device must be set before renderer start.
- E009 (proxy 0.0.7, L3): device=1/mode=1/output=4 placed during CVar registration (before any renderer read) — verified by census — and the level still presents a stale loading card or black. **Early-device hypothesis refuted; no two-eye scene shown; gate stays open.**
- Next: read-only per-frame draw/render-target census in a stereo level to learn whether the eyes are rendered but not copied (DECISIONS D008, option 1); nothing is built on an alternate strategy before that evidence.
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
