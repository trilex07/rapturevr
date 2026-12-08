#include "xr_auto_wait.h"
#include <atomic>
#include <cstdio>

namespace {
HANDLE permits{}, seenGap{};
std::atomic<unsigned> waits{}, gaps{};
LONGLONG frequency{};

XrTime Time(const LARGE_INTEGER& counter) {
    return static_cast<XrTime>(static_cast<double>(counter.QuadPart) * 1e9 / static_cast<double>(frequency));
}

XrResult XRAPI_CALL Clock(XrInstance, const LARGE_INTEGER* counter, XrTime* time) {
    *time=Time(*counter);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL WaitFrame(XrSession, const XrFrameWaitInfo*, XrFrameState* state) {
    if (WaitForSingleObject(permits, 150)!=WAIT_OBJECT_0) return XR_ERROR_SESSION_LOST;
    LARGE_INTEGER now{}; QueryPerformanceCounter(&now);
    ++waits;
    state->predictedDisplayTime=Time(now)+30'000'000;
    state->predictedDisplayPeriod=11'111'111;
    state->shouldRender=XR_TRUE;
    return XR_SUCCESS;
}

void Gap(const XrFrameState&, bool stopping) {
    if (!stopping) { ++gaps; SetEvent(seenGap); }
}
}

int main() {
    LARGE_INTEGER counterFrequency{}; QueryPerformanceFrequency(&counterFrequency); frequency=counterFrequency.QuadPart;
    permits=CreateSemaphoreW(nullptr, 0, 2, nullptr);
    seenGap=CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!permits || !seenGap) return 1;
    xrauto::Wait scheduler;
    if (!scheduler.Start(XR_NULL_HANDLE, &WaitFrame, XR_NULL_HANDLE, &Clock, &Gap)) return 2;
    scheduler.SetGapAllowed(true);
    ReleaseSemaphore(permits, 1, nullptr);
    XrFrameState frame{};
    const bool native=scheduler.Take(frame) && frame.shouldRender && waits==1 && gaps==0;
    scheduler.Complete();
    ReleaseSemaphore(permits, 1, nullptr);
    LARGE_INTEGER t0{}, t1{};
    QueryPerformanceCounter(&t0);
    const bool filled=WaitForSingleObject(seenGap, 500)==WAIT_OBJECT_0 && waits==2 && gaps==1;
    QueryPerformanceCounter(&t1);
    const double gapMs = static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / static_cast<double>(frequency);
    // SteamVR predictedDisplayTime is +30..40 ms ahead; the gap must fire within this 11.1 ms slot (< 20 ms), not wait 30+ ms.
    const bool timelyGap = filled && gapMs < 20.0;
    const bool failurePropagates=!scheduler.Take(frame);
    scheduler.Stop();
    CloseHandle(permits);
    CloseHandle(seenGap);
    std::printf("native=%d gap=%d gapMs=%.1f timely=%d runtime_error=%d\n", native, filled, gapMs, timelyGap, failurePropagates);
    return native && timelyGap && failurePropagates ? 0 : 3;
}
