#pragma once

#include <Windows.h>
#include <Unknwn.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

namespace xrauto {
// The worker owns xrWaitFrame. A native Present can claim the ticket until the
// fill deadline. Only the claimant calls xrBeginFrame/xrEndFrame for that slot.
class Wait {
public:
    using Gap = void (*)(const XrFrameState&, bool stopping);

    bool Start(XrSession session, PFN_xrWaitFrame wait, XrInstance instance,
               PFN_xrConvertWin32PerformanceCounterToTimeKHR clock, Gap gap) noexcept {
        if (thread_) return true;
        session_ = session;
        wait_ = wait;
        instance_ = instance;
        clock_ = clock;
        gap_ = gap;
        pending_ = offered_ = stopping_ = failed_ = false;
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer_) timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        if (!wake_ || !timer_) { CloseTimingHandles(); return false; }
        thread_ = CreateThread(nullptr, 0, &RunThread, this, 0, nullptr);
        if (!thread_) CloseTimingHandles();
        return thread_ != nullptr;
    }

    void SetGapAllowed(bool allowed) noexcept {
        AcquireSRWLockExclusive(&lock_);
        gapAllowed_ = allowed;
        if (allowed) consecutiveGaps_ = 0;
        ReleaseSRWLockExclusive(&lock_);
    }

    bool Take(XrFrameState& frame) noexcept {
        AcquireSRWLockExclusive(&lock_);
        pending_ = true;
        consecutiveGaps_ = 0;
        SetEvent(wake_);
        while (!offered_ && !failed_ && !stopping_)
            SleepConditionVariableSRW(&changed_, &lock_, INFINITE, 0);
        const bool ready = offered_;
        if (ready) frame = frame_;
        ReleaseSRWLockExclusive(&lock_);
        return ready;
    }

    void Complete() noexcept {
        AcquireSRWLockExclusive(&lock_);
        pending_ = offered_ = false;
        WakeAllConditionVariable(&changed_);
        ReleaseSRWLockExclusive(&lock_);
    }

    void Stop() noexcept {
        if (!thread_) return;
        AcquireSRWLockExclusive(&lock_);
        stopping_ = true;
        SetEvent(wake_);
        WakeAllConditionVariable(&changed_);
        ReleaseSRWLockExclusive(&lock_);
        WaitForSingleObject(thread_, INFINITE);
        CloseHandle(thread_);
        thread_ = nullptr;
        CloseTimingHandles();
    }

private:
    static DWORD WINAPI RunThread(void* arg) noexcept { static_cast<Wait*>(arg)->Run(); return 0; }

    void CloseTimingHandles() noexcept {
        if (wake_) CloseHandle(wake_);
        if (timer_) CloseHandle(timer_);
        wake_ = timer_ = nullptr;
    }

    void Run() noexcept {
        AcquireSRWLockExclusive(&lock_);
        while (!stopping_) {
            ReleaseSRWLockExclusive(&lock_);
            XrFrameWaitInfo info{XR_TYPE_FRAME_WAIT_INFO};
            XrFrameState frame{XR_TYPE_FRAME_STATE};
            const auto status = wait_(session_, &info, &frame);
            AcquireSRWLockExclusive(&lock_);
            if (XR_FAILED(status) || status == XR_SESSION_LOSS_PENDING) {
                failed_ = true;
                break;
            }
            // SteamVR's predictedDisplayTime is typically ~35-40 ms (3-4 periods) ahead of now.
            // Waiting until predictedDisplayTime - reserve lets the game stall multiple 90 Hz slots
            // so Auto never fills missed slots. Cap the wait to this display slot (wakeNow + 45% of
            // one period, ~5 ms at 90 Hz), leaving ~6 ms for either native DLAA+EndFrame or a ~0.8 ms
            // txfg gap frame before the next xrWaitFrame tick.
            const bool canGap = gapAllowed_ && consecutiveGaps_ < 2;
            const auto reserve = frame.predictedDisplayPeriod / 3;
            XrTime deadline = frame.predictedDisplayTime - reserve;
            {
                LARGE_INTEGER wakeCounter{};
                XrTime wakeNow{};
                if (frame.predictedDisplayPeriod > 0 && QueryPerformanceCounter(&wakeCounter) &&
                    XR_SUCCEEDED(clock_(instance_, &wakeCounter, &wakeNow))) {
                    const XrTime slotDeadline = wakeNow + (frame.predictedDisplayPeriod * 9) / 20;
                    if (slotDeadline < deadline) deadline = slotDeadline;
                }
            }
            while (!pending_ && !stopping_) {
                if (!canGap) {
                    const HANDLE handles[]{wake_};
                    ReleaseSRWLockExclusive(&lock_);
                    const auto signalled = WaitForMultipleObjects(1, handles, FALSE, 100);
                    AcquireSRWLockExclusive(&lock_);
                    if (signalled == WAIT_FAILED) break;
                    continue;
                }
                LARGE_INTEGER counter{};
                XrTime now{};
                if (!QueryPerformanceCounter(&counter) || XR_FAILED(clock_(instance_, &counter, &now))) break;
                const auto left = deadline - now;
                if (left <= 0) break;
                LARGE_INTEGER due{};
                due.QuadPart = -(left + 99) / 100; // QPC is converted to nanoseconds above; the timer uses 100 ns units.
                if (!SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) break;
                const HANDLE handles[]{wake_, timer_};
                ReleaseSRWLockExclusive(&lock_);
                const auto signalled = WaitForMultipleObjects(2, handles, FALSE, 100);
                AcquireSRWLockExclusive(&lock_);
                if (signalled == WAIT_FAILED) break;
            }
            if (pending_ && !stopping_) {
                frame_ = frame;
                offered_ = true;
                consecutiveGaps_ = 0;
                WakeAllConditionVariable(&changed_);
                while (offered_) SleepConditionVariableSRW(&changed_, &lock_, INFINITE, 0);
            } else {
                const bool stopping = stopping_;
                if (!stopping) ++consecutiveGaps_;
                ReleaseSRWLockExclusive(&lock_);
                gap_(frame, stopping);
                AcquireSRWLockExclusive(&lock_);
            }
        }
        WakeAllConditionVariable(&changed_);
        ReleaseSRWLockExclusive(&lock_);
    }

    SRWLOCK lock_ = SRWLOCK_INIT;
    CONDITION_VARIABLE changed_ = CONDITION_VARIABLE_INIT;
    HANDLE thread_{}, wake_{}, timer_{};
    XrSession session_{};
    XrInstance instance_{};
    PFN_xrWaitFrame wait_{};
    PFN_xrConvertWin32PerformanceCounterToTimeKHR clock_{};
    Gap gap_{};
    XrFrameState frame_{};
    bool pending_{}, offered_{}, stopping_{}, failed_{}, gapAllowed_{};
    unsigned consecutiveGaps_{};
};
}
