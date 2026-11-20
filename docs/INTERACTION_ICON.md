# Interaction icon for VR ("Rączka" / small hand)

Phase: **5 (hands and narrative world interactions)**, with Phase 4 comfort rules. It replaces the engine's hardware-mouse cursor, which is drawn at screen depth and so shows up twice in the headset (E029). D023 hides that cursor with `HideHardwareCursor=1`. This icon is what should take its place.

Evidence level: **L1 only.** The assets are drawn and rendered offline. Nothing has been drawn in game or in the headset yet.

## Chosen design

2026-11-20: the user first picked "Świetlik" (firefly, design A of four in `assets/icons/proposals-sheet.png`), then rejected it as not fitting and asked for "a small hand". From two hand variants (`assets/icons/proposals-hand-sheet.png`) they chose **"Rączka": open hand → pointing hand**. It is a small cream hand with a pen-ink outline and a slight hand-drawn wobble (SVG turbulence filter, fixed seed).

- **idle**: an open hand, palm towards the viewer. It says "something here can be used".
- **active**: the index finger points up and the other fingers curl, in a warmer cream, with a soft gold-to-ember glow and four small light motes above it. It says "Interact will act on this now / it is being used". The change of silhouette shows the change of state even without colour.

Readability comes from the ink outline plus the paper-coloured halo under it. Together they keep the icon legible on dark hedgerow, on bright sky and on the paper-white menus. The hand covers about 72×43 px of the 128 px canvas, roughly 2.1° tall at the default size below.

Files (`assets/icons/`):

| File | Use |
|---|---|
| `hand-idle.svg`, `hand-active.svg` | Source, 128×128 viewBox, centred, transparent |
| `hand-{idle,active}-{64,128,256,512}.png` | RGBA, **straight (unpremultiplied) alpha**, sRGB. Rendered from the SVG at 1024 px and downsampled in premultiplied space, so there are no dark fringes |
| `proposals-hand-sheet.png` | The two hand variants (open→pointing; always pointing) |
| `firefly-*`, `proposals-sheet.png` | The rejected earlier pick and the first four proposals, kept for reference only |

To regenerate: `python tools/make_icons.py assets/icons hand` (the pointing-only variant is `handpoint`). Seeds are fixed, so the output is reproducible. The PNGs were rendered with headless Edge at 1024 px (`--default-background-color=00000000`) and downsampled with PIL in `RGBa` mode.

Both states use the **same canvas and the same quad size**. The active art simply fills more of the canvas, so switching states never moves the centre and never needs a new quad size.

## How to draw it in VR

### 1. World-anchored at the interaction target (preferred)

- **Position**: the point the game's own interaction test resolves to. That is the hit point of its interaction ray on the object, or the object's interaction pivot if no hit point is available. In the VR camera profile the centre camera's rotation follows the head (D018/D020), so the game's ray is effectively the head-gaze ray. Use the game's result. Do not cast a ray of our own, because the game decides what counts as interactable and which story triggers fire.
- **Pull it towards the viewer** by `min(0.03 m, 0.1 × distance)` along the view direction. This keeps it from intersecting the object it marks.
- **Orientation**: billboard it so it faces the head position, not the eye. Keep it upright to world up, with no roll from head tilt.
- **Angular size**: keep the angle constant, so the size in metres is `2 · d · tan(θ/2)`. Default **θ = 3.8° for the whole 128-px canvas**. That makes the hand about 2.1° tall (≈42 px at the PSVR2 centre, ~20 px/deg) and the active glow about 3.4° wide: clearly visible without being loud. Clamp the result to between 0.6× and 1.5× of θ for very near or very far targets if it ever feels wrong. Make it configurable.
- **Distance limits**: draw at the true depth between 0.4 m and 15 m. Below 0.4 m, place it at 0.4 m along the same line, because convergence closer than that is uncomfortable. Beyond 15 m the disparity is negligible anyway.
- **Stereo**: it must be one world-space object seen by both eyes. That is the whole point: screen depth is what doubled the old cursor. Each eye then sees it with the parallax of the target, and it fuses on the object.
- **Occlusion**: draw it on top, with no depth test against the scene. It is already pulled towards the viewer at the target's own depth, so its vergence matches the object. The ink rim and paper halo keep it readable over any background.

### 2. Head-locked gaze reticle (fallback only)

Use this only when interaction is available but no target point is known, for example while the game's interaction state is still unmapped:

- centre it on the gaze direction at a **fixed depth of 2.0 m**. Never at infinity, and never at "screen" depth;
- size θ = 3.0° (smaller than world-anchored, because it is always in the middle of view);
- show it **only while the game reports an interactable**. There is no always-on crosshair, because that hurts comfort and does not fit the game's minimal UI;
- smooth it towards the gaze with roughly 60 ms lag, so it does not jitter with micro head motion.

### 3. Behaviour

- Fade in over 150 ms when an interactable is gained, and fade out over 200 ms when it is lost.
- Cross-fade idle to active over about 120 ms while Interact is held or the interaction runs. Then return to idle, or fade out if the target is gone.
- Idle "breathing": alpha 0.85 to 1.0, with a 2.4 s period. Optionally let the active motes drift upwards slowly (a few px/s, wrapping). Do not flash, blink or scale quickly.
- Hide it during cutscenes, menus and the cinema-screen fallback, i.e. whenever the head-locked screen layer is in use.

### 4. Implementation routes

1. **OpenXR quad layer** (recommended first). Submit an `XrCompositionLayerQuad` in the stage/local space with the pose and size computed above. Put it after the projection layer, which also gives the "no depth test" behaviour. Set `XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT`, because the PNGs have straight alpha. Use an sRGB swapchain format, upload once, and use two images or two array slices for idle and active. Generate mips from the 256 px PNG. This reuses the swapchain and layer plumbing the cinema screen already uses (`src/xr_screen.cpp`). Stereo comes from the runtime, and nothing touches the engine's render.
2. **Engine draw in both eye passes** (only if occlusion against the scene is ever wanted). Draw a textured billboard through the renderer during each eye's scene pass. This costs more and touches the renderer. It is not needed for the first version.

### 5. Prerequisite and switch

World anchoring needs the game's interaction state: whether an interactable is focused, where it is, and whether it is being used. That has not been found yet. E029 did not see the Flash `OnSetInteractionMsg*` prompt in any capture. E033 found the prompt in `e32-int5`. It is a Flash four-dot face-button hint at the same pixels in both eyes, about 42° below the gaze centre. So it has to be hidden as well, and the own icon has to sit higher, at the target or just below the gaze centre. Candidate signals: `OnSetInteractionMsg`/`OnClearInteractionMsg`, `hideInteractionPrompts`, `OnInteractiveHintDraw`. Finding it is part of the Phase 5 interaction inventory, and `src/hud_hide.h` is where the HUD side is being handled.

When this is implemented, it must be opt-in, with the current behaviour as the fallback:

```ini
; 0 = current behaviour (no own icon; hardware cursor governed by HideHardwareCursor)
InteractionIcon=0
; full-canvas angular size in degrees (world-anchored); reticle uses 0.8x
InteractionIconSizeDeg=3.8
; 1 = head-locked 2 m reticle when no target point is known
InteractionIconReticleFallback=0
```

Verify at L3 with eye captures: the icon must appear at different x in the two eyes, matching the target's disparity, and not at the same pixel the way the old cursor did. Then verify at L4: the user reports a single fused icon on the object.

## Implementation status (E034, 2026-11-20)

- **Built (L1, ctest 13/13 passes; L3 log shows the layer is created; not seen in the headset):** `src/xr_icon.cpp` draws the hand as an OpenXR quad. It uses the head-locked fallback from §2, at 2 m and 6° below the gaze centre (well above the game's prompt at about 42° below), 3.8° wide, and only in tracked gameplay frames. The texture is embedded as `src/icon_data.h`, regenerated with `python tools/icon_header.py` after `make_icons.py`. INI keys, all off by default: `InteractionIcon`, `InteractionIconTest` (always shown, for checks), `InteractionIconSizeDeg`, `InteractionIconPitchDeg`, `InteractionIconDistance`, `InteractionPromptHide`.
- **Missing: the signal.** The game's four-dot prompt does not come through the HUD interaction events (`SetInteractionMsg` / `InteractionRequest`, dispatcher exe+0x1357890, `src/prompt_hook.cpp`). None arrived while the prompt was on screen. The next candidate is the UI event sender behind `OnInteractiveHintDraw`. Until it is found, the icon only appears with `InteractionIconTest=1`, and the game's prompt cannot be hidden.
- **World anchoring (§1)** additionally needs the target point. The interaction ray now follows the head (`VrAimMode=1`), so the hit point could come from the game's own interaction query once that query is located.

## Signal and hiding at the draw level (E036, 2026-11-21)

- **Found (L3, `e36-pd1`):** the four-dot prompt is 5 Scaleform vector `DrawIndexed` calls per eye, drawn straight into each eye texture (the two inputs of the game's final compositor) between the tonemap and the compositor, with a 64x64 R32G32B32A32_FLOAT texture in PS slot 0. `src/prompt_draw.cpp` recognises them by that description (pointers are per process) through a draw client of the light hook path (`gfx::EnableDrawClient`).
- **Built and checked at L3 (`e36-pd6`):** with `InteractionIcon=1` the prompt draws drive `xricon::SetPrompt` (on after 2 consecutive frames, off after `InteractionPromptClearFrames`, default 6). Log: `prompt=0` on the way, `prompt shown` at the gatehouse door, `prompt cleared` after walking back. With `InteractionPromptHide=1` those draws are skipped: eye captures at the door show the handle and no four dots in either eye. `pad::SetButtonObserver` shows the active art while A (interact, also both Sense triggers through XrPad) is held — not exercised yet.
- **Needs the light hook path:** the runner's `-DecalFix` (VR profile) carries it. `-PromptDrawTrace N` is the diagnostic that found the draws (synchronous readbacks every N s; not for play).
- **Not verified:** the hand itself (quad layers are not in eye captures; L4 only), the mouse variant of the prompt, and whether any other vector HUD element in later chapters uses the same draw signature (it would be hidden too and would show the hand).
- **Headset check (needs the user's yes):** VR profile + `-VrAimMode 1 -XrLaser -XrVrPanel -InteractionIcon -PromptHide`; look: no four dots at the door handle, a single fused hand 6° below the gaze while looking at the handle, pointing hand while the trigger is held.
- **L4 `e36-hmd1` (2026-11-21):** user: "Rączka, bez kropek" — hand shown, game prompt gone. The run ended in a driver crash after vraim's value-scan fallback (separate session `vraim-value-scan-freezes`). Not yet checked at L4: pointing hand on trigger hold. Still opt-in (`-InteractionIcon -PromptHide`), not in the VR profile.
