# RaptureVR handoff — 2026-11-20 05:55 Europe/Warsaw

## CURRENT CHECKPOINT — read this first; older updates below are historical

### Update 20:30 (2026-11-21) — play6 fixes installed (E056): occlusion readback never waits / occludes nothing, left-eye monitor, L2 hand tilt without yaw
- Cause of play6's low fps: E054's forced occlusion readback waits (17–28 ms each, 3–4 s of every 10 s); never waiting = 89–90 fps at L3 (2560x1440). Vanishing objects: occlusion against the eye-rendered depth readback (not the coverage buffer; three variables tested at L3). Default now `ReadbackDepthMode=2` (no wait + constant far depth = nothing occluded by it; L3 83–89 fps), `ReadbackNoWaitSmall=1`, `XrMirrorLeftEye=1` (whole left eye scaled on the monitor), `VrSettingsProfile=1` (the user's saved 115 % resolution returns once to Auto), L2 hand tilt: hand pitch only (no turning).
- Fallbacks (`Bin64\RaptureVR.ini`): `ReadbackDepthMode=1` (faster, vanishing possible) / `0` (E054); `ReadbackNoWaitSmall=0`; `XrMirrorLeftEye=0`; `VrCameraCanted=0` + `VrCullFovDegrees=120`; panel Resolution 70/85/100.
- Unattended START repaired in the scripts (save → KONTYNUUJ, no `Loading level`); L3 `e56-plain5`: patched plain-launch-check reached the scene at the first START; installed build dinput8 ea86b9a7…, no crash event. Headset check: walk the village and turn the head fast — objects must not vanish; 90 fps with Auto; the monitor shows the left eye; L2 + left hand tilts without turning.

### Update 20:00 (2026-11-21) — canted eyes + bounded occlusion staleness installed (E054, E055)
- VrCameraCanted=1 (eyes turned ~9 deg outward, symmetric frustum = lens width; 2672x2728 at SteamVR 100 %), cl_fov 135, ReadbackNoWait max 2 stale frames. Installed; fusion/comfort of the turned eyes needs the headset. Fallback: VrCameraCanted=0 (+ VrCullFovDegrees=120).

### Update 19:30 (2026-11-21) — play5 fixes installed (E053)
- cl_fov 120 for the FOV-aspect eyes (edge pop), panel resolution applied only in gameplay (black after a change in pause), FXAA cache cleared on resize. Installed; not seen in the headset.

### Update 19:10 (2026-11-21) — Auto resolution + own FXAA installed (E051, E052)
- VR panel: Resolution Auto/70–130 %, Anti-aliasing Off/FXAA. Installed; the user's settings file still holds VrRenderScale=115 (pick Auto in the panel). Not seen in the headset.

### Update 18:50 (2026-11-21) — square-pixel eyes and a resolution row installed (E050)
- RenderAspect=1 (3184x2296 at SteamVR 100 %), VR panel "Resolution" 70–130 % live. Installed; not seen in the headset. Note: lab START into the level now fails (save from play3 changed the main menu) — fix the runner/check before the next unattended scene run.

### Update 18:20 (2026-11-21) — play3 fixes installed (E049)
- Dots hidden in both eyes, tutorial -> own L2 hint, hand lower, Cross = interact, L3 = sprint toggle, L2 dead zone, tilt by left hand option (Controls page), RenderScale 1.0. Installed build 19B9A8E2; plain Steam start reaches the scene with the installed profile (no crash). Not tried in the headset.
- Next candidate: square-pixel eye aspect instead of 16:9 for sharpness (needs projection/culling work, D019).

### Update 17:30 (2026-11-21) — hand icon back (four dots hidden again), hint renderer ready, tutorial prompts to identify (E048)
- L3 `e48-door5`: prompt detected at the gatehouse door, dots hidden. Installed build 660C12EB for the user's headset test; `hud-other:` lines in `Bin64\RaptureVR.log` will name the game's pad-picture tutorials (send the log after play).

### Update 16:40 (2026-11-21) — play2 fixes: panel on a worker thread, eye size kept after Options, L2 on the left trigger (E047)
- Panel render ~0.5 s -> ~20 ms and off the render thread; eye-size watcher for the whole session (3 attempts per mismatch); RenderScale 0.85; left trigger = L2 only (interact on the right trigger). ctest 17/17.
- Second TDR (16:04:31) after the game's Options menu, same crash offset as play1; L3 `e47-resize1` (6 r_Width/r_Height flips with foveation 2, headset on but not worn): every flip restored to 2592x1456 by the watcher (13 re-requests), no TDR, no driver event — not reproduced at L3 (XR not composited). Installed build A47EB380 for the user's headset test.

### Update 14:10 (2026-11-21) — RaptureVR prepared for the TrilexModInstaller (E046)
- Mod side: `GameCfgPreset=1` (mod edits game.cfg itself, original kept in %LOCALAPPDATA%\RaptureVR\gamecfg), static CRT, `plain-launch-check.ps1 -FilesOnly`. L3 `e46-files1` passed (preset applied, resize, XR up, game.cfg restored).
- Installer side: branch `claude/rapture-vr-package` in TrilexModInstaller (adapter, allowlist, tile, tests 115/115, packaging script, unsigned catalog 1.1.13 on the published 1.1.12 with the game as preview). Signing with the publisher key and the GitHub upload wait for the user's go-ahead and a headset acceptance.
- Mod reinstalled with tools/install.ps1 (static-CRT build).

### Update 13:50 (2026-11-21) — VR panel in the user's art style (E045)
- User sent the menu art (background, header, button states, controller picture, icon sheet). Panel now drawn with it (GDI+ skin, plain look as fallback); installer copies the art to `Bin64\RaptureVR-ui`. Installed build dinput8 F5BDA00E…; L1 renders in `docs/ui/panel-skin-*.png`; not seen in the headset.
- All panel art, the controller picture included, is the user's own (user, 13:55). Controls title moved inside the frame.

### Update 13:10 (2026-11-21) — soak passed at L3; vignette + Controls page installed (E044)
- `e43-soak1`: ~12.7 min at 3600x2024 with sys_spec 4, walking/turning, vraim mode 1: no crash, no GPU driver event (L3, headset not worn; the play1 TDR not reproduced).
- New: optional comfort vignette (VR panel, default Off), Controls page (accent button). Installed build dinput8 4DC939F8…; not seen in the headset.
- User proposed a panel background (sunset/village, gold frame, 4:3; uploaded image a5faacc9-image.png in the session uploads); asked what more art is needed: answered (background at 2x, optional header strip, optional 9-slice button states, PSVR2 controller drawings for the Controls page, optional icons, an OFL font). Not implemented yet.

### Update 12:45 (2026-11-21) — candidate for the user's headset test installed (E043 follow-up)
- Installed build dinput8 67891D14… (plain Steam start). Changes since play1: interaction prompt detector fix, foveation 26/42 (eye) 45/60 (fixed), RenderScale 0.72, GPU guard (sys_spec 4 allowed; back to 2 after 5 s below 90 % of the headset Hz), sharpening row in the VR panel (start 50 %), vraim retries instead of rejecting during camera movement. L3 `e43-sharp1`, `e43-fix1`, `e43-cand1` (vraim mode 1 located, panel sharpening saved); ctest 16/16. The refresh-rate part of the guard was built after `e43-cand1` (L1 only).
- Headset check (user): start from Steam; in the VR panel try Sharpening 25–100 %; walking direction "Head" should say "Active now" within a few seconds of standing still; hand icon at the gatehouse door; set graphics to 4 and watch for `spec-guard` in the log if fps drops; play several minutes. Read `Bin64\RaptureVR.log` only after the game has exited.

### Update 12:05 (2026-11-21) — first plain-Steam play (L4 `play1`): fixes for GPU hang risk, fps, icon, foveation ring; engine sharpening (E043, D033)
- User played the installed build: DEVICE_HUNG crash (NVIDIA TDR 11:46:05, ~40 s after sys_spec_Shadows/ObjectDetail/Texture were set to 4), lower fps (SteamVR 100 % → 3600x2024, render-bound 73–87 fps), no hand icon (prompt detector alternated with a 0.4-scale pass → fixed), foveation ring visible (widened to 26/42° eye, 45/60° fixed). User also asked for sharpening → engine `r_Sharpening` held at 0.5 (`VrSharpening=50`).
- Shipped profile: `RenderScale=0.72`, `VrMaxGraphicsSpec=2`, `VrSharpening=50`. L3 `e43-sharp1`, `e43-fix1` (headset on, not worn); ctest 16/16. Reinstalled (dinput8 25F8FFB0…). Cause of the TDR not proven.
- Open: vraim did not locate in `play1` (mode 0, walking follows the game camera); L4 re-check of everything above; sharpening strength and foveation look are user judgements.

### Update 11:50 (2026-11-21) — three branches merged into master; one combined headset check
- Merged on the user's yes: `claude/steam-launch-9e3956` (E040/D030), `claude/cutscene-screen-0d8fba` (E041/D031), `claude/vr-panel-fd677b` (E042/D032). Code merged without conflicts; docs and `config/RaptureVR.vr-camera.ini` conflicts were additive (all entries kept). Release build clean, ctest 16/16 (L1). Merged build not run in game yet. Branches not pushed.
- User verdict (L4): the VR panel walk-speed slider works in the headset (E037). Snap turn not reported yet.
- User takes these headset checks: AA hold (E038), vraim fix (E039), hidden double cursor (E029), visual check of the light decal repair (E019: STOP marking in both eyes), real XInput pad (none connected).
- Combined L4 check = the installed default (it carries every key above plus E040–E042): (1) `powershell -NoProfile -ExecutionPolicy Bypass -File tools/install.ps1`; (2) SteamVR on, game resolution ~50 % first; (3) start the game from the Steam library, headset on before the splash; (4) check splash/menu/video/intro on the cinema screen, switch to VR when control starts, laser hover without a click, panel rows (walk/turn speed, screen size, recentre, reset, persistence after restart), hand icon at the gatehouse door, AA on + high settings in Options keeps the image, no doubled cursor, STOP marking in both eyes, several minutes of walking with head direction without a freeze/driver crash; (5) quit, read `Bin64\RaptureVR.log` (only after exit), then `powershell -NoProfile -ExecutionPolicy Bypass -File tools/uninstall.ps1`. While installed the runner refuses.

### Update 10:05 — installer + plain Steam start into VR; eye size from SteamVR (E040, D030; L1 + L3 with the headset on, not worn)
- Install: `powershell -NoProfile -ExecutionPolicy Bypass -File tools/install.ps1` (needs the OpenXR build in `build\Release`; refuses while the game runs, while a dev deployment or an install is open, on an unknown exe, or if any target exists). Copies `dinput8.dll`, `openxr_loader.dll`, `config/RaptureVR.vr-camera.ini` → `Bin64\RaptureVR.ini`; sets game.cfg windowed / sys_spec 1 / AA 0 / aniso 1 / 2560x1440 start size; receipt + backups in `%LOCALAPPDATA%\RaptureVR\install`. Undo: `tools/uninstall.ps1` (hash-verified; keeps an edited INI and the game-rewritten game.cfg aside; never touches files it did not create, e.g. the panel's settings file). `tools/install.ps1 -Status`. **While installed, `run-trace.ps1`/`deploy.ps1` refuse — uninstall before lab runs.**
- Shipped profile = every key of the headset command (added `StereoDecalFix`, `ReadbackNoWait`, `VrCullAnyCaller`, `InteractionIcon=1`, `InteractionPromptHide=1`), diagnostics off (census, describe, timing, captures, A/B hotkeys, PadLog report — XrPad/PadNoPitch now arm the pad hook themselves).
- Eye size: `RenderSizeFromRuntime=1`, `RenderScale=1.0`: SteamVR's recommended per-eye size → 16:9 at the same pixel count × scale² (PSVR2 100 % 2676x2728 → 3600x2024; ~50 % → 2544x1432). Applied as a resize once XR is up (XR exists only after the renderer starts); `ForceRenderWidth/Height` > 0 still overrides. Slider changes apply at the next start. Log: `xr-screen: runtime recommends …`, `render-size: source=runtime … -> WxH`.
- L1: ctest 16/16; install/uninstall dry run on a scratch game root. L3 `e40-plain1`: plain Steam start (empty command line) ran the installed VR profile into the scene for 60 s; uninstall verified all hashes. XR did not start there (PSVR2 off, FORM_FACTOR_UNAVAILABLE). **L3 `e40-plain2` (PSVR2 on, not worn): plain Steam start → XR session, SteamVR recommends 2676x2728 → `render-size: … -> 3600x2024`, one resize, eye images 3600x2024, `xr-projection: projected=867–877 fallbackHeadLocked=0` per 10 s (86.7–87.7/s, just under 90 at SteamVR 100 %), both eyes every frame, foveation effective; uninstall verified all hashes.** Rerun any time: `powershell -NoProfile -ExecutionPolicy Bypass -File tools/plain-launch-check.ps1 -EvidenceName <name>` (lab lock, install, launch, uninstall).
- Headset check for the user (ask first; nobody else may hold the lab lock): (1) `powershell -NoProfile -ExecutionPolicy Bypass -File tools/install.ps1`; (2) SteamVR running, PSVR2 on, SteamVR resolution for the game around 50 % first (100 % = 3600x2024 eyes, above the measured 90 fps budget); (3) start the game from the Steam library normally, put the headset on, play a few minutes (menu on the cinema screen, laser + VR panel, hand icon at a door, walking); (4) quit the game, then `powershell -NoProfile -ExecutionPolicy Bypass -File tools/uninstall.ps1`. Check: VR from the first menu without any runner; image sharpness vs earlier 2560x1440; 90 fps. Log before uninstalling (`Bin64\RaptureVR.log`, after the game has exited): `render-size: source=runtime …`, `xr-screen: eye images resized to WxH`, `xr-projection: projected≈900`. Nothing pushed; committed on `claude/steam-launch-9e3956`.

### Update 10:45 — cutscenes and splash/loading images on the cinema screen (E041, D031; L1 + L3, headset connected but not worn; branch `claude/cutscene-screen-0d8fba`)
- What was wrong: the start-up images, menu, loading cards and the intro video are 2D (both eyes bit-identical; no 3D scene rendered). But (1) at level load the loading card lies over ~2.5 s of scene frames that already had head-tracked eyes → 222 frames submitted as a full-view projection layer (`e41-cut2`), the likely "first image does not fuse"; (2) the intro Track View sequence `intro_video_game_fade` (16 s, played after the intro video on every New Game; there is no save, so every runner START reaches it) went out as head-tracked VR.
- Signal: the game camera FOV leaves the forced `cl_fov` (110) only while a sequence camera drives the view (60 → 52.5, back to 110 the frame the player gets control). The view object at the view breakpoint never changes (rejected); no sequence has the CutScene flag.
- Built (opt-in, now appended to `config/RaptureVR.vr-camera.ini`): `VrCutsceneScreen=1` — during a sequence vrcam leaves the engine's own stereo eye cameras alone (no projection layer, culling not head-rotated, vraim paused) → anchored cinema screen; until cl_fov is forced (now 5 s after the first scene frame) the frames also stay on the screen. `XrScreenFlatMono=1` — frames without a 3D scene (3 in a row) show the left image in both eyes. Always-on diagnostics: `xr-frame:` classes and transitions, `vrcam-cut:` ENTER/LEAVE/window, `vrcam-view:` view-object changes; with `-CaptureEyes`: `xr-eyecompare:` and captures at start-up and at each class change. Runner `-CutsceneScreen -FlatMono`.
- L3 `e41-cut4`: zero projection frames before LEAVE (loading card, video and the sequence on the screen), LEAVE at FOV 110 → projection only, no false switch through walks, tilt (LT + stick) and mouse turns; vraim mode 1 located afterwards. ctest 16/16. The mono copy and the screen's look are not exercised at L3 (nothing composited without the headset worn). During the cutscene the engine's own stereo has strong screen depth (≈50 px at 2560 px).
- Headset check (ask the user first): `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e41-hmd1 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrSymFov -VrCullFov 110 -VrPosition -VrCullFollowHead -XrScreenFov 38 -XrScreenAnchored -Windowed -RenderWidth 2560 -RenderHeight 1440 -ForceRenderSize -CaptureEyes -SkyScale 1000 -PadNoPitch -HideCursor -XrPad -XrLaser -XrVrPanel -VrAimMode 1 -Foveation 2 -CutsceneScreen -FlatMono`. Put the headset on **before** starting. Check: (a) splash logos, autosave notice, menu, loading card and the "The Chinese Room presents" video sit on the cinema screen and fuse (no doubled image, flat); (b) after the video the intro shot (trees, sunrise, camera drifting) plays on the cinema screen, not around the head, and the 3D depth on the screen is comfortable (if too strong: say so, mono for cutscenes is a one-line option); (c) when control starts, the view switches to normal VR around the head and stays there while walking, tilting (LT) and turning. Log: `vrcam-cut: ENTER` / `LEAVE`, `xr-frame: ... monoFlat>0` in the menu windows, `xr-projection: projected≈900` afterwards.
- Not covered: later sequences (end_seq, Obs_New_End, Camp_Trailer, incinerator) need hours of play; with a save, the first ~5 s of a level would stay on the screen. Committed on the branch, not pushed.

### Update 11:30 (2026-11-21) — VR panel: settings persist, new rows, laser hover without a click (E042, D032; L1 + L3, headset on but not worn; branch `claude/vr-panel-fd677b`)
- **Persistence:** panel choices are saved on every change to `%USERPROFILE%\Saved Games\Rapture\RaptureVR\settings.ini` and loaded at start over the INI (strict parse; bad lines fall back to the INI value and are logged). "Reset to defaults" restores the INI values and deletes the file. INI `VrSettingsFile=<path>` / runner `-VrSettingsFile` use another file (lab runs). **Installer/uninstaller (launch session, E040/D030): leave this file alone; it is user data outside the install.**
- **New rows** (panel now two columns, 1152 × 704): smooth turn speed 50–200 % (CVar `cl_sensitivityController`, INI `VrTurnSpeed`, runner `-TurnSpeed`), cinema screen size 30/38/46/54° (quad height, `xr_screen.cpp` one line), "Recentre view" (same as L3+R3). Not added: render size (launch session), seated height (recentre already zeroes position), handedness (would change the shared action set; L4-only), screen distance.
- **Hover:** `src/di_mouse.cpp` hooks the game's DirectInput system mouse (vtable slots checked against the system dinput8.dll); the game reads it with `GetDeviceState`. Laser movement goes there (burst after each move + a 1-px position change after taking the menu); no SendInput. `LaserMouseInject=0` = old path.
- **L3:** `e42-hover5`: all five laser moves moved the pause-menu selection without a click (first move included); `e42-hover2`: turn 100 % −167.5° vs 50 % −94.2° per 1 s full stick; `e42-hover3`: a new process loaded the saved values (walk 150, turn 50, screen 46), ignored a bad line, Reset removed the file and restored the INI values. `e42-hover1` invalid (PSVR2 off, `get HMD failed -35`). ctest 16/16. Evidence in the worktree's `test-output/matrix/e42-*`.
- **Headset check for the user (L4; ask first; needs the install removed while the runner is used):** `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e42-hmd1 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrSymFov -VrCullFov 110 -VrPosition -VrCullFollowHead -XrScreenFov 38 -XrScreenAnchored -Windowed -RenderWidth 2560 -RenderHeight 1440 -ForceRenderSize -CaptureEyes -SkyScale 1000 -PadNoPitch -HideCursor -XrPad -XrLaser -XrVrPanel -VrAimMode 1 -Foveation 2` (no `-VrSettingsFile`: this run uses and writes the real settings file). Check: (1) △ pause, move the laser over the menu items **without pressing** → the orange marker follows the laser; (2) open VR Settings, set Smooth turn speed 50 % and 150 %, turn with the right stick in the game after each (slower / faster); (3) Cinema screen size 30° and 54° → the screen gets smaller / larger at once, the panel stays under it; (4) Recentre view → resume, the view faces where you look; (5) set Walk speed 150 %, quit the game, start it again with the same command → the panel shows 150 % and the turn speed you chose; (6) Reset to defaults → everything back to the INI values. Log: `vr-settings: user file … loaded`, `menu-pointer: … via DirectInput mouse`, `xr-laser: cinema screen … m`.
- Not done: L4 of all of the above; hover with real hand jitter (expected easier than the steps).

### Update 01:20 — vraim freeze fixed: value-scan batch writes removed, safe locating (E039, D026 amended; L1 + L3, headset not worn)
- Cause (from the logs): when the vtable path found nothing, the old fallback wrote +1° into every "(pitch≈0, 0, yaw)" triple at once — 199–4096 non-angle triples per try in `e36-hmd1` (pitch ≈0 in the VR profile) — and the freezes/crashes of `e34-watch1`, `e36-pd5`, `e36-hmd1` followed such a batch. The "1039°" refusals were other objects; the player's yaw only goes slightly past ±180° (−183.75° after ~800° of turning, `e38-aim4`).
- `src/vr_aim.cpp`: batch scan removed; vtable path vs fresh camera, yaw mod 360, ±0.5°, two passes; read-only tracking fallback (triples must follow two camera turns ≥ 5°, ≤ 8 left); a one-triple +1° write test before any per-frame write; follow guard drops a location the camera does not follow. Helpers + L1 checks in `src/vr_math.h` / `vr_math`. ctest 16/16.
- L3: `e38-aim3` and `e38-aim4` located through the vtable path (try 3 / try 1, stored yaw −183.75° in aim4), `e38-aim5` through the tracking fallback (805 → 2 → 1 triples, write test delta 1.00); mode 1 held, sweeps followed, all clean to the end. `e37-aim1` (intermediate build without the write test) hung after accepting a stale object at yaw 85768° — the reason for the write test. Next: L4 check of VrAimMode 1 with the user's yes (VR profile command; in a "no vtable object" process the head mode starts after two stick turns). Nothing committed.


### Update 01:00 — VR panel: walk speed slider + snap turn (E037, D028; L1 + L3, headset not worn)
- User's request (via the main session): walk-speed slider and snap turn Off / 30 / 45 / 60. Panel rows added under foveation (`src/vr_panel.cpp`, `src/xr_laser.cpp`), values `vrsettings::WalkSpeedPercent()` / `SnapTurnDeg()` (INI `VrWalkSpeed` 50..200, `VrSnapTurnDeg`; VR profile 100 / 0), runner `-WalkSpeed N -SnapTurn N`; `pad` steps take an optional left trigger (`pad ms lx ly rx ry buttons lt`).
- Walk speed: CVar `pl_movement.speedScale` × percent in `src/pad_input.cpp` every poll (the game rewrites it). L3 2 s walks from the start point: 100 % 3.67 m, 150 % 5.55 m, 200 % 7.36 m, 250 % = 200 % (game cap) → slider max 200 %.
- Snap: `src/snap_turn.h` filter; mode 1/2 → `vraim::RequestSnap` adds the step to the body yaw (L3 `e37-loco4`: exactly ±45° per flick, no smooth turn); mode 0 → exact write when vraim has the view angles, otherwise a closed-loop stick turn (L3 `e37-loco6`: 30.2° in 235 ms). LT held (tilt) → stick passes, no snap. `src/vr_aim.cpp` is now in the base DLL source list (pad_input calls it).
- Note: during `e37-loco2` somebody used the real controllers in the headset (panel → 150 %, then quit via the pause menu); later L3 runs left out `-XrPad`. Desktop steps start with `mouse 0 0` (game lost focus in `e37-loco1` → ~30 fps, no pad polls).
- Headset check (ask the user first): the usual VR command plus `-XrLaser -XrVrPanel -VrAimMode 1 -Foveation 2`; in the panel try Walk speed 150/200 % and Snap 30/45/60, walk with Cross (giddyup) at 200 % (per-frame enforcement against the giddyup ramp not measured), tilt with the left trigger while snap is on. Nothing committed.

### Update 00:50 — black headset image after changing graphics: antialiasing; held at 0 + XR follows the compositor (E038, D029; L1 + L3, headset not worn)
- Cause (L3 `gfxopt1–3`, live `-CvarSteps`): `r_AntialiasingMode` ≠ 0 → the engine's stereo eye textures turn black (mean ~1/255), and back at AA 0 they return. Also, after one AA switch the final compositor (same shader, same eye inputs) writes an intermediate target instead of the back buffer for the rest of the process → xr_screen's back-buffer check rejected every frame (`notBackBuffer=899`). `sys_spec_shadows/objectdetail/texture` = 2 alone: no effect.
- Fix, opt-in, now in `config/RaptureVR.vr-camera.ini`: `VrHoldAntialiasingOff=1` (`cvar_ab.cpp` thread holds AA at 0 through the console, logs `aa-hold:`) and `XrFollowCompositor=1` (`xr_screen.cpp` takes the eyes from the learned compositor's inputs whatever it writes; logs `last draw writes …`, counters `xr-screen: noEyes … offBackAccepted=`). Runner: `-XrFollowCompositor -VrHoldAntialiasingOff`. Fallback: remove the keys.
- L3 `gfxopt4`: AA 1 + the three sys_spec 2 (the user's `e35-hmd2` change), then AA 3 → overridden within 0.5 s, live L≠R eyes, 89–90 fps, 0 rejected frames. ctest 16/16. Nothing committed.
- Headset check (ask the user first): the usual VR command plus `-XrFollowCompositor -VrHoldAntialiasingOff`; in the pause menu Options switch AA on and textures/shadows/detail to high, resume → the image must stay. The game's menu may still show AA as on (overridden). Log: `aa-hold: game set r_AntialiasingMode=…`, `xr-projection: projected≈900`.

**Overnight queue N1–N4 is finished (update 05:55 below); no session is working. Next steps need the user.** Workspace `D:\projekty\rapturevr`. All changes remain uncommitted, including prior agents' work. Preserve the working tree.

### Update 00:20 — L4 `e36-hmd1`: hand icon drawn in the headset, run ended in a driver crash
- User wearing PSVR2: `xr-icon: shownFrames=105/57/23` (hand drawn, short prompt episodes); user verdict: **"Rączka, bez kropek"** (hand instead of the four dots, L4). vraim never located (value scan up to 1978 triples), then `game camera not updating` and an APPCRASH in `nvwgf2umx.dll` +0x3D5A4F at 00:16:05 — same pattern as `e36-pd5`. Suspect vraim's value-scan path (not proven). Restore hash-verified. Nothing committed.
- 01:30 next headset check for the icon (ask the user first; vraim freeze fixed at L3 in E039): `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e36-hmd2 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrSymFov -VrCullFov 110 -VrPosition -VrCullFollowHead -XrScreenFov 38 -XrScreenAnchored -Windowed -RenderWidth 2560 -RenderHeight 1440 -ForceRenderSize -CaptureEyes -SkyScale 1000 -PadNoPitch -HideCursor -XrPad -XrLaser -XrVrPanel -VrAimMode 1 -Foveation 2 -VrAbHotkeys -InteractionIcon -PromptHide` (e36-hmd1 lacked `-Foveation`, so the panel row was greyed out). Check: pointing hand on trigger hold, walking follows the head.

### Update 00:20 — game's interaction prompt found at the draw level; own hand icon signal + hiding work at L3 (E036)
- The four-dot prompt = 5 Scaleform vector `DrawIndexed` per eye straight into the eye textures (compositor inputs), PS slot 0 = 64x64 R32G32B32A32_FLOAT texture (`e36-pd1`, probe `-PromptDrawTrace N`). `src/prompt_draw.cpp` (draw client of the light hook path, new `gfx::EnableDrawClient`) recognises them: `InteractionIcon=1` → `xricon::SetPrompt`, `InteractionPromptHide=1` → draws skipped; A held → `xricon::SetActive` (`pad::SetButtonObserver`). `prompt_hook.cpp` no longer drives the icon.
- L3 `e36-pd6`: log `prompt=0` on the way, `prompt shown` at the gatehouse door (10 hidden draws/frame), `prompt cleared` after walking back; eye captures at the door: no four dots in either eye. Hand quad not visible at L3 (no tracked frames). ctest 16/16 (new `decalfix_draw_client`). Runs pd2/pd4/pd5 invalid (plaque, pause, vraim value-scan freeze). Default off.
- Headset command (ask the user first): `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e36-hmd1 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrSymFov -VrCullFov 110 -VrPosition -VrCullFollowHead -XrScreenFov 38 -XrScreenAnchored -Windowed -RenderWidth 2560 -RenderHeight 1440 -ForceRenderSize -CaptureEyes -SkyScale 1000 -PadNoPitch -HideCursor -XrPad -XrLaser -XrVrPanel -VrAimMode 1 -VrAbHotkeys -InteractionIcon -PromptHide`. Check: no four dots at the door handle, one fused hand ~6° below the gaze, pointing hand while the trigger is held; log `prompt-draw: prompt shown/cleared`, `xr-icon: shownFrames>0`. Nothing committed.

### Update 00:15 — e35-hmd2 (L4): eye-tracked foveation confirmed by the user; pause text sharp; graphics-option black image is a separate issue

- User wearing PSVR2, `-Foveation 2 -FoveationGazeMarker`: "działa dobrze" (marker follows the gaze), asked to hide the marker → it is opt-in and off by default. Pause/menu frames have no rate map (`binds=0`), no crash, clean quit.
- The `nvwgf2umx.dll` crash also happened in another session's run without foveation (`e36-pd2`, 23:37:43) → not attributable to foveation.
- Changing graphics in the game's Options (AA on, sys_spec 2) → black headset image (XR skipped 615/886) = known E011/E012 stereo break; proposed as its own task ("Black VR image after changing in-game graphics").
- User's choice: `FoveatedRendering=2` (eye tracked) is now in `config/RaptureVR.vr-camera.ini` (the panel still switches Off / Fixed / Eye tracked). Headset runs built from `-Name xr-screen` + switches do not read that profile: add `-Foveation 2` to those commands. Nothing committed.

### Update 00:05 — foveation headset run e35-hmd1 (L4): gaze delivered, panel works; pause blur + driver crash fixed (L3), re-check pending

- `e35-hmd1` (user wearing PSVR2): panel Off / Fixed / Eye tracked switched live; PSVR2Toolkit gaze arrives through `XR_EXT_eye_gaze_interaction` (~95–100 % of frames tracked), eye-tracked map follows it. User: "działa", unsure whether the gaze is right → wants a visible marker; pause-menu text blurry with foveation on.
- Fixed (L3 `e35-fov3`): no rate map in frames after a frame without both eye cameras (menus/pause: `menuFrames`, `binds=0`); 3-slot rate-map ring per eye after a crash in `nvwgf2umx.dll` at the end of `e35-hmd1` (suspected per-frame in-place update of the bound map; not proven); gaze marker `FoveationGazeMarker=1` / `-FoveationGazeMarker` (white dot+square = gaze, green box = full-rate zone).
- Next headset check (ask first): VR command + `-XrLaser -XrVrPanel -VrAimMode 1 -Foveation 2 -FoveationGazeMarker -FoveationGpuTiming -VrAbHotkeys`; check marker follows the eyes, pause text sharp, no crash over several minutes of eye tracked. Nothing committed.

### Update 23:50 — foveated rendering built: NVAPI VRS, VR panel Off / Fixed / Eye tracked (E035, D027, L1 + L3)

- User asked (via the aim session): do it like Tiny Tina / Borderlands 3 with a VR-settings choice. Read BL3 `src/foveated_vrs.cpp` (D3D11 + NVAPI VRS) and TTW `src/gfx/foveated_vrs.cpp` (D3D12) as method references.
- Built: `src/foveation.{h,cpp}` + `src/fovea_math.h`; hooks = the existing light shadow table (`gfx::EnableLightClient`, adds RSSetViewports); eye from vr_camera's render-thread match (`fovea::SetEye`); per-eye 16x16-tile maps, outside-lens block (24 % of each eye) always 4x4; gaze via `XR_EXT_eye_gaze_interaction` pose action in xr_input (VIEW space), no fresh gaze → fixed. Mode from `vrsettings::FoveationMode()`; panel row "Foveated rendering: Off / Fixed / Eye tracked" + `fovea::StatusLabel()` built by the panel session (`local_3056d1b1…`, greyed when not armed/available).
- Keys: `FoveatedRendering` (presence arms, 0/1/2 start mode), rings `FoveationFixedInnerDeg/OuterDeg` 40/55, `FoveationEyeInnerDeg/OuterDeg` 20/35; diagnostics `FoveationGpuTiming`, `FoveationAbSeconds`. Runner `-Foveation N [-FoveationGpuTiming] [-FoveationAb N]` (needs `-VrCamera`).
- L3 (`e35-fov1/2`, desktop, headset not worn): installed, no NVAPI errors; GPU 7.2–7.8 → 5.8–6.2 ms per frame with 30/45° rings, ≈0.7–1.3 ms less with 40/55°; centre identical, periphery visibly coarse (foliage blocky at 4x4). Eye-tracked selected → fixed fallback (no gaze without the headset). ctest 15/15.
- Correction: the vrcam FOV log line is in radians; real PSVR2 tangents L −1.842 / R 0.947 / ±1.329 (FOVEATED.md corrected).
- Not in the VR profile yet. Headset check (ask the user first): the VR command plus `-XrLaser -XrVrPanel -VrAimMode 1 -Foveation 1 -VrAbHotkeys`, switch Off / Fixed / Eye tracked on the panel (pause), judge the periphery and subtitles; log `fovea: … gazeFresh=1 gazeFrames>0` and `xr-input: gaze … tracked>0` if PSVR2Toolkit eye tracking delivers gaze. Nothing committed.

### Update 23:00 — foveated rendering: feasible as NVAPI VRS in the proxy (L1 only); see `docs/FOVEATED.md`

- L1 probes on this PC: RTX 5070 / driver 621.14 reports D3D11 VRS through NVAPI (`variablePixelRateShading=1`, shading-rate view created; `tools/foveation_nvapi_vrs_probe.cpp`). SteamVR 2.18.4 exposes `XR_EXT_eye_gaze_interaction` with `supportsEyeGaze=1` — only because the third-party PSVR2Toolkit driver is installed; no quad views (only PRIMARY_STEREO); `XR_KHR_visibility_mask` present (`tools/foveation_xr_ext_probe.cpp`, outputs in `test-output/foveation-l1/`). No foveation CVar in the exe.
- Recommendation: opt-in fixed foveation via NVAPI VRS on eye-sized render targets (frustum/depth untouched → stereo and the D021 shadow fix unaffected); first coarsen the ~24 % of each eye outside the lens FOV (D021 symmetric cover waste), then rings; spend the saving on eye resolution (today 695×542 px per tangent unit vs SteamVR ~960/1030). [Numbers corrected 23:30: the vrcam FOV log is in radians, not tangents.] Gaze-driven centre later as an option. Rejected: quad views, OpenXR Toolkit, PimaxXR, multi-res/LMS, extra views. Estimated saving 1.3–2.9 ms at 2560x1440 — inference, not measured. Nothing implemented, nothing run in game, nothing committed.

### Update 00:30 — own interaction icon: layer built, game prompt source not found yet (E034, L1/L3 desktop)
- Built, opt-in, default off: `src/xr_icon.cpp` draws the hand as an OpenXR quad, 2 m, 6° below gaze, 3.8° (`InteractionIcon=1`, `InteractionIconTest=1` = always on in tracked frames; `InteractionIconSizeDeg/PitchDeg/Distance`). `src/prompt_hook.cpp` puts a Dr2 breakpoint on the HUD dispatcher exe+0x1357890 (`PromptTrace=1`; `InteractionPromptHide=1` skips the show event). `src/icon_probe.cpp` is a read-only xref probe (`InteractionPromptProbe=1`). Runner: `-InteractionIcon -IconTest -PromptTrace -PromptHide -PromptProbe`. ctest 13/13 passes.
- Finding (L3 `e34-trace2`): the four-dot prompt is NOT sent as SetInteractionMsg/InteractionRequest HUD events; none arrived while the prompt was on screen. HUD cvars (`hud_cameraOffsetZ`, `hud_cameraDistance`, `hud_stereo_minDist`) do not move it (`e34-hudcv1`). Next: locate the UI event sender behind `OnInteractiveHintDraw` (id 0x16), use it as the show/hide signal, and hide the prompt there. Then do an L4 check of the icon (needs the user's yes).
- 01:15: the name-table watch (`-PromptWatch`, `e34-watch2`) had 0 hits while the prompt was on screen, so that route is dead. Next route: identify the prompt's Scaleform draw call in a traced frame at the door (signal = draw present; hide = skip it in our D3D11 hooks). Side note: in `e34-watch1` vraim's bisection path froze the game (possibly together with the watchpoint).
- Door walk for the gatehouse (L3): `aim target -121 0;wait 3;pad 2500 0 32000 0 0;wait 4;aim target -136 -5;wait 3;pad 1500 0 32000 0 0` ×3, `pad 1000 0 32000 0 0;wait 4;aim target -150 -10` (with `-VrAimMode 1 -AimProbe`). It is not fully deterministic: `e34-hudcv1` walked into the building. Note: a Borderlands Pre-Sequel process (another project) blocked the runner for a while. Nothing committed.

### Update 22:35 — own interaction icon: design chosen, not in game yet (E033, L1)
- The game's interaction prompt is the Flash 4-dot face-button hint (seen in `e32-int5`). It is drawn at the same pixels in both eyes, so at screen depth and doubled, and about 42° below the gaze centre, hence the user's "a bit higher".
- The user's icon is "Rączka" (open hand → pointing hand with gold glow): `assets/icons/hand-{idle,active}.svg` + PNG 64–512 px, generated by `tools/make_icons.py`. How to draw it is in `docs/INTERACTION_ICON.md` (world-anchored at the target, 3.8° quad, true depth; fallback head-locked at 2 m; opt-in `InteractionIcon=0`).
- Not implemented. It needs (1) the game's "prompt shown/cleared" signal (candidates `OnSetInteractionMsg`/`OnClearInteractionMsg`/`hideInteractionPrompts`, not located), (2) hiding the game's prompt, and (3) an OpenXR quad layer next to `src/xr_screen.cpp`. Nothing committed.

### Update 22:30 — VrAimMode 1 confirmed in the headset (`e32-hmd1`, L4)

- User wearing PSVR2, VR profile + `-VrAimMode 1 -XrLaser -XrVrPanel`: view angles located on the third try (~1.3 s; two correct refusals before), head mode held, game camera = head yaw/pitch, panel Game ↔ Head switch live. User: "tak działa". Controller mode (2) not exercised at L4. VR profile now `VrAimMode=1` (head) by the user's choice; fallback 0. Nothing committed.

### Update 22:30 — interaction aims with the game camera; VrAimMode 0/1/2 built (E032, D026, L3); headset check in progress (`e31-hmd2`)

- **L4 (laser session, `e31-hmd2`): interaction works** with both triggers = A (user: "działa wszystko"), aim mode not active — the original failure was most likely the left trigger (tilt only). Still open: L4 check of VrAimMode 1/2 with a located write (proposed `e32-hmd1`, command in the 22:30 update's context: VR profile + `-VrAimMode 1 -XrLaser -XrVrPanel`).
- **Correction (22:55, `e32-int13/14`): the interaction does NOT follow the game camera.** Mode 0, game camera on the road, synthetic head on the gatehouse door handle → icon shows and A opens the door, also with `-HideCursor`. So at L3 the interaction already follows the head in the VR profile; the L4 failure (`e30-hmd1`, `e31-hmd2`) has another cause (not found; A reached the game in `e30-hmd1`, left trigger = tilt was often held). VrAimMode remains useful for the walking direction.
- The game's view state = an Ang3 (pitch, roll, yaw; rad) in the player's data (found live by `AimProbe`, `e32-aim6`; write +20° yaw / +10° pitch → camera follows exactly). `src/vr_aim.cpp` writes it every frame (main thread, left-eye SetCamera) to body yaw + target; eye/culling cameras use the own body yaw; stick turning (whatever the game adds) accumulates into the body yaw. Locating: vtable pair exe+0x1A6D2B0/+0x1A6D408 at angles−0xB18 (works in most processes), else value scan + bisection confirmation by +1° writes; starts after ~3 s of running scene; 16 bytes at angles−0xB18 rechecked every frame (refuse → mode 0).
- `VrAimMode` 0 game / 1 head / 2 right controller (INI; runtime via the VR panel through `vrsettings::AimMode()`; `vraim::SetMode()` returns the mode in effect). VR profile keeps 0 until L4. Runner `-VrAimMode N`, `-AimProbe` (steps `aim discover|mode N|target yawDeg pitchDeg|sweep ampDeg periodS|real`, `wait N`).
- L3 (`e32-nav1`): game camera = written yaw one frame late (≤0.7° in a ±40° sweep), no body drift; walking follows the target (`e32-nav2`); head-aimed door handle highlighted + interaction icon in mode 1 (`e32-int5`). A clean mode-0-vs-1 A comparison was not achieved (the gatehouse double door is one object; later runs lost to slow locating, now fixed with bisection — not yet run in game).
- Also fixed: synthetic pad steps kept walking after the step (`src/pad_input.cpp`, packet number on return to neutral). Never tail the live `Bin64\RaptureVR.log` during runs (blocked the proxy for 3 runs).
- ctest 12/12 (new `vr_aim_refuse`, extended `vr_math`). Nothing committed.

### Update 23:00 — VR panel: "Foveated rendering: Off / Fixed / Eye tracked" row (foveation session's request)

- Panel row wired to `vrsettings::FoveationMode/FoveationAvailable` and `fovea::StatusLabel()` (foveation session owns `src/foveation.*`, D027); greyed out with the status text while unavailable, clicks ignored then. L1 ctest 15/15 (laser_smoke covers the row); L3 `e31-laser11`: in-game panel shows the row disabled with "Not enabled in RaptureVR.ini" (run without `-Foveation`), click on it ignored. Not seen in the headset. Nothing committed.

### Update 22:35 — interaction cause corrected (aim session L3 + e31-hmd2 log)

- Aim session (`e32-int13/14`, L3): the game's interaction already follows the head in mode 0; the earlier L4 failure was most likely the LEFT trigger being tilt only. Since `e31-hmd2` both triggers send A; its pad log shows A (0x1000) reaching the game in fully projected gameplay windows (laser routing does not withhold it), and the user said "działa wszystko". `VrAimMode` locates in ~1.3 s at L3 now and serves the walking direction (panel Game/Head). Nothing committed.

### Update 22:20 — VR panel: only "Game" and "Head" (user)

- User: remove the controller-relative walking option; the panel now offers Game / Head only (`src/vr_panel.cpp`; `VrAimMode=2` still reachable through the INI). L1 (ctest 12/12, panel raster checked), not yet seen in the headset. User also asked when the interaction icon will be replaced and placed a bit higher — forwarded to the `rapture-icon` session (nothing recorded from it yet). Nothing committed.

### Update 22:10 — e31-hmd2 (L4): user "działa wszystko"; laser + VR panel now in the VR profile

- Combined headset run (VR profile + `-XrLaser -XrVrPanel -VrAimMode 1 -VrAbHotkeys`, started on the user's yes): English panel switches Head/Controller/Game, L3+R3 recentres (vrcam confirms), laser + clicks in the pause menu, both triggers. User: "działa wszystko". Caveat from the log: `vraim` refused its write location (0 of 4608 player objects matched the game camera) → head aim was not in effect; sent to the aim session. `XrLaser=1`, `XrVrPanel=1` added to `config/RaptureVR.vr-camera.ini`. Restore hash-verified. Nothing committed.

### Update 22:00 — e31-hmd1 (L4): laser works; follow-ups built (English panel, both triggers interact, L3+R3 recentre); headset re-check pending

- User in the headset: laser works, triangle (pause) works; **trigger interaction in the world still does not work** (forwarded to the aim session — game camera/use ray from the head, `vr_aim.cpp`); panel should be English and the choice should visibly change (it stayed on "Jak gra" because `vraim` was not armed / location not verified); wants interaction on both triggers and recentre on L3+R3.
- Built (L1, ctest 12/12, not yet in game): English panel that keeps the chosen option selected plus a footer "Not available yet – walking follows the game for now" while `vraim::Mode()` differs; left trigger also = A (LT/tilt kept); L3+R3 → `vrcam::RequestRecentre()` (new, flag next to the F8 check) and the cinema screen re-anchors. Headset re-check command = the e31-hmd1 command with `-EvidenceName e31-hmd2` (add `-VrAimMode 1` only once the aim session says its location is verified). Nothing committed.

### Update 20:55 — Phase 6: right-controller menu laser + own "Ustawienia VR" panel (E031, D025, L1/L3); headset check pending

- Decision (D025): the VR settings live in the mod's own panel (OpenXR quad directly under the cinema screen, visible whenever a menu/pause/video is on it), not inside the game's Flash menu (paks untouched, Scaleform runtime API unknown). Collapsed: "Ustawienia VR" button; open: "Kierunek chodzenia (lewy drążek): Głowa / Kontroler / Jak gra" → `VrAimMode` 1/2/0 through `src/vr_settings.h` and `vraim::SetMode` (aim session's mechanism; until its write location is verified the panel shows "Jak gra" = in effect 0).
- Laser: right-hand `aim` pose action in `src/xr_input.cpp`; `src/xr_laser.cpp` intersects it with the cinema screen and the panel, draws ray + dot quads (only on cinema-screen frames), drives the game's menu mouse (`src/menu_pointer.cpp`: window messages + `GetCursorPos` import slot exe+0x1A43100, verified/refused), releases the `HideHardwareCursor` hold while it holds the menu, and sends small SendInput moves for hover. While the laser hits screen or panel the right trigger is the click and never reaches the game as A; A stays withheld until release after the laser leaves.
- L3 (`e31-laser3..9`, desktop, headset not worn, laser via `laser`/`panel` steps): hook verified; panel works (BMPs in `e31-laser3`); click on KONTYNUUJ resumes; click on another item selects it, second click activates; hover from the laser alone NOT shown. `e31-laser1/2` invalid (another session's `tail -F` held `Bin64\RaptureVR.log` → proxy did not initialise; never tail the live log during runs). ctest 12/12 (new `laser_panel`).
- Headset command (ask the user first): `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e31-hmd1 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrSymFov -VrCullFov 110 -VrPosition -VrCullFollowHead -XrScreenFov 38 -XrScreenAnchored -Windowed -RenderWidth 2560 -RenderHeight 1440 -ForceRenderSize -CaptureEyes -SkyScale 1000 -PadNoPitch -HideCursor -XrPad -XrLaser -XrVrPanel -VrAbHotkeys`. Check: △ pause → ray + dot from the right controller, panel under the screen; hover/click on menu items; panel opens and the walking-direction choice; trigger never interacts in the world; log `xr-laser: … tracked>0 screenHits>0`.
- Not done: panel choice not persisted (process only); only the walking-direction option; the laser only on the cinema screen (in-world interaction aim is the aim session's). Nothing committed.

### Update 19:10 — user verdict e30-hmd1: everything works except interaction; new requests (VR settings menu, locomotion direction, laser)

- User (via the sun session): "wszystko poza interakcja dziala". The A press reaches the game (log: buttons 0x1000 seen; pause-menu clicks with the trigger worked — the game even quit through the menu). Leading cause (inference, not tested): the game's `use` ray comes from the game camera (body yaw, pitch fixed because `PadNoPitch` and eye cameras discard game pitch), not from the head the user looks with — so looking at a door with the head does not aim the game's interaction ray at it.
- Fix direction (not started): drive the game camera's yaw/pitch from the head (or the right controller) and keep the eye cameras on an own body yaw (stick turn accumulates there) to avoid double rotation. Same mechanism gives the requested locomotion-direction option (head / controller / game). Candidate mechanisms: inject mouse deltas through the DirectInput proxy (closed loop on the game camera seen in vrcam), or locate and write the player's view rotation.
- New requests (user): a "VR settings" entry in the game menu with the locomotion option, and menu selection with a right-controller laser. Proposed as separate sessions (user preference: one fresh session per task).

### Update 19:00 — e30-hmd1 (L4): Sense controllers reach the game; game quit from the pause menu; pause latch added

- Headset run (started by the sun session on the user's yes): Touch profile on both hands, ~895 syncs/10 s, game gets full sticks, triggers, A/B/X/Start in slot 0; cursor hidden; projection 855–897/10 s.
- Game quit itself 2 s after a pause (`System:Quit` 18:54:32). Likely: stick held while pausing moves the menu selection, trigger (A = ui_click) confirms. Added: after each △ press sticks/trigger are withheld until back at rest (not yet run). User verdict on walking/turning/interaction/✕/△ not collected yet. Nothing committed.

### Update 18:50 — PSVR2 Sense controllers drive the game's pad (E030, L3); `XrPad=1` (D024); headset check pending

- `src/xr_input.cpp`: OpenXR action set (Touch/Index/simple bindings, SteamVR maps Sense) → virtual XInput slot 0 via the pad hook. Mapping from the game's action map + user choices: left stick walk, right stick turn, right trigger interact (A), Cross walk faster (RT), Triangle / left menu pause (Start), Circle back (B), left trigger + right stick tilt (resonance), Square X. `PadNoPitch` now keeps right-stick Y while the left trigger is held (tilt).
- `e30-xrpad2` (desktop, headset not worn): bindings accepted, action set attached, neutral while unfocused, synthetic pad still works, cursor hidden, 89.6 fps. Real controller input needs L4.
- VR profile has `XrPad=1`; runner `-XrPad`. Headset command (ask first): `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e30-hmd1 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrSymFov -VrCullFov 110 -VrPosition -VrCullFollowHead -XrScreenFov 38 -XrScreenAnchored -Windowed -RenderWidth 2560 -RenderHeight 1440 -ForceRenderSize -CaptureEyes -SkyScale 1000 -PadNoPitch -HideCursor -XrPad -VrAbHotkeys` (VrAbHotkeys = attended run up to 10 min, Ctrl+F12 ends it; without it the run ends ~45 s after the timing window). Check in log: `xr-input: left/right hand profile …`, `syncs≈900 activeFrames>0`, `pad: controllerPolls>0`. Nothing committed.

### Update 18:30 — gamepad in the VR path + doubled cursor hidden (E029, L3); `PadLog`/`PadNoPitch`/`HideHardwareCursor` (D023); headset check pending

- Pad: the game uses its own `Bin64\xinput1_3.dll` (IAT exe+0x1A43438, by ordinal); proxy does not touch XInput. **No physical pad is connected on this PC** (only PSVR2 Sense, not XInput). With a synthetic pad (`src/pad_input.cpp`, verified IAT pass-through, runner `pad <ms> lx ly rx ry` entries in `-CvarSteps`) in the full VR profile (`e29-pad1`): game polls slot 0 at ~89/s on the main thread; right stick turns the view (adds to head yaw through the body yaw), left stick walks, `PadNoPitch` zeroes stick pitch. Captures confirm.
- Doubled icon = CryEngine hardware-mouse cursor (`Cursor_Green.tif`) at screen depth in both eyes; cvars (`hud_hide`, `g_crosshair`, `cl_DisableHUDText`) do not touch it. `HideHardwareCursor=1` holds CHardwareMouse +0x51 (global exe+0x1EBCE08, ctor bytes + vtables verified; Render exe+0xF3B890 skips when set): arrow gone in all 40 captures of `e29-hide1` (36–45 px per capture before). Custom icon hook point: see `src/hud_hide.h`.
- VR profile now has `PadLog=1`, `PadNoPitch=1`, `HideHardwareCursor=1`. New runner switches `-PadLog -PadNoPitch -HideCursor -HudCursorProbe -HudCvars "name v;..."`. ctest 10/10 (new `pad_hud_refuse`).
- Headset check (ask first): previous VR command plus `-PadNoPitch -HideCursor`; check: no cursor arrow, menus still usable, and with a pad (if the user has one, via Steam Input) turning/walking. Nothing committed.

### Update 18:35 — sun fix confirmed in the headset (`e28-hmd1`, L4)

- User wearing PSVR2, VR profile + `-SkyScale 1000`: "jest idealnie słońce". Log: 12 scene windows at 88–90 submissions/s `skipped=0`, sky dome scaled every frame, refused=0; captures: sun 0.0–0.1 px disparity. Runner "invalid" only because of a pause and the headset being taken off at the end. Restore hash-verified. Headset commands from now on include `-SkyScale 1000`.
- User then asked for input: Sense controllers → virtual XInput pad mapping (Phase 4) handed to `rapture-pads-hud`, with the user's layout wishes: left stick walk, right stick turn, X = faster walk, triangle = pause. Nothing committed.

### Update 18:15 — sun not fused = sky dome at the centre camera (E028, L3); fix `SkyDomeScale=1000` (D022); headset check pending

- Cause (live probes `e28-sky1/2`): `C3DEngine::RenderSkyBox` (main thread, exe+0x1B33E0) puts the HDR sky dome — a radius-1 sphere — at the centre camera once per frame; each eye draws it from its own position, so the sun disc has ~1 m parallax (VR profile +46 px in front of the horizon, plain engine stereo −13 px). Flares and sun shafts are not involved (`e28-sun6` A/B).
- Fix: `src/sky_fix.cpp`, opt-in `SkyDomeScale=K` (runner `-SkyScale 1000`): Dr1 execute breakpoint on the main thread at exe+0x1B3545, 86 block bytes verified, scales the dome to K. In `config/RaptureVR.vr-camera.ini`. L3: plain stereo excess −13.4 → +0.2 px (`e28-fix1`); VR profile disc 0.0–0.1 px disparity (`e28-fix3`). D020 now needs only Dr0 free.
- New tooling: `tools/sun_fusion.py` (sun excess disparity), cam-probe requests `sunpos`/`skymat`, `src/cvar_ab.cpp` + runner `-CvarSteps "name value;capture;mouse dx dy"` (live cvars, captures, view turns; also skips the XR-continuity check for desktop runs), runner parks the mouse cursor top-left before Enter (a cursor over WYJŚCIE quit the game in `e28-sun4/5`).
- Save game gone: the menu shows START instead of KONTYNUUJ since ~16:30 (`Saved Games\Rapture\SaveGames` holds only `steam_autocloud.vdf`). Not caused by the mod as far as known (no file writes); unattended runs now start a new game, which still opens at the same outdoor start view.
- Next headset run (ask first): `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e28-hmd1 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrSymFov -VrCullFov 110 -VrPosition -VrCullFollowHead -XrScreenFov 38 -XrScreenAnchored -Windowed -RenderWidth 2560 -RenderHeight 1440 -ForceRenderSize -CaptureEyes -SkyScale 1000`. Check: the sun fuses at the start view; sky and horizon look normal. Side sessions started at the user's request: gamepads + hiding the game HUD/cursor (`rapture-pads-hud`), custom interaction icon (`rapture-icon`). Nothing committed.

### Update 16:00 — headset check `e27-hmd1` (L4): shadows OK; new: sun not fused

- User wearing PSVR2, VR profile + `-VrSymFov`: "git jest" (shadows good). Log: 15 scene windows `submitted=889–899 skipped=0`, projection layer every frame, eyes matched 895/895, decal repair OK. Runner said invalid only because of the last window (headset off, state 4→3). Restore hash-verified, lease released.
- New open item (user, noticed earlier): **the sun sits at different places in the left and right eye** (does not fuse). Not investigated; candidate: sun/flare screen position computed from the centre or one eye's camera. Nothing committed.

### Update 15:50 — indoor shadow wedges = asymmetric eye FOV (E027, L3); fix `VrCameraSymmetricFov=1` (D021); headset check pending

- A/B in one attended desktop run at the attic (`e27-ab1`, new live switches `VrAbHotkeys`, runner `-VrAbHotkeys`): asymmetric runtime FOV → wedges + vertical band; symmetric cover FOV → clean, identical beam shadow in both eyes (6DoF, culling follow, cl_fov 110 all on). 6DoF / culling follow / cl_fov switches do not cause it.
- Code (read-only probe `rcam`, `e27-rcam2`, live dump): render-thread shader-parameter case exe+0x10A7364 (function exe+0x10A4210) builds a centred screen→view constant from the camera's FOV and ratio and never reads the asymmetry fields. Which shaders consume it: not read (inference that it drives the wedges).
- Fix: `config/RaptureVR.vr-camera.ini` now `VrCameraSymmetricFov=1`; runner `-VrSymFov` (needs `-VrFov`). Fallback `=0`. Cost: about a quarter of each eye's width is outside the lens; GPU cost not measured.
- Cam probe fixed: it no longer claims/disarms the D020 execute trap (`e27-rcam1` failed on that, see E027).
- Next headset run (ask first): `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e27-hmd1 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrSymFov -VrCullFov 110 -VrPosition -VrCullFollowHead -XrScreenFov 38 -XrScreenAnchored -Windowed -RenderWidth 2560 -RenderHeight 1440 -ForceRenderSize -CaptureEyes`. Check: attic shadows, sharpness at the inner edges, 90 fps. Nothing committed.

### Update 15:00 — B1 retried (`e25-shadow3`, L4): shadows OK in plain engine stereo → artefacts come from the VR camera path (E026)

- Plain engine stereo, head-locked eye screens, no VR cameras, 2560x1440, user in the attic with the headset on: session reached state 5, 85–90 submissions/s with `skipped=0` in 21/23 windows (one brief state 4→3→4 dip). User: no broken shadows; eye captures agree (beam shadow identical in both eyes).
- So the wedge shadows of `e25-shadow1` belong to D018–D020. Next (desktop captures are enough, E026): A/B within the VR profile at the attic — `-VrFov` off (symmetric), `-VrPosition` off, `-VrCullFollowHead` off, `-VrCullFov 0` — one change per run.
- Install restored (3 hashes match), lab lease released. Nothing committed.

### Update 15:30 — world loads with head turns (D020, L4); cinema screen anchored; remaining items

- `e24-view5` (L4): game culling/streaming camera follows the head via an execute breakpoint at exe+0x366CA5 (main thread, bytes verified). User: loading on head turns OK, stable; 90 fps, projection layer every frame.
- Anchored cinema screen (`XrScreenAnchored=1`, 38°): user OK. VR profile `config/RaptureVR.vr-camera.ini` now holds all of it.
- Current headset command: `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName <new> -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrCullFov 110 -VrPosition -VrCullFollowHead -XrScreenFov 38 -XrScreenAnchored -Windowed -RenderWidth 2560 -RenderHeight 1440 -ForceRenderSize`.
- Open: shadows inside buildings (re-check with the head-following camera), double interaction cursor icon (hide, later own icons), first image before the game does not fuse, in-engine cutscenes as cinema (detection), slight left-edge pop-in check. Nothing committed.

### Update 13:45 — e24-hmd2 verdict; culling widened to 110 (L3); smaller cinema screen

- User (e24-hmd2, 2560x1440 + 6DoF): pop-in only at the outermost (left) edge, sharp, no stretching; menus/videos full 16:9 but too big; the first image before the game does not fuse (eyes offset, no depth — open, cause unread).
- Done: VR profile = 2560x1440 + 6DoF + `XrScreenFovDegrees=38` + `VrCullFovDegrees=110` (cl_fov stored past the 80 clamp with read-back, `e24-fov4`). Not yet seen in the headset.
- Next headset run (ask first): `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e24-hmd3 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrCullFov 110 -VrPosition -XrScreenFov 38 -Windowed -RenderWidth 2560 -RenderHeight 1440 -ForceRenderSize`. Check: left-edge pop-in gone, screen size, `vrcam: centreFovDeg≈110`, 90 fps.

### Update 13:10 — e24-hmd1 (L4): 6DoF + 2048x2088 — sharper, no stretching, 90 fps; pop-in and square menus remain

- Scene: projection layer 896–898 frames per window at 89.6–89.8/s. User: sharper, stretching gone, 90 fps. 6DoF (`-VrPosition`) therefore confirmed as the cure for the head-turn stretching (D019).
- User requirement: cutscenes stay a cinema screen (16:9), see DECISIONS D019 note.
- User: e23-hmd1 at 1920x1080 had neither pop-in nor square menus. Likely cause: square back buffer → centre camera (culling) only ~80° wide. Next: `e24-hmd2` at 2560x1440 (16:9) with 6DoF, same command with `-RenderWidth 2560 -RenderHeight 1440`.
- Open: strong pop-in (culling with the centre camera — next real task: widen/rotate the game's culling camera); menus and videos cropped to a square at the square eye size (options: 16:9 eye size such as 2560x1440, or switch size per mode). User is taking screenshots.

### Update 12:50 — headset: user sees VR around the head (E024); asks for resolution, reports slight stretching on head turns

- `e23-hmd1/` (L4, user wearing PSVR2): scene frames submitted as the projection layer, `projected=898/899 fallbackHeadLocked=0` per window, 89.9/s. User: "tak widze w vr", wants higher resolution, picture "stretches a bit" when turning the head.
- Projection matrix on the render thread = submitted FOV (`e23-vr7`, `vrcam-proj` line): FOV mismatch ruled out. Next candidate: missing 6DoF (eyes move around the neck while turning). `VrCameraPosition=1` arms and runs on the desktop (`e23-vr8`), runner `-VrPosition`.
- Resolution: new `ForceRenderWidth/Height` (`src/window_size.cpp`, runner `-Windowed -RenderWidth W -RenderHeight H -ForceRenderSize`) keeps eyes above the desktop size; 2560x2610 held for the whole run, but scene 74–79 fps on the desktop. Next try 2048x2088.
- Next headset run (ask the user first): `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e24-hmd1 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrCullFov 80 -VrPosition -Windowed -RenderWidth 2048 -RenderHeight 2088 -ForceRenderSize`. Look at: sharpness, stretching on head turns, leaning moves the view, 90 fps (`xr-screen: submitted≈899`). The game window is larger than the monitor (expected). Nothing committed.

### Update 11:05 — headset run e23-hmd1 NOT done (user unavailable at 10:57); culling stop-gap measured

- `e23-vr6` (L3 desktop): `VrCullFovDegrees` works but the game clamps `cl_fov` at 80 (from 52): horizontal culling ~112° covers the headset's ~105°, vertical 80° does not cover ~106°. Set in `config/RaptureVR.vr-camera.ini`; runner `-VrCullFov 80`. Proper fix still: rotate/widen the game's view camera before culling.
- Headset command now: `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e23-hmd1 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov -VrCullFov 80` — ask the user first.

### Update 10:40 — VR camera session: engine eye cameras found (E023) and head-tracked (D018); headset check PENDING

- **Found (L3, read-only, `e23-cam1..5/`):** main thread, stereo scene function exe+0x1114B00 builds each eye `CCamera` from the centre camera and calls renderer vtable +0x178 (SetCamera, exe+0x1137420) from exe+0x1114EFC (left) / exe+0x1115176 (right). `CCamera` layout and render-thread matrix setter (+0xBD8) in E023. New read-only tool `src/cam_probe.cpp` (runner `-CameraProbe`).
- **Built (`src/vr_camera.cpp`, `src/vr_math.h`, xr_screen projection layer; opt-in `VrCamera=1`, runner `-Name xr-screen -VrCamera -VrFov`):** vtable slot replaced after byte checks; eye cameras = game yaw × recentred OpenXR view orientation, OpenXR eye positions (IPD), runtime asymmetric FOV through the engine's own SetFrustum + asymmetry; render-thread match of every rendered view to the camera it was built from; projection layer submitted with exactly that pose/FOV, head-locked screen as per-frame fallback. F8 recentres. Reference profile `config/RaptureVR.vr-camera.ini`; `config/RaptureVR.xr-screen.ini` unchanged = fallback.
- **Evidence:** L1 ctest 9/9 (new `vr_math`). L3 desktop, headset not worn (`e23-vr5/`): 90 eye-camera pairs/s built, 0 centre mismatches, both eyes matched on the render thread in 898/898 frames per window, OpenXR IPD 64.0 mm, FOV L(−61.5°, +43.4°, ±53°). Projection layer itself NOT yet shown in a headset (runtime wants no frames while not worn) — L4 pending.
- **Known gap:** culling still uses the game's centre camera (52° vertical) → objects may be missing at the edges of the wider headset FOV and when turning the head; `VrCullFovDegrees` stop-gap exists but is untested (ICVar::Set(float) slot inferred). Eye images stay 1920x1080 (16:9) for a ~1:1 FOV → low vertical resolution. No 6DoF yet (stage 4).
- **Next headset run (ask the user first):** `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName e23-hmd1 -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait -VrCamera -VrFov`. Accept: `xr-projection: projected≈900 fallbackHeadLocked≈0` per window, user sees a world fixed around the head (no swimming when turning), correct scale. Nothing committed.

### Update 09:20 — headset scene holds 90 with `ReadbackNoWait` (E022, D017)

- Cause of the headset drops: blocking `Map(READ)` on 256x128 R32F staging textures (engine depth readback). Bypass `ReadbackNoWait=1` (runner `-ReadbackNoWait`, needs `-DecalFix`, light path).
- `xr-nowait1/`, user wearing the headset: 89.8 submissions/s, zero skips in 8 of 9 scene windows, `xrWaitFrame` blocks 3–7 ms again, frame p99 about 13 ms. One window lost to a session state change. User's verdict (09:25): smooth, no late-appearing objects ("Tak, płynnie").
- Open: second blocking readback, 32x32 RGBA8 staging, about 3 ms, intermittent, not identified. Only 1080p per eye measured. Runner's XR pass criterion keeps failing on state changes at the end; evidence is in the logs.
- Current best command for a headset run: `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName <new> -LowestGraphics -DescribeTargets -InProcessTiming -DecalFix -ReadbackNoWait` (`TimerPeriodMs=1` is in the xr-screen profile).
- **Next big task (user request 08:40): real VR around the head instead of the head-locked screen** — head pose into the game camera, per-eye projection/FOV, projection layers. Own fresh session; start from PHASE_PLAN and REFERENCE_MAP (KCD1VR method), and from E011/E015 for what is known about the eye renders. Nothing committed.

### Update 09:00 — headset runs done (E021): scene misses 90 in the headset because the render thread blocks in D3D11 `Map`

- With the user wearing the headset: loading frames 90.0/s; scene 55–88/s with 11/22 ms frames. XR steps total about 0.4 ms — transport is not the cause. Sampler: 63% of render-thread samples wait inside `Map` called from exe+0x1244580 ← exe+0x10F2B90 ← scene function. Details E021.
- User asked (08:40) for two things: (1) fix the drops; (2) replace the head-locked "cinema" screen with real VR around the head — camera/head tracking and projection layers. (2) is the next big task and should get its own fresh session once (1) is settled; both touch `src/xr_screen.cpp`.
- User also suggested an XR simulator. Installed OpenXR runtimes: SteamVR (active), Meta, Virtual Desktop — all need a headset; no simulator present. A per-process `XR_RUNTIME_JSON` override would avoid global registry changes if one is installed later.
- In progress: `map:` timing lines on the light hook path (which resource blocks in Map, how long). Built, ctest 8/8, not run. Next run, desktop only, no user needed: `tools/run-trace.ps1 -Name perf-stereo -EvidenceName e21-map1 -LowestGraphics -InProcessTiming -TimerPeriod 1 -DecalFix`. Then decide: engine variable that turns the readback off, or another way to avoid the blocking Map; verify in the headset.
- Lab was taken by Pre-Sequel at about 08:55; waiting.

### Update 08:25 — `xr-t1-fix1` (headset run A): NOT accepted, XR session never left SYNCHRONIZED

- User resumed at 08:16. Run launched without waiting for the user to confirm the headset was on. START and scene load worked this time (user present; unattended START problem from 05:32 still unexplained).
- Scene data (L3, desktop, XR frame loop active but nothing shown): game Presents 89.7–89.8/s, mean 11.15 ms, p99 11.7 ms, render-owner CPU 4.4 ms/frame — i.e. paced by the XR frame wait at 90 Hz with the timer fix. Light decal path: `framesRepaired=8822 framesSingle=0`, `hookLost=0`.
- XR: session state 1→2→3 only, `submitted=0` in 21 report windows (one single image early). State 3 = runtime does not want frames, consistent with the headset not being worn; not proven. Runner correctly failed the run. Restore verified, lease released.
- Next: rerun as `xr-t1-fix2` only after the user says the headset is on.

### Update 05:55 — N4 DONE: recommendation written; the extra scaling measurement FAILED (unattended START broken) (E020, D016)

- 05:31 scheduled check found no live RaptureVR session, no file changes since 02:13, lab free, no game, no open receipt. Rebuilt Release, ctest 8/8, Python 4/4. Session tools could not start a new session, so this session did N4 itself.
- **Recommendation: `docs/ROUTE_TO_90FPS.md`.** Short form: baseline = `TimerPeriodMs=1` + `StereoDecalFix=1` + low profile → 164–180 fps stereo at 1080p per eye (L3, game's own desktop stereo, headset not worn, start view only). 90 FPS at 1080p per eye is no longer the problem; the open question is GPU cost at 2560x2610 (3.22x pixels), **not measured**. From the 1080p numbers (inference): fits only if less than about half of GPU time scales with pixels; if all of it does, about 2060x2100 fits (1860x1890 with 2 ms margin). Plan a per-eye scale setting.
- **Failed (no data):** tried to measure GPU scaling with 1280x720 eyes. Four guarded runs 05:32–05:38 all stopped with `Level loading not confirmed`: `n4-stereo-720`, `-720b`, `-720w` (windowed), and `n4-stereo-1080-ctl` — the exact command that worked at 02:07. Menu rendered, foreground guard passed, Enter sent 3x, game never loaded the level. Cause not found (not a locked desktop; synthetic keys register system-wide; no capture of the menu taken). All four: restore hash-verified, lab released. **Treat unattended perf runs as broken until one passes**; do not burn more lab slots on blind retries.
- Minor new observation: GPU power 135–143 W at "83–96%" nvidia-smi utilisation in the stereo runs (87 W mono) — hints at headroom beyond what utilisation shows; inference only.
- **Next, with the user (in this order):** (A) headset run of the stereo screen with timer + decal repair, never run in this combination: `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName xr-t1-fix1 -LowestGraphics -DescribeTargets -DecalFix` — accept only with about 90 scene submissions/s, zero skips, headset worn. (B) make the eye size independent of the desktop window (engine did create 2560x2610 eyes in `xr-screen-5k` before the window resize pulled it back), then measure at that size. (C) per-eye scale setting. Also open: why START is ignored unattended; visual check of the light decal path at the SLOW marking; r38 eye-1-only group (E019).
- State at 05:55: no game, no receipt, install hashes original, lab lease null. Nothing committed. Files added/changed by this session: `docs/ROUTE_TO_90FPS.md` (new), this file, ENGINE_NOTES (E020), DECISIONS (D016), PHASE_PLAN status.

### Update 02:15 — N3 DONE: decal repair runs without the census; cost below run-to-run spread (E019, D013 update)

- **Change:** `StereoDecalFix=1` without `GfxCensus` → light hook path: shadow table with only CopyResource (detect) + OMSetRenderTargets / ...AndUnorderedAccessViews (restore), Present reset. No draw hooks. Same byte check/refusal. Census path kept. `run-trace.ps1 -DecalFix` now works on perf profiles. Code: `src/gfx_probe.{h,cpp}` (`DecalLight*`, `BuildShadowTable`, `EnableStereoDecalFix`, `DecalFixState`), `src/proxy.cpp`, `tests/decalfix_smoke.cpp` (3 ctest cases), CMakeLists. ctest 8/8.
- **Measured (L3, game's own desktop stereo, headset not worn, low profile, 1080p/eye, start view, `-TimerPeriod 1`, hook-free timing):** base 5.74 / 5.54 ms (174 / 180 fps), fix 5.67 / 6.08 ms (176 / 164 fps). Mean +0.24 ms, range −0.07…+0.54 ms — not resolved beyond run-to-run spread (baselines tonight 5.54–5.98 ms). Hook overhead itself ≈ 3 µs/frame (L1 per-call bench × 189 OMSetRenderTargets + 6 copies per frame). `n3-stereo-base/fix/base2/fix2/`; all four: unpaused scene, restore hash-verified, lab released.
- **Function (L3 log):** armed (path=light), start view has one decal (`lastCount=1`), `framesRepaired` = one per scene Present, `framesSingle=0`, `hookLost=0`. Picture not captured on this path (E016 visual check was on the census path); user's road-marking view still open.
- **Read-only finding:** with the repair, the two eye renders match except one group: exe+0x10EF07C → 0x1160CA7 builds a 256x256 7-mip texture (r38) from eye 1's G-buffer/HDR and eye 2 reuses it. Gate not read; dump run (`-Name xr-screen -TraceScene -DumpFunctions "10EF07C 1160CA7 1160CB4"`, menu-only, ~2 min) was refused at 02:11 — Pre-Sequel holds the lab. Not shown to cause the darker road (right eye ~1–3% darker before and after the repair, parallax could explain it).
- **For N4:** the decal repair is not a performance obstacle (≤0.5 ms, likely ~0); include `StereoDecalFix=1` in the play profile. The 90 FPS question stays per-eye resolution (GPU) + render-thread work + headset timing. Open user/headset items: visual check of the light path at the SLOW marking, the r38 group if it shows up as a visible eye difference. Nothing committed.

### Update 01:48 — N2 DONE: 1 ms timer lifts the scene from 32 to 167 fps stereo (E018, D015)

- **Change (one key):** `TimerPeriodMs=1` → proxy calls `timeBeginPeriod(1)` at input init, process-only. Runner `-TimerPeriod 1`. In-process `Sleep(1)` 15.0 → 1.9 ms.
- **Result (L3, game's own desktop stereo, headset not worn, low profile, 1080p per eye, start view, hook-free timing):** stereo **167.1 Present/s, 5.98 ms** (p99 8.8) vs 32.1 / 31.2 ms in E017; mono **179.1, 5.58 ms** vs 31.9 / 31.3. GPU util (nvidia-smi): stereo 89%, mono 47%. `n2-stereo-t1/`, `n2-mono-t1/`. Both runs: unpaused scene, restore hash-verified, lab released.
- **Current limiter (stereo):** render-thread work ≈ 4.9 ms + GPU ≈ 5.3 ms busy, both near the 6 ms frame. Mono is still main-thread/"Wait For Data" bound. Best config is 5.1 ms under 11.1 ms **at 1920x1080 per eye only**.
- **Not measured:** 2560x2610 eyes (estimate 5–17 ms GPU; earlier 5K attempts were resized back to 1080p by the game on this 1920x1080 desktop), OpenXR/headset frame timing, `TimerPeriodMs` together with `XrStereoScreen` (now set in `config/RaptureVR.xr-screen.ini`, never run).
- **For N3:** use `-TimerPeriod 1` for the hook-free baseline and the decal-fix runs; E017's 32 fps numbers would hide hook cost behind the timer wait. Expect ~6 ms stereo baseline.
- **For N4:** the 32 fps wall is gone; the open question for 90 FPS is the per-eye resolution (GPU scaling) and render-thread work, plus headset-side timing. Needs either a solution to the 2560 resize on a 1080p desktop or an attended headset run with the user.
- Code: `src/proxy.cpp` (TimerPeriodMs + `timer:` log), `CMakeLists.txt` (winmm), `tools/run-trace.ps1` (`-TimerPeriod`, gpu.csv for every timed run). ctest 5/5. Nothing committed.

### Update 01:40 — N1 DONE: the 31 ms are mostly waiting; leading hypothesis is `Sleep(1)` granularity (E017, D014)

- **Mono = stereo** at the start view (L3): 31.9 vs 32.1 Present/s, 31.3 vs 31.2 ms. Stereo adds about 3.6 ms of real render-thread work, hidden behind a wait. `n1-mono1/`, `n1-stereo1/`.
- **Render thread** (L3 sampler): ~71% of the time it spins `Sleep(0)` waiting for the main thread's flush (exe+0x1187970). Real work is about 8.8 ms stereo / 5.2 ms mono. The 97% "CPU busy" is this spin.
- **Main thread**: 23–29% CPU. 82% of the time it is in `SleepEx` under "RenderBufferedRenderMeshes" → exe+0x1AB0 **"Wait For Data"**, a queue consumer that falls back to **`Sleep(1)`** (live code, `n1-code1/`).
- `Sleep(1)` in a process without `timeBeginPeriod` = 15.4 ms on this machine (L1). Two per frame ≈ 31 ms. **Hypothesis, not yet proven.** Sign in game: timing windows that overlapped sampling ran at 59 fps (mono) / 37 fps (stereo).
- Live registry: `sys_MaxFPS=0`, `r_VSync=0`, `sys_highrestimer=0`, `r_MultiThreaded=1`, `r_Flush=1`. Present sync=0. No frame cap is set.
- Not done: producer of the "Wait For Data" queue unknown; all-thread run failed (`n1-stereo2`, my runner path bug, fixed, cleanup verified) and its retry was refused because Pre-Sequel took the lab (`presequel-main254-runtime-20261119`). GPU busy not measured.
- **N2 should test first:** opt-in in-process `timeBeginPeriod(1)` (new INI key, process-only, ends with the process) in perf-mono and perf-stereo, one change per run, hook-free timing, compared with E017. If fps rises well above 32: report the new limiter. If not: run `-SampleProfile` again (now samples up to 16 threads with start addresses, plus `gpu.csv`) to find the queue producer.
- New: `src/sampler.{h,cpp}`, `tests/sampler_smoke.cpp` (ctest 5/5), `config/RaptureVR.perf-mono.ini`, runner `-Name perf-mono` and `-SampleProfile`. Nothing committed.

### Update 01:15 — OVERNIGHT MANDATE: find the best route to 90 real scene FPS (read this first)

User (01:13): decal repair looked right in the headset, both eyes, no flicker ("tak było git"). User is away for the night and asked for autonomous work, **one fresh session per task, each started from this file**, to save tokens. Nobody is at the controls and nobody wears the headset.

Consequences for every night session:
- No attended steps: no F9 by a person, no walking, no headset impressions. With the headset off, OpenXR `shouldRender` is false, so XR submission numbers cannot be collected; measure the game's own stereo rendering on the desktop (`-Name perf-stereo`, `-InProcessTiming`) at the automatic start view. State this limit in every result.
- Runs must be unattended and bounded; guards stay on (lab lock, receipt, hash-verified restore). The lab is shared with the Pre-Sequel session: never touch its lease or game; if the lab is busy, do offline work and retry.
- Focus loss pauses the game and START/resume automation is imperfect; a run that never reaches an unpaused scene is a failed run, not a result.
- No commits unless the user asks. Sessions share this working tree, so they run one at a time.
- Each session ends by updating this file (short dated update at the top), ENGINE_NOTES/DECISIONS, and the work state, then stops.

Known starting facts (see below and ENGINE_NOTES): low profile, 1920x1080 per eye, stereo scene about 32–39 Presents/s; render-owner thread about 27–31 ms CPU per frame; Present itself about 0.1 ms; menu about 90/s. That pattern points at a CPU-side limit or a frame cap on the render thread, not at GPU load — an inference, not measured. Target is 11.1 ms per frame at 2560-wide eyes.

Task queue (take the first one not marked done; add findings, reorder if evidence says so):
1. **N1 — where do the 30 ms go?** DONE 01:40, see update above and E017. Unattended. (a) Mono vs stereo scene frame time at the same start view with identical settings, hook-free, to learn whether stereo doubles the cost or a cap applies. (b) Read the frame-cap/pacing variables from the live CVar registry (names containing MaxFPS, VSync, r_Stereo*, sys_*timer, e.g.) and log their values. (c) Add a read-only sampling profiler to the proxy: a helper thread suspends the render-owner thread every ~1 ms for a bounded window, records RIP and a short unwind as executable RVAs, and writes a histogram (top functions, share of samples in waits/sleeps vs work). Deliver a ranked table and state what is CPU work, what is waiting.
2. **N2 — act on N1.** DONE 01:48, see update above and E018 (timer 1 ms: 167 fps stereo). If a cap or wait dominates: find and test the controlling variable reversibly. If the scene is traversed/submitted twice: evaluate, with evidence, the alternatives (engine options that reduce per-eye CPU work, sharing once-per-frame work between eyes, lower-cost stereo modes the engine offers) and measure each. One change per run.
3. **N3 — production hook path for the decal repair** DONE 02:15, see update above and E019. (D013): hook only CopyResource and the draw entry needed for the restore, no census; measure its cost against the hook-free baseline.
4. **N4 — write the recommendation** DONE 05:55, see update above and `docs/ROUTE_TO_90FPS.md`: best route to 90 FPS with measured numbers, what was tried, what remains unproven, and what needs the user and the headset.

### Update 01:10 — decal repair confirmed in game (E016); supersedes "PENDING" below

- `xr-decal-fix1/` PID 63392: repair armed, 956 frames repaired, marking in both eye sources in a same-frame capture, decal pass issued in both eye renders. Install restored, lease released. User's headset impression of this run not yet recorded — ask.
- Next: (1) lighter hook path for the repair (no census); (2) look for other per-frame lists consumed by the first eye (second-eye road looked darker in E014); (3) then camera/view ownership for head tracking, per the earlier plan. Nothing committed.

### Update 01:05 — cause found (E015), repair written (D013), in-game test of the repair PENDING

- Cause (L3, live code): decal function exe+0x107AF90 zeroes its list count at 0x107B0DB after the first eye; the second eye returns early on count 0. Details and RVAs in ENGINE_NOTES E015.
- Repair: `StereoDecalFix=1`, enabled by `tools/run-trace.ps1 ... -TraceScene -DecalFix`. Data-only, byte-verified, opt-in. Built, ctest 4/4, never run in the game.
- Launch of `xr-decal-fix1` was refused by our own guard: Pre-Sequel session holds the lab (`presequel-main253-runtime-20261119`). Do not touch its lease or game. No evidence folder `xr-decal-fix1` exists, so the name is free.
- Next: when the lab is free and the user is at the controls: `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName xr-decal-fix1 -LowestGraphics -HighResolutionTimer -DescribeTargets -CaptureEyes -TraceScene -DecalFix`. User walks to the SLOW marking, checks both eyes in the headset, presses F9. Accept only if: `decalfix: code verified, armed`, `framesRepaired` grows, right-eye source capture shows the marking, `python tools/trace_eye_diff.py` shows the decal groups in both eyes, and no duplicated decals/flicker reported.
- New diagnostics: `TraceStacks=1` (caller chains per traced group), `-DumpFunctions "RVA ..."` (menu-only run saving live function bytes; local artifacts only). Physical F9 by the user works.

### Update 00:55 — `xr-stop-trace4` (PID 7904): accepted scene trace, stage of the loss identified (E014)

- Result (L3): only the first eye render has `CopyResource r0→r7` plus groups 207–216 (10 groups, 11 draws, shaders …2EFB3DF8/…400FE238) writing the four G-buffer targets. The second eye has neither. G-buffer colour and normals contain the marking for eye 1 (slot 0, left) and not for eye 2. See ENGINE_NOTES E014, DECISIONS D012, `test-output/matrix/xr-stop-trace4/gbuffer-eye-compare.png`.
- Not known: the engine function/list behind those groups, or why the second eye lacks them. No patch written.
- Scene trace is now triggered by **F9 in the game** (`TraceOnF9=1`, set by `-TraceScene`; `TraceAfterSeconds=0`), deadline 600 s. In this run the user wrote "widze" instead; the game owned the foreground, so one guarded synthetic F9 was sent from the agent shell. The key path worked; a physical key press by the person is untested.
- Runner changes exercised in this run: owned-PID archival, foreground holder named (`explorer`), refused resume left to the person. Exit 0, restore verified, lease released.
- New tool: `python tools/trace_eye_diff.py RUN_DIR [SRC,DST]`.
- Next (D012): read-only, find what issues the decal groups — on the first draw with that pixel shader bound, record the return-address chain in both eye renders; check KCD1VR / Crysis VR for the method they use; then choose a fix. Shader pointers differ per process, so identify the shader by position (first group after the r0 copy that follows the main G-buffer fill).
- Build is proxy 0.0.10 with `TraceOnF9`; ctest 4/4. Nothing committed.

### Update 00:45 — user resumed work; `xr-stop-trace3` (PID 31896) has NO scene trace

- User said "kontynuuj" and attended the run. The stop instruction above is superseded.
- Second independent reproduction (L3, new process): `test-output/matrix/xr-stop-trace3/eyes-31896-516426687-{left,right}.bmp` (00:37:07) show the road marking in the left native source only. The marking reads **SLOW**, not STOP; earlier notes call it STOP.
- Scene trace did not run. Scene was live from 00:36:26; pause at 00:36:50 (pause menu visible in the 00:36:52 capture), then focus flapping at 00:37:14–16. The runner's resume hit the foreground guard and aborted about 40 s before the 180 s trace point. Which window took the foreground is unknown. Only the menu trace (event 1) exists. Restore verified, lease released.
- Runner fixes, parse-checked only, not yet exercised in game: exact owned PID kept for close/archival (archival of 37 BMPs after the abort already worked this way); a foreground-guard failure names the holding process; with `-TraceScene` a refused resume is logged and left to the person at the controls instead of aborting.
- Superseded by the 00:55 update above.

### Goal and latest user observations

- Target explicitly confirmed: PSVR2 through SteamVR, approximately5120 horizontal pixels combined (2560 per eye),90 real scene frames/s. Full VR with head tracking is the desired destination; current transport is only a diagnostic stereo screen.
- Native low-quality outdoor stereo works. User confirmed beautiful stereo, then said no VR in goggles. We added GPU-only OpenXR screen transport.
- Latest physical feedback: image is visible **in cinema form**, with depth. User then reported the STOP road marking only in the left eye.
- **Reproduced and diagnosed the STOP loss before OpenXR:** multiple same-frame source captures show STOP in left native texture and absent in right. See `test-output/matrix/xr-eyes-stop/stop-confirmed.png` (left source on left, right on right), and raw triplets below. This rules out the transport as the point where this particular text first disappears. The responsible native rendering pass is NOT identified yet; a decal-pass issue is a hypothesis, not a proven function/patch.
- Do not hide this by duplicating the left eye. Do not describe head-locked quad screens as full VR.

### Clean stopped state — verified at 00:31

- No Rapture process, no background test runner remaining. Unified exec sessions71600,28226,33991,43656 all finished.
- Last candidate `xr-stop-trace2`, PID44224, was interrupted during startup on user's STOP. Runner reports `Game window missing`, then restored profile/install and released lease. No scene trace accepted.
- `python C:\Users\Trilex\vr-test-coordination\20261110\lab-lock.py status`: lease=null, reserved=false, live_games=[] at00:31. Recheck before future runs; never interfere with Pre-Sequel's lease/process.
- `tools/deploy.ps1 status`: game running False, receipt open False; dinput8.dll/RaptureVR.ini/RaptureVR.log/openxr_loader.dll absent from game Bin64.
- Restore verified3 original hashes and4 added files absent. Profile SHA256 equals last archived original: `18781CF45BDA4C95A6E999D46802982E0F87DB5AF6C5A5C9F30A65BD82EF87A1`.
- Installed originals: exe SHA256 `4B9E527DEA516E33C1C3C5EA10B99C3482B1B8BE20670F7F908C23C7FE4C1FEF`; autoexec `FD53845DD9DFF3E79D4AE14FFAEE4B19280218CAB45E916D2961633C7AC21A1F`; system.cfg `4E3E695A78A5187E0AD085CCB9B13C270E1D2629FB92B8A7776DF55F8C3BE9DC`.

### New source and transport behavior

- `src/xr_screen.{h,cpp}` compiled only with optional `RAPTURE_XR_TOOLS=ON`. Runtime opt-in `XrStereoScreen=1`, profile `config/RaptureVR.xr-screen.ini`.
- App-local loader loaded by absolute executable-parent path. Instance/session on game's existing D3D11 device; compares runtime-required adapter LUID/feature level; VIEW reference space, two acquired/waited/released sRGB swapchains; GPU-only CopyStereoPair of actual final-compositor PSslot0/1 textures; left/right visibility quad layers. Native compositor shader learned from backbuffer+distinct full-size RGBA8 inputs. Invalid sources submit zero layers rather than a stale picture.
- **Head-locked stereo SCREEN only. No xrLocateViews camera integration, projection-layer view rendering, 6DoF, controller input or game-camera tracking.** Approximately52-degree screen vertical FOV. Changing layer type alone would not solve camera/FOV/tracking.
- Runtime accepts request90Hz, session reaches VISIBLE/FOCUSED and submits images. Native scene submissions around32–39/s; menu89.9/s is not90 scene FPS. Removing goggles makes shouldRender false while desktop continues.
- `src/gpu_eye_copy.*` validates both sides before copying, matching device/layout/format family, no aliases; no readbacks/waits/state changes. WARP smoke covers actual pixels including UNORM→sRGB, refusal/no partial pair and unchanged RTV. No actual GPU-time benchmark yet.
- Initial5K trial (`xr-screen-5k/`) started2560x2610 eyes, then game/window resized both to1920x1080. Old transport stopped on resize before visibility. Current code rebuilds both swapchains outside the active frame, retaining session; this resize recovery is not independently accepted in goggles. Actual sustained5K is unresolved.
- `gfx::CaptureStereoPair` (gfx_probe.h/cpp): explicit synchronous same-frame left/right/backbuffer capture on Present owner. Filenames PID/tick/role, max12 triplets, interval configurable5–60 seconds. `XrCaptureEverySeconds=0` default OFF; `-CaptureEyes` sets15. These readbacks invalidate performance comparison.
- XR reports now include endTick for validation. Runtime cleanup happens on Present owner on failure, never DllMain; state is process-lifetime allocation to avoid loader-lock teardown. Production lifecycle is still diagnostic quality.

### Evidence and run outcomes

1. `perf-timing-1080/`: Present-only provisional unpaused32-ish FPS, render-owner CPU about30.7ms/frame, real Present about0.09ms. No complete stable benchmark due focus pauses; manually stopped/clean restored. Not GPU busy evidence.
2. `xr-screen-5k/`: failed resize experiment above; clean restored. No5K acceptance.
3. `xr-screen-hd/` PID16048: actual1920x1080 per eye; positive XR scene submission windows about32–39/s and user cinema/depth feedback. Runner recorded a45-second game timing window, about35.5 Presents/s,26.9ms render-thread CPU/frame,0.10ms inside Present. BUT that window overlaps XR SYNCHRONIZED/zero submitted images, so it is not a headset-performance pass. Old runner's completion criterion was insufficient; fixed below.
4. **`xr-eyes-stop/` PID59440:** accepted diagnostic source evidence, NOT an accepted performance run.12 triplets =36 raw BMPs, plus pair-preview.png and stop-confirmed.png. Typical clear road frame `eyes-59440-515796515-{left,right,desktop}.bmp`; final frame `eyes-59440-515841546-{left,right,desktop}.bmp`. STOP exists only in left source in consecutive frames. Left/right native pointers in this process0x32eccf60/0x32ecf8a0. User explicitly positioned view on STOP. Closed owned game normally after sufficient diagnostics; runner exited1 (`Game exited before trace completion`) and restored/released. Triplets manually copied into this evidence folder because runner archive bug below.
5. `xr-stop-trace/` PID28788: attempted full scene dependency trace, but duplicate INI keys kept GfxProbe/GfxCensus OFF. Manually closed and restored; not a valid trace. Fixed script then retried.
6. `xr-stop-trace2/` PID44224: fixed profile has single effective GfxProbe=1/GfxCensus=1 and15-second eye capture setting; log confirms census shadow table installed. User STOP came before menu/scene trace, so no scene evidence. Clean restored/released. Do not present either interrupted trace as a pass.

### Runner, timing and known issues

- `tools/run-trace.ps1` supports Name trace-stereo/trace-mono/perf-stereo/xr-screen, safe EvidenceName, LowestGraphics, HighResolutionTimer, DescribeTargets, InProcessTiming, InventoryXR, Windowed, RenderWidth/Height, **CaptureEyes, TraceScene**.
- `-TraceScene` currently only valid with Name xr-screen: turns off performance-run completion, enables census+menu trace15sec and scene trace180sec,128 snapshots. Validates event2 draw/group counts and unpaused state. Never use its stalls for FPS claims.
- Fixed duplicate INI override bug: `Set-ProbeSetting` removes prior occurrences then writes one effective value in staged profile; CaptureEyes/TraceScene/DescribeTargets/InProcessTiming all use it. Fixed profile confirmed in xr-stop-trace2/profile.ini, runtime census installation confirmed. Full scene run after fix not completed.
- XR performance success now requires >=2 full in-window XR reports with positive submissions and zero skips. Previously a desktop-only timing window incorrectly counted as success. New gate not yet exercised to completion.
- **Remaining runner bug:** finally reacquires `$process=Get-Process Rapture_Release`; if owned game already exited, `$process` becomes null and capture archival skips files. Fix by retaining exact owned PID separately for archival/cleanup; avoid closing other processes by name. For xr-eyes-stop,36 files have already been copied manually into evidence folder; originals also remain in `%LOCALAPPDATA%\RaptureVR\captures`.
- Guarded Enter/focus automation is still imperfect. Focus changes pause game (`e_Render=0`), invalidating windows. Bounded AttachThreadInput focus with exact foreground guard exists. `DisableFocusPause=1` attempts to locate g_pauseOnLostFocus, but current validation fails and makes NO write. Don't guess its ABI or claim it works. Do not manipulate another session's windows.
- PresentMon/FrameView tools exit1 without CSV/stdout/stderr; current shell not elevated, cause not proved. Do not keep retrying or request UAC automatically. Present-only timing fallback is built; not GPU busy evidence. `sys_highrestimer=1` is a reversible tested configuration route but its performance benefit remains unproved.
- Read live probe log ONLY using FileStream with FileShare.ReadWrite|Delete; direct Get-Content/rg can cause append-open contention and missing records. Archived logs can be read normally.

### Build/test state and next work after explicit resume

- Build cache has RAPTURE_XR_TOOLS=ON with SDK root `C:/Users/Trilex/openxr-sdk` (official1.1.63 headers/loader). Build: `cmake --build build --config Release`. Optional SDK discovery is configurable, not hardcoded into repo.
- Last Release build passed; ctest4/4 and Python comparison4/4 passed after capture code change. Later changes are runner/config/docs and CMake option description; no game test after user's stop. Last build remains proxy0.0.10; per-run build-sha256.json distinguishes variants. No commits.
- Once user resumes: read this checkpoint, verify lock/process/deploy cleanliness, inspect source/diff and runner archival bug, then run a fresh evidence name under own lease:
  `powershell -NoProfile -ExecutionPolicy Bypass -File tools/run-trace.ps1 -Name xr-screen -EvidenceName xr-stop-trace3 -LowestGraphics -HighResolutionTimer -DescribeTargets -CaptureEyes -TraceScene`
- Keep STOP view stationary/unpaused around the180-second trace point. Scene must have enough draws; a paused/loading trace must fail. Existing copy-boundary snapshots include working scene-sized targets before each native eye copy. Analyse with `tools/trace_report.py <folder>` and `tools/trace_boundary_report.py <folder>`; compare diffuse/normal/lighting images at left/right copy boundaries and pass counts/shader identities to find the first stage missing the marking. No proven decal-pass or engine-function identity yet; do not blindly patch based on other CryEngine builds.
- After binocular content is correct, identify actual camera/view/projection ownership for head tracking and runtime FOV; then solve sustained2560-wide per-eye render size and profile CPU/GPU for11.11ms/frame. Current32–39 scene submissions are far from native90. Do not claim5K90/full VR from runtime90Hz.
- Detailed history: ENGINE_NOTES E010–E013, DECISIONS D009–D011, PHASE_PLAN, TRACE_GUIDE. E011 proves true native eye ownership via metadata chains; E012 proves low-quality native outdoor parallax. Quality setting responsible remains unisolated.

---

# Historical checkpoints — superseded where they conflict with the state above

User asked for a plan comparable to Tiny Tina/Borderlands, inspection of other local project skills, and staged implementation. See docs/PHASE_PLAN.md for scope, gates and next work.

Completed: local reference/skill discovery (Tiny Tina, Darkness II, Singularity, PreSequel), upstream KCD1VR MIT reference pinned, read-only installed executable census, independently written x64 DirectInput forwarding proxy, CMake build and native forwarding smoke test. Release and Debug checks passed; executable/config fingerprints unchanged; no game deployment or launch performed.

Current stage: 0 partial. Runtime entry, visual stock/candidate comparison and verified rollback are still pending. The diagnostic module is NOT a VR implementation. `SafeMode=0` enables nothing in version 0.0.1.

Next: implement guarded deployment receipt/restoration, establish flat baseline via Steam, verify candidate loading and menu/scene input, restore originals. Then isolated startup-only stereo A/B using embedded CVar help. Native stereo strings exist, but registration/live rendering and exact engine revision remain unproven. Keep all runtime artifacts and game content outside commits.

Reference checkout ignored at references/KCD1VR, commit 7b68875af196b1452d1190c3c0d93a4a72fe834f. Read-only census report ignored at test-output/recon.json. Never transplant KCD camera offsets. Headset/controller/connection remain unknown; batch those questions at the physical acceptance gate.

## Update — 2026-11-19, first in-game run

Project goal is fixed in CLAUDE.md: native VR mod, done only when playable start to finish in a physical headset.

Stage 0 entry is proven in the real game: app-local `Bin64\dinput8.dll` loads, `DirectInput8Create` is reached, `RaptureVR.log` names `Rapture_Release.exe`, `d3d11.dll` and `dxgi.dll` as loaded. Stock and candidate both start and close cleanly; install was restored and hashes match. Evidence in ignored `test-output/stage0/`, write-up in `docs/playtests/PLAYTEST-0.md`.

Not done: nobody pressed a key in the game. Menu input and scene load with the proxy remain unverified. Deploy/restore was done by hand with checks, not yet by a committed script.

New facts: engine version 3.6.17.3222 (from `Game.log`), DX11 live, PSVR2 audio device present with SteamVR running. The game window was not on the primary display during the run, so a full-screen grab shows the desktop, not the game — capture the game window or its display specifically.

Next: input check (person or desktop control), then Phase 1 stereo A/B via `config/stereo-probe.cfg`.

## Update — 2026-11-19, input run

Keyboard and mouse verified in game with the proxy present (menu, scene load, walking, mouse look, pause, normal exit); install restored, hashes match. The "Not done" list above is superseded except for the deploy/restore script. Gamepad untested.

Practical notes for the next in-game run: grant desktop control to `Rapture_Release.exe` (the display name is not resolvable); the game starts in exclusive fullscreen, press Alt+Enter to get a capturable window; expect a few dark captures after each focus change. User profile and `game.cfg` live in `%USERPROFILE%\Saved Games\Rapture` — relevant for Phase 1, because CVars in `game.cfg` are regenerated by the game.

Next: Phase 1 stereo A/B. Write the deploy/restore script first so the config change for the stereo probe is restored by the same mechanism as the DLL.

## Update — 2026-11-19, Phase 1 first experiments

Proxy is 0.0.3: read-only CVar census plus one opt-in experiment (`SafeMode=0`, `StereoWriteMode`, `StereoWriteOutput`) that writes the engine's own stereo variables in process memory. Profiles: `config/RaptureVR.ini` (safe), `config/RaptureVR.stereo-write.ini` (experiment). Deploy with `tools/deploy.ps1 deploy -Proxy [-Ini ...] [-SystemCfgAppend ...]`, undo with `restore`.

Result: engine stereo exists and switches on (side-by-side menu), but after a level load the image stays on the loading card. Details, RVAs and next tests in `docs/ENGINE_NOTES.md`. Game code on disk is encrypted — analyse only in the live process.

In a stereo run the pause menu cannot be seen, so the game was closed with a window close request rather than through the menu. Install restored and verified after every run; no save was created.

## Update — 2026-11-19 20:45, hotkey build blocked by a parallel Steam launch

Proxy 0.0.4 adds `StereoHotkeys` (F6 toggle, F7 cycle output, F8 cycle mode; profile `config/RaptureVR.stereo-keys.ini`) so stereo can be switched on while a scene is visible. Built and smoke-tested offline only; **never loaded in the game**.

Two launch attempts did not start the game at all: Steam stayed on its "Uruchamianie" dialog with `LaunchApp waiting for user response to ShowInterstitials`, `Game.log` was not rewritten and no `RaptureVR.log` appeared, so the proxy was never reached. At the same time another process was launching Steam app 261640 with VR arguments (20:42 and 20:45). Treat this as Steam/SteamVR being shared with another test session, not as a proxy fault — but that is an inference; a clean relaunch is the check. Install was restored and verified.

Do not run in-game tests while another VR mod session is using Steam.

## Update — 2026-11-19 21:00, evidence method changed

E006 ran in a coordinated slot. Result is inconclusive because desktop screenshots of this game return stale or black frames; see `docs/ENGINE_NOTES.md` E006. Proxy 0.0.5 replaces them with in-process evidence: Present counter and F9 capture of the back buffer (`GfxProbe=1`, in `config/RaptureVR.stereo-keys.ini`), analysed with `tools/stereo_compare.py`. Offline tests pass (2/2); not yet run in the game.

Next in-game run, about 6 minutes, no Alt+Enter: deploy with the stereo-keys profile, START, wait ~100 s, hold F9 (mono reference), hold F6, wait 5 s, hold F9, hold F6, hold F9, close with a window close request, restore. Synthetic key taps shorter than ~30 ms are missed by the key thread: hold keys for 0.4 s. Then read the `keys:` and `gfx:` lines and run the compare tool on the captures.

Shared machine protocol agreed with the Pre-Sequel session: `lab-lock.py status` → `acquire --owner rapturevr-...` → run → `release --owner ... --token ...`; never take over a lease; slots up to ~15 min. Its `live_games()` does not know Rapture or Pre-Sequel, so also check the process list.

## Update — 2026-11-19 21:30, E007

In-process captures ran in two coordinated slots. Outcome in `docs/ENGINE_NOTES.md` E007: side-by-side works for menu/loading card only; in a level the back buffer gets no scene image with stereo on; runtime toggles during a level are ignored. Phase 1 gate open. Captures and logs are in ignored `test-output/stage1/`.

Working recipe for an in-game run (about 4 minutes): `lab-lock.py acquire`, `deploy.ps1 deploy -Proxy -Ini <profile>`, open `steam://open/main` then `steam://rungameid/417880` (launch hangs on an interstitial when Steam's main window is hidden), focus the game through desktop control, hold keys 0.4 s, close with a window close request, `deploy.ps1 restore`, `lab-lock.py release`.

## Update — 2026-11-19 21:55, E008

Proxy 0.0.6 (timed captures, optional device write). `tools/deploy.ps1` can place a `user.cfg` (`-UserCfg`). Matrix and `user.cfg` results in ENGINE_NOTES E008: no config file reaches the stereo CVars in this build, and late writes never give a scene. Next step is an early in-process write before renderer start. Run helpers used for the matrix live in ignored `test-output/matrix/` (start.ps1 / finish.ps1); wait ~9 s after focusing the game before sending Enter.

## Update — 2026-11-19 22:20, E009

Proxy 0.0.7: `StereoEarlyWrite=1` (profile `config/RaptureVR.stereo-early.ini`) puts device/mode/output in place during CVar registration via one-shot hardware write watchpoints armed from a thread created in `DllMain` (`src/early_write.*`, offline test `early_write`, 3/3 tests pass). In game (L3) it worked as designed: armed +469 ms, registration at +1391 ms, census at input init device=1 mode=1 output=4.

Result: **hypothesis refuted.** The level still presents a byte-identical stale loading card or black at about 32 presents/s; no capture has two different eye views. Details in `docs/ENGINE_NOTES.md` E009; options and recommended next step (read-only per-frame draw/render-target census in a stereo level) in `docs/DECISIONS.md` D008. Phase 1 gate stays open. Captures and logs in ignored `test-output/matrix/early/`.

Run notes: the desktop-control approval dialog's Enter can reach the game and trigger START — request access before launching next time. Install restored and verified, lock released.

## Update — 2026-11-19 22:30, E010 census built, NOT yet run in game

Proxy 0.0.8 (uncommitted working tree at the time of writing): `GfxCensus=1` adds a read-only per-frame census of draw calls and render targets (`src/gfx_probe.*`), profiles `config/RaptureVR.census-stereo.ini` (E009 early write + census) and `config/RaptureVR.census-mono.ini` (control). Offline only (L1): `ctest` 3/3 pass; the host test checks exact counts for every hooked call, 50 further frames, and two target captures.

Finding (L1, this OS build): a D3D11 context keeps its function table inside the object and the runtime rewrites Draw/Copy/Clear/Resolve entries while running, so patching vtable slots silently loses calls. The census therefore switches the context's vtable pointer to a shadow table (counting hooks plus `jmp [rcx+offset]` thunks). Draws recorded on deferred contexts are not counted; `execLists>0` in a census line marks that undercount.

Not done: no game run (stereo level, mono level, stereo menu), no E010 entry in ENGINE_NOTES, PHASE_PLAN/DECISIONS unchanged, `tools/stereo_compare.py` has no two-file mode yet, nothing committed. Next: run `test-output/matrix/census-run.ps1 -Name census-stereo` then `-Name census-mono` under the lab lock (the script sends Enter itself via `keybd_event`; untested — fall back to desktop control, which can only be requested while the game runs), read the `census:` lines, write E010.

## Update — 2026-11-19 23:00, E010 run in game; supersedes the pending list above

Release 0.0.8 rebuilt and `ctest` passed 3/3. L3 stereo menu + stereo level + mono control completed under owner `rapturevr-e010`. Both deployments restored and verified (three original hashes match, three added files absent), game closed normally by window-close request, no receipt open, lab reservation released. No headset test and nothing committed.

Result: **scene work occurs in stereo; an eye pair is not proven.** Representative captured frames: stereo Present 205422 = 5082 draws, 635 target binds, 39 targets; mono Present 219186 = 2496 draws, 116 binds, 60 targets. Both report execLists=0, hookLost=0, dropped=0. Stereo busy targets contain scene geometry buffers and a stale side-by-side illustration, while the presented scene remains black/stale. Mono presents the outdoor road/gate correctly. MRT counts cannot identify eyes. Automatic startup camera timing differs, so raw counts are not a matched-view performance measurement. Full evidence/interpretation: ENGINE_NOTES E010; next decision D009; PHASE_PLAN status updated.

Evidence: ignored `test-output/matrix/census-stereo/` (23 BMPs, logs, backbuffer-analysis.txt, compact target previews) and `census-mono/` (12 BMPs, logs, previews). Stereo final scene samples are after MMRM and e_Render=1 at 22:55:43; mono after e_Render=1 at 22:58:47. Ignore the low-draw loading/paused samples. `tools/stereo_compare.py --pair LEFT.bmp RIGHT.bmp` now compares full targets, requires equal dimensions, and refuses a stereo verdict for flat views; 4 Python regression checks pass (`python tests/test_stereo_compare.py`). It remains a luminance/shift heuristic, not semantic eye identification.

Run harness caveat: the fullscreen window minimized during initial desktop control. User explicitly granted about five minutes of game control. Locally amended ignored census-run.ps1 with `-SkipStart`, ShowWindow restore and a foreground guard before Enter. Mono needed a separate guarded resume after MMRM; the existing loading/paused automation remains imperfect. First direct `start.ps1` attempt lacked its staged INI and failed before deploy; copying the profile resolved it. Do not reuse the script as a proven unattended runner without its focus/resume handling being hardened. No desktop automation helper was left running.

Next: read-only tracing/capture of the final scene-to-stereo composition targets at the write boundary, including lightly drawn full-size targets, before they are reused. Identify equal-semantic same-frame views and show depth-dependent parallax before OpenXR eye transport; do not mistake normals/material buffers for eyes. Windowed/per-eye size alternatives from D008 remain untested.

## Update — 2026-11-19 23:45, E011/E012 and confirmed 5K/90 target

E011 identifies actual `$StereoL`/`$StereoR` through read-only owner/name/device/native-pointer chains and captures the same-frame two-copy/final-compositor graph. Evidence in `test-output/matrix/trace-stereo2/` (complete graph), `trace-stereo3/` (copy-boundary pixels and VS constant-buffer readbacks, partial log). Engine notes contain exact identities and limitations. Higher-quality runs write the compositor result to an intermediate resource and show no measurable useful eye disparity.

**E012 succeeds in visible native scene stereo:** `trace-stereo-low/`, all existing quality groups 1, AA 0, anisotropy 1, 1920x1080, same early stereo1/1/4. Back-buffer captures 006–010 show live scene SBS; shifts vary -20/-16 pixels with scene regions, positive comparison in `stereo-analysis.txt`. User independently confirmed beautiful stereo. The individual responsible quality setting is not isolated. Timed scene trace hit pause (3 draws), so it is invalid despite the previous runner reporting success. Runner now checks actual traced frame counts; parser flags missing-BEGIN/incomplete logs. Other positive captures remain valid. Low scene counters about32/s for long windows, later39–41/s; diagnostic overhead and differing scenes prevent a clean performance comparison.

User now explicitly requests PSVR2 + SteamVR, approximately5120 combined horizontal pixels across both eyes, **90 real rendered FPS**. This is the active next scope. No OpenXR session/transport/head tracking or headset acceptance yet; do not call current desktop output 5K90 VR. RTX5070 observed. Active OpenXR registry points to SteamVR; runtime was not running at inventory time.

Tools built: optional `xr_inventory` (CMake `-DRAPTURE_XR_TOOLS=ON -DOPENXR_SDK=<SDK root>`); queries runtime/HMD, view recommendations, required D3D11 LUID and suggested2560-wide per-eye size, no session/rendering. Not run yet because lab is held by Pre-Sequel. `config/RaptureVR.perf-stereo.ini` keeps native stereo but disables all DXGI/D3D census/captures. `run-trace.ps1 -Name perf-stereo -LowestGraphics` runs exact-PID PresentMon45s after30s stable unpaused scene, invalidates captures on pause, archives CSV; profile restored and hash-verified. Optional `-RenderWidth/-RenderHeight` changes game dimensions reversibly, but actual native-eye dimensions still need verification before calling it5K.

First no-probe performance attempt `perf-low-1080/` failed before START because game did not own foreground; exact profile/installation restored and verified, lease released. Added bounded focus attempts with temporary AttachThreadInput and final exact-window guard. Retry refused because Pre-Sequel acquired lease `presequel-main250-runtime-20261119` at23:43:37 and game is running. **Do not take its lease, close its game or start SteamVR while it tests.** Wait/use offline work. Our game closed, no receipt or proxy left installed; game.cfg SHA256 equals `trace-stereo-low/game.cfg.original`.

Release build and native tests3/3, Python comparison4/4, whitespace checks pass. All work uncommitted, includes prior-session edits. Next: when lab is free, no-probe baseline PresentMon run, inspect CPU/GPU/display/pacing metrics, then appropriate5K render-size trial. Run `xr_inventory` under our own lab lease to obtain actual PSVR2 dimensions and adapter. GPU-only same-device eye transport is required; CPU readbacks stay diagnostics only. Official D3D11 OpenXR graphics-requirements specification checked; no global runtime settings changed.

### Update 23:59 — performance tooling and current wait

`perf-low-1080b/` reached a stable scene with all D3D hooks/captures off. PresentMon exited1 immediately without CSV/stdout/stderr; current process is not elevated. No performance result obtained. Both installed NVIDIA FrameView/SDK PresentMon binaries also exited1 in exact-PID selfchecks; do not keep retrying ETW or request elevation automatically. Installation/profile restored and lease released again. Before these tests, the new bounded AttachThreadInput focus handling did successfully reach the scene; guarded resume can still require a second attempt.

Added `-InProcessTiming`: Present-only QPC intervals, p95/p99, actual Present-call duration/results, per-render-thread and all-process CPU deltas. No draw hooks or readbacks; `GfxTimingEverySeconds=10`. Sparse `-DescribeTargets` logs current backbuffer/PS slots0/1 descriptors, sync interval and flags every10s with no key thread. Timing resets on swapchain/thread identity changes. `tools/timing_report.py` accepts only complete windows inside the runner's recorded stable interval, rejects non-S_OK/unretained samples. CPU deltas are not GPU busy measurements.

`run-trace.ps1 -Name perf-stereo -LowestGraphics -InProcessTiming -DescribeTargets` is next baseline. `-HighResolutionTimer` reversibly appends the shipped engine option `sys_highrestimer=1`; current stock setting0 and about32FPS suggest a pacing hypothesis, **not a demonstrated fix**. `-InventoryXR` optionally runs the built hardware query under our lease before game launch, with30s process timeout. `-RenderWidth/-RenderHeight` supported; actual eye sizes must be described. Runner invalidates even intervening pause transitions and requires30s stable then45s measurement.

L1 foundation `src/gpu_eye_copy.*`: two current native eyes copied directly on GPU after validating both destinations, device, format/layout and aliasing; no state change/readback/wait/resample, not yet linked into proxy/OpenXR. New WARP smoke test verifies pixels, no partial pair on invalid right target, unchanged bound RTV, foreign-device refusal. Native tests now4/4; Python4/4. Optional xr_inventory builds with local OpenXR1.1.63 headers/loader, still not run. Game's own config archive shows quality changes include shader quality, renderer quality, SSAO and AA; no single stereo-enabling option isolated. Original archives unchanged, no extracted game files committed.

Current own background command: unified exec session90690 runs ignored `test-output/matrix/wait-perf.ps1` (15-minute lab wait), then launches `perf-timing-1080` with `-InProcessTiming -DescribeTargets` once both lease and game processes are free. Its already-loaded wrapper predates addition of `-InventoryXR`, so inventory may not be requested on this queued baseline. Monitor session90690 rather than launching a duplicate. At23:58:54 lease belongs to `presequel-main251-runtime-20261119`, acquired23:56:05. Do not touch their process/lease. Our install is clean while waiting. After baseline, analyse timing, then timer A/B and actual5K eye-size trial; query PSVR2 under our lease. No5K90/headset result exists yet.
