# Decisions

## D001 — Native CryEngine stereo first
Use embedded dual-render stereo as the initial hypothesis. Do not transplant UE3/D3D9 replay infrastructure. Failure requires captured evidence and a documented alternate strategy, not a silent mono or AFR fallback.

## D002 — Stage 0 diagnostic entry
Use the statically imported DirectInput8Create as the first entry candidate. Resolve the real DLL through the Windows system directory. No hooks or experimental features are active, even if SafeMode=0. Initialization and logging occur on the first exported input call, outside DllMain.

## D003 — Gate semantics
Continue independent offline foundations while runtime evidence is missing, but do not mark engine/stereo/headset gates passed from compilation or simulator output. Stage 0 is currently partial. The game install is untouched at this checkpoint.

## D004 — Exploration-specific scope
Do not copy gun holsters, reloads or combat mechanics into a game that does not need them. Prioritize natural exploration, narrative interaction, comfort and Polish subtitles. Physical props, body IK and teleport remain feasibility-dependent features with explicit acceptance criteria.

## D005 — Code analysis in the live process only
The shipped executable's code section is encrypted on disk. Xref and value discovery is done read-only by the proxy inside the running game, logging RVAs and values. No decrypted image or code dump is written to disk or committed.

## D006 — First memory write is opt-in and self-locating
Experimental writes require `SafeMode=0` plus an explicit key, locate their target at runtime from the registration site, and refuse when the target is ambiguous or not at its expected default. Shipped default profile stays read-only.

## D007 — Early values through one-shot write watchpoints, not code patches
To place a value before any engine code reads it, arm hardware write watchpoints on the variable from a thread created in `DllMain` (nothing else is done under the loader lock) and replace the value in the trap that follows the engine's own first store. Chosen over a polling write (cannot win the registration-to-first-read window reliably) and over patching the default immediate in decrypted code (modifies game code). Guards: opt-in (`SafeMode=0` + `StereoEarlyWrite=1`), addresses re-derived at runtime, refusal when ambiguous, when the thread already uses debug registers, when the variable is already non-zero (race lost), or when the stored value is not the expected default. Offline test: `early_write`.

## D008 — After E009: engine stereo as shipped does not deliver the scene; options
E003–E009 show that this build composes flat front-end content side by side but never puts a level image in the back buffer with `r_StereoMode=1`, whether the variables are written late, with any output, or from registration onward. Config files do not reach the variables. Nothing is built on any option below until its own evidence exists.

1. **Look inside the frame before choosing (recommended next, read-only).** Extend the probe from "back buffer at Present" to a per-frame census in a stereo level: draw-call count, render targets bound (sizes, formats, count of distinct targets), and whether two scene-sized targets receive draws. Counter-prediction is explicit: a handful of draws per frame means no scene is rendered at all; thousands of draws into two targets means the eyes exist and only the final copy is missing. If the eyes exist, take them from those targets (still native same-frame stereo; KCD1VR also copies eye images itself rather than using the engine's presentation).
2. **KCD1VR's companion settings, one run each, cheap, lower prior.** Windowed mode (`r_Fullscreen=0`, which in this game comes from the user's `game.cfg` — needs a reversible route, not Alt+Enter) and per-eye `r_Width`/`r_Height`. Lower prior because the back buffer was not doubled for output 4, so this build's stereo path already differs from KCD's.
3. **`r_StereoMode=2` (post stereo) as a diagnostic only.** It is depth reprojection and can never be the product (excluded by the project goal); its only value is to show whether the stereo presentation path can show a scene at all. The one earlier attempt (E008 m2o4) was invalid.
4. **Own dual render if the engine's path is dead.** Drive two full scene renders per frame ourselves by hooking the engine's scene/camera entry (re-entry method: `vrframework/guides/08`, Dishonored "reentry", KCD1VR `PrepareCamera` hook as method only). Native and same-frame, but requires locating the render entry in the live process and is the most expensive route.

Excluded regardless of results: AFR, depth reprojection or a mono quad presented as stereo.
