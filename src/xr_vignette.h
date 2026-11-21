// Phase 4 comfort (E044): optional comfort vignette. A head-locked OpenXR quad (VIEW space, 1 m ahead, covering the
// whole field of view) with a radial black gradient that darkens the periphery while the player moves or turns with
// the sticks (pad::LocomotionAmount), fading in fast and out slowly. Off by default; VR panel row
// "Comfort vignette: Off / Low / High" (vrsettings::VignetteMode, INI/settings file `VrVignette` 0/1/2).
// Only in tracked gameplay frames (projection layer present); never over menus or the cinema screen.
#pragma once
#ifdef RAPTURE_OPENXR
#ifndef XR_NO_PROTOTYPES
#define XR_NO_PROTOTYPES
#endif
#include <Windows.h>
#include <d3d11.h>
#include <filesystem>
#include <openxr/openxr.h>

namespace xrvignette {
void Configure(const std::filesystem::path& log);
bool Create(PFN_xrGetInstanceProcAddr get, XrInstance instance, XrSession session, ID3D11Device* device, int64_t format);
// Render thread, every submitted frame. Writes at most one quad into *out (in `view` space); returns 1 when drawn.
int Frame(ID3D11DeviceContext* context, XrSpace view, bool tracked, XrCompositionLayerQuad* out);
}
#endif

namespace xrvignette {
// Pure helper (tests): alpha 0..255 of the vignette at view tangent (tx, ty) for mode 1/2 at full strength.
unsigned char AlphaAt(int mode, float tx, float ty);
}
