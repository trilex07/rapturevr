# RaptureVR checkpoint — 2026-11-19

User asked for a plan comparable to Tiny Tina/Borderlands, inspection of other local project skills, and staged implementation. See docs/PHASE_PLAN.md for scope, gates and next work.

Completed: local reference/skill discovery (Tiny Tina, Darkness II, Singularity, PreSequel), upstream KCD1VR MIT reference pinned, read-only installed executable census, independently written x64 DirectInput forwarding proxy, CMake build and native forwarding smoke test. Release and Debug checks passed; executable/config fingerprints unchanged; no game deployment or launch performed.

Current stage: 0 partial. Runtime entry, visual stock/candidate comparison and verified rollback are still pending. The diagnostic module is NOT a VR implementation. `SafeMode=0` enables nothing in version 0.0.1.

Next: implement guarded deployment receipt/restoration, establish flat baseline via Steam, verify candidate loading and menu/scene input, restore originals. Then isolated startup-only stereo A/B using embedded CVar help. Native stereo strings exist, but registration/live rendering and exact engine revision remain unproven. Keep all runtime artifacts and game content outside commits.

Reference checkout ignored at references/KCD1VR, commit 7b68875af196b1452d1190c3c0d93a4a72fe834f. Read-only census report ignored at test-output/recon.json. Never transplant KCD camera offsets. Headset/controller/connection remain unknown; batch those questions at the physical acceptance gate.
