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
// E063: FXAA edge thresholds (relative to the local max luma / absolute); defaults 0.125 / 0.0312 (E052).
void ConfigureFxaa(float relative, float absolute);

// E063 temporal accumulation (TAA without jitter): engine AA blacks out the stereo eyes (E038), and at VR pixel density
// the remaining shimmer is aliasing that crawls with every head movement (L2: ~12 % of pixels under a 2 deg/s yaw). Per
// eye a history image is kept; each frame the previous history is reprojected by the rotation between the previous and
// the current eye camera (game-world rotation, so head, body and stick turns are covered; translation is not, near
// objects rely on the clip), clipped to the 3x3 neighbourhood colour box (YCoCg mean +- gamma sigma, Catmull-Rom history
// sample) and blended with the current (FXAA'd) pixel: out = lerp(history, current, alpha). Written to the swapchain
// image and the next history in one MRT pass.
// sharpen > 0: a second pass sharpens the accumulated (temporally stable) image into the swapchain image (5-tap unsharp
// mask limited to the neighbourhood min/max, so no halos); 0 = one MRT pass.
// Translation is not reprojected, so while the eye moves through the world (walking) alpha rises towards moveAlpha and the
// clip tightens towards moveGamma, reaching them at moveMetres of eye travel per frame (near ground would smear otherwise).
struct TemporalOptions { float alpha{0.12f}; float gamma{1.25f}; bool fxaa{true}; float sharpen{0.f};
                         float moveAlpha{0.4f}; float moveGamma{0.75f}; float moveMetres{0.04f};
                         bool catmull{true};
                         // B002 (tester: blur on head turns): the history is resampled on every frame of a head turn, which softens
                         // the picture; alpha rises towards turnAlpha, reached at turnDegrees of eye rotation per frame.
                         float turnAlpha{0.2f}; float turnDegrees{1.f}; };   // history sample: Catmull-Rom (sharper) or bilinear (cheaper)
// tan: tangents of the eye's FOV (left, right, up, down; OpenXR signs); rot: OpenXR eye axes in world, rot[3*c + r].
struct TemporalView { float tan[4]{}; float rot[9]{}; float pos[3]{}; bool havePos{}; };   // pos: eye in the world (m)
void ConfigureTemporal(const TemporalOptions& options);
// Render thread. Like Apply (FXAA when options.fxaa) plus the temporal blend with this eye's history. False = not done.
bool ApplyTemporal(ID3D11DeviceContext* context, ID3D11Texture2D* src, ID3D11Texture2D* dst, int eye, const TemporalView& view);
// Render thread. Next ApplyTemporal starts each eye's history fresh (menus, cinema screen, frames without rendered views).
void ResetTemporal();
// E086: post-DLAA colour boost (VrColourBoost) and optional panel sharpening into dst (swapchain image).
// Returns false if neither colour boost nor sharpening is active (caller copies src -> dst directly).
bool ApplyPostGrade(ID3D11DeviceContext* context, ID3D11Texture2D* src, ID3D11Texture2D* dst);
}
