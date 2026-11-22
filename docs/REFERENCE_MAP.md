# Reference and allowed API map

## Skills actually consulted
- `C:/Users/Trilex/.codex/skills/vr-mod-wizard/SKILL.md`: staged build/gates and evidence levels.
- `C:/Users/Trilex/.codex/skills/game-recon/SKILL.md`: fingerprint and community-route investigation.
- `C:/Users/Trilex/.codex/plugins/cache/claude-mem-local/claude-mem/15.21.0/skills/make-plan/SKILL.md`: delegated fact discovery and phase-specific verification.
- `C:/Users/Trilex/Tiny Tina VR/.agents/skills/trilex-vr-mod-engineering/SKILL.md:20–30,333–350`: reuse methods, derive target addresses independently, default-off experiments, same-frame stereo, verified rollback.
- `C:/Users/Trilex/.codex/skills/mod-reverse-engineering/SKILL.md`: binary evidence and private analysis output.

## Concrete source patterns
| Area | Source | Allowed pattern / limitation |
|---|---|---|
| CryEngine native stereo | `references/KCD1VR/KCD1VR.cfg:5–9`; `src/Hooks.cpp:651`; `src/KcdCamera.cpp` | Stereo configuration and camera method only; no KCD addresses/signatures |
| Proxy entry | KCD1VR `src/DInputProxy.cpp` | Forward DirectInput to absolute system DLL; our implementation avoids worker startup in DllMain |
| DX11 XR session | `C:/Users/Trilex/Tiny Tina VR/src/xr/mono_screen.cpp:431–459` | `xrGetD3D11GraphicsRequirementsKHR`, DXGI LUID, `XrGraphicsBindingD3D11KHR`, `xrCreateSession` |
| Session states | same source `:1663–1696` | `xrPollEvent`, READY/begin, STOPPING/end, loss teardown |
| Frame ownership | same source `:2696–2732`, `:2970` | wait/begin/end, predicted display time, current two-eye views |
| Runtime isolation | `D:/projekty/preSequel/src/xr_process_runtime.cpp:204–217` | Process-local environment before loader load, never change global registry |
| Diagnostic boundaries | `C:/Users/Trilex/Darkness2VR/src/d3d9.cpp:3944,4265,4316` | Submission/timing diagnostics; D3D9 capture/replay is not the chosen DX11 architecture |
| Deploy/restore | `C:/Users/Trilex/vr-mods/SingularityVR/tools/deploy-singularityvr.ps1:150–172,297–325` | Backup original absence/presence, manifest hashes, stopped-game guard, verified restore |
| PSVR2 adaptive triggers (E064) | `C:/Users/Trilex/Tiny Tina VR/src/xr/psvr2_triggers.cpp/.h`, `C:/Users/Trilex/borderlands3vr/src/vr_trigger_policy.h`, `C:/Users/Trilex/D2VR-fence/src/psvr2/TriggerEffectAbi.h` | Method only: runtime load of the user's PSVR2 Toolkit C API (Bnuuy Solutions, MIT; `psvr2_toolkit_capi_loader.dll` never shipped), 56-byte command layout re-defined in `src/haptics_policy.h`, worker thread + `__try`; policy and game signals are Rapture's own |
| Lab ownership | `D:/projekty/preSequel/tools/lab.py:182–207` | Release lease only after original hashes restored |

OpenXR API names above are reference-backed, not implemented yet. Verify exact extension/profile definitions from current official Khronos headers/specification at that phase. No imaginary engine interfaces are approved by this list.

## Upstream provenance
KCD1VR: https://github.com/farmerarmor/KCD1VR ; local reference commit `7b68875af196b1452d1190c3c0d93a4a72fe834f`, MIT. Its README calls the project experimental. Local checkout is ignored, not shipped or embedded. Our bootstrap is independently written around Win32 DirectInput forwarding. Retain upstream notices if copying source later.

Crysis VR: https://github.com/fholger/crysis_vrmod ; secondary engine/integration reference only, no code copied. Local Tiny Tina/Darkness patterns do not themselves establish licensing for source copying. GPL Overlord and UEVR source are not dependencies.
