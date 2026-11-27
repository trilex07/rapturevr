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
    // E067 (L2 e67-walk2): the game's crosshair (g_crosshair 1) is drawn with the same 64x64 fill texture, one draw per eye;
    // a frame counts as "prompt shown" only with at least this many fill draws (the four dots: several per eye).
    unsigned minPromptDraws{4};
    unsigned censusEveryMs{};  // E048 diagnostic: one frame every N ms, log every draw into the eye images (HUD census)
    double traceBox[4]{0.440, 0.700, 0.560, 0.930};   // E065 lab: x0,y0,x1,y1 fractions read back by the trace (PromptTraceBox)
    bool sigDiag{};            // E069 lab (PromptSigDiag=1): prompt-sig lines
    bool traceHudOnly{};       // E067 lab (PromptTraceHudOnly=1): the trace reads back only text / vector-fill draws
    // E065 HUD placement (subtitles): every other game HUD draw into the eye images in head-tracked gameplay gets a per-eye
    // viewport/scissor so the canvas point (anchorX, anchorY) lands on a head-locked point pitchDeg below the gaze at
    // distM metres, scaled by scale (1 = the game's pixel size). Off = the game's own placement (screen pixels).
    int hudPlace{};
    bool hudLayerImages{true};   // E083 (B006): HUD images / fills after the tone map go to the text layer too
    // hudPlace (above), E067: 1 = text (glyph-cache) draws only, 2 = every HUD draw after the tone map (E065), 3 = text layer (E069, xr_hud)
    bool fill2AnyEyeTarget{false};   // E069: sharpening variant of the prompt fill accepted in any exact eye-size target (PromptFillAnyEyeTarget)
    double hudPitchDeg{-17}, hudDistM{2.0}, hudScale{0.6}, hudAnchorX{0.5}, hudAnchorY{0.93};   // E067: subtitle line at y 0.915-0.944 (e67-new8)
    // E066 frame generation: collect the scissor rectangles of the game's HUD draws (Scaleform/Flash: subtitles, prompts)
    // into the eye-size targets after the eye's tone map, so the synthesized frame takes those pixels from the newest
    // native frame instead of interpolating the letters (txfg ui_rects).
    bool uiRects{};
    // B005: squeeze the game's 2D draws horizontally while a cutscene owns the view or a video plays, for the 16:9 cinema
    // screen (VrCutsceneWide, see prompt_draw.cpp).
    bool wide2d{};
};
// E066: the HUD rectangles of the last finished frame (eye-image pixels, [x0,x1) x [y0,y1), padded, merged to at most
// `capacity`), the same for both eyes (the HUD is drawn at the same pixels in both eye images). Render thread only.
// Returns the rectangle count; `unbounded` is set when a HUD-like draw had no scissor (rects then incomplete).
unsigned TakeUiRects(unsigned short (*rects)[4], unsigned capacity, bool& unbounded);

// B005: 2D draws were squeezed for the 16:9 screen in a frame since the last call (render thread, xr_screen).
bool TakeWideFrame();

// Registers the draw client (before the first Present). Returns false if nothing was enabled.
bool Arm(const std::filesystem::path& log, const Options& options);
}
