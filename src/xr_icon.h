// Phase 5 (E034, docs/INTERACTION_ICON.md): the mod's own interaction icon ("Rączka", a small hand) as an
// OpenXR quad layer, replacing the game's four-dot prompt that the game draws at screen depth (doubled in
// the headset, ~42° below the gaze centre, E033).
//
// Opt-in `InteractionIcon=1` (0 = current behaviour: nothing drawn). Shown only in tracked gameplay frames
// (projection layer present) while the game shows its prompt (SetPrompt from the prompt signal), or always
// with `InteractionIconTest=1` (L3 check of the layer itself). Head-locked in VIEW space at
// `InteractionIconDistance` metres (default 2.0; one world-space quad seen by both eyes, so it fuses at
// that depth), `InteractionIconPitchDeg` below the gaze centre (default 6), whole canvas
// `InteractionIconSizeDeg` wide (default 3.8). Idle art (open hand) normally; active art (pointing hand
// with glow) while the interact button is held (SetActive).
#pragma once
#ifdef RAPTURE_OPENXR
#ifndef XR_NO_PROTOTYPES
#define XR_NO_PROTOTYPES
#endif
#include <Windows.h>
#include <d3d11.h>
#include <filesystem>
#include <openxr/openxr.h>

namespace xricon {
void Configure(const std::filesystem::path& log);
bool Enabled();
bool Create(PFN_xrGetInstanceProcAddr get, XrInstance instance, XrSession session, ID3D11Device* device, int64_t format);
// Render thread, every submitted frame. `tracked`: the projection layer is in this frame. Writes at most
// one quad into *out (in `view` space); returns 1 when the icon is drawn.
int Frame(ID3D11DeviceContext* context, XrSpace view, bool tracked, XrCompositionLayerQuad* out);
}
#endif

namespace xricon {
// Any thread: the game shows / clears its interaction prompt; the interact action is held.
void SetPrompt(bool shown);
// E049: what the game shows: 1 = interaction prompt (hand), 2 = pad-picture tutorial (own hint "L2 + right stick").
void SetPromptKind(int kind);
void SetActive(bool held);
// E064: what the prompt signal last said (haptics policy).
bool PromptShown();
int PromptKind();
}
