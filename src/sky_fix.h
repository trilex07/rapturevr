// Phase 3 (E028): the HDR sky dome is a unit sphere that C3DEngine::RenderSkyBox places at the
// pass camera (the centre camera), once per frame for both eyes. Each eye sits a few cm from that
// centre, so the sun disc (drawn on the dome) shows the parallax of an object ~1 m away and does
// not fuse. Opt-in `SkyDomeScale=K` (K >= 1, 0 = off): a hardware execute breakpoint (Dr1, main
// thread only, armed after the RenderSkyBox block bytes match) scales the dome object's identity
// rotation to K right after the engine writes it, so the parallax falls K-fold. No code bytes are
// written; any mismatch leaves the sky as the engine draws it.
#pragma once
#include <Windows.h>
#include <filesystem>
namespace skyfix {
struct Options {
    float scale{};       // SkyDomeScale
    bool scaleFlag{};    // SkyDomeScaleFlag: also set object flag bit 2 (FOB_TRANS_SCALE, inferred)
    DWORD mainThread{};  // the game's main thread (process initial thread)
};
void Arm(const std::filesystem::path& log, const Options& options);
}
