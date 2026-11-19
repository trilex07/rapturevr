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
