# Stage 0 acceptance (flat game, no headset required)

1. Fingerprint the executable and configs with recon.py; match TARGET_PROFILE.
2. Launch stock via Steam; capture menu and confirm normal input; exit normally.
3. With the process stopped, preserve any existing dinput8.dll, RaptureVR.ini and RaptureVR.log plus original absence and hashes before deploying the candidate.
4. Launch diagnostic candidate. Expect an input-usable normal menu and RaptureVR.log diagnostic-entry line naming Rapture_Release.exe as loaded. A smoke-host log is insufficient.
5. Load a normal scene, verify movement/menu, then exit. Record visual or crash differences, do not infer success from process survival.
6. Restore originals or remove only our newly added files; verify original hashes/absence. Configs and global runtime must remain unchanged.
7. Record results separately from any stereo/headset claims.

## Result — 2026-11-19, automated run (L3 partial)

Candidate `dinput8.dll` SHA-256 `5a3958c7…8456cc` (Release, version 0.0.1, SafeMode=1). Both runs launched through Steam, observed for ~45 s at the first screen, closed with a window close request.

| Step | Result |
|---|---|
| 1 Fingerprint | PASS — executable hash matches TARGET_PROFILE. |
| 2 Stock launch | PARTIAL — process responsive, exits on close. Loads `C:\WINDOWS\SYSTEM32\DINPUT8.dll`, `d3d11.dll`, `dxgi.dll`. Menu input not exercised. |
| 3 Pre-deploy state | PASS — no `dinput8.dll`, `RaptureVR.ini` or `RaptureVR.log` existed in `Bin64`; hashes of exe, `autoexec.cfg`, `system.cfg` recorded. |
| 4 Candidate launch | PARTIAL — `Bin64\DINPUT8.dll` (ours) loaded alongside the system one; `RaptureVR.log` written from pid of `Rapture_Release.exe` with `Rapture_Release.exe`, `d3d11.dll`, `dxgi.dll` loaded=1, `openxr_loader.dll` loaded=0. Process responsive, exits on close, no crash artifacts. Menu input not exercised. |
| 5 Scene load, movement | NOT RUN — needs a person or desktop control at the game window. |
| 6 Restore | PASS — our three files removed, absence verified, exe and config hashes identical to pre-deploy. |

Counter-prediction that could have failed: had app-local resolution not applied, the module list would show only the System32 path and no `RaptureVR.log` would exist. Neither happened.

Not proven by this run (keyboard and mouse were proven by the input run below): that keyboard/mouse/gamepad still work in menu and in a scene with the proxy present. The engine log shows `Input initialization` followed by normal startup in both runs, which is consistent with working input but is not a test of it.

Only log difference between runs: the stock run printed the one-time "machine spec auto detect" block (first launch on this machine); unrelated to the proxy.

`Game.log` in the install root is written by the game itself on every launch; it did not exist before the stock run and is left in place.

Comfort gate applies later with stereo/head tracking: eye strain, nausea and orientation stability must be reported by the wearer.


## Result — 2026-11-19, input run with desktop control (L3)

Same candidate binary, deployed again, launched through Steam, driven with synthetic keyboard and mouse input and observed through screenshots of the game window.

| Check | Result |
|---|---|
| Main menu, keyboard | PASS — Up moved the selection WYJŚCIE → USTAWIENIA → START; Enter on START began loading. |
| Scene load | PASS — title card, illustrated intro, then the first 3D scene rendered (road, trees, brick house). |
| Movement | PASS — holding W for 5 s moved the player from the road onto the grass by the tree. |
| Mouse look | PASS — moving the mouse right turned the view; the house moved from the right edge towards the centre-right of frame. |
| Pause menu | PASS — Esc opened KONTYNUUJ / NOWA GRA / USTAWIENIA / WYJŚCIE; Down moved the selection. |
| Normal exit | PASS — WYJŚCIE, confirmation dialog, Right + Enter on Potwierdź; process ended. |
| Restore | PASS — our three files removed, exe and config hashes identical to pre-deploy. |
| Polish localisation | Observed intact in menus and dialog. |

Stage 0 acceptance steps 4–6 are met for keyboard and mouse. Not tested: gamepad, a long play session, a stock run of the same route for side-by-side comparison (the stock run stopped at the first screen).

Observations worth keeping:
- The game starts in exclusive fullscreen and is not visible to desktop capture; Alt+Enter switches to a capturable window. Alt+Enter was pressed three times in total and `r_fullscreen = 1` is still what the profile `game.cfg` holds afterwards.
- Screenshots taken right after a focus change showed a uniform dark client area for a few seconds, then the scene. Treated as a capture/focus artifact; cause not established, and not compared against stock.
- Exit dialog said no progress had been saved; `SaveGames` holds only Steam's `steam_autocloud.vdf`.
- The game writes its profile, `game.cfg` and shader cache under `%USERPROFILE%\Saved Games\Rapture`, and keeps previous logs in `LogBackups` in the install root. These are the game's own outputs, left in place.
