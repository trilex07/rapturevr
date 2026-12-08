#pragma once
#include <dxgi.h>
#include <filesystem>
namespace xrdiag {
// Opt-in stereo screen only. Native eyes remain controlled by the game camera;
// this is not tracked world rendering or a finished VR mode.
void Enable(const std::filesystem::path& log);
void Present(IDXGISwapChain* chain);
// E040/D030: the OpenXR runtime's recommended per-eye size (xrEnumerateViewConfigurationViews, PRIMARY_STEREO),
// known once the instance/system exist (first stereo Present). Thread-safe; false until then.
bool RecommendedEyeSize(unsigned& width, unsigned& height);
// E059: size of the engine eye images last accepted at Present (the real eye render size, not r_Width). Thread-safe;
// false before the first accepted eye pair.
bool EyeImageSize(unsigned& width, unsigned& height);
// E043: head-tracked projection frames submitted since start (gameplay frames). Thread-safe.
unsigned long long ProjectedFrames();
// E043: headset refresh rate from the runtime's predictedDisplayPeriod (72/90/120 Hz ...); 0 until the first frame.
double DisplayHz();
// E060: the frame rate the mod aims for: DisplayHz, or half of it in the Quality mode (guards and Auto compare to this).
double TargetHz();
// E062: projection frames since start with a measured wall gap between new eye images, and how many of those gaps were
// late (>= 1.5 display periods at full rate, >= 2.5 in Quality: 16.7 / 27.8 ms at 90 Hz). Thread-safe.
void PaceTotals(unsigned long long& newFrames, unsigned long long& late);
// E051: total time spent in xrWaitFrame (+ input sync) and frames counted, for the auto resolution (headroom).
void WaitTotals(unsigned long long& micros, unsigned long long& frames);
// E050: width/height of the symmetric cover FOV over both eyes (what vrcam renders with VrCameraSymmetricFov=1);
// false until views can be located.
bool CoverAspect(double& aspect);
// E064: class of the last XR frame (E041): 0 projection (head-tracked gameplay), 1 cinema screen with a stereo scene
// (cutscene), 2 cinema screen without a 3D scene (menu, loading, video), 3 no eyes; -1 before the first frame.
int FrameClass();
// E055: width/height of the canted symmetric frustum (half of each eye's runtime FOV span), the larger over both eyes.
bool CantedAspect(double& aspect);
}
#ifdef RAPTURE_OPENXR
#ifndef XR_NO_PROTOTYPES
#define XR_NO_PROTOTYPES
#endif
#include <openxr/openxr.h>
namespace xrdiag {
// E057 XrSkipDesktopCompositor=1: the engine's final desktop compositor pixel shader while the left-eye mirror
// overwrites the whole back buffer anyway (its draw can be skipped: XR takes the eyes from its bound inputs at
// Present, not from its output). nullptr = do not skip (key off, mirror off/refused, not learned yet).
void* DesktopCompositorToSkip();
// Phase 3: views (LOCAL space) for a display time `frames` refresh periods after the last
// predicted display time. Thread-safe; false before the session runs or when tracking is invalid.
bool LocateAhead(int frames, XrView out[2]);
// VrAimMode: the LOCAL space and the display time LocateAhead(frames) uses (for xrinput::LocateRightAim).
bool AheadTime(int frames, XrSpace* local, XrTime* time);
// Submit the eyes as a projection layer with the pose/FOV they were rendered with (vr_camera),
// falling back to the head-locked screen for frames without a matched eye camera.
void EnableProjection(bool on);
// E030: map the tracked controllers to the game's pad slot 0 (XrPad=1; needs PadLog). Call before the first Present.
void EnablePad(bool on);
// Diagnostic: save one same-frame eye pair at the next scene Present (at most 24 per run; needs
// XrCaptureEverySeconds > 0, i.e. the runner's -CaptureEyes). Thread-safe.
void RequestCapture();
// E087 (owner L4 2026-12-08, Lizzie chapter snow): the engine's left stereo texture is reused as a scratch target by a
// later pass (snow) during the right eye, so at Present it held a G-buffer normals copy. Called by vr_camera when an eye
// camera starts (render thread): at the first right-eye start the left eye's finished image is copied to a private
// texture that Present submits instead (XrSaveLeftEye=1, default).
void OnEyeStart(int eye);
// E087b: render-target binds (light hook): restores the saved left eye before the UI draws into it.
void OnTargets(struct ID3D11DeviceContext* context, unsigned count, struct ID3D11RenderTargetView* const* views);
}
#endif
