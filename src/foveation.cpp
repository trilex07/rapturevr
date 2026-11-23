// See foveation.h.
#include "foveation.h"
#include "gpu_prof.h"
#include "fovea_math.h"
#include "vr_settings.h"
#include <Windows.h>
#include <d3d11_1.h>
#include <dxgi.h>
#include <atomic>
#include <mutex>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

namespace fovea {
namespace {
// Minimal NVAPI ABI (public nvapi.h: NV_D3D11_VIEWPORT_SHADING_RATE_DESC_V1, NV_D3D11_VIEWPORTS_SHADING_RATE_DESC_V1,
// NV_D3D11_SHADING_RATE_RESOURCE_VIEW_DESC_V1, NV_D3D1x_GRAPHICS_CAPS_V1); IDs from nvapi_interface.h. Same layout
// the Borderlands 3 VR mod asserts. No NVAPI binary is shipped: nvapi64.dll comes with the NVIDIA driver.
struct ViewportRate { BOOL enabled; int rates[16]; };
struct Rates { std::uint32_t version, count; ViewportRate* viewports; };
struct ViewDesc { std::uint32_t version; DXGI_FORMAT format; int dimension; std::uint32_t mip, first, count; };
struct Caps { std::uint32_t bits; std::uint32_t reserved[7]; };
static_assert(sizeof(ViewportRate) == 68 && sizeof(Rates) == 16 && sizeof(ViewDesc) == 24 && sizeof(Caps) == 32);
using Query = void*(__cdecl*)(std::uint32_t);
using InitFn = int(__cdecl*)();
using CapsFn = int(__cdecl*)(IUnknown*, std::uint32_t, Caps*);
using SetRatesFn = int(__cdecl*)(IUnknown*, Rates*);
using CreateViewFn = int(__cdecl*)(ID3D11Device*, ID3D11Resource*, ViewDesc*, IUnknown**);
using SetViewFn = int(__cdecl*)(IUnknown*, IUnknown*);
// Palette -> NV_PIXEL_SHADING_RATE: 0 -> X1_PER_RASTER_PIXEL (5), 1 -> 1 per 2x2 (8), 2 -> 1 per 4x4 (11).
constexpr int paletteRates[3] = {5, 8, 11};

struct EyeMap {
    static constexpr int slots = 3;    // ring: the slot written is never the one bound in the last two frames
    IUnknown* view[slots]{};
    ID3D11Texture2D* texture[slots]{};
    int current{};
    std::vector<std::uint8_t> tiles;
    std::uint32_t tw{}, th{};
    Tangents rendered{}, lens{};
    bool haveFov{};
    float cx{}, cy{}, inner{}, outer{};
    int builtMode{-1};
    float share{};
    int pal[16]{5, 8, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11};   // E057: viewport palette of this map
    int maskBuilt{-1};     // E061: mask version the tiles were built with
    std::uint32_t maskCulled{};
};

struct State {
    std::filesystem::path log;
    Options options;
    Zones eyeZones, fixedZones;   // E057
    Zones abZones, baseEye, baseFixed;
    std::atomic<float> zoneScale{1.0f};   // E070 perf guard: ring radii x this (1 = as configured)
    bool abZonesOn{};
    bool armed{}, installed{}, failed{};
    int nvStatus{};
    ID3D11Device* device{};            // identity; the game keeps it alive
    ID3D11DeviceContext* context{};    // identity
    SetRatesFn setRates{};
    CreateViewFn createView{};
    SetViewFn setView{};
    std::uint32_t sceneW{}, sceneH{};
    std::uintptr_t backBuffer{};
    EyeMap eyes[2];
    Tangents pendingRendered[2]{}, pendingLens[2]{};
    bool pendingFov[2]{};
    int eye{-1};                        // eye camera current on the render thread this frame
    bool seen[2]{};                     // both eye cameras matched this frame
    bool stereoFrame{};                 // the previous frame matched both eyes: a VR scene frame, not a menu/pause (E035 hmd1)
    long menuFrames{};
    bool applied{};
    int appliedEye{-1};
    DWORD lastRebuild{}, lastReport{};
    // gaze
    float gaze[3]{};
    ULONGLONG gazeTick{};
    long gazeSamples{}, gazeInvalid{};
    // counters since the last report
    long binds{}, resets{}, sceneTargets{}, otherTargets{}, ldrSkipped{}, noEye{}, viewportRebinds{}, mapUpdates{}, frames{},
        framesGaze{}, framesFixed{}, framesEye[2]{};
    std::atomic<int> effective{0};
    // GPU span per frame (gpuTiming): first scene-sized target after an eye camera -> start of Present.
    bool timing{};
    struct Span { ID3D11Query* disjoint{}; ID3D11Query* begin{}; ID3D11Query* end{}; int mode{}; bool open{}, pending{}; } spans[8];
    int spanNext{};
    Span* spanOpen{};
    double gpuSum[3]{};
    long gpuCount[3]{}, gpuLost{};
    double gpuMax[3]{};
    // A/B (abSeconds): selected alternates between 0 and abMode.
    int abMode{};
    int abPhase{-1};
    // E061 mask cull
    std::mutex maskLock;
    std::vector<float> maskLoop[2];     // view-space tangents (guarded by maskLock)
    std::atomic<int> maskVersion{0};    // +1 per new loop or cant change
    std::atomic<float> cant[2][2]{};    // yaw, pitch per eye
    std::vector<float> cantedLoop[2];   // render thread: loop in the rendered frame
    int cantedVersion[2]{-1, -1};
    bool maskAbOff{};                   // E061 FoveationMaskAb: phase B
} s;

void Log(const char* format, ...)
{
    FILE* file{};
    if (s.log.empty() || _wfopen_s(&file, s.log.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

template <class T> void Release(T*& p) { if (p) { p->Release(); p = nullptr; } }

bool GazeFresh() { return s.gazeTick && GetTickCount64() - s.gazeTick <= 150; }

void Reset()
{
    if (!s.applied) return;
    Rates off{sizeof(Rates) | (1u << 16), 0, nullptr};
    const int a = s.setRates(s.context, &off), b = s.setView(s.context, nullptr);
    s.applied = false;
    s.appliedEye = -1;
    ++s.resets;
    if (a || b) { s.failed = true; s.nvStatus = a ? a : b; Log("fovea: NVAPI reset failed (%d %d); foveation off\n", a, b); }
}

int SetViewportRates(unsigned count)
{
    if (!count) count = 1;
    if (count > 16) count = 16;
    ViewportRate v[16]{};
    const int* pal = s.appliedEye >= 0 ? s.eyes[s.appliedEye].pal : nullptr;
    for (unsigned i = 0; i < count; ++i) {
        v[i].enabled = TRUE;
        for (int& r : v[i].rates) r = paletteRates[2];
        if (pal) for (int p = 0; p < 16; ++p) v[i].rates[p] = pal[p];
        else for (int p = 0; p < 3; ++p) v[i].rates[p] = paletteRates[p];
    }
    Rates rates{sizeof(Rates) | (1u << 16), count, v};
    return s.setRates(s.context, &rates);
}

void Apply(int eye)
{
    if (s.applied && s.appliedEye == eye) return;
    EyeMap& map = s.eyes[eye];
    IUnknown* view = map.view[map.current];
    if (!view) { Reset(); return; }
    D3D11_VIEWPORT vp[16]{};
    UINT n = 16;
    s.context->RSGetViewports(&n, vp);
    s.applied = true;   // before the calls: any partial failure gets an explicit reset
    s.appliedEye = eye;
    int r = s.setView(s.context, view);
    if (!r) r = SetViewportRates(n);
    if (r) { s.nvStatus = r; Log("fovea: NVAPI bind failed (%d); foveation off\n", r); Reset(); s.failed = true; return; }
    ++s.binds;
}

bool TextureOf(ID3D11View* view, D3D11_TEXTURE2D_DESC& desc, std::uintptr_t& identity)
{
    if (!view) return false;
    ID3D11Resource* resource{};
    view->GetResource(&resource);
    if (!resource) return false;
    D3D11_RESOURCE_DIMENSION dimension{};
    resource->GetType(&dimension);
    const bool ok = dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D;
    if (ok) static_cast<ID3D11Texture2D*>(resource)->GetDesc(&desc);
    identity = reinterpret_cast<std::uintptr_t>(resource);
    resource->Release();
    return ok && desc.SampleDesc.Count == 1;
}

bool EightBitColour(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        return true;
    default: return false;
    }
}

void TimingBegin(int mode)
{
    if (s.spanOpen) return;
    auto& span = s.spans[s.spanNext];
    if (span.pending) { ++s.gpuLost; span.pending = false; }   // never read back in 8 frames: drop
    if (!span.disjoint) {
        D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        D3D11_QUERY_DESC t{D3D11_QUERY_TIMESTAMP, 0};
        if (FAILED(s.device->CreateQuery(&q, &span.disjoint)) || FAILED(s.device->CreateQuery(&t, &span.begin)) ||
            FAILED(s.device->CreateQuery(&t, &span.end))) {
            Release(span.disjoint); Release(span.begin); Release(span.end);
            s.timing = false;
            Log("fovea: GPU timestamp queries unavailable; timing off\n");
            return;
        }
    }
    s.context->Begin(span.disjoint);
    s.context->End(span.begin);
    span.mode = mode;
    span.open = true;
    s.spanOpen = &span;
    s.spanNext = (s.spanNext + 1) % 8;
}

void TimingEnd()
{
    if (s.spanOpen) {
        s.context->End(s.spanOpen->end);
        s.context->End(s.spanOpen->disjoint);
        s.spanOpen->open = false;
        s.spanOpen->pending = true;
        s.spanOpen = nullptr;
    }
    for (auto& span : s.spans) {
        if (!span.pending) continue;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
        UINT64 a{}, b{};
        if (s.context->GetData(span.disjoint, &d, sizeof d, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
        span.pending = false;
        if (d.Disjoint || !d.Frequency || s.context->GetData(span.begin, &a, sizeof a, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
            s.context->GetData(span.end, &b, sizeof b, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK || b < a) { ++s.gpuLost; continue; }
        const double ms = static_cast<double>(b - a) * 1000.0 / static_cast<double>(d.Frequency);
        const int m = span.mode < 0 ? 0 : span.mode > 2 ? 2 : span.mode;
        s.gpuSum[m] += ms;
        ++s.gpuCount[m];
        if (ms > s.gpuMax[m]) s.gpuMax[m] = ms;
    }
}

bool BuildEye(int index, int mode)
{
    EyeMap& m = s.eyes[index];
    if (!m.haveFov || !s.sceneW || !s.sceneH) return false;
    const std::uint32_t tw = (s.sceneW + 15) / 16, th = (s.sceneH + 15) / 16;
    float cx = 0, cy = 0;
    if (mode == 2) GazeTangent(s.gaze, cx, cy);
    const float zk = s.zoneScale.load(std::memory_order_relaxed);
    const float inner = (mode == 2 ? s.options.eyeInnerDeg : s.options.fixedInnerDeg) * zk;
    const float outer = (mode == 2 ? s.options.eyeOuterDeg : s.options.fixedOuterDeg) * zk;
    Zones zones = mode == 2 ? s.eyeZones : s.fixedZones;
    if (zk != 1.0f) for (int i = 0; i < zones.count; ++i) zones.edgeDeg[i] *= zk;   // E070: tighter rings under GPU load
    const bool sameSize = m.texture[0] && m.tw == tw && m.th == th;
    if (sameSize && m.builtMode == mode && std::fabs(cx - m.cx) < 0.02f && std::fabs(cy - m.cy) < 0.02f && m.inner == inner &&
        m.maskBuilt == s.maskVersion.load())
        return true;
    m.tiles.resize(static_cast<size_t>(tw) * th);
    BuildMapZones(m.tiles.data(), tw, th, s.sceneW, s.sceneH, m.rendered, m.lens, cx, cy, zones);
    ZonePalette(zones, m.pal);
    m.maskBuilt = s.maskVersion.load();
    m.maskCulled = 0;
    if (s.options.maskCull && !s.maskAbOff) {   // E061: tiles outside the runtime's visibility mask are never shaded
        const int version = m.maskBuilt;
        if (s.cantedVersion[index] != version) {
            std::vector<float> loop;
            { std::lock_guard<std::mutex> g(s.maskLock); loop = s.maskLoop[index]; }
            const float c = s.cant[index][0].load(), cp = s.cant[index][1].load();
            std::vector<float>& out = s.cantedLoop[index];
            out.clear();
            for (size_t i = 0; i + 1 < loop.size(); i += 2) {
                float ox, oy;
                if (!ViewToCanted(loop[i], loop[i + 1], c, cp, ox, oy)) { out.clear(); break; }
                out.push_back(ox); out.push_back(oy);
            }
            s.cantedVersion[index] = version;
        }
        const auto& out = s.cantedLoop[index];
        if (out.size() >= 6) {
            m.maskCulled = ApplyMaskCull(m.tiles.data(), tw, th, s.sceneW, s.sceneH, m.rendered, out.data(), static_cast<int>(out.size() / 2),
                                         s.options.maskMarginPx);
            static int logged[2]{};
            if (logged[index] < 4 && (logged[index] == 0 || m.maskCulled)) {
                ++logged[index];
                Log("fovea: mask cull eye%d: loop %zu points, cant %.2f/%.2f deg, culled %u of %u tiles (%.1f %%), margin %.0f px\n", index,
                    out.size() / 2, s.cant[index][0].load() * 57.29578f, s.cant[index][1].load() * 57.29578f, m.maskCulled, tw * th,
                    100.0 * m.maskCulled / (tw * th), s.options.maskMarginPx);
            }
        }
    }
    if (!sameSize) {
        for (int k = 0; k < EyeMap::slots; ++k) { Release(m.view[k]); Release(m.texture[k]); }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = tw; td.Height = th; td.MipLevels = td.ArraySize = 1; td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R8_UINT; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{m.tiles.data(), tw, 0};
        ViewDesc vd{sizeof(ViewDesc) | (1u << 16), DXGI_FORMAT_R8_UINT, 4 /*TEXTURE2D*/, 0, 0, 1};
        for (int k = 0; k < EyeMap::slots; ++k) {
            if (FAILED(s.device->CreateTexture2D(&td, &init, &m.texture[k]))) { Log("fovea: rate texture %ux%u failed\n", tw, th); return false; }
            const int r = s.createView(s.device, m.texture[k], &vd, &m.view[k]);
            if (r || !m.view[k]) { s.nvStatus = r; Log("fovea: CreateShadingRateResourceView failed (%d)\n", r); Release(m.texture[k]); return false; }
        }
        m.current = 0;
        m.tw = tw; m.th = th;
    } else {
        // E035 hmd1: a crash in the NVIDIA driver followed per-frame in-place updates of the bound rate texture (eye
        // tracked). Never rewrite a map the GPU may still read: write the slot not used for the last two frames.
        const int next = (m.current + 1) % EyeMap::slots;
        s.context->UpdateSubresource(m.texture[next], 0, nullptr, m.tiles.data(), tw, 0);
        m.current = next;
    }
    m.cx = cx; m.cy = cy; m.inner = inner; m.outer = outer; m.builtMode = mode;
    m.share = ShadedShareZones(m.tiles.data(), tw * th, zones);
    ++s.mapUpdates;
    return true;
}
}

void Arm(const std::filesystem::path& log, const Options& options)
{
    s.log = log;
    s.options = options;
    s.armed = true;
    // E057 zones: default = the two inner/outer rings (1x1 / 2x2 / 4x4), replaced by a valid ring list.
    auto setup = [&](Zones& z, float inner, float outer, const std::string& text, const char* what) {
        z = Zones{};
        z.edgeDeg[0] = inner; z.edgeDeg[1] = outer;
        z.outsideRate = static_cast<std::uint8_t>(options.outsideRate);
        z.lensCull = options.lensCull;
        if (!text.empty() && !ParseZones(text.c_str(), z)) Log("fovea: %s zones '%s' invalid; inner/outer rings kept\n", what, text.c_str());
        char line[256]; int k = 0;
        for (int i = 0; i < z.count; ++i) k += std::snprintf(line + k, sizeof line - k, "%.0f:%d ", z.edgeDeg[i], z.rate[i]);
        std::snprintf(line + k, sizeof line - k, "*:%d outside:%d lensCull:%.2f", z.rate[z.count], z.outsideRate, z.lensCull);
        Log("fovea: %s zones %s (NV rates: 5 1x1, 6 1x2, 8 2x2, 9 2x4, 11 4x4, 0 cull)\n", what, line);
    };
    setup(s.fixedZones, options.fixedInnerDeg, options.fixedOuterDeg, options.fixedZones, "fixed");
    setup(s.eyeZones, options.eyeInnerDeg, options.eyeOuterDeg, options.eyeZones, "eye");
    s.baseEye = s.eyeZones; s.baseFixed = s.fixedZones;
    if (options.abSeconds && !options.abZones.empty()) {
        setup(s.abZones, options.fixedInnerDeg, options.fixedOuterDeg, options.abZones, "A/B alternative (B)");
        Zones probe = s.abZones;
        s.abZonesOn = ParseZones(options.abZones.c_str(), probe);
    }
    s.timing = options.gpuTiming;
    if (options.gazeMarker) Log("fovea: gaze marker on (eye tracked: white dot/square = gaze, green box = full-rate zone)\n");
    s.abMode = vrsettings::FoveationMode();
    if (options.abSeconds)
        Log("fovea: L3 A/B: selected mode alternates %d <-> 0 every %u s\n", s.abMode, options.abSeconds);
    Log("fovea: armed (selected mode %d; fixed %.0f/%.0f deg, eye %.0f/%.0f deg); installs with the light hooks at the first Present\n",
        vrsettings::FoveationMode(), options.fixedInnerDeg, options.fixedOuterDeg, options.eyeInnerDeg, options.eyeOuterDeg);
}
bool Armed() { return s.armed; }
bool MaskWanted() { return s.armed && s.options.maskCull; }
void SetVisibilityLoop(int eye, const float* xy, int count)
{
    if (eye < 0 || eye > 1 || !xy || count < 0) return;
    { std::lock_guard<std::mutex> g(s.maskLock); s.maskLoop[eye].assign(xy, xy + 2 * count); }
    s.maskVersion.fetch_add(1);
    Log("fovea: visibility mask eye%d: line loop %d points (mask cull %s)\n", eye, count, s.options.maskCull ? "on" : "off");
}
void SetViewCant(int eye, float c, float cp)
{
    if (eye < 0 || eye > 1) return;
    if (std::fabs(s.cant[eye][0].load() - c) < 1e-4f && std::fabs(s.cant[eye][1].load() - cp) < 1e-4f) return;
    s.cant[eye][0].store(c); s.cant[eye][1].store(cp);
    s.maskVersion.fetch_add(1);
}
bool GazeWanted() { return s.armed; }

void SetZoneScale(float k)
{
    k = k < 0.3f ? 0.3f : k > 1.0f ? 1.0f : k;
    s.zoneScale.store(k, std::memory_order_relaxed);
}
float ZoneScale() { return s.zoneScale.load(std::memory_order_relaxed); }
int ActiveMode() { return s.effective.load(std::memory_order_relaxed); }
void RingDegrees(int mode, float& inner, float& outer)
{
    const float k = s.zoneScale.load(std::memory_order_relaxed);   // E070: the perf guard narrows txfg's rings too
    inner = (mode == 2 ? s.options.eyeInnerDeg : s.options.fixedInnerDeg) * k;
    outer = (mode == 2 ? s.options.eyeOuterDeg : s.options.fixedOuterDeg) * k;
}

void Install(ID3D11Device* device, ID3D11DeviceContext* context, IDXGISwapChain*)
{
    if (!s.armed || s.installed || s.failed) return;
    const char* refusal = nullptr;
    HMODULE nv = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto query = nv ? reinterpret_cast<Query>(GetProcAddress(nv, "nvapi_QueryInterface")) : nullptr;
    auto init = query ? reinterpret_cast<InitFn>(query(0x0150e828)) : nullptr;
    auto caps = query ? reinterpret_cast<CapsFn>(query(0x52b1499a)) : nullptr;
    s.setRates = query ? reinterpret_cast<SetRatesFn>(query(0x34f7938f)) : nullptr;
    s.createView = query ? reinterpret_cast<CreateViewFn>(query(0x99ca2dff)) : nullptr;
    s.setView = query ? reinterpret_cast<SetViewFn>(query(0x1b0c2f83)) : nullptr;
    Caps c{};
    if (!nv) refusal = "nvapi64.dll not present (not an NVIDIA driver)";
    else if (!init || !caps || !s.setRates || !s.createView || !s.setView) refusal = "NVAPI VRS functions missing";
    else if ((s.nvStatus = init()) != 0) refusal = "NvAPI_Initialize failed";
    else if ((s.nvStatus = caps(device, sizeof(Caps) | (1u << 16), &c)) != 0) refusal = "NvAPI_D3D1x_GetGraphicsCapabilities failed";
    else if (!((c.bits >> 1) & 1)) refusal = "GPU/driver reports no variable pixel rate shading";
    if (refusal) {
        s.failed = true;
        vrsettings::SetFoveationAvailable(false);
        Log("fovea: REFUSED, %s (status %d); full-rate rendering\n", refusal, s.nvStatus);
        return;
    }
    s.device = device;
    s.context = context;
    s.installed = true;
    vrsettings::SetFoveationAvailable(true);
    Log("fovea: installed on immediate context %p (thread=%lu): NVAPI VRS supported (caps 0x%X)\n", static_cast<void*>(context),
        GetCurrentThreadId(), c.bits);
    // The proxy's startup log is held open while Arm runs, so the options are reported here.
    Log("fovea: start mode %d; fixed %.0f/%.0f deg, eye %.0f/%.0f deg; gpuTiming=%d abSeconds=%u gazeMarker=%d\n", vrsettings::FoveationMode(),
        s.options.fixedInnerDeg, s.options.fixedOuterDeg, s.options.eyeInnerDeg, s.options.eyeOuterDeg, s.timing, s.options.abSeconds,
        s.options.gazeMarker);
}

void SetEye(int eye, float rl, float rr, float ru, float rd, float ll, float lr, float lu, float ld)
{
    if (!s.installed || eye < 0 || eye > 1) return;
    s.eye = eye;
    s.seen[eye] = true;
    ++s.framesEye[eye];
    s.pendingRendered[eye] = {rl, rr, ru, rd};
    s.pendingLens[eye] = {ll, lr, lu, ld};
    s.pendingFov[eye] = ValidTangents(s.pendingRendered[eye]) && ValidTangents(s.pendingLens[eye]);
    // A change of eye inside a frame: the next target bind applies that eye's map.
    if (s.applied && s.appliedEye != eye) Reset();
}

void OnTargets(ID3D11DeviceContext* context, unsigned count, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView* depth)
{
    if (!s.installed || s.failed || context != s.context) return;
    const int mode = s.effective.load(std::memory_order_relaxed);
    if (s.eye < 0) { if (mode && s.applied) ++s.noEye; Reset(); return; }
    // Menus / pause: the cameras match only one eye (E035 hmd1, eyeFrames 0/N) and the frame shows UI text on the
    // cinema screen. Foveation only after a frame that matched both eyes.
    if (!s.stereoFrame) { Reset(); return; }
    if (gpuprof::Enabled() && s.eye >= 0) {   // E057 profile: eye 0 / eye 1 scene starts
        D3D11_TEXTURE2D_DESC pd{}; std::uintptr_t pid{};
        const bool pc = count && views && TextureOf(views[0], pd, pid);
        if ((pc || TextureOf(depth, pd, pid)) && SceneSized(pd.Width, pd.Height, s.sceneW, s.sceneH) && pid != s.backBuffer)
            gpuprof::Stamp(context, s.eye == 0 ? gpuprof::SceneStart : gpuprof::Eye1Start);
        else if (pc && pid == s.backBuffer && s.eye == 1)
            gpuprof::Stamp(context, gpuprof::BackBufferBind);
        if (gpuprof::CensusEnabled()) gpuprof::CensusTargets(context, views, count, depth, s.eye, pc && pid == s.backBuffer);
    }
    if (!mode && !s.timing) return;   // off and not measuring: nothing to do
    D3D11_TEXTURE2D_DESC desc{};
    std::uintptr_t identity{};
    const bool colour = count && views && TextureOf(views[0], desc, identity);
    if (!colour && !TextureOf(depth, desc, identity)) { Reset(); return; }
    if (!SceneSized(desc.Width, desc.Height, s.sceneW, s.sceneH) || identity == s.backBuffer) { ++s.otherTargets; Reset(); return; }
    if (s.timing) TimingBegin(mode);   // first scene target of the frame: GPU span starts here, whatever the mode
    if (!mode) return;
    if (colour && !depth && EightBitColour(desc.Format)) { ++s.ldrSkipped; Reset(); return; }
    ++s.sceneTargets;
    Apply(s.eye);
}

void OnViewports(ID3D11DeviceContext* context, unsigned count, const D3D11_VIEWPORT*)
{
    if (!s.applied || context != s.context || s.failed) return;
    const int r = SetViewportRates(count);
    ++s.viewportRebinds;
    if (r) { s.nvStatus = r; Log("fovea: NVAPI viewport rates failed (%d); foveation off\n", r); Reset(); s.failed = true; }
}

void OnPresent(IDXGISwapChain* chain)
{
    if (!s.installed) return;
    Reset();
    if (s.timing) TimingEnd();
    const bool hadEye = s.eye >= 0;
    if (hadEye && !(s.seen[0] && s.seen[1])) ++s.menuFrames;
    s.stereoFrame = s.seen[0] && s.seen[1];
    s.seen[0] = s.seen[1] = false;
    s.eye = -1;
    ++s.frames;
    DXGI_SWAP_CHAIN_DESC sd{};
    if (chain && SUCCEEDED(chain->GetDesc(&sd))) { s.sceneW = sd.BufferDesc.Width; s.sceneH = sd.BufferDesc.Height; }
    ID3D11Texture2D* back{};
    if (chain && SUCCEEDED(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) && back) {
        s.backBuffer = reinterpret_cast<std::uintptr_t>(back);
        back->Release();
    }
    const DWORD now = GetTickCount();
    int selected = s.failed ? 0 : vrsettings::FoveationMode();
    if (s.options.abSeconds && !s.failed && s.options.maskAb) {
        // E061: mask cull A/B (zones unchanged): A = mask cull on, B = off. Same log line as the zones A/B, so
        // tools/sim_zone_report.py reads it.
        const int phase = static_cast<int>((now / (s.options.abSeconds * 1000u)) % 2u);
        if (phase != s.abPhase) {
            s.abPhase = phase;
            s.maskAbOff = phase == 1;
            s.maskVersion.fetch_add(1);
            Log("fovea: A/B zones -> %s tick=%llu (mask cull %s)\n", phase ? "B" : "A", GetTickCount64(), phase ? "off" : "on");
        }
    } else if (s.options.abSeconds && !s.failed && s.abZonesOn) {
        // E057: zones A/B (mode unchanged): phase 1 = the alternative list for both modes.
        const int phase = static_cast<int>((now / (s.options.abSeconds * 1000u)) % 2u);
        if (phase != s.abPhase) {
            s.abPhase = phase;
            s.eyeZones = phase ? s.abZones : s.baseEye;
            s.fixedZones = phase ? s.abZones : s.baseFixed;
            s.eyes[0].builtMode = s.eyes[1].builtMode = -1;   // rebuild both maps
            Log("fovea: A/B zones -> %s tick=%llu\n", phase ? "B" : "A", GetTickCount64());
        }
    } else if (s.options.abSeconds && !s.failed) {
        const int phase = static_cast<int>((now / (s.options.abSeconds * 1000u)) % 2u);
        selected = phase ? s.abMode : 0;
        if (phase != s.abPhase) { s.abPhase = phase; Log("fovea: A/B phase -> selected %d tick=%llu\n", selected, GetTickCount64()); }
    }
    const bool fresh = GazeFresh();
    int mode = EffectiveMode(selected, fresh);
    for (int e = 0; e < 2; ++e)
        if (s.pendingFov[e]) { s.eyes[e].rendered = s.pendingRendered[e]; s.eyes[e].lens = s.pendingLens[e]; s.eyes[e].haveFov = true; }
    if (mode) {
        // Eye tracked maps follow the gaze at most every 11 ms; fixed maps are rebuilt only on change.
        if (mode != 2 || now - s.lastRebuild >= 11) {
            const bool ok = BuildEye(0, mode) && BuildEye(1, mode);
            if (!ok) mode = 0;
            s.lastRebuild = now;
        }
        if (hadEye) ++(mode == 2 ? s.framesGaze : s.framesFixed);
    }
    s.effective.store(mode, std::memory_order_relaxed);
    if (now - s.lastReport >= 10000) {
        s.lastReport = now;
        Log("fovea: selected=%d effective=%d failed=%d scene=%ux%u frames=%ld eyeFrames=%ld/%ld fixedFrames=%ld gazeFrames=%ld "
            "binds=%ld resets=%ld viewportRebinds=%ld sceneTargets=%ld ldrSkipped=%ld otherTargets=%ld noEye=%ld menuFrames=%ld mapUpdates=%ld "
            "gazeSamples=%ld gazeInvalid=%ld gazeFresh=%d share L=%.2f R=%.2f nv=%d\n",
            selected, mode, s.failed, s.sceneW, s.sceneH, s.frames, s.framesEye[0], s.framesEye[1], s.framesFixed, s.framesGaze,
            s.binds, s.resets, s.viewportRebinds, s.sceneTargets, s.ldrSkipped, s.otherTargets, s.noEye, s.menuFrames, s.mapUpdates,
            s.gazeSamples, s.gazeInvalid, fresh, s.eyes[0].share, s.eyes[1].share, s.nvStatus);
        if (mode && s.eyes[0].haveFov)
            Log("fovea: eye0 rendered(%.3f %.3f %.3f %.3f) lens(%.3f %.3f %.3f %.3f) centre(%.3f %.3f) tiles %ux%u\n",
                s.eyes[0].rendered.l, s.eyes[0].rendered.r, s.eyes[0].rendered.u, s.eyes[0].rendered.d, s.eyes[0].lens.l,
                s.eyes[0].lens.r, s.eyes[0].lens.u, s.eyes[0].lens.d, s.eyes[0].cx, s.eyes[0].cy, s.eyes[0].tw, s.eyes[0].th);
        if (s.timing) {
            Log("fovea-gpu: scene span (first scene target -> Present) off n=%ld mean=%.3f max=%.2f ms | fixed n=%ld mean=%.3f max=%.2f ms | "
                "eye n=%ld mean=%.3f max=%.2f ms | lost=%ld\n",
                s.gpuCount[0], s.gpuCount[0] ? s.gpuSum[0] / s.gpuCount[0] : 0.0, s.gpuMax[0], s.gpuCount[1],
                s.gpuCount[1] ? s.gpuSum[1] / s.gpuCount[1] : 0.0, s.gpuMax[1], s.gpuCount[2],
                s.gpuCount[2] ? s.gpuSum[2] / s.gpuCount[2] : 0.0, s.gpuMax[2], s.gpuLost);
            for (int m = 0; m < 3; ++m) { s.gpuSum[m] = s.gpuMax[m] = 0; s.gpuCount[m] = 0; }
            s.gpuLost = 0;
        }
        s.frames = s.framesEye[0] = s.framesEye[1] = s.framesFixed = s.framesGaze = 0;
        s.binds = s.resets = s.viewportRebinds = s.sceneTargets = s.ldrSkipped = s.otherTargets = s.noEye = s.menuFrames = s.mapUpdates = 0;
        s.gazeSamples = s.gazeInvalid = 0;
    }
}

void SetGaze(const float direction[3], bool valid)
{
    float cx, cy;
    if (valid && direction && GazeTangent(direction, cx, cy)) {
        std::memcpy(s.gaze, direction, sizeof s.gaze);
        s.gazeTick = GetTickCount64();
        ++s.gazeSamples;
    } else {
        ++s.gazeInvalid;
    }
}

namespace {
struct MarkerTarget { ID3D11Texture2D* texture{}; ID3D11RenderTargetView* view{}; bool refused{}; };
MarkerTarget markerTargets[2];
long markersDrawn{};

DXGI_FORMAT ViewFormat(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return f;
    }
}

ID3D11RenderTargetView* MarkerView(int eye, ID3D11Texture2D* texture)
{
    MarkerTarget& t = markerTargets[eye];
    if (t.texture == texture) return t.refused ? nullptr : t.view;
    Release(t.view);
    t = MarkerTarget{};
    t.texture = texture;   // identity only
    D3D11_TEXTURE2D_DESC d{};
    texture->GetDesc(&d);
    D3D11_RENDER_TARGET_VIEW_DESC rd{};
    rd.Format = ViewFormat(d.Format);
    rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    if (!(d.BindFlags & D3D11_BIND_RENDER_TARGET) || d.SampleDesc.Count != 1 || FAILED(s.device->CreateRenderTargetView(texture, &rd, &t.view))) {
        t.refused = true;
        Log("fovea: gaze marker refused for eye %d (texture %ux%u format %d bind 0x%X)\n", eye, d.Width, d.Height, d.Format, d.BindFlags);
        return nullptr;
    }
    return t.view;
}
}

void DrawGazeMarker(ID3D11DeviceContext* context, ID3D11Texture2D* left, ID3D11Texture2D* right)
{
    if (!s.installed || !s.options.gazeMarker || context != s.context || s.effective.load() != 2 || !s.stereoFrame || !GazeFresh()) return;
    ID3D11DeviceContext1* context1{};
    if (FAILED(context->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&context1))) || !context1) return;
    float cx{}, cy{};
    if (GazeTangent(s.gaze, cx, cy)) {
        ID3D11Texture2D* textures[2] = {left, right};
        const float green[4] = {0.1f, 1.f, 0.2f, 1.f}, white[4] = {1.f, 1.f, 1.f, 1.f};
        for (int e = 0; e < 2; ++e) {
            if (!textures[e] || !s.eyes[e].haveFov) continue;
            ID3D11RenderTargetView* view = MarkerView(e, textures[e]);
            if (!view) continue;
            D3D11_TEXTURE2D_DESC d{};
            textures[e]->GetDesc(&d);
            const Tangents& r = s.eyes[e].rendered;
            const auto px = [&](float tx) { return static_cast<LONG>((tx - r.l) / (r.r - r.l) * d.Width); };
            const auto py = [&](float ty) { return static_cast<LONG>((r.u - ty) / (r.u - r.d) * d.Height); };
            const LONG x = px(cx), y = py(cy);
            // Full-rate zone: the tangent box of the inner ring around the gaze (approximation of the circle).
            const float t = std::tan(s.options.eyeInnerDeg * 0.0174533f);
            const LONG zx0 = px(cx - t), zx1 = px(cx + t), zy0 = py(cy + t), zy1 = py(cy - t);
            const LONG k = 4;   // line thickness
            const D3D11_RECT zone[4] = {{zx0, zy0, zx1, zy0 + k}, {zx0, zy1 - k, zx1, zy1}, {zx0, zy0, zx0 + k, zy1}, {zx1 - k, zy0, zx1, zy1}};
            const D3D11_RECT dot[5] = {{x - 6, y - 6, x + 6, y + 6}, {x - 30, y - 30, x + 30, y - 26}, {x - 30, y + 26, x + 30, y + 30},
                                       {x - 30, y - 30, x - 26, y + 30}, {x + 26, y - 30, x + 30, y + 30}};
            context1->ClearView(view, green, zone, 4);
            context1->ClearView(view, white, dot, 5);
            ++markersDrawn;
        }
    }
    context1->Release();
}

const wchar_t* StatusLabel()
{
    if (!s.armed) return L"Not enabled in RaptureVR.ini";
    if (s.failed) return L"Unavailable: no NVIDIA VRS";
    if (!s.installed) return L"Waiting for the game renderer";
    const int selected = vrsettings::FoveationMode();
    if (!selected) return L"Full resolution everywhere";
    if (selected == 2) return GazeFresh() ? L"NVIDIA VRS - live eye tracking" : L"No gaze data - using fixed";
    return L"NVIDIA VRS - fixed (lens centre)";
}
}
