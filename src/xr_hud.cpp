// See xr_hud.h.
#include "xr_hud.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <unordered_map>
#include <dxgi.h>
#include <wrl/client.h>

namespace xrhud {
namespace {
using Microsoft::WRL::ComPtr;
struct Canvas {
    bool on{};
    Geometry g;
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11RenderTargetView> rtv;
    unsigned w{}, h{}, srcW{}, srcH{};
    std::atomic<long> frameSerial{0};
    long copiedSerial{};   // text frames drawn / copied into the layer
    std::unordered_map<ID3D11BlendState*, ComPtr<ID3D11BlendState>> blends;
    std::atomic<bool> ready{false};
    long binds{}, failed{};
};
Canvas& c = *new Canvas;   // process lifetime
}

void Configure(bool on, const Geometry& g) { c.on = on; c.g = g; }
bool Wanted() { return c.on; }
bool Ready() { return c.on && c.ready.load(); }

Quad Place(const Geometry& g, double aspectHW, double extend)
{
    const double pi = 3.14159265358979323846;
    const double p = -g.belowDeg * pi / 180.0, d = g.distM;
    const double bandW = 2.0 * d * std::tan(g.widthDeg * 0.5 * pi / 180.0);   // canvas x 0.10..0.90
    const double qw = bandW / 0.8, qh = qw * aspectHW;
    // anchor on the line of sight p below the gaze; quad perpendicular to it (rotation about +X by p)
    const double ax = 0, ay = d * std::sin(p), az = -d * std::cos(p);
    const double upY = std::cos(p), upZ = std::sin(p);
    const double offUp = (g.anchorY - 0.5) * qh, offRight = (0.5 - g.anchorX) * qw;   // B004: the extra canvas width lies on both sides of the eye image (centred text)
    Quad q{};
    q.px = static_cast<float>(ax + offRight);
    q.py = static_cast<float>(ay + upY * offUp);
    q.pz = static_cast<float>(az + upZ * offUp);
    q.qx = static_cast<float>(std::sin(p * 0.5)); q.qy = 0; q.qz = 0; q.qw = static_cast<float>(std::cos(p * 0.5));
    q.w = static_cast<float>(qw * extend); q.h = static_cast<float>(qh);
    return q;
}

bool BindCanvas(ID3D11DeviceContext* context, unsigned eyeW, unsigned eyeH, const D3D11_VIEWPORT& vp, const D3D11_RECT* sc, bool first)
{
    if (!c.on || !eyeW || !eyeH) return false;
    const unsigned ew = 2048, h = static_cast<unsigned>(std::lround(2048.0 * eyeH / eyeW));
    const unsigned w = (static_cast<unsigned>(std::lround(ew * CanvasExtend)) + 7u) & ~7u;   // B004: room on both sides of the eye image (the game's text is centre-aligned)
    if (!c.tex || c.w != w || c.h != h) {
        if (c.tex && c.ready.load()) return false;   // the layer's swapchain has the old size; keep the game's draw
        ComPtr<ID3D11Device> device; context->GetDevice(&device);
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        c.tex.Reset(); c.rtv.Reset();
        if (!device) { c.tex.Reset(); c.rtv.Reset(); ++c.failed; return false; }
        if (FAILED(device->CreateTexture2D(&d, nullptr, &c.tex))) {
            d.MiscFlags = 0;
            if (FAILED(device->CreateTexture2D(&d, nullptr, &c.tex))) { c.tex.Reset(); c.rtv.Reset(); ++c.failed; return false; }
        }
        if (FAILED(device->CreateRenderTargetView(c.tex.Get(), nullptr, &c.rtv))) {
            c.tex.Reset(); c.rtv.Reset(); ++c.failed; return false;
        }
        c.w = w; c.h = h;
    }
    c.srcW = eyeW; c.srcH = eyeH;
    if (first) { const float zero[4]{}; context->ClearRenderTargetView(c.rtv.Get(), zero); }
    ID3D11RenderTargetView* rt = c.rtv.Get();
    context->OMSetRenderTargets(1, &rt, nullptr);
    const double k = static_cast<double>(ew) / eyeW, ox = (w - ew) * 0.5;
    D3D11_VIEWPORT v = vp;
    v.TopLeftX = static_cast<float>(vp.TopLeftX * k + ox); v.TopLeftY = static_cast<float>(vp.TopLeftY * k);
    v.Width = static_cast<float>(vp.Width * k); v.Height = static_cast<float>(vp.Height * k);
    context->RSSetViewports(1, &v);
    if (sc) {
        D3D11_RECT r = *sc;
        auto cl = [](double x, unsigned hi) { return static_cast<LONG>(x < 0 ? 0 : x > hi ? hi : x); };
        r.left = sc->left <= 0 ? 0 : cl(std::floor(sc->left * k + ox), w);
        r.right = sc->right >= static_cast<LONG>(eyeW) ? static_cast<LONG>(w) : cl(std::ceil(sc->right * k + ox), w);   // B004: a full-view scissor opens the extra width on both sides
        r.top = cl(std::floor(sc->top * k), h); r.bottom = cl(std::ceil(sc->bottom * k), h);
        context->RSSetScissorRects(1, &r);
    }
    ++c.binds;
    return true;
}

ID3D11BlendState* CanvasBlend(ID3D11Device* device, ID3D11BlendState* game)
{
    if (!game || !device) return nullptr;
    auto it = c.blends.find(game);
    if (it != c.blends.end()) return it->second.Get();
    D3D11_BLEND_DESC d{}; game->GetDesc(&d);
    auto& t = d.RenderTarget[0];
    if (t.BlendEnable) { t.SrcBlendAlpha = D3D11_BLEND_ONE; t.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; t.BlendOpAlpha = D3D11_BLEND_OP_ADD; }
    t.RenderTargetWriteMask |= D3D11_COLOR_WRITE_ENABLE_ALPHA;
    d.IndependentBlendEnable = FALSE;
    ComPtr<ID3D11BlendState> mine;
    if (FAILED(device->CreateBlendState(&d, &mine))) mine.Reset();
    if (c.blends.size() > 256) c.blends.clear();
    c.blends[game] = mine;
    return mine.Get();
}

void NoteFrameText() { c.frameSerial.fetch_add(1, std::memory_order_release); }
}

#ifdef RAPTURE_OPENXR
#include <vector>
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr_platform.h>

namespace xrhud {
namespace {
struct Layer {
    std::filesystem::path log;
    PFN_xrCreateSwapchain CreateSwapchain{};
    PFN_xrEnumerateSwapchainImages EnumerateImages{};
    PFN_xrAcquireSwapchainImage Acquire{};
    PFN_xrWaitSwapchainImage Wait{};
    PFN_xrReleaseSwapchainImage Release{};
    XrSession session{};
    int64_t format{};
    XrSwapchain chain{};
    std::vector<XrSwapchainImageD3D11KHR> images;
    ComPtr<ID3D11Texture2D> sharedTex;
    ID3D11Texture2D* sharedSrcPtr{};
    unsigned w{}, h{};
    bool chainFailed{};
    long shown{}, copies{}, tracked{};
    DWORD lastReport{};
};
Layer& L = *new Layer;

void Log(const char* format, ...)
{
    if (L.log.empty()) return;
    FILE* file{};
    if (_wfopen_s(&file, L.log.c_str(), L"a") || !file) return;
    va_list a; va_start(a, format); vfprintf(file, format, a); va_end(a);
    fclose(file);
}

bool EnsureChain()
{
    if (L.chain && L.w == c.w && L.h == c.h) return true;
    if (L.chain || L.chainFailed || !c.w) return false;   // one size per session (canvas width fixed at 2048)
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    info.format = L.format; info.sampleCount = 1; info.width = c.w; info.height = c.h;
    info.faceCount = info.arraySize = info.mipCount = 1;
    uint32_t count{};
    if (XR_FAILED(L.CreateSwapchain(L.session, &info, &L.chain)) || XR_FAILED(L.EnumerateImages(L.chain, 0, &count, nullptr))) {
        L.chainFailed = true; Log("xr-hud: text layer swapchain %ux%u failed; text stays in the eye images (HudPlace=1)\n", c.w, c.h); return false;
    }
    L.images.resize(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
    if (XR_FAILED(L.EnumerateImages(L.chain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(L.images.data())))) {
        L.chainFailed = true; Log("xr-hud: text layer images failed\n"); return false;
    }
    L.w = c.w; L.h = c.h;
    Log("xr-hud: text layer %ux%u (canvas of the %ux%u eye image), %.0f deg wide band, %.0f deg below, %.1f m\n", c.w, c.h, c.srcW, c.srcH,
        c.g.widthDeg, c.g.belowDeg, c.g.distM);
    return true;
}
}

void SetLog(const std::filesystem::path& log) { L.log = log; }

bool Create(PFN_xrGetInstanceProcAddr get, XrInstance instance, XrSession session, int64_t format)
{
    if (!c.on) return false;
#define LOADFN(var, name) if (XR_FAILED(get(instance, name, reinterpret_cast<PFN_xrVoidFunction*>(&L.var))) || !L.var) { Log("xr-hud: %s missing; text layer off\n", name); return false; }
    LOADFN(CreateSwapchain, "xrCreateSwapchain") LOADFN(EnumerateImages, "xrEnumerateSwapchainImages")
    LOADFN(Acquire, "xrAcquireSwapchainImage") LOADFN(Wait, "xrWaitSwapchainImage") LOADFN(Release, "xrReleaseSwapchainImage")
#undef LOADFN
    L.session = session; L.format = format;
    c.ready.store(true);
    Log("xr-hud: text layer armed (HudPlace=3: game text -> one head-locked quad, %.0f deg band, %.0f deg below, %.1f m)\n", c.g.widthDeg, c.g.belowDeg, c.g.distM);
    return true;
}

int Frame(ID3D11DeviceContext* context, XrSpace view, bool tracked, XrCompositionLayerQuad* out)
{
    if (!c.ready.load()) return 0;
    if (tracked) ++L.tracked;
    const DWORD now = GetTickCount();
    if (!L.lastReport) L.lastReport = now;
    if (now - L.lastReport >= 10000) {
        Log("xr-hud: shownFrames=%ld copies=%ld trackedFrames=%ld canvasBinds=%ld canvasFailed=%ld\n", L.shown, L.copies, L.tracked, c.binds, c.failed);
        L.shown = L.copies = L.tracked = 0; c.binds = 0; L.lastReport = now;
    }
    const long serial = c.frameSerial.load(std::memory_order_acquire);
    const bool fresh = serial != c.copiedSerial;
    if (!tracked || !fresh || !c.tex) return 0;
    if (!EnsureChain()) return 0;
    uint32_t index{};
    XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(L.Acquire(L.chain, &acquire, &index))) return 0;
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wait.timeout = XR_INFINITE_DURATION;
    bool waited = XR_SUCCEEDED(L.Wait(L.chain, &wait));
    if (waited) {
        ID3D11Texture2D* src = c.tex.Get();
        ComPtr<ID3D11Device> srcDev, dstDev;
        src->GetDevice(&srcDev);
        context->GetDevice(&dstDev);
        if (srcDev && dstDev && srcDev.Get() != dstDev.Get()) {
            if (L.sharedSrcPtr != src) {
                L.sharedTex.Reset();
                L.sharedSrcPtr = src;
                ComPtr<IDXGIResource> dxgi;
                HANDLE h{};
                if (SUCCEEDED(src->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetSharedHandle(&h)) && h) {
                    (void)dstDev->OpenSharedResource(h, IID_PPV_ARGS(&L.sharedTex));
                }
            }
            src = L.sharedTex.Get();
        }
        if (src) context->CopyResource(L.images[index].texture, src);
        else waited = false;
    }
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    L.Release(L.chain, &release);
    if (!waited) return 0;
    c.copiedSerial = serial;
    ++L.copies; ++L.shown;
    const Quad q = Place(c.g, static_cast<double>(c.h) / 2048.0, c.w / 2048.0);
    *out = {XR_TYPE_COMPOSITION_LAYER_QUAD};
    out->layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;   // premultiplied (CanvasBlend)
    out->space = view;
    out->eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    out->subImage.swapchain = L.chain;
    out->subImage.imageRect.extent = {static_cast<int32_t>(c.w), static_cast<int32_t>(c.h)};
    out->pose.orientation = {q.qx, q.qy, q.qz, q.qw};
    out->pose.position = {q.px, q.py, q.pz};
    out->size = {q.w, q.h};
    return 1;
}
}
#endif
