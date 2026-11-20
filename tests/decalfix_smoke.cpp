// Offline check of the D013 decal repair on both hook paths (N3).
// A synthetic "executable image" is laid out like the pinned game executable at the
// RVAs the repair uses: the verified entry and clear bytes, the thread index, the
// recursion table and the deferred-decal list. A generated stub whose CopyResource
// call returns to image+0x107B087 plays the engine's decal pass (with registered
// unwind data, so the caller chain is found exactly as in the game). The test then
// plays the engine's frame: first eye pass, engine zeroes the count, later state
// calls, second eye pass, Present; and checks what the repair wrote.
//   decalfix_smoke <scratch> light   — light path: no census, no draw hooks
//   decalfix_smoke <scratch> census  — census path (restore at the next draw)
//   decalfix_smoke <scratch> refuse  — one entry byte differs: repair refuses, writes nothing
#include "../src/gfx_probe.h"

#include <Windows.h>
#include <d3d11.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

namespace {
int Fail(const char* message)
{
    fprintf(stderr, "FAIL: %s\n", message);
    return 1;
}

constexpr std::uintptr_t rvaFunction = 0x107AF90, rvaClear = 0x107B0DB, rvaAfterCopy = 0x107B087;
constexpr std::uintptr_t rvaThread = 0x1EFD220, rvaRecurse = 0x1F1A3D8, rvaCount = 0x1EFF580 + 8;
constexpr std::uintptr_t rvaUnwind = 0x107B100, imageSize = 0x1F20000;
// sub rsp,28h; mov rax,[rcx]; call [rax+47*8] (CopyResource); add rsp,28h; ret
constexpr unsigned char stubCode[] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x01, 0xFF, 0x90, 0x78, 0x01, 0x00, 0x00,
                                      0x48, 0x83, 0xC4, 0x28, 0xC3};
constexpr std::uintptr_t rvaStub = rvaAfterCopy - 13;
RUNTIME_FUNCTION stubFunction{};

using Stub = void (*)(ID3D11DeviceContext*, ID3D11Resource*, ID3D11Resource*);

std::uint8_t* MakeImage(bool corrupt)
{
    auto* image = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, imageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    if (!image) return nullptr;
    static const unsigned char entry[] = {0x48, 0x83, 0xEC, 0x38, 0x83, 0x3D, 0x45, 0xEF, 0xE9, 0x00, 0x00, 0x0F, 0x84,
                                          0x94, 0x01, 0x00, 0x00, 0x8B, 0x0D, 0x79, 0x22, 0xE8, 0x00};
    static const unsigned char clear[] = {0xC7, 0x46, 0x08, 0x00, 0x00, 0x00, 0x00};
    std::memcpy(image + rvaFunction, entry, sizeof entry);
    std::memcpy(image + rvaClear, clear, sizeof clear);
    if (corrupt) image[rvaFunction + 5] ^= 0xFF;
    std::memcpy(image + rvaStub, stubCode, sizeof stubCode);
    static const unsigned char unwind[] = {0x01, 0x04, 0x01, 0x00, 0x04, 0x42, 0x00, 0x00};   // UWOP_ALLOC_SMALL 0x28
    std::memcpy(image + rvaUnwind, unwind, sizeof unwind);
    *reinterpret_cast<std::uint32_t*>(image + rvaThread) = 0;
    reinterpret_cast<std::int32_t*>(image + rvaRecurse)[0] = 1;
    stubFunction = {static_cast<DWORD>(rvaStub), static_cast<DWORD>(rvaStub + sizeof stubCode), static_cast<DWORD>(rvaUnwind)};
    if (!RtlAddFunctionTable(&stubFunction, 1, reinterpret_cast<DWORD64>(image))) return nullptr;
    FlushInstructionCache(GetCurrentProcess(), image + rvaStub, sizeof stubCode);
    return image;
}

std::string ReadLog(const std::filesystem::path& path)
{
    std::ifstream file(path);
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 3) return Fail("usage: decalfix_smoke <scratch directory> light|census|refuse");
    const std::wstring mode = argv[2];
    const bool client = mode == L"client";   // D027: light path armed only by a client (foveation), no decal repair
    const bool draws = mode == L"draws";     // E036: draw client next to the foveation client
    const bool light = mode == L"light" || mode == L"refuse" || client || draws, refuse = mode == L"refuse";
    if (!light && mode != L"census") return Fail("unknown mode");
    const std::filesystem::path scratch = std::filesystem::path(argv[1]) / mode;
    std::error_code error;
    std::filesystem::remove_all(scratch, error);
    std::filesystem::create_directories(scratch);
    SetEnvironmentVariableW(L"LOCALAPPDATA", scratch.c_str());

    std::uint8_t* image = MakeImage(refuse);
    if (!image) return Fail("synthetic image");
    auto* count = reinterpret_cast<std::int32_t*>(image + rvaCount);
    const auto stub = reinterpret_cast<Stub>(image + rvaStub);

    FILE* log{};
    const auto logPath = scratch / L"probe.log";
    if (_wfopen_s(&log, logPath.c_str(), L"a") || !log) return Fail("log");
    const bool installed = gfx::InstallPresentProbe(log, logPath);
    fclose(log);
    if (!installed) return Fail("probe not installed");

    const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 64, 32, nullptr, nullptr, nullptr, nullptr);
    DXGI_SWAP_CHAIN_DESC description{};
    description.BufferCount = 1;
    description.BufferDesc.Width = 64;
    description.BufferDesc.Height = 32;
    description.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.OutputWindow = window;
    description.SampleDesc.Count = 1;
    description.Windowed = TRUE;
    IDXGISwapChain* chain{};
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                             &description, &chain, &device, nullptr, &context)))
        return Fail("swap chain");

    const auto makeTexture = [&](UINT bind, D3D11_USAGE usage, UINT cpu) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = 4; d.Height = 4; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1; d.Usage = usage; d.BindFlags = bind; d.CPUAccessFlags = cpu;
        ID3D11Texture2D* texture{};
        device->CreateTexture2D(&d, nullptr, &texture);
        return texture;
    };
    ID3D11Texture2D* source = makeTexture(D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, 0);
    ID3D11Texture2D* normals = makeTexture(D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, 0);
    ID3D11Texture2D* staging = makeTexture(0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
    ID3D11RenderTargetView* view{};
    if (!source || !normals || !staging || FAILED(device->CreateRenderTargetView(source, nullptr, &view))) return Fail("textures");
    const float colour[4]{0.0f, 0.0f, 1.0f, 1.0f};
    context->ClearRenderTargetView(view, colour);

    if (draws) {
        // Both clients on one shadow table: the foveation client keeps RSSetViewports, the draw client sees PS inputs
        // and every draw before the runtime call; a draw it skips never reaches the runtime (no `after`).
        static long viewports, installs, resources, before, after, presents;
        gfx::LightClient c;
        c.viewports = [](ID3D11DeviceContext*, unsigned, const D3D11_VIEWPORT*) { ++viewports; };
        gfx::EnableLightClient(c);
        gfx::DrawClient d;
        d.install = [](ID3D11Device*, ID3D11DeviceContext*) { ++installs; };
        d.psResources = [](unsigned, unsigned, ID3D11ShaderResourceView* const*) { ++resources; };
        d.draw = [](ID3D11DeviceContext*, const gfx::DrawCall& call) { ++before; return call.count == 7; };
        d.after = [](ID3D11DeviceContext*, const gfx::DrawCall&) { ++after; };
        d.present = [](IDXGISwapChain*) { ++presents; };
        gfx::EnableDrawClient(d);
        chain->Present(0, 0);
        const D3D11_VIEWPORT vp{0, 0, 4, 4, 0, 1};
        ID3D11ShaderResourceView* none[1]{};
        context->RSSetViewports(1, &vp);
        context->PSSetShaderResources(0, 1, none);
        context->Draw(3, 0);
        context->Draw(7, 0);      // skipped by the client
        context->DrawInstanced(3, 1, 0, 0);
        chain->Present(0, 0);
        printf("draws: installs=%ld viewports=%ld resources=%ld before=%ld after=%ld presents=%ld\n", installs, viewports, resources,
               before, after, presents);
        if (installs != 1 || viewports != 1 || resources != 1) return Fail("draw client hooks");
        if (before != 3 || after != 2) return Fail("draw client skip");
        if (presents < 1) return Fail("draw client present");
        puts("decalfix_smoke draws: ok");
        return 0;
    }
    if (client) {
        // The client gets install once, every target bind (after the runtime call), viewport changes and Present.
        static long installs, targets, viewports, presents;
        static ID3D11DeviceContext* seen;
        gfx::LightClient c;
        c.install = [](ID3D11Device*, ID3D11DeviceContext* ctx, IDXGISwapChain*) { ++installs; seen = ctx; };
        c.targets = [](ID3D11DeviceContext* ctx, unsigned, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*) {
            ID3D11RenderTargetView* bound{};
            ctx->OMGetRenderTargets(1, &bound, nullptr);   // the runtime call already happened
            if (bound) { ++targets; bound->Release(); }
        };
        c.viewports = [](ID3D11DeviceContext*, unsigned, const D3D11_VIEWPORT*) { ++viewports; };
        c.present = [](IDXGISwapChain*) { ++presents; };
        gfx::EnableLightClient(c);
        chain->Present(0, 0);   // installs; the first present itself runs before the hooks exist
        const D3D11_VIEWPORT vp{0, 0, 4, 4, 0, 1};
        context->OMSetRenderTargets(1, &view, nullptr);
        context->OMSetRenderTargetsAndUnorderedAccessViews(1, &view, nullptr, 1, 0, nullptr, nullptr);
        context->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, nullptr, nullptr, 1, 0, nullptr, nullptr);
        context->RSSetViewports(1, &vp);
        chain->Present(0, 0);
        gfx::DecalFixStats stats;
        const bool repair = gfx::DecalFixState(stats);
        printf("client: installs=%ld targets=%ld viewports=%ld presents=%ld lightHooked=%d repairWanted=%d\n", installs, targets,
               viewports, presents, stats.lightHooked, repair);
        if (installs != 1 || seen != context) return Fail("client install");
        if (targets != 2) return Fail("client target binds (KEEP must be skipped)");
        if (viewports != 1) return Fail("client viewport hook");
        if (presents < 1) return Fail("client present");
        if (repair) return Fail("decal repair armed without being requested");
        if (ReadLog(logPath).find("RSSetViewports (foveation client)") == std::string::npos) return Fail("client install not logged");
        puts("decalfix_smoke client: ok");
        return 0;
    }

    // L1 cost of the light hooks per call (WARP; prints, does not assert): same calls before and after install.
    const auto bench = [&](const char* phase) {
        LARGE_INTEGER f{}, a{}, b{}, c{};
        QueryPerformanceFrequency(&f);
        constexpr int setCalls = 200000, copyCalls = 20000;
        QueryPerformanceCounter(&a);
        for (int i = 0; i < setCalls; ++i) context->OMSetRenderTargets(1, &view, nullptr);
        QueryPerformanceCounter(&b);
        for (int i = 0; i < copyCalls; ++i) context->CopyResource(normals, source);
        context->Flush();
        QueryPerformanceCounter(&c);
        printf("bench %s: OMSetRenderTargets %.1f ns/call, CopyResource(4x4, incl. WARP work) %.1f ns/call\n", phase,
               (b.QuadPart - a.QuadPart) * 1e9 / f.QuadPart / setCalls, (c.QuadPart - b.QuadPart) * 1e9 / f.QuadPart / copyCalls);
    };
    if (mode == L"light") bench("unhooked");
    if (light) {
        gfx::EnableStereoDecalFix();
    } else {
        gfx::CensusOptions options;
        options.stereoDecalFix = true;
        options.frames = 1;
        gfx::EnableCensus(options);
        gfx::EnableStereoDecalFix();   // must be a no-op while the census carries the repair
    }
    gfx::DecalFixUseImageForTest(image);
    void* const runtimeTable = *reinterpret_cast<void**>(context);
    chain->Present(0, 0);   // installs the hooks
    gfx::DecalFixStats stats;
    gfx::DecalFixState(stats);
    if (light != stats.lightHooked) return Fail(light ? "light hooks not installed" : "light hooks installed beside the census");
    if (*reinterpret_cast<void**>(context) == runtimeTable) return Fail("context vtable pointer not switched");
    if (mode == L"light") {
        bench("light-hooked");
        bench("light-hooked-repeat");   // second hooked pass: shows the run-to-run spread
    }

    // "State call" between the engine's zeroing and the second eye pass: what each path restores at.
    const auto stateCall = [&](bool withUav) {
        if (!light) { context->Draw(3, 0); return; }
        if (withUav) context->OMSetRenderTargetsAndUnorderedAccessViews(1, &view, nullptr, 1, 0, nullptr, nullptr);
        else context->OMSetRenderTargets(1, &view, nullptr);
    };

    // Frame 1: two eye renders.
    *count = 3;
    stub(context, normals, source);                     // eye 1 decal pass begins
    if (*count != 3) return Fail("repair wrote during the first pass");
    *count = 0;                                         // engine: mov dword [rsi+8], 0
    stateCall(false);
    gfx::DecalFixState(stats);
    if (refuse) {
        if (!stats.refused || stats.armed || *count != 0) return Fail("refusal: repair armed or wrote the count");
        ID3D11RenderTargetView* bound{};
        context->OMGetRenderTargets(1, &bound, nullptr);
        if (bound != view) return Fail("refusal: OMSetRenderTargets not forwarded");
        bound->Release();
    } else {
        if (!stats.armed || *count != 3 || stats.restores != 1) return Fail("count not restored before the second eye");
        if (light) {
            ID3D11RenderTargetView* bound{};
            context->OMGetRenderTargets(1, &bound, nullptr);
            if (bound != view) return Fail("OMSetRenderTargets not forwarded");
            bound->Release();
        }
        stub(context, normals, source);                 // eye 2 decal pass consumes the list
        *count = 0;
        stateCall(false);
        if (*count != 0) return Fail("restored again after the second pass");
    }
    chain->Present(0, 0);
    gfx::DecalFixState(stats);
    if (!refuse && (stats.framesRepaired != 1 || stats.framesSingle != 0)) return Fail("frame 1 counters");

    // The copy itself must have reached the runtime (non-decal copy to staging also passes through).
    context->CopyResource(staging, normals);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) return Fail("map");
    const auto* pixel = static_cast<const std::uint8_t*>(mapped.pData);
    const bool copied = pixel[0] == 0 && pixel[1] == 0 && pixel[2] == 255 && pixel[3] == 255;
    context->Unmap(staging, 0);
    if (!copied) return Fail("decal-pass CopyResource not forwarded to the runtime");

    if (!refuse) {
        // Frame 2: only one eye render (mono frame): Present finishes what the engine intended.
        *count = 2;
        stub(context, normals, source);
        *count = 0;
        stateCall(true);
        if (*count != 2) return Fail("frame 2 not restored");
        chain->Present(0, 0);
        gfx::DecalFixState(stats);
        if (*count != 0 || stats.framesSingle != 1 || stats.pending) return Fail("single-pass frame not zeroed at Present");

        // Frame 3: empty list; frame 4: a copy that is not the decal pass. Neither may write.
        stub(context, normals, source);
        stateCall(false);
        chain->Present(0, 0);
        *count = 5;
        context->CopyResource(normals, source);
        stateCall(false);
        chain->Present(0, 0);
        gfx::DecalFixState(stats);
        if (*count != 5 || stats.restores != 2 || stats.framesRepaired != 1 || stats.framesSingle != 1)
            return Fail("repair touched an empty list or a non-decal copy");
    }

    const std::string text = ReadLog(logPath);
    if (light) {
        if (text.find("decalfix: light hooks installed") == std::string::npos) return Fail("light install not logged");
        if (text.find("census: installed") != std::string::npos) return Fail("census installed on the light path");
    } else if (text.find("census: installed") == std::string::npos) {
        return Fail("census not installed");
    }
    if (refuse) {
        if (text.find("repair refused, nothing written") == std::string::npos) return Fail("refusal not logged");
    } else {
        const char* armed = light ? "decalfix: code verified, armed (path=light)" : "decalfix: code verified, armed (path=census)";
        if (text.find(armed) == std::string::npos) return Fail("arming not logged with its path");
    }
    gfx::DecalFixState(stats);
    printf("decalfix %ls: repaired=%ld single=%ld restores=%ld setTargetCalls=%ld copyCalls=%ld refused=%d\n", mode.c_str(),
           stats.framesRepaired, stats.framesSingle, stats.restores, stats.setTargetCalls, stats.copyCalls, stats.refused);
    return 0;
}
