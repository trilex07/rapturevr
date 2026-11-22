// Phase 4 (E066): Quality mode (half the headset rate, E060) with a SYNTHESIZED frame in the second display period
// instead of the engine frame shown again. Uses trilex-xr-framegen (txfg, MIT, own library, statically linked; see
// THIRD_PARTY_NOTICES.md): both eyes of the synthesized frame S come from the same pair of engine stereo frames
// (N-1, N) at t = 0.5 with interpolated poses, so S is stereo-consistent; native engine frames are unchanged.
//
// Pacing (docs/ENGINE_NOTES.md E066): new engine frame N arrives at Present -> period k shows S(N-1, N) with the
// interpolated poses, period k+1 shows N with its rendered poses. New engine content therefore reaches the display one
// period (11.1 ms at 90 Hz) later than in the repeat mode - the price of interpolation; head rotation is still
// reprojected by the runtime every period.
//
// Synthesized frames are a separate quality class: counted and logged apart (`xr-fg:` native / synthesized / fallback).
// Every error, reset, missing pair or a GPU cost above XrFrameGenMaxMs falls back to the E060 repeat.
//
// UI: the game's HUD/subtitles are drawn into the eye images (Scaleform); their scissor rectangles (prompt_draw.cpp,
// XrFrameGenUi=1) make txfg take those pixels from the newest native frame (letters never interpolated). The mod's own
// overlays (VR panel, laser, icon, vignette) are compositor layers and never pass through txfg.
//
// INI ([RaptureVR], comments in config/RaptureVR.vr-camera.ini): XrFrameGen (panel row "Quality: Repeat / Synth"),
// XrFrameGenUi 0 off / 1 scissor rectangles / 2 rectangles + detection / 3 detection only, XrFrameGenFoveation 0/1,
// XrFrameGenMaxMs (GPU ms per synthesized pair before the session falls back), XrFrameGenCapture N (diagnostic: N
// synchronous captures of S and its neighbours N-1 / N, every XrFrameGenCaptureSeconds s; stalls - never for timing).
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
    std::int64_t format{};       // DXGI format of the XR images (state.format)
    XrPosef pose[2]{};           // poses / FOVs N was rendered with (LOCAL space)
    XrFovf fov[2]{};
    XrTime displayTime{};
    bool reset{};                // discontinuity before N (previous frame not on this path, recentre, scene cut ...)
    const char* resetWhy{""};
    bool gazeValid{};            // gaze direction in the head VIEW space (-Z forward), this frame
    float gaze[3]{};
    int foveaMode{};             // vrsettings::FoveationMode()
};
struct Output {
    bool synthesized{};          // eye[] holds S: submit with pose[]/fov[]; false: eye[] holds N (submit N, repeat next)
    XrPosef pose[2]{};
    XrFovf fov[2]{};
};
// Period k, images acquired: keeps a private copy of N, pushes N, synthesizes S into eye[]. Never leaves eye[]
// without a valid picture (on any error N is put back). Returns true when the caller must show N in period k+1 from
// the private copy (CopyNative), i.e. when S was shown.
bool Synthesize(ID3D11DeviceContext* context, const Input& in, Output& out);
// Period k+1, newly acquired images: copies the kept native frame N into them.
bool CopyNative(ID3D11DeviceContext* context, ID3D11Texture2D* const eye[2]);
// The repeat path ran in Quality (setting off, not a projection frame ...): history restarts at the next push.
void NoteRepeat();
// Every 10 s from xr_screen's report: counters and costs since the last report.
void Report();
// Session totals (for the L2 report): native / synthesized / fallback.
void Totals(unsigned long long& native, unsigned long long& synthesized, unsigned long long& fallback);
}
