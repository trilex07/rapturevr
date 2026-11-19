# Engine findings — 2026-11-19

Source: `tools/recon.py`, actual installed executable, hash in TARGET_PROFILE.md. Addresses below are **file offsets**, not runtime hook addresses.

| Evidence | File offset | Interpretation |
|---|---|---|
| `r_StereoDevice` | `0x1a67ed0` | Help says startup-only; 1 = frame-compatible formats |
| `r_StereoMode` | `0x1a67f40` | Help says 1 = Dual rendering; 2 = Post Stereo |
| `r_StereoOutput` | `0x1a68070` | Help says 4 = Side by Side; 7 = VR Headset (Oculus Rift) |
| `$StereoL` / `$StereoR` | `0x1a50488` / `0x1a50498` | Candidate separate eye resource labels |
| `r_StereoEyeDist` | `0x1bc8588` | Eye-distance name present; runtime units/behavior unproven |
| DINPUT8 import | PE import directory | Only DirectInput8Create statically imported from this DLL |

These are strong discovery leads, not proof of live CVar registration, two geometry passes, compatible shader permutations, native Oculus support or headset-ready stereo. Registration xrefs and observed rendered output are the next evidence.

Game configuration already contains `cl_fov=52` with a shipped warning about scene construction. Do not blindly widen it or copy another game's scale. No camera offsets or signatures are established yet.

## Experiments
E001: diagnostic proxy builds, five export lookups and native DirectInput create/release passed in a separate host. Does not establish in-game loading or stability.
E002: stereo startup profile prepared only. Not deployed or runtime-tested.

## Findings — 2026-11-19, live process

**The on-disk code is encrypted.** `.text` has entropy 8.00 and the entry point is in a `.bind` section (store wrapper). Offline xref/disassembly of the file is impossible; a first offline xref scan returned zero hits even for `cl_fov`. All code analysis must run in the live process (the proxy does this read-only) and no decrypted image is written to disk.

**Stereo CVars are registered and consumed.** Census from the proxy (`CvarCensus=1`), RVAs for the build in TARGET_PROFILE.md:

| Name | Registration xref | Backing variable (.data RVA) | Live value, no stereo config |
|---|---|---|---|
| `r_StereoDevice` | `0x117ab9f` | `0x1f19e58` | 100 |
| `r_StereoMode` | `0x117abe7` | `0x1f19e5c` | 0 |
| `r_StereoOutput` | `0x117ac2c` | `0x1f19e60` | 0 |
| `r_StereoFlipEyes` | `0x117ac71` | `0x1f19e64` | 0 |
| `r_StereoStrength` | `0x117acff` | `0x1f19b98` | 1.0 (float) |

The variable is taken from the RIP-relative LEA 7 bytes before the name LEA; the proxy re-derives it at runtime and refuses if it is not unique. Control: the same scan finds `cl_fov` and `r_Fullscreen` (4+ xrefs each). Further consumers: `r_StereoEyeDist` / `r_StereoScreenDist` / `r_StereoFlipEyes` cluster at `0x4c8916`–`0x4c9518` (likely the stereo renderer's parameter update), `r_StereoOutput` at `0x1441173`, `r_StereoMode` at `0x16e5ae0`, `g_stereoFrameworkEnable` at `0x1469b2a`, `sys_CurrentHMDType` at `0xf763d6` and `0x1115d50`–`0x1115e81`.

Device value 100 with mode 0 is read here as "default/auto device, stereo off"; that reading is an inference from the values, not from decoded code.

## Experiments (continued)
E003 — stereo CVars appended to `system.cfg` (`config/stereo-probe.cfg`): **no effect.** Image stayed mono in menu and in the first scene; with the same config the census still read device=100, mode=0, output=0. So the values never reached the variables. Why (whitelist, load order, or the file being ignored for these names) is not established.

E004 — census (above). Read-only.

E005 — in-memory write of `r_StereoMode=1`, `r_StereoOutput=4` at input initialization (`SafeMode=0`, `StereoWriteMode/Output`), device left at 100: **the renderer honours it for the front end, the 3D scene is unproven.**
- Main menu rendered as two side-by-side half-width copies. Counter-prediction (a stored but ignored value would leave a single image) did not happen.
- After START the level loaded (`Game.log` reaches the same `MMRM`/`e_Render = 1` lines as a mono run, no error lines), but the picture stayed on the side-by-side loading card for more than three minutes; Esc and Enter changed nothing visible. A mono run shows the intro about 30 s after START.
- Therefore: stereo composition is alive in this build; whether the scene is rendered twice with real parallax is **not** shown. Menu copies looked identical, which is expected for flat UI and proves nothing about depth.
- Not ruled out: scene targets not presented when stereo is switched on after renderer start; the loading overlay not being dismissed in stereo; missing stereo shader permutations (`r_ShadersAllowCompilation=0`); capture showing a stale frame.

Next discriminating tests, one change each: (1) write mode/output only after the first scene is visible in mono; (2) `r_StereoOutput` 0–7 and `r_StereoMode=2` (post stereo) for comparison; (3) find a way to apply the values before renderer start — `DirectInput8Create` is called after "Renderer initialization", so the current entry point is too late for the startup-only device variable.

E006 — live toggle with the scene visible (proxy 0.0.4, F6), 2026-11-19 20:48–20:56: **inconclusive, and it invalidates part of E005.**
- Desktop screenshots of this game are not trustworthy evidence. In fullscreen they returned a stale frame: the picture did not change after F6, after Esc, or after F6 again, yet `Game.log` shows the pause menu opening (`e_Render = 0`) and the proxy log shows every F6. After Alt+Enter the capture jumped to the live pause menu with the selection already moved.
- Consequence for E005: "stuck on the loading card" may have been the same stale capture. That observation is withdrawn as evidence about the renderer. What stands from E005: the menu was presented side by side after the startup write.
- With stereo on in a level and after an Alt+Enter mode switch, the window captured as pure black, and stayed black after stereo was switched off again. Whether that is what the game presented or another capture failure is unknown.
- Proxy log confirms the variables flip both ways on demand (mode 0↔1, output 0↔4, six events).

Method change: judge the image from inside the process. Proxy 0.0.5 adds `GfxProbe` — a Present counter and an F9 capture of the real back buffer to `%LOCALAPPDATA%\RaptureVR\captures` — and `tools/stereo_compare.py`, which reports per-band horizontal shift between the two halves and refuses to judge a flat frame. Both are checked offline (`gfx_probe` test; synthetic and flat frames). Not yet run in the game.

Side effect found and reverted: Alt+Enter left `r_fullscreen = 0` in the user's `game.cfg`; set back to 1. Avoid Alt+Enter in future runs — the in-process capture does not need a window.

E007 — in-process evidence (proxy 0.0.5, Present counter + F9 back-buffer capture), 2026-11-19 21:20–21:27. Two runs, fullscreen, no Alt+Enter. Back buffer 1920x1080, `DXGI_FORMAT_R8G8B8A8_UNORM`, 3 buffers, swap effect DISCARD, not windowed.

Run A — game started mono, stereo switched on in the level with F6:
| Capture | State | Back buffer |
|---|---|---|
| 1 | menu, mono | menu, full width |
| 2 | scene, mono | scene, full width |
| 3, 4 | scene, mode=1 output=4 for 6 s and 11 s | scene, full width, unchanged layout — `stereo_compare`: halves match at no shift, ordinary mono frame |
| 5 | scene, stereo off again | scene, full width |
Presents stayed at about 32 per second throughout (78 in 2.4 s, 206 in 6.5 s, 142 in 4.5 s). **Writing the variables while a level is running does not change what is presented.**

Run B — mode=1 output=4 written at input initialization:
| Capture | State | Back buffer |
|---|---|---|
| 1 | menu | side by side, halves identical at zero shift in every band |
| 2 | 40 s after START | loading card, side by side, halves identical |
| 3 | 100 s after START | entirely black (mean 0, spread 0) |
| 4 | 105 s | byte-identical to capture 2 |
| 5 | 6 s after F6 off | byte-identical to capture 2 |
Presents continued at about 32 per second (175 in 5.5 s). **With stereo active from startup the level presents stale buffer contents: the three swap-chain buffers hold the old loading card or black, and nothing new is drawn into them.** Switching stereo off did not bring the scene back within 6 s.

What this establishes:
- Engine stereo composes flat front-end content (menu, loading card) side by side when the variables are set before the front end starts. Both halves are identical, as expected for 2D UI.
- In a level, this build's stereo path delivers no scene image to the back buffer. The "stuck loading card" of E005 was real after all; the screenshots were merely an unreliable way to see it.
- The variables are not live switches: a change during a level is ignored, so the renderer latches stereo state somewhere earlier (which event is unknown).

What it does not establish: whether the engine renders the two eye views into its own targets and only the final copy to the back buffer is missing, or whether no scene is rendered at all. The probe sees only the back buffer. `Game.log` has no shader or stereo error lines in either run.

Open explanations, none tested: stereo shader permutations absent from the shipped cache (`r_ShadersAllowCompilation=0`); the frame-compatible output needing a device the auto value 100 does not select; a post-stereo-only build (`r_StereoMode=2` untested); other `r_StereoOutput` values untested.

Tool note: `tools/stereo_compare.py` first called mono frames "stereo" because it ranked shifts without checking the residual. It now requires the halves to actually match (residual ≤ 12) before judging; the mono verdicts above are from the corrected tool.

E008 — output/mode/device matrix and `user.cfg`, 2026-11-19 21:28–21:50 (proxy 0.0.6, automatic capture every 20 s):

| Run | Setting | Result |
|---|---|---|
| m1o6 | late write mode=1 output=6 (anaglyph) | Level loaded, about 32 presents/s, back buffer byte-identical stale loading card in 5 consecutive captures. Same failure as output 4. |
| m1o4d1 | late write mode=1 output=4 **and device=1** | Level loaded, about 32 presents/s, 4 consecutive byte-identical captures. Writing the device after renderer start changes nothing. |
| m2o4 | late write mode=2 output=4 | Menu side by side. **Invalid for the scene**: Enter was sent before the menu accepted input, the level never loaded. Not repeated. |
| usercfg | `user.cfg` in the game root with device=1, mode=1, output=4 (KCD1VR's method) | Census still read device=100, mode=0, output=0. **This build ignores `user.cfg` for these variables**, as it ignored `system.cfg` (E003). |

Conclusions:
- The scene failure does not depend on the output layout and is not fixed by a late device write. Everything so far is consistent with the stereo renderer needing its device chosen **before** renderer initialisation — which is exactly what the KCD1VR reference states for CryEngine ("r_StereoDevice ... read before the renderer starts", `references/KCD1VR/install.ps1`). That is the leading hypothesis, not a demonstrated cause.
- No config file route works in this build. The value must be put in place in-process before the renderer starts. `DirectInput8Create` is too late (it runs after "Renderer initialization"), and at DLL load time the game's code is still encrypted.

Next: get control between code decryption and renderer start — e.g. from the proxy's `DllMain`, start a thread or arm a one-shot trigger that waits until the registration site bytes are readable and the CVar has been registered, then writes device/mode/output before `Renderer initialization`. Evidence of success: census shows device=1 at input init, and a level capture shows two different halves.

Reference check done late: KCD1VR's stereo recipe (device=1 at startup, per-eye `r_Width`, backbuffer doubled, windowed) should have been read before E003–E007.

E009 — stereo values in place from CVar registration onward (proxy 0.0.7), 2026-11-19 22:04–22:10. **The "set the device before renderer start" hypothesis is refuted as a sufficient fix: same failure as E007/E008.**

Method (`StereoEarlyWrite=1`, profile `config/RaptureVR.stereo-early.ini`): `DllMain` only records the initial thread id and creates a thread. That thread polls the still-encrypted `.text` until the three registration sites are found unambiguously, then arms one-shot hardware write watchpoints (debug registers, 4-byte, write) on the three variables for the initial thread. When the engine's registration stores the default, the trap fires on the engine's own thread right after that store and the handler replaces the value — only if the stored value is the expected default (100 / 0 / 0). No code bytes are modified, nothing is written to disk. The only race is "arm before registration"; it is detectable because the variables sit in zero-initialised `.data` (file has no bytes for RVA `0x1f19e58`), so a non-zero device at arm time means the race was lost and nothing is armed.

Timing measured in the run (ms after the proxy's `DLL_PROCESS_ATTACH`):
| Event | Time |
|---|---|
| registration sites readable (code decrypted), 27 scans | +469 |
| watchpoints armed on initial thread | +469 |
| first write to device / mode / output (stored 100 / 0 / 0, all replaced) | +1391 |
All three traps report the same instruction, return RVA `0xf871b8` — a shared store inside the console's register routine, not the renderer; the writes happen on the initial thread. Margin about 0.9 s in this run; one run, so the margin is an observation, not a guarantee.

Values: census at input initialisation read **device=1, mode=1, output=4** (first half of the success criterion met). Because the replacement happens inside registration, no engine code can have read the registered default before it.

Image (automatic capture every 20 s, 16 captures, back buffer 1920x1080 format 28, 3 buffers):
| Captures | Game state (`Game.log`) | Back buffer |
|---|---|---|
| 1–4 | menu | side by side, byte-identical frames, halves identical at zero shift |
| 5 | level loading (`Loading level` 22:05:46) | loading card, side by side, halves identical |
| 6–9, 11–13 | loading, then level running (`e_Render = 1` from 22:06:58 to 22:08:47) | **byte-identical stale loading card** |
| 10 | level running | entirely black (mean 0, spread 0) |
| 14–16 | paused after a focus change (`e_Render = 0` 22:08:47), resumed 22:09:27 | stale card, then black |
Presents in the level: 641–643 per 20 s (about 32/s), the same rate as a mono level (E007 run A). `stereo_compare.py`: every non-black capture "halves align at zero shift in every band". **No capture holds two different eye views.** The back buffer stayed 1920x1080; this build did not double it for output 4 as KCD1VR describes for its engine.

Run notes: START was accepted at about 22:05:40, before the planned synthetic Enter (most likely the Enter that confirmed the desktop-control approval dialog reached the game); the later Enter landed while the game was paused by a focus change and resumed it. The level window 22:06:58–22:08:47 is covered by captures 8–13 regardless. Install restored and verified (3 hashes), `game.cfg` still `r_fullscreen = 1`, lab lock released.

What this establishes:
- A sound in-process trigger exists for "after decryption, during CVar registration, before the renderer": it is deterministic once armed and measured its own margin.
- With device=1, mode=1, output=4 present from registration, the level still presents stale buffers. Timing of the device write is **not** what keeps the scene out of the back buffer.

Not tested (deliberately, one change per build): windowed mode and per-eye `r_Width`/`r_Height` (KCD1VR sets them alongside); `r_StereoMode=2`; whether the two eye views are rendered into the engine's own `$StereoL`/`$StereoR` targets and only the final copy is missing. The probe still sees only the back buffer. Options and the recommended order are in `docs/DECISIONS.md` D008.
