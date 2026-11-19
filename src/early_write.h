// One-shot write watchpoints (x64 debug registers) on 32-bit variables.
// Purpose: replace a value at the instant the engine first stores its default,
// i.e. during console-variable registration, deterministically and on the
// engine's own thread. No code bytes are modified.
#pragma once
#include <Windows.h>
#include <cstdint>

namespace early {
constexpr int maxWatches = 3;

struct Watch {
    std::int32_t* address{};      // must be 4-byte aligned
    std::int32_t expected{};      // value the first write must store, else nothing is replaced
    std::int32_t replacement{};
};

struct Hit {
    bool fired{};                 // the watchpoint trapped at least once
    bool replaced{};              // the stored value was `expected` and was replaced
    std::int32_t stored{};        // value found right after the trapping write
    DWORD tick{};
    DWORD threadId{};
    const void* instruction{};    // address after the writing instruction
};

// Arms the watchpoints on `thread` (suspends it briefly). Refuses if the thread
// already uses debug registers, on misaligned addresses, or when armed before.
// Returns nullptr on success, otherwise a static reason string.
const char* Arm(HANDLE thread, const Watch* watches, int count);
Hit Result(int index);
}
