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
