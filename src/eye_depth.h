// Phase 4 (E074): per-eye scene depth and camera motion vectors for Quality frame generation (txfg game motion).
//
// The engine renders each eye as its own scene pass on the same targets (E014), so the left eye's linear depth
// ($ZTarget, R32F, view depth / far plane - KCD1VR ToDeviceDepth, DLSS_STUDY) is overwritten by the right eye. The
// renderer announces each eye on the render thread (vr_camera's +0xBD8 match -> OnEye); the first R32 render target
// (eye size, any slot; written by one fullscreen draw after the G-buffer, no DSV) inside an eye is that eye's $ZTarget (OnTargets, from the foveation target hook). When the
// right eye starts, the left eye's target is copied; at submit (before Present) the right eye's.
//
// Build(): one compute pass per eye reprojects every pixel with its depth from this frame's eye camera to the eye
// camera of the previously pushed frame (game camera translation from stick walking, stick/snap turns, head pose and
// cant: the full world transform of both eyes, vrcam::RenderedWorldRotation) -> txfg_frame_desc.motion[] (R16G16F,
// pixels, +x right +y down, to the previous frame) and depth[] (R32F nearness = 0.05 m / view depth, reversed: larger =
// nearer, sky 0). Exact for the static world; wind in foliage and moving lights stay camera-only (approximate).
//
// INI ([RaptureVR]): XrFrameGenMotion 0/1 (E074), XrFrameGenMotionTarget (index of the R32 eye target, default 0),
// XrFrameGenMotionDepthScale (x far plane, default 1.0), XrFrameGenMotionDump N (diagnostic: N left-eye pictures of
// depth/motion, one per XrFrameGenMotionDumpSeconds; stalls).
#pragma once
#include <filesystem>

struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;
struct ID3D11DepthStencilView;
struct ID3D11Texture2D;

namespace eyedepth {
void Configure(const std::filesystem::path& log);
bool Enabled();           // XrFrameGenMotion=1 or DLAA active, and not disabled for this session
bool MotionForFrameGen(); // XrFrameGenMotion=1 and not disabled (used by xr_framegen)
void SetDlssConsumer(bool on);   // E086: DLAA needs per-eye depth/motion even when XrFrameGenMotion=0

// Render thread hooks.
void OnEye(int eye);      // the renderer starts drawing this eye (vr_camera match)
void OnTargets(ID3D11DeviceContext* context, unsigned count, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView* depth);

// One eye camera: rotation in the game world as OpenXR eye axes (columns x right, y up, z back; rot[3*c + r]),
// position (m), tangents of the rendered FOV (left, right, up, down; left/down negative).
struct Camera { float rot[9]; float pos[3]; float tan[4]; };

// Submit (render thread, before Present): finishes this frame. True when both eyes' depth of this frame is held at
// width x height (Depth(eye) valid until the next TakeFrame). Always clears the frame state.
// With immediateBuild the caller must invoke Build on this same context before any other GPU work.
// In that case the right eye may be borrowed and both Depth pointers expire on return from Build.
bool TakeFrame(ID3D11DeviceContext* context, unsigned width, unsigned height, bool immediateBuild = false);
ID3D11Texture2D* Depth(int eye);
// The GPU timer TakeFrame started measures nothing this frame (lab truth path: depth copied, motion built later).
void DiscardTiming(ID3D11DeviceContext* context);

// Motion vectors + nearness for both eyes: pixels of depth[] (rendered with cur) to the cameras prev. far = metres per
// unit of linear depth (the eye camera's far plane). Outputs are owned by the module (valid until the next Build).
bool Build(ID3D11DeviceContext* context, ID3D11Texture2D* const depth[2], float zFar, const Camera cur[2], const Camera prev[2],
           ID3D11Texture2D* motion[2], ID3D11Texture2D* nearness[2]);
// Diagnostic (XrFrameGenMotionDump): saves the left eye of the last Build as eyemv-<pid>-<tick>-<tag>.bmp when due.
void MaybeDump(ID3D11DeviceContext* context, const char* tag);
// Every 10 s (xrfg::Report): capture counters.
void Report();

// Offline (L1): CPU reference of the shader for one pixel (x, y) of a width x height eye.
void ReferenceMotion(float lin, float zFar, const Camera& cur, const Camera& prev, unsigned width, unsigned height, float x, float y,
                     float& mvx, float& mvy, float& nearness);
}
