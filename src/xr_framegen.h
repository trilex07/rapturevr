// Phase 4 (E066): Quality mode (half the headset rate, E060) with a SYNTHESIZED frame in the second display period
// instead of the engine frame shown again. Uses trilex-xr-framegen (txfg, MIT, own library, statically linked; see
// THIRD_PARTY_NOTICES.md): both eyes of the synthesized frame S come from the same pair of engine stereo frames
// (N-1, N) at t = 0.5 with interpolated poses, so S is stereo-consistent; native engine frames are unchanged.
//
// Pacing (docs/ENGINE_NOTES.md E066): new engine frame N arrives at Present -> period k shows S(N-1, N) with the
// interpolated poses, period k+1 shows N with its rendered poses. New engine content therefore reaches the display one
// period (11.1 ms at 90 Hz) later than in the repeat mode - the price of interpolation; head rotation is still
// reprojected by the runtime every period. N for period k+1 comes from txfg's own history (txfg_copy_newest, E068).
// E068 extrapolation (XrFrameGen=2, panel "Extrap", or XrFrameGen=1 + XrFrameGenMode=extrap): period k shows N at once
// (no added latency, as the repeat), period k+1 shows S extrapolated from (N-1, N) to t = 1.5 with the extrapolated
// poses. EXPERIMENTAL in the library: motion assumed constant, revealed areas have no data.
//
// Synthesized frames are a separate quality class: counted and logged apart (`xr-fg:` native / synthesized / fallback).
// Every error, reset, missing pair or a GPU cost above XrFrameGenMaxMs falls back to the E060 repeat.
//
// UI: the game's HUD/subtitles are drawn into the eye images (Scaleform); their scissor rectangles (prompt_draw.cpp,
// XrFrameGenUi=1) make txfg take those pixels from the newest native frame (letters never interpolated). The mod's own
// overlays (VR panel, laser, icon, vignette) are compositor layers and never pass through txfg.
//
// INI ([RaptureVR], comments in config/RaptureVR.vr-camera.ini): XrFrameGen 0/1/2 (panel row "Quality: Repeat / Synth /
// Extrap"), XrFrameGenMode interp/extrap (maps XrFrameGen=1 to 2), XrFrameGenVerifyCopy (diagnostic, E068),
// XrFrameGenUi 0 off / 1 scissor rectangles / 2 rectangles + detection / 3 detection only, XrFrameGenFoveation 0/1,
// XrFrameGenMaxMs (GPU ms per synthesized pair before the session falls back), XrFrameGenCapture N (diagnostic: N
// synchronous captures of N, S, N+1 (+ C, K, P), every XrFrameGenCaptureSeconds s; stalls - never for timing).
#pragma once
#include <cstdint>
#include <filesystem>
#ifndef XR_NO_PROTOTYPES
#define XR_NO_PROTOTYPES
#endif
#include <openxr/openxr.h>

struct ID3D11DeviceContext;
struct ID3D11Texture2D;

namespace xrfg {
void Configure(const std::filesystem::path& log);
bool Compiled();          // txfg built into this proxy
bool Wanted();            // compiled, the setting is on (vrsettings::FrameGen) and not disabled for this session

struct Input {
    ID3D11Texture2D* eye[2]{};   // swapchain images holding engine frame N after AA; overwritten with S
    ID3D11Texture2D* src[2]{};   // E073 upscaler: render-size images holding N after AA (pushed); eye[] is then only output
    std::int64_t format{};       // DXGI format of the XR images (state.format)
    XrPosef pose[2]{};           // poses / FOVs N was rendered with (LOCAL space)
    XrFovf fov[2]{};
    XrTime displayTime{};
    XrTime engineTime{};         // QPC -> XrTime of the engine Present (for decoupled cadence smoothing)
    XrDuration period{};         // E070: predicted display period (extrapolation timing guard)
    bool reset{};                // discontinuity before N (previous frame not on this path, recentre, scene cut ...)
    const char* resetWhy{""};
    bool gazeValid{};            // gaze direction in the head VIEW space (-Z forward), this frame
    float gaze[3]{};
    int foveaMode{};             // vrsettings::FoveationMode()
    bool haveWorldRot{};         // E071: left eye's rotation in the game world (vrcam::RenderedWorldRotation, row-major 3x3)
    float worldRot[9]{};         //   a jump > XrFrameGenTurnResetDeg between engine frames (snap turn) = TXFG_FRAME_RESET
    bool haveWorldPos{};         // E073: left eye's position in the game world (m; stick walking moves it, the pose does not)
    float worldPos[3]{};
    bool haveCams{};             // E074: both eyes' game-world camera of N (vrcam::RenderedWorldRotation, OpenXR eye axes as
    float camRot[2][9]{};        //   columns, rot[3*c + r]) and position (m), and the eye camera's far plane (the engine's
    float camPos[2][3]{};        //   linear depth = view depth / far): per-eye depth -> game motion vectors (XrFrameGenMotion)
    float camFar{};
    bool preBuiltTried{};        // E086: xr_screen already ran eyedepth::TakeFrame+Build (shared with DLAA)
    ID3D11Texture2D* preBuiltMotion[2]{};
    ID3D11Texture2D* preBuiltDepth[2]{};
};
struct Output {
    bool synthesized{};          // eye[] holds S: submit with pose[]/fov[]; false: eye[] holds N (submit N, repeat next)
    bool eyeWritten{};           // E073 upscaler: eye[] holds a valid picture (S or upscaled N); false -> call Upscale
    XrPosef pose[2]{};
    XrFovf fov[2]{};
};
// What the second display period (k+1) of this engine frame shows.
enum class Next {
    None,          // repeat: eye[] holds N, submit it in period k and again in k+1 (E060)
    Native,        // interpolation: eye[] holds S (submit with out.pose/fov); k+1 shows N via CopyNative
    Extrapolate,   // extrapolation (E068, XrFrameGen=2): eye[] holds N (submit with the rendered poses); k+1 calls SynthesizeNext
};
// Period k, images acquired: pushes N to txfg once per engine frame; in interpolation also synthesizes S(N-1, N) at
// t = 0.5 into eye[]. Never leaves eye[] without a valid picture (on a synthesis error N is put back from txfg's
// history; on a push error eye[] was not touched).
// E081 two-thirds cadence (xr_screen, 60 + 30 at 90 Hz): cadence 1 = interpolate whatever XrFrameGen says (the frame of
// the pair that is shown as S); cadence 2 = push N only, eye[] keeps N, returns Next::None (the frame after it).
Next Synthesize(ID3D11DeviceContext* context, const Input& in, Output& out, int cadence = 0);
// Period k+1 after Next::Native, newly acquired images: N from txfg's history (txfg_copy_newest, E068; no private copy).
bool CopyNative(ID3D11DeviceContext* context, ID3D11Texture2D* const eye[2]);
// Period k+1 after Next::Extrapolate, newly acquired images: S extrapolated from (N-1, N) at t = 1.5 (out.synthesized,
// submit with out.pose/fov), or N again on a fallback/error (submit with N's rendered poses). False: eye[] holds no
// valid picture.
// E070: displayTime = the period k+1 display time; t = 1 + (displayTime - N's display) / (N's display - N-1's display)
// (1.5 for an even 2-period cadence); an irregular cadence (N-1 -> N not 2 periods +- 25 %, or t > 1.6) shows N again.
bool SynthesizeNext(ID3D11DeviceContext* context, ID3D11Texture2D* const eye[2], Output& out, XrTime displayTime = 0);
bool AutoGapReady(XrTime displayTime, XrDuration period);
// E070: txfg GPU ms of the frames since the last call (any thread); false without data.
bool TakeGpu(double& sumMs, unsigned& frames);
// The repeat path ran in Quality (setting off, not a projection frame ...): history restarts at the next push.
void NoteRepeat();
// E073 lab (XrFrameGenTruth=N, Performance pacing = a new engine frame every call): ground truth for the synthesized
// frame. Three consecutive engine frames A, G, B are copied while the camera moves through the world; S is synthesized
// from (A, B) at t = G's position between A and B (world translation), once with the library's image-rotation search
// (as the mod runs) and once without; A, G, B, S, R (left eye) are saved as fgt-<pid>-<tick>-*.bmp. Stalls when saving.
void TruthStep(ID3D11DeviceContext* context, const Input& in);
// E073 upscaler: true when this session renders below the eye size (gamecfg::UpscaleStart) and txfg is built in.
bool UpscaleActive();
// E073 upscaler without synthesis (Performance, Quality Repeat, menus, cinema screen, fallbacks): pushes the render-size
// images (frame reset: no pair is kept) and writes the upscaled frame into eye[] (txfg_copy_newest). pose/fov may be
// null (non-projection frames). False: eye[] not written.
bool Upscale(ID3D11DeviceContext* context, ID3D11Texture2D* const src[2], ID3D11Texture2D* const eye[2], std::int64_t format,
             const XrPosef* pose, const XrFovf* fov, XrTime displayTime);
// Every 10 s from xr_screen's report: counters and costs since the last report.
void Report();
// Session totals (for the L2 report): native / synthesized / fallback.
void Totals(unsigned long long& native, unsigned long long& synthesized, unsigned long long& fallback);
}
