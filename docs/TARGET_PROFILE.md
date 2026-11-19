# Target profile

- Confirmed install: `D:\SteamLibrary\steamapps\common\Rapture`.
- Confirmed store: Steam app 417880, manifest build 1197371, installed language Polish.
- Confirmed executable: `Bin64/Rapture_Release.exe`, PE x64, 34,609,152 bytes.
- SHA-256: `4b9e527dea516e33c1c3c5ea10b99c3482b1b8be20670f7f908c23c7fe4c1fef`.
- Engine family confirmed by embedded CryENGINE names and shipped CryEngine configuration. Exact engine revision is not established.
- DX11 evidence: imported d3dx11 functions and embedded D3D11 creation names. Live device/API still requires observation.
- Entry candidate confirmed in imports: DINPUT8.dll!DirectInput8Create. App-local DLL resolution is not yet tested inside the game.
- Stereo CVar names/help and left/right resource names present; runtime usability unknown.
- Existing `autoexec.cfg` and `system.cfg` captured read-only in ignored local report; not modified.
- Steam manifest currently permits automatic updates; version is fingerprinted, not update-pinned. Refuse unfamiliar fingerprints before native patching.
- Headset/controller/connection: unknown; PSVR2/Sense/SteamVR is a proposed initial target based on requested project parity, not confirmed hardware.
- Play style: seated and standing planned; handedness selectable.

## Game dossier and coverage
Narrative first-person exploration with environmental storytelling and spatial audio. Exact interaction/action inventory, forced camera states, save/config location, mod policy and runtime compatibility remain discovery tasks. The standard combat/weapon stages are out of scope; story activation and readable subtitles take priority. No native mod API or dedicated Rapture VR framework has been established by this session. KCD1VR is an experimental reference for a different CryEngine game, not compatibility proof.
