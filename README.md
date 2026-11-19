# RaptureVR

Work-in-progress VR conversion of Everybody's Gone to the Rapture. **Not playable VR yet.** Current implementation is an x64 diagnostic entry module and read-only executable census. No render hooks, OpenXR session, head tracking or motion controls are implemented.

Plan: [docs/PHASE_PLAN.md](docs/PHASE_PLAN.md). Verified target and evidence: [docs/TARGET_PROFILE.md](docs/TARGET_PROFILE.md), [docs/ENGINE_NOTES.md](docs/ENGINE_NOTES.md).

## Build and offline checks
Requires Windows x64, MSVC C++ toolchain, Windows SDK, CMake 3.24+, Python 3.

```powershell
python tools/recon.py --game 'D:\SteamLibrary\steamapps\common\Rapture' --output test-output/recon.json
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Candidate: `build/Release/dinput8.dll`. Smoke test creates a real system DirectInput interface and releases it. This proves forwarding in a separate host, not in-game acceptance.

Do not install KCD1VR binaries or camera hooks into Rapture. `config/stereo-probe.cfg` is an isolated, untested experiment; do not merge it into stock configuration. See stage-0 playtest for deployment/restore requirements. Game folder remains untouched at this checkpoint.
