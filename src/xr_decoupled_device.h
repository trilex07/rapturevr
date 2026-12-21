#pragma once
// Crisol-style decoupled high-priority D3D11 OpenXR presenter device + shared fence + 3-slot stereo eye ring.
// Zero GPU head-of-line blocking between the game's immediate context and 90 Hz SteamVR presentation/TXFG synthesis.

#include <Windows.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <openxr/openxr.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <unordered_map>

namespace xrdecoupled {
using Microsoft::WRL::ComPtr;

struct Slot {
    ComPtr<ID3D11Texture2D> gameTex[2];
    ComPtr<ID3D11Texture2D> xrTex[2];
    ComPtr<ID3D11Texture2D> gameMv[2];
    ComPtr<ID3D11Texture2D> xrMv[2];
    ComPtr<ID3D11Texture2D> gameNr[2];
    ComPtr<ID3D11Texture2D> xrNr[2];
    bool motionTried{};
    bool motionOk{};
    std::uint64_t serial{};
    std::uint64_t fenceValue{};
    int cls{};
    bool projection{};
    bool wideScreen{};
    bool recentredNow{};
    bool sceneStreakReset{};
    bool copyOk{};
    XrTime entryTime{};
    std::array<XrPosef, 2> pose{};
    std::array<XrFovf, 2> fov{};
    bool renderedOk[2]{};
    bool haveWorldRot{};
    float worldRot[9]{};
    bool haveWorldPos{};
    float worldPos[3]{};
    bool haveCams{};
    float camRot[2][9]{};
    float camPos[2][3]{};
    float camFar{};
    bool gazeOk{};
    float gaze[3]{};
    int foveaMode{};
    bool pending{};
    bool reading{};
};

struct Device {
    bool active{};
    int gpuPriority{};
    HRESULT priorityHr{E_FAIL};

    ComPtr<ID3D11Device> gameDevice;
    ComPtr<ID3D11Device5> gameDev5;
    ComPtr<ID3D11DeviceContext> gameContext;
    ComPtr<ID3D11DeviceContext4> gameCtx4;

    ComPtr<ID3D11Device> xrDevice;
    ComPtr<ID3D11Device5> xrDev5;
    ComPtr<ID3D11DeviceContext> xrContext;
    ComPtr<ID3D11DeviceContext4> xrCtx4;

    ComPtr<ID3D11Fence> gameFence;
    ComPtr<ID3D11Fence> xrFence;
    HANDLE fenceEvent{};
    HANDLE gameWaitEvent{};
    HANDLE presenterWake{};

    std::uint64_t nextFence{};
    std::uint64_t nextSerial{};
    UINT width{}, height{};
    UINT motionWidth{}, motionHeight{};
    std::array<Slot, 3> ring{};
    SRWLOCK lock = SRWLOCK_INIT;
    std::unordered_map<ID3D11Texture2D*, ComPtr<ID3D11Texture2D>> sharedCache;

    void Reset() noexcept {
        AcquireSRWLockExclusive(&lock);
        active = false;
        gpuPriority = 0;
        priorityHr = E_FAIL;
        sharedCache.clear();
        for (auto& s : ring) s = Slot{};
        width = height = 0;
        motionWidth = motionHeight = 0;
        nextFence = nextSerial = 0;
        xrFence.Reset();
        gameFence.Reset();
        xrCtx4.Reset();
        xrContext.Reset();
        xrDev5.Reset();
        xrDevice.Reset();
        gameCtx4.Reset();
        gameContext.Reset();
        gameDev5.Reset();
        gameDevice.Reset();
        if (fenceEvent) { CloseHandle(fenceEvent); fenceEvent = nullptr; }
        if (gameWaitEvent) { CloseHandle(gameWaitEvent); gameWaitEvent = nullptr; }
        if (presenterWake) { CloseHandle(presenterWake); presenterWake = nullptr; }
        ReleaseSRWLockExclusive(&lock);
    }

    bool Init(ID3D11Device* inGameDevice) noexcept {
        Reset();
        if (!inGameDevice) return false;
        gameDevice = inGameDevice;
        inGameDevice->GetImmediateContext(&gameContext);
        if (!gameContext) { Reset(); return false; }

        ComPtr<IDXGIDevice> gameDxgi;
        ComPtr<IDXGIAdapter> adapter;
        if (FAILED(gameDevice->QueryInterface(IID_PPV_ARGS(&gameDxgi))) ||
            FAILED(gameDxgi->GetAdapter(&adapter)) || !adapter) {
            Reset();
            return false;
        }
        const D3D_FEATURE_LEVEL fl = gameDevice->GetFeatureLevel();
        const HRESULT cr = D3D11CreateDevice(
            adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            &fl, 1, D3D11_SDK_VERSION, &xrDevice, nullptr, &xrContext);
        if (FAILED(cr) || !xrDevice || !xrContext) {
            Reset();
            return false;
        }
        ComPtr<IDXGIDevice> xrDxgi;
        if (SUCCEEDED(xrDevice->QueryInterface(IID_PPV_ARGS(&xrDxgi))) && xrDxgi) {
            priorityHr = xrDxgi->SetGPUThreadPriority(7);
            if (FAILED(xrDxgi->GetGPUThreadPriority(&gpuPriority))) gpuPriority = 0;
        }
        if (FAILED(gameDevice.As(&gameDev5)) || FAILED(gameContext.As(&gameCtx4)) ||
            FAILED(xrDevice.As(&xrDev5)) || FAILED(xrContext.As(&xrCtx4))) {
            Reset();
            return false;
        }
        if (FAILED(gameDev5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&gameFence)))) {
            Reset();
            return false;
        }
        HANDLE hFence = nullptr;
        if (FAILED(gameFence->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &hFence)) || !hFence) {
            Reset();
            return false;
        }
        const HRESULT openHr = xrDev5->OpenSharedFence(hFence, IID_PPV_ARGS(&xrFence));
        CloseHandle(hFence);
        if (FAILED(openHr) || !xrFence) {
            Reset();
            return false;
        }
        fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        gameWaitEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        presenterWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!fenceEvent || !gameWaitEvent || !presenterWake) {
            Reset();
            return false;
        }
        active = true;
        return true;
    }

    bool EnsureRing(UINT w, UINT h) noexcept {
        if (!active || !w || !h) return false;
        if (width == w && height == h && ring[0].gameTex[0] && ring[0].xrTex[0]) return true;
        AcquireSRWLockExclusive(&lock);
        sharedCache.clear();
        for (auto& s : ring) s = Slot{};
        width = height = 0;
        motionWidth = motionHeight = 0;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w;
        d.Height = h;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        bool ok = true;
        for (auto& s : ring) {
            for (int e = 0; e < 2 && ok; ++e) {
                if (FAILED(gameDevice->CreateTexture2D(&d, nullptr, &s.gameTex[e])) || !s.gameTex[e]) {
                    ok = false;
                    break;
                }
                ComPtr<IDXGIResource> res;
                HANDLE hShared = nullptr;
                if (FAILED(s.gameTex[e].As(&res)) || FAILED(res->GetSharedHandle(&hShared)) || !hShared ||
                    FAILED(xrDevice->OpenSharedResource(hShared, IID_PPV_ARGS(&s.xrTex[e]))) || !s.xrTex[e]) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) {
            for (auto& s : ring) s = Slot{};
            ReleaseSRWLockExclusive(&lock);
            return false;
        }
        width = w;
        height = h;
        ReleaseSRWLockExclusive(&lock);
        return true;
    }

    bool EnsureMotionRing(UINT w, UINT h) noexcept {
        if (!active || !w || !h || !gameDevice || !xrDevice) return false;
        if (motionWidth == w && motionHeight == h && ring[0].gameMv[0] && ring[0].xrMv[0] &&
            ring[0].gameNr[0] && ring[0].xrNr[0]) {
            return true;
        }
        AcquireSRWLockExclusive(&lock);
        if (motionWidth == w && motionHeight == h && ring[0].gameMv[0] && ring[0].xrMv[0] &&
            ring[0].gameNr[0] && ring[0].xrNr[0]) {
            ReleaseSRWLockExclusive(&lock);
            return true;
        }
        for (const auto& s : ring) {
            if (s.reading) {
                ReleaseSRWLockExclusive(&lock);
                return false;
            }
        }
        motionWidth = motionHeight = 0;
        for (auto& s : ring) {
            for (int e = 0; e < 2; ++e) {
                s.gameMv[e].Reset();
                s.xrMv[e].Reset();
                s.gameNr[e].Reset();
                s.xrNr[e].Reset();
            }
            s.motionOk = false;
        }
        auto makeSharedPair = [&](DXGI_FORMAT fmt, ComPtr<ID3D11Texture2D>& outGame, ComPtr<ID3D11Texture2D>& outXr) -> bool {
            D3D11_TEXTURE2D_DESC d{};
            d.Width = w;
            d.Height = h;
            d.MipLevels = 1;
            d.ArraySize = 1;
            d.Format = fmt;
            d.SampleDesc.Count = 1;
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
            if (FAILED(gameDevice->CreateTexture2D(&d, nullptr, &outGame)) || !outGame) return false;
            ComPtr<IDXGIResource> res;
            HANDLE hShared = nullptr;
            if (FAILED(outGame.As(&res)) || FAILED(res->GetSharedHandle(&hShared)) || !hShared) return false;
            return SUCCEEDED(xrDevice->OpenSharedResource(hShared, IID_PPV_ARGS(&outXr))) && outXr;
        };
        bool ok = true;
        for (auto& s : ring) {
            for (int e = 0; e < 2 && ok; ++e) {
                ok = makeSharedPair(DXGI_FORMAT_R16G16_FLOAT, s.gameMv[e], s.xrMv[e]) &&
                     makeSharedPair(DXGI_FORMAT_R32_FLOAT, s.gameNr[e], s.xrNr[e]);
            }
        }
        if (!ok) {
            for (auto& s : ring) {
                for (int e = 0; e < 2; ++e) {
                    s.gameMv[e].Reset();
                    s.xrMv[e].Reset();
                    s.gameNr[e].Reset();
                    s.xrNr[e].Reset();
                }
            }
            ReleaseSRWLockExclusive(&lock);
            return false;
        }
        motionWidth = w;
        motionHeight = h;
        ReleaseSRWLockExclusive(&lock);
        return true;
    }

    // Limits game queue to <= 1 frame ahead and returns a slot not currently read by presenter.
    int AcquireWriteSlot() noexcept {
        if (!active) return -1;
        if (nextFence >= 2 && gameFence && gameWaitEvent) {
            const std::uint64_t target = nextFence - 1;
            const std::uint64_t done = gameFence->GetCompletedValue();
            if (done != UINT64_MAX && done < target) {
                ResetEvent(gameWaitEvent);
                if (SUCCEEDED(gameFence->SetEventOnCompletion(target, gameWaitEvent))) {
                    // Long enough for a slow GPU frame. Giving up here lets the queue grow until every slot is overwritten
                    // before its frame has finished, and the headset gets no new image at all (GPU frames over ~28 ms).
                    (void)WaitForSingleObject(gameWaitEvent, 250);
                }
            }
        }
        AcquireSRWLockExclusive(&lock);
        int chosenFree = -1;
        std::uint64_t oldestFreeSerial = UINT64_MAX;
        int chosenPending = -1;
        std::uint64_t oldestPendingSerial = UINT64_MAX;
        for (int i = 0; i < static_cast<int>(ring.size()); ++i) {
            const auto& s = ring[i];
            if (s.reading) continue;
            if (!s.pending) {
                if (s.serial < oldestFreeSerial) {
                    oldestFreeSerial = s.serial;
                    chosenFree = i;
                }
            } else if (s.serial < oldestPendingSerial) {
                oldestPendingSerial = s.serial;
                chosenPending = i;
            }
        }
        const int chosen = chosenFree >= 0 ? chosenFree : chosenPending;
        if (chosen >= 0) {
            ring[chosen].pending = false;
        }
        ReleaseSRWLockExclusive(&lock);
        return chosen;
    }

    void Diagnose(std::uint64_t& gameDone, std::uint64_t& xrDone, HRESULT& gameHr, HRESULT& xrHr) const noexcept {
        gameDone = gameFence ? gameFence->GetCompletedValue() : UINT64_MAX;
        xrDone = xrFence ? xrFence->GetCompletedValue() : UINT64_MAX;
        gameHr = gameDevice ? gameDevice->GetDeviceRemovedReason() : E_POINTER;
        xrHr = xrDevice ? xrDevice->GetDeviceRemovedReason() : E_POINTER;
    }

    std::uint64_t SignalGameAndFlush() noexcept {
        if (!active || !gameCtx4 || !gameFence) return 0;
        const std::uint64_t val = ++nextFence;
        if (FAILED(gameCtx4->Signal(gameFence.Get(), val))) return 0;
        gameContext->Flush();
        return val;
    }

    void PublishSlot(int idx, std::uint64_t fenceVal) noexcept {
        if (idx < 0 || idx >= static_cast<int>(ring.size())) return;
        AcquireSRWLockExclusive(&lock);
        ring[idx].serial = ++nextSerial;
        ring[idx].fenceValue = fenceVal;
        ring[idx].pending = true;
        ReleaseSRWLockExclusive(&lock);
        if (presenterWake) SetEvent(presenterWake);
    }

    // Crisol-aligned PromoteReadyCaptures: promotes newest GPU-completed slot.
    // Only waits up to waitMs when no completed slot exists and an in-flight slot is pending.
    // `oldest`: the oldest completed slot instead, later ones stay pending (xr_slot_pacer.h).
    int PromoteReadySlot(std::uint64_t waitAfterSerial, DWORD waitMs, bool oldest = false) noexcept {
        if (!active || !xrFence) return -1;
        auto scan = [&](int& bestReady, std::uint64_t& waitFenceVal) {
            bestReady = -1;
            waitFenceVal = UINT64_MAX;
            std::uint64_t bestSerial = 0;
            std::uint64_t earliestPendingSerial = UINT64_MAX;
            const std::uint64_t completed = xrFence->GetCompletedValue();
            AcquireSRWLockExclusive(&lock);
            for (int i = 0; i < static_cast<int>(ring.size()); ++i) {
                const auto& s = ring[i];
                if (!s.pending || s.reading) continue;
                if (completed != UINT64_MAX && completed >= s.fenceValue) {
                    if (bestReady < 0 || (oldest ? s.serial < bestSerial : s.serial >= bestSerial)) {
                        bestSerial = s.serial;
                        bestReady = i;
                    }
                } else if (s.serial > waitAfterSerial && s.serial < earliestPendingSerial) {
                    earliestPendingSerial = s.serial;
                    waitFenceVal = s.fenceValue;
                }
            }
            if (bestReady >= 0) {
                ring[bestReady].reading = true;
                for (auto& s : ring) {
                    if (s.serial <= bestSerial) s.pending = false;
                }
            }
            ReleaseSRWLockExclusive(&lock);
        };

        int bestReady = -1;
        std::uint64_t waitFenceVal = UINT64_MAX;
        scan(bestReady, waitFenceVal);
        if (bestReady < 0 && waitMs > 0 && waitFenceVal != UINT64_MAX && fenceEvent) {
            ResetEvent(fenceEvent);
            if (SUCCEEDED(xrFence->SetEventOnCompletion(waitFenceVal, fenceEvent))) {
                (void)WaitForSingleObject(fenceEvent, waitMs);
            }
            scan(bestReady, waitFenceVal);
        }
        return bestReady;
    }

    void FinishReadingSlot(int idx) noexcept {
        if (idx < 0 || idx >= static_cast<int>(ring.size())) return;
        AcquireSRWLockExclusive(&lock);
        ring[idx].reading = false;
        ReleaseSRWLockExclusive(&lock);
    }

    ID3D11Texture2D* OpenSharedOnXr(ID3D11Texture2D* gameTex) noexcept {
        if (!active || !gameTex || !xrDevice) return nullptr;
        auto it = sharedCache.find(gameTex);
        if (it != sharedCache.end()) return it->second.Get();
        ComPtr<IDXGIResource> res;
        HANDLE h = nullptr;
        ComPtr<ID3D11Texture2D> xrTex;
        if (SUCCEEDED(gameTex->QueryInterface(IID_PPV_ARGS(&res))) && SUCCEEDED(res->GetSharedHandle(&h)) && h &&
            SUCCEEDED(xrDevice->OpenSharedResource(h, IID_PPV_ARGS(&xrTex))) && xrTex) {
            if (sharedCache.size() > 32) sharedCache.clear();
            sharedCache[gameTex] = xrTex;
            return xrTex.Get();
        }
        return nullptr;
    }
};

} // namespace xrdecoupled
