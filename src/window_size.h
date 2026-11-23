#pragma once
#include <filesystem>
namespace winsize {
// Phase 3 (eye resolution): keep the game's windowed render size at width x height per eye even
// when that is larger than the desktop. Lets the window grow past the screen (WM_GETMINMAXINFO),
// logs every size change and the r_Width/r_Height console values, and re-requests the size
// through the console a few times if the game shrinks it. Opt-in; no game-memory writes.
void Arm(const std::filesystem::path& log, int width, int height);
// E040/D030: same, with the size derived from the OpenXR runtime's recommended per-eye size (query, e.g.
// xrdiag::RecommendedEyeSize; waits up to 180 s for it) at 16:9 and equal pixel count x scale^2 (rsize::FromRecommended).
// E050: `aspect` (optional) returns the rendered FOV aspect; null keeps 16:9.
// E051: frames/hz/wait feed the Auto resolution (VrRenderScale 0); null disables it.
void ArmFromRuntime(const std::filesystem::path& log, double scale, bool (*query)(unsigned&, unsigned&), bool (*aspect)(double&) = nullptr,
                    unsigned long long (*frames)() = nullptr, double (*hz)() = nullptr, void (*wait)(unsigned long long&, unsigned long long&) = nullptr,
                    bool (*eyeSize)(unsigned&, unsigned&) = nullptr, bool saveSize = false);
// E059: eyeSize = the real eye image size (xrdiag::EyeImageSize; requests stop after 3 refusals), saveSize = write the
// wanted size to eye-size.txt for game.cfg at the next start (EyeSizeAtStart=1).
// E062: the window must be created at the eye size. Windows clamps a captioned window to SM_CYMAXTRACK (virtual
// screen height + frame, ~1257 px here) inside CreateWindowEx; from ~120 % the engine's window came up 3208x1061 and
// the main menu kept that client size (selection stuck on NOWA GRA). A WH_CBT hook on `thread` (the initial thread)
// subclasses the first top-level window at HCBT_CREATEWND, before WM_GETMINMAXINFO, and raises the track size to the
// frame for width x height. Returns false (logged) if the hook cannot be installed.
// E062: new-image pace counters (xrdiag::PaceTotals) for res-adapt (res_adapt.h, window_size.cpp).
void SetPaceQuery(void (*query)(unsigned long long&, unsigned long long&));
// E070: frame-generation GPU ms since the last call (xrfg::TakeGpu) for res-adapt's GPU budget and the perf guard.
void SetFrameGenGpuQuery(bool (*query)(double&, unsigned&));
bool ArmEarlyMaxTrack(const std::filesystem::path& log, int width, int height, unsigned long thread);
}
