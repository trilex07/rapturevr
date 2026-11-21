#pragma once
// E057: per-phase GPU/CPU frame profile (INI GpuProfile=1, default off). Timestamp queries at fixed points of
// one frame, read back a few frames later without waiting; one log line per 10 s with mean/max per phase.
#include <d3d11.h>
#include <filesystem>

namespace gpuprof {
enum Mark : int {
    SceneStart = 0,   // first scene-sized target after an eye camera (fovea hook, eye 0)
    Eye1Start,        // first scene-sized target of eye 1
    BackBufferBind,   // first bind of the back buffer after the eyes (the engine's desktop compositor / UI)
    PresentEntry,     // xr_screen::Present entered (engine work incl. its desktop compositor done)
    AfterWait,        // xrWaitFrame/BeginFrame returned (CPU only on GPU timeline: nothing issued)
    AfterCopy,        // eye pair copied into the swapchain images
    AfterAa,          // FXAA passes done
    AfterSubmit,      // overlays (laser/panel/icon/vignette) drawn and xrEndFrame returned
    AfterMirror,      // desktop mirror drawn (end of the mod's work in this frame)
    Count
};
void Arm(const std::filesystem::path& log);
bool Enabled();
// GPU timestamp (and CPU QPC) at this point of the current frame; the first call of a frame opens it.
void Stamp(ID3D11DeviceContext* context, Mark m);
// End of the frame (after the last mark): closes the frame, collects finished older frames, logs every 10 s.
void FrameEnd(ID3D11DeviceContext* context);
}
