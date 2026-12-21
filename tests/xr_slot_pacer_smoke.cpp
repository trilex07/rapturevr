// XrSlotScheduler on two real D3D11 devices against a simulated display: a game thread with GPU work publishes frames
// into the ring, the presenter thread shows, generates (a stand-in compute pass) or repeats once per display slot.
// Default: short check. Bench: --hz 90 --fps 60 --game-ms 9 --synth 1 --seconds 5 --width 2632 --height 2640
// Prints the old decisions (XrSlotScheduler=2) and the scheduler (=1) for the same load.
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include "xr_slot_pacer.h"

using Microsoft::WRL::ComPtr;
static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

struct Options { double hz{90}, fps{60}, gameMs{4}, synth{1}, seconds{1.5}; UINT width{1024}, height{1024}; };

// Fills a texture with a tunable number of shader iterations.
struct Load {
    ComPtr<ID3D11ComputeShader> shader; ComPtr<ID3D11Buffer> buffer; ComPtr<ID3D11UnorderedAccessView> uav; ComPtr<ID3D11Buffer> constants;
    bool Create(ID3D11Device* device) {
        static const char source[] = "cbuffer C:register(b0){uint n;uint3 pad;};RWByteAddressBuffer o:register(u0);"
            "[numthreads(64,1,1)]void main(uint3 i:SV_DispatchThreadID){float x=i.x;[loop]for(uint k=0;k<n;++k)x=sin(x)*1.7+k;o.Store(4*(i.x&65535),asuint(x));}";
        ComPtr<ID3DBlob> code;
        if (FAILED(D3DCompile(source, sizeof source - 1, nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &code, nullptr))) return false;
        if (FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader))) return false;
        D3D11_BUFFER_DESC b{65536 * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
        if (FAILED(device->CreateBuffer(&b, nullptr, &buffer))) return false;
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{}; u.Format = DXGI_FORMAT_R32_TYPELESS; u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements = 65536; u.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        if (FAILED(device->CreateUnorderedAccessView(buffer.Get(), &u, &uav))) return false;
        D3D11_BUFFER_DESC c{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        return SUCCEEDED(device->CreateBuffer(&c, nullptr, &constants));
    }
    void Run(ID3D11DeviceContext* context, UINT dispatches) {
        const UINT n[4]{64, 0, 0, 0};
        context->UpdateSubresource(constants.Get(), 0, nullptr, n, 0, 0);
        context->CSSetShader(shader.Get(), nullptr, 0);
        context->CSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->CSSetUnorderedAccessViews(0, 1, uav.GetAddressOf(), nullptr);
        for (UINT i = 0; i < dispatches; ++i) context->Dispatch(4096, 1, 1);
    }
    double MsPerDispatch(ID3D11Device* device, ID3D11DeviceContext* context) {
        D3D11_QUERY_DESC q{D3D11_QUERY_EVENT, 0}; ComPtr<ID3D11Query> done;
        if (FAILED(device->CreateQuery(&q, &done))) return 0;
        double best = 1e9;
        for (int k = 0; k < 6; ++k) {
            const auto t = txfg::pacing::NowNs();
            Run(context, 100); context->End(done.Get()); context->Flush();
            while (context->GetData(done.Get(), nullptr, 0, 0) == S_FALSE) {}
            best = (std::min)(best, static_cast<double>(txfg::pacing::NowNs() - t) / 1e8);
        }
        return best;
    }
};

struct Result { unsigned native{}, generated{}, repeated{}, resets{}; std::string report; };

static Result Run(xrdecoupled::Device& dec, ID3D11DeviceContext* game, Load& gameLoad, Load& xrLoad, double msPerDispatch,
                  ID3D11Texture2D* source, ID3D11Texture2D* target, const Options& o, int mode) {
    Result r;
    xrpace::SlotPacer pacer;
    CHECK(pacer.Start(mode, dec));
    CHECK(pacer.Enabled() == (mode == xrpace::On));
    std::atomic<bool> stop{false};
    const auto dispatches = static_cast<UINT>((std::max)(1.0, o.gameMs / msPerDispatch));
    const auto synth = static_cast<UINT>((std::max)(1.0, o.synth / msPerDispatch));
    std::thread producer([&] {
        txfg::pacing::SlotWaiter waiter;
        const auto step = static_cast<std::int64_t>(1e9 / o.fps);
        auto next = txfg::pacing::NowNs();
        while (!stop) {
            if (o.fps < 1000) { waiter.Wait(nullptr, next); next = (std::max)(next + step, txfg::pacing::NowNs()); }
            const auto entry = txfg::pacing::NowNs();
            gameLoad.Run(game, dispatches);
            const int s = dec.AcquireWriteSlot();
            if (s < 0) continue;
            auto& slot = dec.ring[static_cast<std::size_t>(s)];
            for (auto& t : slot.gameTex) game->CopyResource(t.Get(), source);
            slot.projection = slot.copyOk = true; slot.recentredNow = slot.sceneStreakReset = false; slot.entryTime = entry;
            const auto value = dec.SignalGameAndFlush();
            dec.PublishSlot(s, value);
            pacer.game.Watch(value);
        }
    });
    txfg::pacing::SlotWaiter vsync;
    const auto period = static_cast<std::int64_t>(1e9 / o.hz);
    const auto begin = txfg::pacing::NowNs();
    auto slotAt = begin;
    std::uint64_t last{}; std::int64_t entry[2]{}, shownAt{}; bool pair{}; unsigned gaps{};
    while (txfg::pacing::NowNs() - begin < static_cast<std::int64_t>(o.seconds * 1e9)) {
        slotAt += period;
        const auto late = txfg::pacing::NowNs() - slotAt;
        if (late > 0) slotAt += (late / period + 1) * period;
        vsync.Wait(nullptr, slotAt);
        const auto display = slotAt + 2 * period;
        pacer.Begin(txfg::pacing::NowNs(), display, display, period, true);
        const auto ahead = display - shownAt, step = entry[0] - entry[1];
        const bool can = pair && step > 0 && ahead <= step + period / 2;
        const int idx = pacer.Enabled() ? pacer.Choose(last, can, stop) : dec.PromoteReadySlot(last, last && ahead < period * 3 / 2 ? 0u : 4u);
        if (idx >= 0) {
            auto& s = dec.ring[static_cast<std::size_t>(idx)];
            CHECK(s.serial > last);
            const bool reset = last && s.serial != last + 1;
            if (reset) ++r.resets;
            pair = last && !reset;
            entry[1] = entry[0]; entry[0] = s.entryTime; last = s.serial; shownAt = display; gaps = 0;
            for (auto& t : s.xrTex) dec.xrContext->CopyResource(target, t.Get());
            pacer.Submitted(0, false); dec.xrContext->Flush(); pacer.Flushed();
            dec.FinishReadingSlot(idx);
            ++r.native;
        } else if (pacer.Enabled() ? pacer.Generate() && can : can && gaps < 2) {
            const auto t = txfg::pacing::NowNs();
            xrLoad.Run(dec.xrContext.Get(), synth);
            pacer.Submitted(t, true); dec.xrContext->Flush(); pacer.Flushed();
            ++r.generated; ++gaps;
        } else { pacer.GenerateFailed(); if (last) ++r.repeated; ++gaps; }
    }
    stop = true; producer.join();
    r.report = pacer.Report(static_cast<double>(txfg::pacing::NowNs() - begin) / 1e9);
    pacer.Stop();
    return r;
}

int main(int argc, char** argv) {
    Options o; const bool bench = argc > 1;
    for (int i = 1; i + 1 < argc; i += 2) {
        const double v = std::atof(argv[i + 1]);
        if (!std::strcmp(argv[i], "--hz")) o.hz = v; else if (!std::strcmp(argv[i], "--fps")) o.fps = v;
        else if (!std::strcmp(argv[i], "--game-ms")) o.gameMs = v; else if (!std::strcmp(argv[i], "--synth")) o.synth = v;
        else if (!std::strcmp(argv[i], "--seconds")) o.seconds = v; else if (!std::strcmp(argv[i], "--width")) o.width = static_cast<UINT>(v);
        else if (!std::strcmp(argv[i], "--height")) o.height = static_cast<UINT>(v); else { std::printf("unknown %s\n", argv[i]); return 2; }
    }
    ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx; D3D_FEATURE_LEVEL fl{};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx))) {
        std::printf("xr_slot_pacer_smoke: no hardware D3D11 device; skipped\n"); return 0;
    }
    xrdecoupled::Device dec;
    if (!dec.Init(dev.Get())) { std::printf("xr_slot_pacer_smoke: no shared D3D11 fence; skipped\n"); return 0; }
    CHECK(dec.EnsureRing(o.width, o.height));
    D3D11_TEXTURE2D_DESC d{}; dec.ring[0].gameTex[0]->GetDesc(&d); d.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> source, target;
    CHECK(SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &source))); CHECK(SUCCEEDED(dec.xrDevice->CreateTexture2D(&d, nullptr, &target)));

    // Oldest finished slot first; the newer one stays pending.
    if (!bench) {
        std::uint64_t first{};
        for (int k = 0; k < 2; ++k) { const int s = dec.AcquireWriteSlot(); dec.PublishSlot(s, dec.SignalGameAndFlush()); if (!k) first = dec.ring[static_cast<std::size_t>(s)].serial; }
        Sleep(50);
        const int a = dec.PromoteReadySlot(0, 50, true); CHECK(a >= 0 && dec.ring[static_cast<std::size_t>(a)].serial == first); dec.FinishReadingSlot(a);
        const int b = dec.PromoteReadySlot(first, 50, true); CHECK(b >= 0 && dec.ring[static_cast<std::size_t>(b)].serial == first + 1); dec.FinishReadingSlot(b);
        CHECK(dec.PromoteReadySlot(first + 1, 0, true) == -1);
    }
    Load game, xr; CHECK(game.Create(dev.Get())); CHECK(xr.Create(dec.xrDevice.Get()));
    if (failures) return 1;
    const double ms = game.MsPerDispatch(dev.Get(), ctx.Get());
    for (const int mode : {static_cast<int>(xrpace::Measure), static_cast<int>(xrpace::On)}) {
        const auto r = Run(dec, ctx.Get(), game, xr, ms, source.Get(), target.Get(), o, mode);
        const auto total = (std::max)(1u, r.native + r.generated + r.repeated);
        std::printf("%s: %.0f Hz, game %.0f fps %.0f ms: native %u generated %u repeated %u (%.1f %% new), history resets %u\n  %s\n",
            mode == xrpace::On ? "scheduler" : "before   ", o.hz, o.fps, o.gameMs, r.native, r.generated, r.repeated,
            100.0 * (total - r.repeated) / total, r.resets, r.report.c_str());
        CHECK(r.native > 0);
        if (!bench) { CHECK(r.native + r.generated > r.repeated); }
    }
    dec.Reset();
    std::printf(failures ? "xr_slot_pacer_smoke: %d FAILED\n" : "xr_slot_pacer_smoke: ok\n", failures);
    return failures ? 1 : 0;
}
