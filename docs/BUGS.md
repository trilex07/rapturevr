# Bug register

Record each issue with severity, build/hash, scene, trigger, expected/actual behavior, evidence and retest status.

## Tester report 2026-11-25 (paul_atredies, Discord)

Build: installer 1.1.4 / RaptureVR preview 20261123 (b1068cf). Evidence level: L4 user report, about 30 minutes of
play, render size set to the fixed 140 % (game restarted after the change). Headset, GPU, monitor resolution and
`Bin64\RaptureVR.log` not received yet. Headset per the owner (2026-11-25, not yet confirmed by the tester): Steam Frame (LCD, PC image streamed wirelessly
with eye-tracked foveated encoding) - none of the mod's L4 evidence is from that headset; B002 (stream encoder on head
turns) and B007 (LCD vs PSVR2 OLED) may be headset-side. Nothing below is reproduced; "Suspect" lines are code-reading hypotheses.

| ID | Sev | Report | Suspect (unverified) | Status |
|----|-----|--------|----------------------|--------|
| B001 | high | Leaving/entering the pause menu: the two eye images are misaligned and merge slowly; after 30 min the tester's eyes stayed misaligned for a few minutes. | `xr_screen.cpp`: `XrScreenFlatMono` covers class 2 (no scene) only. Class 1 frames (scene rendered, eyes not matched) put the two canted, wide-FOV eye images on the flat screen at 2 m; that pair cannot fuse. Pause transitions may pass through class 1. The log's `xr-frame: a -> b` lines will show it. The lasting strain may have another cause (IPD/scale on a headset other than PSVR2); `vrcam: ... OpenXR IPD` log line needed. | fix built and installed (E075: mono rule never ran with AA on); L2 `e75-pause1` passes; L4 pending; cause of the tester's case not established |
| B002 | med | Image blurs on head turns from about the park onward. | Fixed 140 % runs at the full headset rate without frame generation or res-adapt; if the GPU misses the rate, SteamVR reprojects and the own TAA (`VrAntiAliasing=2`) smears. Could also be a consequence of B001. `gpu-prof`/pace lines needed. | open, needs log |
| B003 | med | The hand interaction icon appeared for the first few interactions, then stopped (doors, radios). | Prompt signal is draw-signature based (`prompt_draw.cpp`, `InteractionPromptMinDraws=4`, fill texture in an eye-size target). Known to break under engine sharpening (E069); 140 % was never tested with it. Ask whether the game's own dots showed instead. | open |
| B004 | med | Subtitles cut off on the right. | Cause found by reasoning + E069 measurement: the subtitle box is laid out for a 16:9 stage (about 1.45 eye widths), long lines ran past the text canvas. E076: canvas 1.6x wider to the right. | fix built and installed, L1 only (no long line reached at L2); L4 pending |
| B005 | low | Opening movie: left and right edges cut. | Reproduced at L2 (`e76-wide1`): 16:9 stage fitted to the eye image height, title cut on both sides. E076: 16:9 cutscene frustum, 16:9 screen, 2D squeeze and an own video pass. | fixed at L2 (`e76-video3`: whole frame and title), installed; L4 pending |
| B006 | med | Chapter / new-area titles cut off at the bottom of the view. | Titles are probably not glyph-cache text draws, so HudPlace=3 does not move them; they stay at screen pixels, about 45 degrees below the gaze (E065). | open |
| B007 | low | Colours look washed out; sunlit grass is one flat green even with shadows on high. | Swapchain is sRGB (encoding looks right). The VR profile holds `r_SSDO 0`, caps `sys_spec` at 2 (`VrMaxGraphicsSpec`) and the first start applies spec 1; missing ambient occlusion flattens grass. | open |
| F001 | — | Request: seated mode. | Reference space is LOCAL; L3+R3 recentres. Code reading (`vr_camera.cpp` originPos): the recentre origin is the full head position, height included, so the game's eye height follows wherever the head was at recentre. Sitting down and pressing L3+R3 should already give a seated view; not checked in a headset, and there is no panel entry or hint for it. | likely works via recentre; needs L4 check + hint in the panel/README |
