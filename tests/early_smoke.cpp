// Offline check of the one-shot write watchpoints: a worker thread stores
// "engine defaults" into three variables; the armed watchpoints must replace the
// expected ones at that instant, leave an unexpected value alone, and let later
// writes through.
#include "../src/early_write.h"

#include <cstdio>

namespace {
alignas(4) volatile std::int32_t device = 0, mode = 0, output = 0;
std::int32_t seenDevice, seenMode, seenOutput, later;
HANDLE go, ready;

DWORD WINAPI Worker(LPVOID)
{
    SetEvent(ready);   // debug registers set before a thread first runs are lost
    WaitForSingleObject(go, INFINITE);
    device = 100;            // expected default -> replaced
    seenDevice = device;
    mode = 0;                // expected default -> replaced
    seenMode = mode;
    output = 55;             // NOT the expected default -> must be left alone
    seenOutput = output;
    device = 7;              // one shot: a later write is not touched
    later = device;
    return 0;
}

int Fail(const char* text) { std::printf("FAIL: %s\n", text); return 1; }
}

int main()
{
    go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const HANDLE worker = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    if (!go || !ready || !worker) return Fail("setup");
    WaitForSingleObject(ready, 5000);
    const early::Watch watches[3] = {
        {const_cast<std::int32_t*>(&device), 100, 1},
        {const_cast<std::int32_t*>(&mode), 0, 1},
        {const_cast<std::int32_t*>(&output), 0, 4},
    };
    if (const char* reason = early::Arm(worker, watches, 3)) return Fail(reason);
    if (!early::Arm(worker, watches, 3)) return Fail("second Arm must refuse");
    SetEvent(go);
    if (WaitForSingleObject(worker, 5000) != WAIT_OBJECT_0) return Fail("worker did not finish");

    std::printf("device=%d mode=%d output=%d later=%d\n", seenDevice, seenMode, seenOutput, later);
    for (int i = 0; i < 3; ++i) {
        const early::Hit hit = early::Result(i);
        std::printf("slot %d fired=%d replaced=%d stored=%d thread=%lu\n", i, hit.fired, hit.replaced, hit.stored, hit.threadId);
    }
    if (seenDevice != 1 || seenMode != 1) return Fail("expected defaults were not replaced");
    if (seenOutput != 55) return Fail("unexpected value was replaced");
    if (later != 7) return Fail("watchpoint was not one-shot");
    for (int i = 0; i < 3; ++i) {
        const early::Hit hit = early::Result(i);
        if (!hit.fired || hit.threadId != GetThreadId(worker)) return Fail("hit not recorded on the worker thread");
        if (hit.replaced != (i != 2)) return Fail("replaced flag wrong");
    }
    if (early::Result(0).stored != 100 || early::Result(2).stored != 55) return Fail("stored value wrong");
    std::printf("PASS\n");
    return 0;
}
