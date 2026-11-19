# Decisions

## D001 — Native CryEngine stereo first
Use embedded dual-render stereo as the initial hypothesis. Do not transplant UE3/D3D9 replay infrastructure. Failure requires captured evidence and a documented alternate strategy, not a silent mono or AFR fallback.

## D002 — Stage 0 diagnostic entry
Use the statically imported DirectInput8Create as the first entry candidate. Resolve the real DLL through the Windows system directory. No hooks or experimental features are active, even if SafeMode=0. Initialization and logging occur on the first exported input call, outside DllMain.

## D003 — Gate semantics
Continue independent offline foundations while runtime evidence is missing, but do not mark engine/stereo/headset gates passed from compilation or simulator output. Stage 0 is currently partial. The game install is untouched at this checkpoint.

## D004 — Exploration-specific scope
Do not copy gun holsters, reloads or combat mechanics into a game that does not need them. Prioritize natural exploration, narrative interaction, comfort and Polish subtitles. Physical props, body IK and teleport remain feasibility-dependent features with explicit acceptance criteria.
