// Phase 5 (E036, docs/INTERACTION_ICON.md): the game's four-dot / mouse interaction prompt at the D3D11 draw level.
//
// The prompt is a 2D HUD element the game draws at the same pixels in both eye textures (screen depth, doubled
// in the headset, ~42° below the gaze centre; E033). It is not sent as a SHUDEvent interaction message (E034).
// This module is a draw client of the light hook path (gfx::EnableDrawClient): no engine code is touched.
//
// InteractionPromptDrawTrace=N (diagnostic, seconds): every N s one frame is examined. For each draw into a
// 16:9 colour target the pixels of the prompt rectangle (scaled to the target size) are read back before and
// after the draw; every draw that changes them is logged with its state (shaders, inputs, viewport, counts,
// changed-pixel box). Synchronous readbacks: that frame stalls; never use it for timing.
//
// InteractionIcon=1: the prompt draw (signature below) drives xricon::SetPrompt — true in a frame that contains
// it, false after `clearFrames` frames without it. InteractionPromptHide=1 additionally skips that draw.
#pragma once
#include <filesystem>

namespace promptdraw {
struct Options {
    unsigned traceEveryMs{};   // 0 = no diagnostic frames
    bool signal{};             // feed xricon::SetPrompt
    bool hide{};               // skip the prompt draw
    unsigned clearFrames{6};
    unsigned censusEveryMs{};  // E048 diagnostic: one frame every N ms, log every draw into the eye images (HUD census)
};
// Registers the draw client (before the first Present). Returns false if nothing was enabled.
bool Arm(const std::filesystem::path& log, const Options& options);
}
