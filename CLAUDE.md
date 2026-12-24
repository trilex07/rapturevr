# RaptureVR

## Open audit fixes: check before you edit or merge

[docs/AUDIT-FIXES-20261224.md](docs/AUDIT-FIXES-20261224.md) lists audit fixes and open problems with their exact places in the code.
Before you edit a listed file, merge a branch or prepare a release: read its row, carry the READY fixes along,
and update the row in the same commit. Applies to every branch of this repository.

## Goal

Build a **native VR mod for Everybody's Gone to the Rapture** (CryEngine, x64, DX11).

"Native" is the binding constraint. The mod runs inside the game process and drives the engine's own rendering and camera:

- genuine same-frame stereo from two engine-rendered eyes — no AFR, no depth reprojection, no mono quad presented as VR;
- OpenXR with 6DoF head tracking and correct world scale;
- tracked controllers, comfortable locomotion, hands and narrative interactions;
- readable Polish subtitles, menus and VR settings inside the headset;
- stable performance and a reversible installer.

The goal is reached only when the game is playable start to finish in a physical headset. A build that compiles, loads, or shows a flat screen in VR is progress evidence, not the goal.

## How to work toward it

- The staged route is [docs/PHASE_PLAN.md](docs/PHASE_PLAN.md); keep its Status block current and do not advance past a failed stereo gate.
- Every piece of work should state which phase it serves. Work that does not move a phase forward is out of scope.
- Report evidence by level: L1 offline, L2 simulator, L3 in game, L4 physical headset. Never claim a higher level than was run.
- Game installation files stay untouched unless an experiment is reversible and restored with hash checks.
- Addresses and signatures are Rapture-specific; KCD1VR and the earlier mods (Tiny Tina, Darkness II, Singularity, Pre-Sequel) are method references only — see [docs/REFERENCE_MAP.md](docs/REFERENCE_MAP.md).
- Session state lives in [HANDOFF.md](HANDOFF.md); decisions, bugs and open questions in `docs/`.
