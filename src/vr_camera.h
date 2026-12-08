// Phase 3 (stages 2-4): head-tracked eye cameras for the engine's own dual rendering.
//
// Main thread: the stereo renderer's scene function (exe+0x1114B00) builds the left and the
// right eye CCamera from the centre camera and hands each to the renderer's virtual
// SetCamera (vtable slot +0x178) from exe+0x1114EFC / exe+0x1115176 (E023). We replace that
// slot (data write, verified) and, for those two call sites only, rebuild the eye camera
// from the centre camera, the game's yaw and the OpenXR view of that eye.
//
// Render thread: the renderer's slot +0xBD8 receives the view matrix of every camera that
// is rendered. We observe it (no change) and match it to the eye cameras we built, so the
// projection layer is submitted with exactly the pose and FOV each eye was rendered with.
//
// Everything is opt-in (VrCamera=1 and friends) and refuses on any byte mismatch.
#pragma once
#include <filesystem>
#ifdef RAPTURE_OPENXR
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>
#endif

namespace vrcam {
struct Options {
    bool rotation{};      // VrCamera: head orientation on top of the game's yaw, per-eye positions from OpenXR
    bool runtimeFov{};    // VrCameraFov: render each eye with the runtime's FOV (asymmetric unless symmetricFov)
    bool symmetricFov{};  // VrCameraSymmetricFov: smallest symmetric frustum covering the runtime FOV
    bool cantedFov{};     // E055 VrCameraCanted: per eye a symmetric frustum turned to the centre of that eye's runtime FOV
                          // (outward on PSVR2); the submitted pose carries the same turn. Overrides symmetricFov.
    bool position{};      // VrCameraPosition: 6DoF head translation
    float worldScale{1};  // VrWorldScale: metres of game world per metre of head motion
    float ipdScale{1};    // E084 VrIpdScale: eye separation x this (around the head centre), comfort experiments (B001)
    int predictFrames{1}; // VrPredictFrames: frames between the main-thread camera and the frame's display
    float cullFov{};      // VrCullFovDegrees: >0 sets cl_fov (centre camera, culling) through the console
    bool cullAnyCaller{};  // VrCullAnyCaller: rotate every SetViewCamera call, not only the view update's
    bool cullFollowHead{}; // VrCullFollowHead: rotate the game's view camera (culling, streaming) with the head (E024)
    bool abHotkeys{};      // VrAbHotkeys: Ctrl+F1..F4 toggle FOV mode / 6DoF / culling follow / cl_fov live, Ctrl+F12 ends (E027 A/B)
    bool cutsceneWide{};   // VrCutsceneWide (B005): cutscene eye and culling cameras get a 16:9 frustum (anamorphic in the eye image); xr_screen shows them on a 16:9 screen
    bool cutsceneScreen{}; // VrCutsceneScreen (E041/D031): while a scripted camera owns the view, leave the engine's own
                           // stereo eye cameras alone, so the frame goes to the anchored cinema screen instead of the projection layer
};
void Arm(const std::filesystem::path& log, const Options& options);

#ifdef RAPTURE_OPENXR
// Render thread, at submit: the pose (in the XR LOCAL space) and FOV each eye of the frame just
// rendered was built with. False for an eye that was not matched this frame. Clears the frame.
bool TakeRenderedViews(XrPosef pose[2], XrFovf fov[2], bool matched[2]);
// E063: game-world rotation of each eye camera of the frame last returned by TakeRenderedViews (head, body yaw, stick
// turns and cant included), as OpenXR eye axes in world coordinates: columns x right, y up, z back, rot[3*c + r].
// False when that frame had no match for the eye.
bool RenderedWorldRotation(float rot[2][9], bool ok[2], float pos[2][3] = nullptr);   // pos: eye position in the game world (m)
// E074: near / far plane of the left eye camera of that frame (the engine's linear depth = view depth / far).
bool RenderedClip(float& nearPlane, float& farPlane);
// E086: Halton sub-pixel jitter (pixels, [-0.5, +0.5]) that was applied to each eye's projection on that frame.
bool RenderedJitter(float jitterX[2], float jitterY[2]);
// E031: recentre on the next valid pose, like F8 (controller L3+R3). Any thread.
void RequestRecentre();
// E041: true when the engine's stereo scene function handed both eye cameras to the renderer since the last
// call (a 3D frame; false for menus, splash, loading cards and videos). Clears. Present thread.
bool TakeSceneFrame();
// E041: a scripted camera (Track View sequence) owns the view (VrCutsceneScreen). Any thread.
bool CutsceneActive();
// B005: frames built with the 16:9 cutscene frustum since the last call (present thread; xr_screen's screen aspect).
bool CutsceneWideFrame();
// B005: a cutscene owns the view and the 16:9 option is on (any thread).
bool CutsceneWide();
// E065: latest matched pose/FOV per eye without clearing (render thread, for the HUD placement). False before both
// eyes were ever matched or while a cutscene owns the view.
bool PeekRenderedViews(XrPosef pose[2], XrFovf fov[2]);
#endif
}
