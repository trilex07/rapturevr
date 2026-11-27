// E069 (Phase 6): the game's 2D text (Scaleform subtitles and other text) as ONE head-locked OpenXR quad layer.
//
// L4 play7: with HudPlace=1 (E067) the subtitle line was moved per eye with an affine viewport. A flat head-locked line
// seen through canted eyes (±9°, E055) is not an affine image in either eye: away from the anchor the two eyes disagree
// (vertical disparity ~2° at 20° from the anchor at 17° below the gaze), so long lines did not fuse, and at scale 0.6 the
// line was ~48° wide (longer dialogue left the lens). Here the left eye's text draws are redirected into a canvas
// texture (the game's whole canvas, scaled), the right eye's text draws are skipped, and the canvas is submitted as a
// quad layer: the compositor projects one plane into both eyes, so it fuses exactly at HudDistance.
//
// Geometry: the canvas band x 0.10-0.90 (the game's subtitle width) spans HudWidthDeg; the canvas point
// (HudAnchorX, HudAnchorY) sits HudBelowDeg below the gaze at HudDistance m; the quad faces the eye.
#pragma once
#include <Windows.h>
#include <d3d11.h>

namespace xrhud {
struct Geometry { double widthDeg{34}, belowDeg{15}, distM{3.0}, anchorX{0.5}, anchorY{0.93}; };
void Configure(bool on, const Geometry& g);
bool Wanted();               // HudPlace=3 configured
bool Ready();                // the XR layer exists (xr_screen created it); otherwise the caller falls back to HudPlace=1
// Render thread, inside a game text draw of the left eye: binds the canvas (cleared at the first draw of a frame) and
// maps the game's viewport/scissor of an eyeW x eyeH target into it. Returns false when the canvas cannot be used.
bool BindCanvas(ID3D11DeviceContext* context, unsigned eyeW, unsigned eyeH, const D3D11_VIEWPORT& vp, const D3D11_RECT* sc,
                bool firstThisFrame);
// The game's blend state with the alpha channel accumulated (ONE / INV_SRC_ALPHA) so the canvas holds premultiplied
// alpha; cached per game state. Null = keep the game's.
ID3D11BlendState* CanvasBlend(ID3D11Device* device, ID3D11BlendState* game);
void NoteFrameText();        // text reached the canvas in this frame (render thread)
// Pure geometry (tested offline): quad pose/size in VIEW space for a canvas of aspect h/w.
struct Quad { float px, py, pz, qx, qy, qz, qw, w, h; };
// B004: `extend` (>= 1) = canvas width / the part that maps the eye image; the extra width lies on both sides of it.
Quad Place(const Geometry& g, double canvasAspectHW, double extend = 1.0);
// B004 (tester report 2026-11-25): HUD_2D.gfx has a 1680x720 stage; the subtitle fields are 1225 stage px wide, centre-
// aligned and centred on the stage (E077, read from the game's pak), scaled for a 16:9 view of the eye height. At the
// near-square eye size a full line is about 1.3 eye widths, centred, and was cut at the canvas edges. The viewport does
// not clip in D3D11 (the scissor does), so the canvas is this much wider than the mapped eye image, half on each side.
constexpr double CanvasExtend = 1.9;   // E083: 1.6 still cut the ends of very long lines (tester L4 2026-11-26)
}

#ifdef RAPTURE_OPENXR
#ifndef XR_NO_PROTOTYPES
#define XR_NO_PROTOTYPES
#endif
#include <filesystem>
#include <openxr/openxr.h>
namespace xrhud {
void SetLog(const std::filesystem::path& log);
bool Create(PFN_xrGetInstanceProcAddr get, XrInstance instance, XrSession session, int64_t format);
// Render thread, every submitted frame (after the game drew it). `tracked`: projection layer in this frame.
int Frame(ID3D11DeviceContext* context, XrSpace view, bool tracked, XrCompositionLayerQuad* out);
}
#endif
