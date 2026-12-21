#pragma once
// XrSlotScheduler: TXRFG's slot scheduler on the decoupled D3D11 presenter thread (xr_decoupled_device.h).
// For every display slot it waits for the game's frame as long as a generated one can still be finished in time, then
// generates or repeats. Without it the presenter looks once at the start of a slot, so a frame that finishes just after
// that is shown a whole slot late behind an unneeded generated one.
// No OpenXR call here: tests/xr_slot_pacer_smoke.cpp runs the same code against a simulated display.
// All host times are QueryPerformanceCounter nanoseconds.
#include "xr_decoupled_device.h"

#include <txfg/slot_scheduler.hpp>
#include <txfg/slot_waiter_win32.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

namespace xrpace {

// When fence values were reached. Its own thread waits for them, so nobody else has to; `wake` is set afterwards.
class FenceClock {
public:
    FenceClock() = default;
    ~FenceClock() { Stop(); }
    FenceClock(const FenceClock&) = delete;
    FenceClock& operator=(const FenceClock&) = delete;

    bool Start(ID3D11Fence* fence, HANDLE wake) {
        Stop();
        if (!fence) return false;
        fence_ = fence; wake_ = wake;
        reached_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        queued_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        stop_ = false; head_ = tail_ = 0; items_ = {};
        if (!reached_ || !queued_) { Stop(); return false; }
        thread_ = std::thread([this] { Run(); });
        SetThreadPriority(thread_.native_handle(), THREAD_PRIORITY_HIGHEST);
        return true;
    }
    void Stop() {
        stop_ = true;
        if (thread_.joinable()) { SetEvent(queued_); SetEvent(reached_); thread_.join(); }
        if (reached_) { CloseHandle(reached_); reached_ = nullptr; }
        if (queued_) { CloseHandle(queued_); queued_ = nullptr; }
        fence_.Reset(); wake_ = nullptr;
    }
    // Any thread, values in increasing order. Oldest entries are dropped when the GPU is more than 32 behind.
    void Watch(std::uint64_t value) {
        if (!value || !queued_) return;
        { std::lock_guard lock(mutex_); items_[head_++ % items_.size()] = {value, 0}; }
        SetEvent(queued_);
    }
    // 0: not reached (or not recorded yet).
    std::int64_t FinishedNs(std::uint64_t value) const {
        std::lock_guard lock(mutex_);
        for (const auto& i : items_) if (value && i.value == value) return i.ns;
        return 0;
    }

private:
    struct Item { std::uint64_t value{}; std::int64_t ns{}; };
    void Run() {
        while (!stop_) {
            std::uint64_t value{}, at{};
            {
                std::lock_guard lock(mutex_);
                if (head_ - tail_ > items_.size()) tail_ = head_ - items_.size();
                if (tail_ < head_) { at = tail_++; value = items_[at % items_.size()].value; }
            }
            if (!value) { WaitForSingleObject(queued_, INFINITE); continue; }
            // Bounded: a removed device completes nothing.
            while (!stop_ && fence_->GetCompletedValue() < value) {
                if (FAILED(fence_->SetEventOnCompletion(value, reached_))) { Sleep(1); break; }
                WaitForSingleObject(reached_, 100);
            }
            {
                std::lock_guard lock(mutex_);
                auto& item = items_[at % items_.size()];
                if (item.value == value) item.ns = txfg::pacing::NowNs();
            }
            if (wake_) SetEvent(wake_);
        }
    }
    Microsoft::WRL::ComPtr<ID3D11Fence> fence_;
    HANDLE wake_{}, reached_{}, queued_{};
    std::atomic<bool> stop_{true};
    mutable std::mutex mutex_;
    std::array<Item, 32> items_{};
    std::uint64_t head_{}, tail_{};
    std::thread thread_;
};

enum Mode : int { Off = 0, On = 1, Measure = 2 };   // Measure: old decisions, but the same timing report

class SlotPacer {
public:
    using Action = txfg::pacing::SlotAction;
    static constexpr std::int64_t kSubmitNs = 700'000;   // SlotConfig's submit cost + safety margin
    static constexpr std::int64_t kLateNs = 12'000'000;  // SteamVR shows an image finished later than this one slot late

    bool Start(int mode, xrdecoupled::Device& device) {
        Stop();
        if (mode != On && mode != Measure) return false;
        if (!device.xrDev5 || !device.xrCtx4 ||
            FAILED(device.xrDev5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&work_)))) return false;
        if (!game.Start(device.xrFence.Get(), device.presenterWake) || !done_.Start(work_.Get(), nullptr)) { Stop(); return false; }
        device_ = &device;
        txfg::pacing::SlotConfig config;
        config.enabled = true;
        sched_ = txfg::pacing::SlotScheduler(config);
        last_ = {};
        nextWork_ = 0; sinceGap_ = 1000; chained_ = 0; costFence_ = 0;
        images_ = {}; ClearWindow();
        mode_.store(mode);
        return true;
    }
    void Stop() {
        mode_.store(Off);
        game.Stop(); done_.Stop(); work_.Reset(); device_ = nullptr;
    }
    bool Enabled() const noexcept { return mode_.load(std::memory_order_acquire) == On; }
    bool Active() const noexcept { return mode_.load(std::memory_order_acquire) != Off; }

    // Every slot, right after xrWaitFrame returned at `wake`. `displayHost`: the display time on the host clock, 0 = unknown.
    void Begin(std::int64_t wake, std::int64_t displayHost, std::int64_t display, std::int64_t period, bool render) {
        wake_ = wake; displayHost_ = displayHost;
        Collect();
        ++slots_;
        if (Enabled()) sched_.BeginSlot(wake, display, period, render);
    }

    // Returns the promoted ring slot, or -1: see Generate(). `canGenerate`: layers and history allow a generated image.
    int Choose(std::uint64_t lastSerial, bool canGenerate, const std::atomic<bool>& stop) {
        generate_ = bySched_ = false;
        for (;;) {
            Collect();
            // After a gap the next slot probably lacks a frame too: show finished frames one by one then. Skipping one
            // would also reset the motion history. A game faster than the display gets the newest frame instead.
            const int idx = device_->PromoteReadySlot(lastSerial, 0, sinceGap_ < 30);
            txfg::pacing::NativeFrame native;
            if (idx >= 0) {
                const auto& s = device_->ring[static_cast<std::size_t>(idx)];
                const auto finished = game.FinishedNs(s.fenceValue);
                sched_.OnNativeCompleted(finished ? finished : txfg::pacing::NowNs());
                native.serial = s.serial;
                native.content_ns = s.entryTime;
                native.guided = s.projection;
                native.reset = s.recentredNow || s.sceneStreakReset || (lastSerial && s.serial != lastSerial + 1);
                (void)sched_.Decide(txfg::pacing::NowNs(), &native);
                if (sinceGap_ < 1000) ++sinceGap_;
                chained_ = 0;
                return idx;
            }
            const auto now = txfg::pacing::NowNs();
            // Generation that does not fit into a slot any more: start at once, as without the scheduler. Its image is
            // late, but a repeat is worse, and waiting would only make it later.
            if (canGenerate && chained_ < 3 && sched_.Cost() + kSubmitNs > sched_.DeadlineNs() - now) {
                ++overBudget_; generate_ = true; bySched_ = false; break;
            }
            const auto choice = sched_.Decide(now, nullptr);
            if (choice.action != Action::Wait || stop.load(std::memory_order_acquire)) {
                generate_ = bySched_ = choice.action == Action::Generate;
                break;
            }
            (void)waiter_.Wait(device_->presenterWake, choice.wake_ns);
        }
        sinceGap_ = 0;
        ++chained_;
        return -1;
    }
    bool Generate() const noexcept { return generate_; }
    void GenerateFailed() noexcept { if (generate_ && bySched_) sched_.OnGenerateFailed(); }
    void Forget() noexcept { sched_.ForgetNatives(); }   // the shown frame has no usable history

    // After the image's copies/synthesis were recorded and before the context is flushed.
    void Submitted(std::int64_t started, bool generated) {
        if (!Active()) return;
        const auto value = ++nextWork_;
        if (FAILED(device_->xrCtx4->Signal(work_.Get(), value))) return;
        images_[value % images_.size()] = {value, wake_, displayHost_, generated};
        if (generated) { costFence_ = value; costStarted_ = started; }
        pendingWatch_ = value;
    }
    // After the flush: a fence value that was not flushed would never be reached.
    void Flushed() { if (pendingWatch_) { done_.Watch(pendingWatch_); pendingWatch_ = 0; } }

    // Since the last call. Presenter thread.
    std::string Report(double seconds) {
        Collect();
        const auto& s = sched_.Stats();
        const auto n = [](std::uint64_t a, std::uint64_t b) { return static_cast<unsigned long long>(a - b); };
        const auto q = [&](int kind, double share) {
            unsigned total{}, sum{};
            for (auto v : hist_[kind]) total += v;
            for (std::size_t i = 0; i < hist_[kind].size(); ++i) { sum += hist_[kind][i]; if (sum && sum >= share * total) return static_cast<double>(i + 1) * 0.5; }
            return 0.0;
        };
        char text[512];
        int used = std::snprintf(text, sizeof text,
            "%.1fs, %u slots: image finished after the slot began, native p50/p95 %.1f/%.1f ms (n=%u), generated %.1f/%.1f ms (n=%u); "
            "later than 12 ms before display: native %u generated %u",
            seconds, slots_, q(0, .5), q(0, .95), count_[0], q(1, .5), q(1, .95), count_[1], late_[0], late_[1]);
        if (Enabled() && used > 0 && used < static_cast<int>(sizeof text))
            std::snprintf(text + used, sizeof text - static_cast<std::size_t>(used),
                "; scheduler native %llu generated %llu (over budget %u) repeated %llu skipped %llu failed %llu, cost %.1f ms, deadline %.0f%%",
                n(s.native, last_.native), n(s.generated, last_.generated) + overBudget_, overBudget_, n(s.repeated, last_.repeated),
                n(s.skipped, last_.skipped), n(s.generate_failed, last_.generate_failed),
                static_cast<double>(sched_.Cost()) / 1e6, 100.0 * static_cast<double>(sched_.DeadlineShare()));
        last_ = s;
        ClearWindow();
        return text;
    }

    FenceClock game;   // finish times of the game's frames; the game thread adds them

private:
    struct Image { std::uint64_t value{}; std::int64_t wake{}, displayHost{}; bool generated{}; };
    void ClearWindow() { hist_ = {}; count_ = {}; late_ = {}; slots_ = 0; overBudget_ = 0; }
    void Collect() {
        for (auto& i : images_) {
            if (!i.value) continue;
            const auto finished = done_.FinishedNs(i.value);
            if (!finished) continue;
            const int kind = i.generated ? 1 : 0;
            const auto ms = static_cast<double>(finished - i.wake) / 1e6;
            ++hist_[kind][static_cast<std::size_t>(std::clamp(ms * 2.0, 0.0, 99.0))];
            ++count_[kind];
            if (i.displayHost && i.displayHost - finished < kLateNs) ++late_[kind];
            if (i.value == costFence_) { sched_.OnGenerated(costStarted_, finished); costFence_ = 0; }
            i = {};
        }
    }

    xrdecoupled::Device* device_{};
    std::atomic<int> mode_{Off};
    Microsoft::WRL::ComPtr<ID3D11Fence> work_;
    FenceClock done_;
    txfg::pacing::SlotScheduler sched_;
    txfg::pacing::SlotStats last_{};
    txfg::pacing::SlotWaiter waiter_;
    std::uint64_t nextWork_{}, costFence_{}, pendingWatch_{};
    std::int64_t costStarted_{}, wake_{}, displayHost_{};
    unsigned sinceGap_{1000}, chained_{}, slots_{}, overBudget_{};
    bool generate_{}, bySched_{};
    std::array<Image, 8> images_{};
    std::array<std::array<unsigned, 100>, 2> hist_{};
    std::array<unsigned, 2> count_{}, late_{};
};

} // namespace xrpace
