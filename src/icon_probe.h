// Phase 5 (E033/E034): read-only probe for the game's interaction prompt (the Flash four-dot hint drawn
// at screen depth). InteractionPromptProbe=1: ~90 s after start (code decrypted, scene running) it looks
// up the HUD event names (OnSetInteractionMsg, OnClearInteractionMsg, ...) in .rdata, logs every
// RIP-relative lea/mov site in .text and every absolute pointer in .data that references them, and saves
// each referencing function to %LOCALAPPDATA%\RaptureVR\captures\code-<pid>-<rva>.bin for offline
// reading (same method as HudCursorProbe, E029). Nothing in the game is written.
#pragma once
#include <filesystem>

namespace iconprobe {
void Arm(const std::filesystem::path& log);
// InteractionPromptWatch=1: data watchpoint (Dr3, all threads) on the "OnInteractiveHintDraw" UI name-table
// entry; logs each access site and return addresses (E034).
void ArmWatch(const std::filesystem::path& log);
}
