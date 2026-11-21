// E052: own anti-aliasing on the eye images. The engine's AA modes black out the stereo eyes (E038), so edges shimmer in
// the headset even at a steady 90 fps (L4 play4). When enabled (vrsettings::AntiAliasing), the copy of each eye into its
// OpenXR swapchain image is replaced by an FXAA pass (spatial, one sample pattern, luma-based) drawn in an isolated device
// context state (ID3D11DeviceContextState), so the game's pipeline state is untouched. Bytes keep their gamma encoding:
// the destination is written through a UNORM view; if only an sRGB view is possible, the pass is refused and the plain
// copy is used (logged once).
#pragma once
#include <d3d11.h>
#include <filesystem>

namespace eyeaa {
void Configure(const std::filesystem::path& log);
// Render thread. Draws src (eye image) into dst (acquired XR swapchain image of the same size). False = not done (caller
// copies instead).
bool Apply(ID3D11DeviceContext* context, ID3D11Texture2D* src, ID3D11Texture2D* dst);
// E056 desktop mirror: clears dst (the back buffer) to black and draws all of src scaled into rect (bilinear), same
// isolated context state. False = not done.
bool Blit(ID3D11DeviceContext* context, ID3D11Texture2D* src, ID3D11Texture2D* dst, const D3D11_VIEWPORT& rect);
}
