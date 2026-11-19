#include "early_write.h"

#include <atomic>

namespace early {
namespace {
struct Slot {
    Watch watch;
    std::atomic<bool> done{false};
    std::atomic<bool> fired{false};
    std::atomic<bool> replaced{false};
    std::atomic<std::int32_t> stored{0};
    std::atomic<DWORD> tick{0};
    std::atomic<DWORD> threadId{0};
    std::atomic<const void*> instruction{nullptr};
};
Slot slots[maxWatches];
std::atomic<int> armedCount{0};

DWORD64* DebugAddress(CONTEXT* context, int index)
{
    return index == 0 ? &context->Dr0 : index == 1 ? &context->Dr1 : &context->Dr2;
}

// Runs on the thread that performed the write, right after the writing instruction.
// No allocation, no I/O: only atomics and one store.
LONG CALLBACK Handler(EXCEPTION_POINTERS* info)
{
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* context = info->ContextRecord;
    const int count = armedCount.load();
    bool ours = false;
    for (int i = 0; i < count; ++i) {
        Slot& slot = slots[i];
        if (!(context->Dr6 & (1ull << i))) continue;
        if (*DebugAddress(context, i) != reinterpret_cast<DWORD64>(slot.watch.address)) continue;
        ours = true;
        context->Dr7 &= ~(3ull << (2 * i));   // one shot: disarm this slot
        // Our own store below traps again while the slot is still live in the CPU;
        // `done` makes that nested entry a no-op.
        if (slot.done.exchange(true)) continue;
        const std::int32_t stored = *slot.watch.address;
        slot.stored = stored;
        slot.tick = GetTickCount();
        slot.threadId = GetCurrentThreadId();
        slot.instruction = reinterpret_cast<const void*>(context->Rip);
        slot.fired = true;
        if (stored == slot.watch.expected) {
            *slot.watch.address = slot.watch.replacement;
            slot.replaced = true;
        }
    }
    if (!ours) return EXCEPTION_CONTINUE_SEARCH;
    context->Dr6 &= ~0xFull;
    context->ContextFlags |= CONTEXT_DEBUG_REGISTERS;
    return EXCEPTION_CONTINUE_EXECUTION;
}
}

const char* Arm(HANDLE thread, const Watch* watches, int count)
{
    if (count < 1 || count > maxWatches) return "bad watch count";
    for (int i = 0; i < count; ++i) {
        if (!watches[i].address || (reinterpret_cast<std::uintptr_t>(watches[i].address) & 3)) return "misaligned address";
    }
    int none = 0;
    if (!armedCount.compare_exchange_strong(none, count)) return "already armed";
    for (int i = 0; i < count; ++i) slots[i].watch = watches[i];
    if (!AddVectoredExceptionHandler(1, Handler)) { armedCount = 0; return "exception handler not installed"; }

    // Nothing between suspend and resume may take a lock the target could hold.
    if (SuspendThread(thread) == static_cast<DWORD>(-1)) { armedCount = 0; return "suspend failed"; }
    const char* failure = nullptr;
    CONTEXT context{};
    context.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    if (!GetThreadContext(thread, &context)) {
        failure = "get context failed";
    } else if (context.Dr7 & 0xFF) {
        failure = "thread already uses debug registers";
    } else {
        for (int i = 0; i < count; ++i) {
            *DebugAddress(&context, i) = reinterpret_cast<DWORD64>(watches[i].address);
            context.Dr7 |= 1ull << (2 * i);              // local enable
            context.Dr7 &= ~(0xFull << (16 + 4 * i));
            context.Dr7 |= 0xDull << (16 + 4 * i);       // RW=01 write, LEN=11 four bytes
        }
        context.Dr6 = 0;
        if (!SetThreadContext(thread, &context)) failure = "set context failed";
    }
    ResumeThread(thread);
    if (failure) armedCount = 0;
    return failure;
}

Hit Result(int index)
{
    Hit hit;
    if (index < 0 || index >= armedCount.load()) return hit;
    const Slot& slot = slots[index];
    hit.fired = slot.fired;
    hit.replaced = slot.replaced;
    hit.stored = slot.stored;
    hit.tick = slot.tick;
    hit.threadId = slot.threadId;
    hit.instruction = slot.instruction;
    return hit;
}
}
