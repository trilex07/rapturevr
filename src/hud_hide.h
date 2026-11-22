// Phase 3/6 (E029): hide the game's flat HUD / interaction icon in VR through its own console variables.
//
// Opt-in `HudCvars=name value;name value;...` (integers; empty = off, the game's behaviour). A thread
// waits for the console (IConsole* at exe+0x1EBCDA8, E023) and holds each variable at its value:
// it checks once per second, sets it through ICVar::Set(int) when the game changed it, reads it back
// and logs every change. Refused (nothing set) unless the console's vtable lies in the exe's .rdata
// and its GetCVar slot (+0xB8) points into the exe's .text. Values last only for this process.
//
// Custom interaction icon (designed in a separate session): with the game's icon hidden, the mod's own
// icon belongs on the interaction ray in world space, drawn per eye with the eye cameras of
// src/vr_camera.cpp (or as an OpenXR quad layer in src/xr_screen.cpp at the ray's hit distance), never
// at screen depth — a screen-depth icon is what the user saw doubled. Hook point: hud::IconVisible()
// would report whether the game wants an icon this frame; not implemented (the game's "interactable
// in focus" state has not been located yet).
#pragma once
#include <filesystem>

namespace hud {
void Arm(const std::filesystem::path& log, const wchar_t* list);
void SetDump(bool on);   // E061: VrHoldCvarsDump=1, read-only dump of each held variable (vtable, object bytes)
// Read-only (HudCursorProbe=1): saves the functions referencing the hardware-mouse strings to captures\code-<pid>-<rva>.bin.
void ArmCursorProbe(const std::filesystem::path& log);
// Opt-in HideHardwareCursor=1: hold CHardwareMouse's hide flag (+0x51) at 1 so the engine's own
// cursor (EngineAssets/Textures/Cursor_Green.tif, drawn at the same screen spot in both eyes = doubled
// in VR) is not drawn. Constructor bytes (exe+0xF3AC43) and both vtables verified; refused otherwise.
void ArmHideCursor(const std::filesystem::path& log);
// E031: while on, the HideHardwareCursor hold is released (hide flag 0) so the engine's menu mouse reacts to
// hover (the VR laser drives it; e31-laser5 showed clicks but no hover with the flag held). No effect if not armed.
void SuspendCursorHide(bool on);
}
