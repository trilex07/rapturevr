# Stage 0 acceptance (flat game, no headset required)

1. Fingerprint the executable and configs with recon.py; match TARGET_PROFILE.
2. Launch stock via Steam; capture menu and confirm normal input; exit normally.
3. With the process stopped, preserve any existing dinput8.dll, RaptureVR.ini and RaptureVR.log plus original absence and hashes before deploying the candidate.
4. Launch diagnostic candidate. Expect an input-usable normal menu and RaptureVR.log diagnostic-entry line naming Rapture_Release.exe as loaded. A smoke-host log is insufficient.
5. Load a normal scene, verify movement/menu, then exit. Record visual or crash differences, do not infer success from process survival.
6. Restore originals or remove only our newly added files; verify original hashes/absence. Configs and global runtime must remain unchanged.
7. Record results separately from any stereo/headset claims. Current result: PENDING, offline forwarding test passed only.

Comfort gate applies later with stereo/head tracking: eye strain, nausea and orientation stability must be reported by the wearer.
