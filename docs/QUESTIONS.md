# Open questions

- Q001: Which headset/controllers and connection? Needed for hardware acceptance and binding priority. Proposed initial target: PSVR2 Sense; not confirmed.
- Q002: Seated or standing primarily, dominant hand? Default: both modes and selectable handedness. Both are selectable now: posture `VrSeated` (E079), handedness `VrLeftHanded` / `VrSwapSticks` (D034, L1 only). Which one is used most is still unknown.
- Q003: Does this exact Rapture build execute native dual rendering with valid shader permutations? No assumption; isolated runtime experiment required.
- Q004: Which native interaction consumes camera direction/tilt for story activation? Must observe and trace before assigning a controller gesture.
- Q005: Are a usable player skeleton and physical object manipulation exposed? Investigate before choosing hands-only/body implementation.
