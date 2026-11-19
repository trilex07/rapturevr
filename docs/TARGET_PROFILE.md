# Target profile

- Confirmed install: `D:\SteamLibrary\steamapps\common\Rapture`.
- Confirmed store: Steam app 417880, manifest build 1197371, installed language Polish.
- Confirmed executable: `Bin64/Rapture_Release.exe`, PE x64, 34,609,152 bytes.
- SHA-256: `4b9e527dea516e33c1c3c5ea10b99c3482b1b8be20670f7f908c23c7fe4c1fef`.
- Engine: the game's own `Game.log` reports FileVersion/ProductVersion `3.6.17.3222`, BuildTime `Jun 24 2016 12:19:22`, 64 bit (observed 2026-11-19). Treat as CryEngine 3.6.17 lineage; source-level equivalence with any public SDK is not established.
- DX11 confirmed live: `Game.log` reports feature level DX11 (SM 5.0); `d3d11.dll` and `dxgi.dll` are loaded in the running process. `d3d9.dll` is also loaded (likely via a dependency; not the render path).
- Entry confirmed in game (2026-11-19): an app-local `Bin64\dinput8.dll` is loaded by `Rapture_Release.exe` and `DirectInput8Create` is called during engine input initialization. See `docs/playtests/PLAYTEST-0.md`.
- Test machine as reported by the game: Ryzen 7 7700, RTX 5070, 32 GB, desktop 1920x1080, `r_Fullscreen=1`, `r_VSync=1`, `r_AntialiasingMode=3`.
- Audio device at launch was "PS VR2 (NVIDIA High Definition Audio)" with SteamVR running — indicates a PSVR2 is connected, not yet confirmed by the user as the target headset.
- Stereo CVar names/help and left/right resource names present; runtime usability unknown.
- Existing `autoexec.cfg` and `system.cfg` captured read-only in ignored local report; not modified.
- Steam manifest currently permits automatic updates; version is fingerprinted, not update-pinned. Refuse unfamiliar fingerprints before native patching.
- Headset/controller/connection: unknown; PSVR2/Sense/SteamVR is a proposed initial target based on requested project parity, not confirmed hardware.
- Play style: seated and standing planned; handedness selectable.

## Game dossier and coverage
Narrative first-person exploration with environmental storytelling and spatial audio. Exact interaction/action inventory, forced camera states, save/config location, mod policy and runtime compatibility remain discovery tasks. The standard combat/weapon stages are out of scope; story activation and readable subtitles take priority. No native mod API or dedicated Rapture VR framework has been established by this session. KCD1VR is an experimental reference for a different CryEngine game, not compatibility proof.
