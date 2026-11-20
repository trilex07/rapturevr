// Phase 5 (E034): the game's interaction prompt as a signal for the mod's own icon (src/xr_icon.h).
//
// The game sends HUD events through one dispatcher, CHUDEventDispatcher::CallEvent(const SHUDEvent&) at
// exe+0x1357890 (pinned exe; found through the HUD event name table, E034): SHUDEvent +0 event type
// (OnInteractionRequest 0x6B, OnSetInteractionMsg 0x6C, OnClearInteractionMsg 0x6D, 3D variants 0x6E/0x6F),
// +8 pointer to the argument array (+8 count, entries of 16 bytes from +0x10: value, type byte at +8).
// Armed only after both SHUDEventWrapper call sites (exe+0x1358E29, exe+0x135BAAF) are verified to call it.
// One execute breakpoint (Dr2) on the main thread; the handler reads the event and continues (RF).
//
// PromptTrace=1 (diagnostic): logs a per-10-s histogram of event types and every interaction-range event
// with its first arguments. With InteractionIcon=1 the show/clear events drive xricon::SetPrompt, and
// InteractionPromptHide=1 skips the dispatch of the show event (emulated return) so the game's own
// screen-depth prompt is not drawn.
#pragma once
#include <filesystem>
#include <Windows.h>

namespace prompthook {
struct Options {
    bool trace{};
    bool icon{};        // InteractionIcon: feed xricon
    bool hide{};        // InteractionPromptHide
    DWORD mainThread{};
};
void Arm(const std::filesystem::path& log, const Options& options);
}
