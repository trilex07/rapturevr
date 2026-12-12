// Foveated rendering through NVIDIA variable rate shading in D3D11 (NVAPI). docs/FOVEATED.md, D027/E035.
//
// Method reference: Borderlands 3 VR src/foveated_vrs.cpp (D3D11 + NVAPI VRS, OMSetRenderTargets* /
// RSSetViewports hooks, Off / Fixed / Eye tracked). Rapture specifics:
//   * the hooks are the proxy's existing light shadow table on the immediate context (gfx_probe.cpp,
//     gfx::EnableLightClient), not new detours;
//   * which eye is being rendered comes from vr_camera's render-thread match of the engine's eye
//     cameras (SetEye), so a rate map is bound only between an eye camera and the next Present;
//   * each eye has its own map: rings around the optical axis (fixed) or the gaze (eye tracked), and
//     the part of the eye outside the lens FOV (D021 symmetric cover) at 4x4;
//   * only scene-sized render targets get the map; 8-bit colour targets without a depth buffer (tone
//     mapping output, post AA, Flash UI / subtitles) are left at full rate.
// Gaze: XR_EXT_eye_gaze_interaction through xr_input (SetGaze); without a fresh gaze the eye-tracked
// mode runs the fixed pattern. Mode is read every frame from vrsettings::FoveationMode() (VR panel).
//
// Opt-in: INI `FoveatedRendering` = 0 off / 1 fixed / 2 eye tracked arms the machinery (absent = nothing
// installed, the panel shows it unavailable). Refuses (logged) without NVAPI VRS support.
#pragma once
#include <filesystem>
#include <string>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;
struct ID3D11DepthStencilView;
struct D3D11_VIEWPORT;
struct IDXGISwapChain;
struct ID3D11Texture2D;

namespace fovea {
struct Options {
    float fixedInnerDeg{45}, fixedOuterDeg{60};   // fixed: full rate inside inner, 2x2 to outer, 4x4 beyond (e35: 30/45 too coarse at 61 deg FOV)
    float eyeInnerDeg{30}, eyeOuterDeg{46};       // eye tracked: rings around the gaze (E043: 20/35 ring visible at L4; E073: 26/42 -> 30/46 + 1x2 band)
    bool eyeSoftEdge{true};                       // E073 FoveationEyeSoftEdge: without FoveationEyeZones, 1x1 / 1x2 (8 deg) / 2x2 / 4x4
    bool gpuTiming{};          // FoveationGpuTiming: timestamp queries from the first scene target to Present, per mode
    unsigned abSeconds{};      // FoveationAbSeconds: L3 A/B, alternate the start mode with off every N s (0 = no)
    bool gazeMarker{};
    // E057: ring lists (FoveationEyeZones / FoveationFixedZones "deg:rate,...,*:rate"); when absent they are built from
    // the inner/outer degrees above (1x1 / 2x2 / 4x4). Outside the lens: FoveationOutsideRate, FoveationLensCull.
    std::string eyeZones, fixedZones;
    std::string abZones;       // FoveationAbZones: with abSeconds, alternate the zones of BOTH modes between theirs (A) and this list (B)
    int outsideRate{11};
    bool maskCull{};          // E061 FoveationMaskCull: cull tiles outside the runtime's visibility mask (XR_KHR_visibility_mask)
    float maskMarginPx{16};
    bool maskAb{};            // E061 FoveationMaskAb: with abSeconds, mask cull on (A) / off (B) alternating (L2 measurement)   // E061 FoveationMaskMargin: extra distance (pixels) between a culled tile and the visible area
    float lensCull{};         // FoveationGazeMarker: draw the gaze point + full-rate zone into both eye images (eye tracked)
    // E073 (L4 play10: flicker close to the gaze). FoveationGazeCant: the gaze centre is turned into each canted eye's
    // frame (E055 eyes are yawed -+9 deg; before E073 the head-view tangent was used as is -> zone 9 deg off, opposite per
    // eye). FoveationGazeFilter: saccade-aware smoothing (jumps > FoveationSaccadeDeg follow at once, fixation noise is
    // averaged with FoveationGazeTauMs). FoveationGazeHoldMs: last gaze kept through blinks / dropouts (was 150 ms).
    // FoveationGuardInnerMinDeg: the perf guard never shrinks the 1x1 zone below this (E070 went to x0.5 = 13 deg).
    // FoveationSimGaze (lab): synthetic gaze (fixations, noise, saccades, blinks) instead of XR_EXT_eye_gaze_interaction.
    bool gazeCant{true};
    bool gazeFilter{true};
    float saccadeDeg{4.f}, gazeTauMs{60.f};
    unsigned gazeHoldMs{400};
    float guardInnerMinDeg{26.f};
    int simGaze{};
};
// From the proxy at startup. Arms the light hook client; installs at the first Present.
void Arm(const std::filesystem::path& log, const Options& options);
bool Armed();

// Light hook client (gfx_probe.cpp), all on the thread that owns the immediate context.
void Install(ID3D11Device* device, ID3D11DeviceContext* context, IDXGISwapChain* chain);
void OnTargets(ID3D11DeviceContext* context, unsigned count, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView* depth);
void OnViewports(ID3D11DeviceContext* context, unsigned count, const D3D11_VIEWPORT* viewports);
void OnPresent(IDXGISwapChain* chain);   // start of Present: rates off, maps updated, report

// vr_camera, render thread: the eye whose camera the renderer just received (matched), and the FOV
// tangents it was rendered with plus the runtime (lens) FOV of that eye.
void SetEye(int eye, float renderedL, float renderedR, float renderedU, float renderedD,
            float lensL, float lensR, float lensU, float lensD);

// xr_screen frame loop: gaze direction in VIEW space (-Z forward), valid or not this frame.
void DlaaCentre(int e, float& u, float& v);
void SetGaze(const float direction[3], bool valid);
// E073 lab: FoveationSimGaze=1 -> true and a synthetic gaze for this frame (direction in VIEW space, valid flag).
bool SimGaze(float direction[3], bool& valid);
// E073: the eye-tracked map changes rate within this many degrees of the gaze (1x1 edge after the perf guard), for the
// frame-generation foveation; RingDegrees(2) is the configured ring (never narrowed by the guard).
float EffectiveInnerDeg();
bool GazeWanted();   // the OpenXR instance should enable XR_EXT_eye_gaze_interaction
// E066: the ring angles (degrees from the gaze / lens centre) of mode 1 (fixed) or 2 (eye tracked), for the frame-generation foveation.
void RingDegrees(int mode, float& inner, float& outer);
// E070 perf guard (window_size): ring radii x k (0.3..1) for the next map builds; 1 = as configured.
void SetZoneScale(float k);
float ZoneScale();
int ActiveMode();   // 0 off, 1 fixed, 2 eye tracked (last frame)

// xr_screen, at Present before the eye copy: with gazeMarker and live eye tracking, marks the gaze point (dot +
// small square) and the full-rate zone (rectangle) in the two eye source textures (ClearView, no draw state).
void DrawGazeMarker(ID3D11DeviceContext* context, ID3D11Texture2D* left, ID3D11Texture2D* right);

// E061 mask cull. xr_screen after session creation: the visibility-mask line loop of a view (view-space tangents,
// x right, y up on z=-1). vr_camera per eye build: the cant (yaw c, pitch cp, radians, vr_camera's convention) by which
// the rendered eye frame is turned from the runtime's view (0, 0 when not canted).
bool MaskWanted();
void SetVisibilityLoop(int eye, const float* xy, int count);
void SetViewCant(int eye, float c, float cp);

// Short status for the VR panel row (static strings).
const wchar_t* StatusLabel();
}
