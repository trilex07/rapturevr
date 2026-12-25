// Phase 6 (E031): menu laser from the main hand's Sense controller (right; left with VrLeftHanded, D034) and the mod's "Ustawienia VR" panel.
//
// Opt-in `XrLaser=1` (needs XrStereoScreen, XrPad and XrScreenAnchored; refused and logged otherwise).
// Only while the world-anchored cinema screen is shown (menus, pause, videos, loading — i.e. frames
// without the projection layer): the main hand's aim pose (xr_input) is intersected with the screen
// quad and the panel quad; a thin ray and a dot are drawn as extra quad layers; on the screen the game's
// menu mouse follows the dot (menu_pointer) and that hand's trigger clicks there instead of reaching the
// game as A (interact). In tracked gameplay frames nothing is drawn and the trigger is A as before.
// `XrVrPanel=1` adds the panel under the screen (vr_panel; setting vr_settings AimMode).
// `LaserSteps=1` (runner "laser ..."/"panel ..." entries in -CvarSteps) drives the pointer and panel from
// %LOCALAPPDATA%\RaptureVR\captures\laser-<pid>.req for desktop (L3) checks.
#pragma once
#ifdef RAPTURE_OPENXR
#ifndef XR_NO_PROTOTYPES
#define XR_NO_PROTOTYPES
#endif
#include <Windows.h>
#include <d3d11.h>
#include <filesystem>
#include <openxr/openxr.h>

namespace xrlaser {
// From xrdiag::Enable (reads the INI next to the log). `anchored`/`pad` are the screen's own settings.
void Configure(const std::filesystem::path& log, bool anchored, bool pad);
bool EditingSettings();
bool Enabled();
// After the session exists (render thread). Creates the small layer images; false disables the laser.
bool Create(PFN_xrGetInstanceProcAddr get, XrInstance instance, XrSession session, ID3D11Device* device, int64_t format);
void SetWindow(HWND window);
// Render thread, every submitted frame after the eye copy. `screenShown`: the cinema screen layers are in
// this frame at `screen` (LOCAL) with size w x h metres. Writes up to `max` extra layers; returns the count.
int Frame(ID3D11DeviceContext* context, XrSpace local, XrTime time, bool screenShown, const XrPosef& screen, float w, float h,
          XrCompositionLayerQuad* out, int max);
}
#endif
