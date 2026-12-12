// See xr_dlss.h (E086): NVIDIA NGX D3D11 DLAA for RaptureVR.
#include "xr_dlss.h"
#include "gaze_dlaa_d3d11.h"
#include "vr_settings.h"
#include <Windows.h>
#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#ifdef RAPTURE_NGX
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_defs.h>
#include <nvsdk_ngx_helpers.h>
#endif

namespace xrdlss {

float Halton(uint32_t index, uint32_t base)
{
    float result = 0.0f;
    float fraction = 1.0f;
    while (index > 0) {
        fraction /= static_cast<float>(base);
        result += fraction * static_cast<float>(index % base);
        index /= base;
    }
    return result;
}

void JitterForFrame(uint64_t frameIndex, uint32_t phaseCount, float& jx, float& jy)
{
    if (phaseCount == 0) { jx = 0.0f; jy = 0.0f; return; }
    const uint32_t phase = static_cast<uint32_t>(frameIndex % phaseCount) + 1u;
    jx = Halton(phase, 2u) - 0.5f;
    jy = Halton(phase, 3u) - 0.5f;
}

char ParsePreset(const char* text)
{
    if (!text || !text[0]) return 'K';
    while (*text == ' ' || *text == '\t') ++text;
    const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(*text)));
    if (c == 'K' || c == 'F' || c == 'J' || c == 'M' || c == 'L' || c == 'E' || c == 'A') return c;
    return 'K';
}

namespace {
using Microsoft::WRL::ComPtr;

// RaptureVR's own project UUID (never impersonate a third-party NVIDIA game ID).
constexpr const char* kProjectId = "7a9c2e41-8b3d-4e52-a10f-6d8e3c4b9a12";

struct Timer {
    ComPtr<ID3D11Query> dis, t0, t1;
    bool pending{};
};

struct Window {
    unsigned evaluated{}, resets{}, fallbacks{}, errors{};
    double gpuSum{}, gpuMax{};
    unsigned gpuN{};
};

#ifdef RAPTURE_NGX
struct EyeHandle {
    NVSDK_NGX_Handle* handle{};
    NVSDK_NGX_Parameter* params{};
    uint32_t width{}, height{};
    char preset{'K'};
    uint64_t frames{};
    bool failed{};
};
#endif

struct State {
    std::filesystem::path log;
    bool configured{};
    char preset{'K'};
    bool jitterEnabled{true};
    bool loggedPreset{};
    std::atomic<bool> failed{false};
    std::atomic<bool> available{false};
    std::mutex mutex;
    ID3D11Device* device{};
    bool initAttempted{};
    bool initialized{};
    bool ready{};
    bool pendingReset{true};
    ComPtr<ID3DDeviceContextState> ctxState;
    gaze_dlaa::Pipeline11 window;
    bool cropFailed{};
    ComPtr<ID3D11Texture2D> outTex[2];
    uint32_t outW{}, outH{};
    DXGI_FORMAT outFmt{DXGI_FORMAT_UNKNOWN};
#ifdef RAPTURE_NGX
    std::array<EyeHandle, 2> eyes{};
#endif
    Timer timers[4];
    unsigned timerNext{};
    Window w;
    uint64_t totEvaluated{}, totResets{}, totFallbacks{}, totErrors{};
    double lastGpuMs{};
    uint32_t lastNgxResult{};
};

State& s = *new State;

void Log(const char* format, ...)
{
    FILE* file{};
    if (s.log.empty() || _wfopen_s(&file, s.log.c_str(), L"a") || !file) return;
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fclose(file);
}

#ifdef RAPTURE_NGX
void NVSDK_CONV NgxLogCallback(const char* /*message*/, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature) {}

bool IsNvidiaDevice(ID3D11Device* device)
{
    if (!device) return false;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || !dxgi ||
        FAILED(dxgi->GetAdapter(&adapter)) || !adapter) return false;
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(adapter->GetDesc(&desc))) return false;
    return desc.VendorId == 0x10DEu;
}

void EnsureContextState(ID3D11Device* device)
{
    if (s.ctxState || !device) return;
    ComPtr<ID3D11Device1> dev1;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dev1))) || !dev1) return;
    const D3D_FEATURE_LEVEL fl = device->GetFeatureLevel();
    dev1->CreateDeviceContextState(0, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, &s.ctxState);
}

struct ContextStateGuard {
    ComPtr<ID3D11DeviceContext1> ctx1;
    ComPtr<ID3DDeviceContextState> prev;
    bool swapped{};
    ContextStateGuard(ID3D11DeviceContext* immediate, ID3DDeviceContextState* state)
    {
        if (!immediate || !state) return;
        if (SUCCEEDED(immediate->QueryInterface(IID_PPV_ARGS(&ctx1))) && ctx1) {
            ctx1->SwapDeviceContextState(state, &prev);
            swapped = true;
        }
    }
    ~ContextStateGuard()
    {
        if (swapped && ctx1 && prev) ctx1->SwapDeviceContextState(prev.Get(), nullptr);
    }
};

unsigned int PresetHintValue(char letter)
{
    switch (letter) {
        case 'E': return NVSDK_NGX_DLSS_Hint_Render_Preset_E;
        case 'F': return NVSDK_NGX_DLSS_Hint_Render_Preset_F;
        case 'J': return NVSDK_NGX_DLSS_Hint_Render_Preset_J;
        case 'K': return NVSDK_NGX_DLSS_Hint_Render_Preset_K;
        case 'L': return NVSDK_NGX_DLSS_Hint_Render_Preset_L;
        case 'M': return NVSDK_NGX_DLSS_Hint_Render_Preset_M;
        case 'A':
        default: return NVSDK_NGX_DLSS_Hint_Render_Preset_Default;
    }
}

void PollTimers(ID3D11DeviceContext* context)
{
    for (auto& t : s.timers) {
        if (!t.pending) continue;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
        UINT64 a{}, b{};
        if (context->GetData(t.dis.Get(), &dj, sizeof dj, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
        if (context->GetData(t.t0.Get(), &a, sizeof a, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
            context->GetData(t.t1.Get(), &b, sizeof b, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
        t.pending = false;
        if (dj.Disjoint || !dj.Frequency || b < a) continue;
        const double ms = static_cast<double>(b - a) * 1000.0 / static_cast<double>(dj.Frequency);
        s.w.gpuSum += ms;
        ++s.w.gpuN;
        if (ms > s.w.gpuMax) s.w.gpuMax = ms;
        s.lastGpuMs = ms;
    }
}

int BeginTimer(ID3D11DeviceContext* context, ID3D11Device* device)
{
    PollTimers(context);
    const unsigned idx = s.timerNext;
    auto& t = s.timers[idx];
    if (t.pending) return -1;
    if (!t.dis) {
        D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        D3D11_QUERY_DESC ts{D3D11_QUERY_TIMESTAMP, 0};
        if (FAILED(device->CreateQuery(&q, &t.dis)) ||
            FAILED(device->CreateQuery(&ts, &t.t0)) ||
            FAILED(device->CreateQuery(&ts, &t.t1))) {
            t = {};
            return -1;
        }
    }
    context->Begin(t.dis.Get());
    context->End(t.t0.Get());
    s.timerNext = (idx + 1u) % 4u;
    return static_cast<int>(idx);
}

void EndTimer(ID3D11DeviceContext* context, int idx)
{
    if (idx < 0 || idx >= 4) return;
    auto& t = s.timers[idx];
    context->End(t.t1.Get());
    context->End(t.dis.Get());
    t.pending = true;
}

bool InitializeLocked(ID3D11Device* device)
{
    if (s.initAttempted) return s.ready && s.device == device;
    s.initAttempted = true;
    if (!IsNvidiaDevice(device)) {
        s.failed.store(true, std::memory_order_release);
        s.available.store(false, std::memory_order_release);
        Log("xr-dlss: non-NVIDIA D3D11 device; DLAA unavailable\n");
        return false;
    }
    s.device = device;
    s.device->AddRef();

    wchar_t exePath[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) {
        s.failed.store(true, std::memory_order_release);
        Log("xr-dlss: GetModuleFileNameW failed; DLAA unavailable\n");
        return false;
    }
    const std::wstring exeDir = std::filesystem::path(exePath).parent_path().wstring();
    std::wstring logDir = s.log.empty() ? exeDir : s.log.parent_path().wstring();
    const wchar_t* searchPaths[2]{exeDir.c_str(), logDir.c_str()};
    const unsigned searchCount = (logDir != exeDir) ? 2u : 1u;

    NVSDK_NGX_FeatureCommonInfo info{};
    info.PathListInfo = {searchPaths, searchCount};
    info.LoggingInfo = {NgxLogCallback, NVSDK_NGX_LOGGING_LEVEL_OFF, false};

    const NVSDK_NGX_Result init = NVSDK_NGX_D3D11_Init_with_ProjectID(
        kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "RaptureVR",
        logDir.c_str(), s.device, &info);
    s.lastNgxResult = static_cast<uint32_t>(init);
    if (NVSDK_NGX_FAILED(init)) {
        s.failed.store(true, std::memory_order_release);
        s.available.store(false, std::memory_order_release);
        Log("xr-dlss: NVSDK_NGX_D3D11_Init_with_ProjectID failed (0x%08X); DLAA unavailable\n",
            static_cast<unsigned>(init));
        return false;
    }
    s.initialized = true;

    NVSDK_NGX_Parameter* caps = nullptr;
    const NVSDK_NGX_Result capRes = NVSDK_NGX_D3D11_GetCapabilityParameters(&caps);
    s.lastNgxResult = static_cast<uint32_t>(capRes);
    int available = 0;
    if (NVSDK_NGX_SUCCEED(capRes) && caps) {
        NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_SuperSampling_Available, &available);
    }
    if (caps) NVSDK_NGX_D3D11_DestroyParameters(caps);

    s.ready = (available != 0);
    s.available.store(s.ready, std::memory_order_release);
    if (!s.ready) {
        s.failed.store(true, std::memory_order_release);
        Log("xr-dlss: NGX initialized but SuperSampling_Available=0 (capRes=0x%08X); DLAA unavailable\n",
            static_cast<unsigned>(capRes));
        return false;
    }
    EnsureContextState(s.device);
    Log("xr-dlss: NVIDIA NGX D3D11 DLAA ready (preset=%c, jitter=%d, searchDir=%ls)\n",
        s.preset, s.jitterEnabled ? 1 : 0, exeDir.c_str());
    return true;
}

void ReleaseEyeLocked(EyeHandle& e)
{
    if (e.handle) { NVSDK_NGX_D3D11_ReleaseFeature(e.handle); e.handle = nullptr; }
    if (e.params) { NVSDK_NGX_D3D11_DestroyParameters(e.params); e.params = nullptr; }
    e.width = e.height = 0;
    e.frames = 0;
}

bool EnsureEyeLocked(ID3D11DeviceContext* context, EyeHandle& e, int eyeIndex, uint32_t w, uint32_t h)
{
    const bool hasCustomLetter = (s.preset != 'K' && s.preset != 'F');
    const char activePreset = hasCustomLetter ? s.preset : (vrsettings::DlssPreset() == 0 ? 'F' : 'K');
    if (e.handle && e.width == w && e.height == h && e.preset == activePreset) return true;
    if (e.failed) return false;
    ReleaseEyeLocked(e);

    const NVSDK_NGX_Result alloc = NVSDK_NGX_D3D11_AllocateParameters(&e.params);
    s.lastNgxResult = static_cast<uint32_t>(alloc);
    if (NVSDK_NGX_FAILED(alloc) || !e.params) {
        e.failed = true;
        Log("xr-dlss: AllocateParameters eye %d failed (0x%08X)\n", eyeIndex, static_cast<unsigned>(alloc));
        return false;
    }

    NVSDK_NGX_Parameter_SetUI(e.params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, PresetHintValue(activePreset));

    NVSDK_NGX_DLSS_Create_Params cp{};
    cp.Feature.InWidth = w;
    cp.Feature.InHeight = h;
    cp.Feature.InTargetWidth = w;
    cp.Feature.InTargetHeight = h;
    cp.Feature.InPerfQualityValue = NVSDK_NGX_PerfQuality_Value_DLAA;
    // Post-tonemap LDR eye images (IsHDR=0), native-res camera motion vectors (MVLowRes),
    // reversed-Z nearness depth (DepthInverted: 1.0 near, 0.0 sky), auto-exposure.
    cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                              NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
                              NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    cp.InEnableOutputSubrects = false;

    const NVSDK_NGX_Result created = NGX_D3D11_CREATE_DLSS_EXT(context, &e.handle, e.params, &cp);
    s.lastNgxResult = static_cast<uint32_t>(created);
    if (NVSDK_NGX_FAILED(created) || !e.handle) {
        ReleaseEyeLocked(e);
        e.failed = true;
        Log("xr-dlss: CREATE_DLSS_EXT DLAA eye %d %ux%u preset=%c failed (0x%08X)\n",
            eyeIndex, w, h, activePreset, static_cast<unsigned>(created));
        return false;
    }
    e.width = w;
    e.height = h;
    e.preset = activePreset;
    e.frames = 0;
    Log("xr-dlss: DLAA eye %d feature created %ux%u (preset=%c [%s], flags=MVLowRes|DepthInverted|AutoExposure)\n",
        eyeIndex, w, h, activePreset, activePreset == 'F' ? "Low" : "High");
    return true;
}

DXGI_FORMAT UnormFormatOf(DXGI_FORMAT fmt)
{
    switch (fmt) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
            return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
    }
}

bool EnsureOutputsLocked(ID3D11Device* device, uint32_t w, uint32_t h, DXGI_FORMAT srcFmt)
{
    const DXGI_FORMAT fmt = UnormFormatOf(srcFmt);
    if (s.outTex[0] && s.outTex[1] && s.outW == w && s.outH == h && s.outFmt == fmt) return true;
    s.window = {};
    s.outTex[0].Reset();
    s.outTex[1].Reset();
    s.outW = s.outH = 0;
    s.outFmt = DXGI_FORMAT_UNKNOWN;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    for (int e = 0; e < 2; ++e) {
        if (FAILED(device->CreateTexture2D(&td, nullptr, &s.outTex[e]))) {
            s.outTex[0].Reset();
            s.outTex[1].Reset();
            Log("xr-dlss: failed to create output texture %ux%u fmt %d\n", w, h, static_cast<int>(fmt));
            return false;
        }
    }
    s.outW = w;
    s.outH = h;
    s.outFmt = fmt;
    return true;
}
#endif
} // namespace

void Configure(const std::filesystem::path& log)
{
    std::lock_guard<std::mutex> lock(s.mutex);
    s.log = log;
    const auto ini = log.parent_path() / L"RaptureVR.ini";
    wchar_t presetW[16]{};
    GetPrivateProfileStringW(L"RaptureVR", L"XrDlssPreset", L"K", presetW, 16, ini.c_str());
    char presetA[16]{};
    for (int i = 0; i < 15 && presetW[i]; ++i) presetA[i] = static_cast<char>(presetW[i]);
    s.preset = ParsePreset(presetA);
    s.jitterEnabled = GetPrivateProfileIntW(L"RaptureVR", L"XrDlssJitter", 1, ini.c_str()) != 0;
    if (s.preset == 'F') vrsettings::SetDlssPreset(0);
    else if (s.preset == 'K') vrsettings::SetDlssPreset(1);
    vrsettings::SetDlssJitter(s.jitterEnabled ? 1 : 0);
    s.configured = true;
    Log("xr-dlss: configured compiled=%d preset=%c (%s) jitter=%d (VrAntiAliasing=%d)\n",
        Compiled() ? 1 : 0, s.preset, vrsettings::DlssPreset() == 0 ? "Low" : "High", vrsettings::DlssJitter(), vrsettings::AntiAliasing());
}

bool Compiled()
{
#ifdef RAPTURE_NGX
    return true;
#else
    return false;
#endif
}

bool Available()
{
#ifdef RAPTURE_NGX
    return !s.failed.load(std::memory_order_acquire);
#else
    return false;
#endif
}

bool JitterWanted()
{
#ifdef RAPTURE_NGX
    return s.configured && vrsettings::DlssJitter() != 0 && !s.failed.load(std::memory_order_acquire) &&
           vrsettings::AntiAliasing() == 3;
#else
    return false;
#endif
}

char ConfiguredPreset()
{
    if (s.preset != 'K' && s.preset != 'F') return s.preset;
    return vrsettings::DlssPreset() == 0 ? 'F' : 'K';
}

bool ProbeDevice(ID3D11Device* device)
{
#ifdef RAPTURE_NGX
    std::lock_guard<std::mutex> lock(s.mutex);
    return InitializeLocked(device);
#else
    (void)device;
    return false;
#endif
}

EvalOutput Evaluate(ID3D11DeviceContext* context, const EvalInput& in)
{
    EvalOutput out{};
#ifdef RAPTURE_NGX
    if (!context || !in.color[0] || !in.color[1]) return out;
    if (s.failed.load(std::memory_order_acquire)) return out;

    std::lock_guard<std::mutex> lock(s.mutex);
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    if (!device || !InitializeLocked(device.Get())) return out;

    if (!in.depth[0] || !in.depth[1] || !in.motion[0] || !in.motion[1]) {
        s.pendingReset = true;
        ++s.w.fallbacks;
        ++s.totFallbacks;
        return out;
    }

    D3D11_TEXTURE2D_DESC cd{};
    in.color[0]->GetDesc(&cd);
    D3D11_TEXTURE2D_DESC cd1{};
    in.color[1]->GetDesc(&cd1);
    if (cd.Width < 64 || cd.Height < 64 || cd.Width != cd1.Width || cd.Height != cd1.Height) {
        s.pendingReset = true;
        ++s.w.fallbacks;
        ++s.totFallbacks;
        return out;
    }

    if (!EnsureOutputsLocked(device.Get(), cd.Width, cd.Height, cd.Format)) {
        ++s.w.errors;
        ++s.totErrors;
        return out;
    }

    ContextStateGuard guard(context, s.ctxState.Get());
    auto& pipe = s.window;
    bool crop = in.area > 0 && !s.cropFailed && guard.swapped;
    gaze_dlaa::Window rect[2]{};
    if (crop) {
        for (int e = 0; e < 2; ++e)
            rect[e] = gaze_dlaa::Place(cd.Width, cd.Height, {in.u[e], in.v[e]}, pipe.previous[e],
                                      in.reset || s.pendingReset, in.area);
        if (pipe.width && (pipe.focus_w != rect[0].w || pipe.focus_h != rect[0].h ||
            pipe.width != cd.Width || pipe.height != cd.Height)) pipe = {};
        if ((!pipe.width && !pipe.Init(device.Get(), cd.Width, cd.Height, rect[0], s.outTex)) ||
            !pipe.Inputs(device.Get(), 0, in.color[0], in.motion[0]) ||
            !pipe.Inputs(device.Get(), 1, in.color[1], in.motion[1])) {
            s.cropFailed = s.pendingReset = true;
            pipe = {};
            crop = false;
            Log("xr-dlss: area resources unavailable, using full DLAA\n");
        }
    }
    const int timerIdx = BeginTimer(context, device.Get());

    const bool doReset = in.reset || s.pendingReset;
    const float dt = (std::isfinite(in.deltaMs) && in.deltaMs > 0.1f && in.deltaMs < 250.f) ? in.deltaMs : 11.111f;

    for (int e = 0; e < 2; ++e) {
        auto& eye = s.eyes[e];
        const auto& a = rect[e];
        if (!EnsureEyeLocked(context, eye, e, crop ? a.w : cd.Width, crop ? a.h : cd.Height)) {
            EndTimer(context, timerIdx);
            ++s.w.errors;
            ++s.totErrors;
            if (crop) {
                s.cropFailed = s.pendingReset = true;
                eye.failed = false;
                ReleaseEyeLocked(eye);
                return {};
            }
            s.failed.store(true, std::memory_order_release);
            s.available.store(false, std::memory_order_release);
            return out;
        }
        NVSDK_NGX_D3D11_DLSS_Eval_Params ep{};
        ep.Feature.pInColor = in.color[e];
        ep.Feature.pInOutput = s.outTex[e].Get();
        ep.pInDepth = in.depth[e];
        ep.pInMotionVectors = in.motion[e];
        ep.InJitterOffsetX = in.jitterX[e];
        ep.InJitterOffsetY = in.jitterY[e];
        ep.InRenderSubrectDimensions = {cd.Width, cd.Height};
        ep.InReset = (doReset || eye.frames == 0) ? 1 : 0;
        if (crop) {
            pipe.Dispatch(context, e, a, false);
            ep.Feature.pInOutput = pipe.focus[e].Get();
            ep.pInMotionVectors = pipe.local_mv[e].Get();
            ep.InColorSubrectBase = ep.InDepthSubrectBase = {a.x,a.y};
            ep.InRenderSubrectDimensions = {a.w,a.h};
            ep.InReset = (a.reset || !eye.frames) ? 1 : 0;
        }
        // eye_depth computes motion = prev_px - cur_px in pixels (+x right, +y down),
        // matching NGX DLSS MVLowRes pixel-space convention directly (scale = 1.0).
        ep.InMVScaleX = 1.0f;
        ep.InMVScaleY = 1.0f;
        ep.InPreExposure = 1.0f;
        ep.InExposureScale = 1.0f;
        ep.InFrameTimeDeltaInMsec = dt;

        const NVSDK_NGX_Result res = NGX_D3D11_EVALUATE_DLSS_EXT(context, eye.handle, eye.params, &ep);
        s.lastNgxResult = static_cast<uint32_t>(res);
        if (NVSDK_NGX_FAILED(res)) {
            EndTimer(context, timerIdx);
            if (crop) {
                ++s.w.errors; ++s.totErrors;
                s.cropFailed = s.pendingReset = true;
                return {};
            }
            eye.failed = true;
            ++s.w.errors;
            ++s.totErrors;
            s.failed.store(true, std::memory_order_release);
            s.available.store(false, std::memory_order_release);
            Log("xr-dlss: EVALUATE_DLSS_EXT eye %d failed (0x%08X); DLAA disabled for this session\n",
                e, static_cast<unsigned>(res));
            return out;
        }
        if (crop) {
            pipe.Dispatch(context, e, a, true, in.jitterX[e], in.jitterY[e]);
            out.windowWidth = a.w; out.windowHeight = a.h;
        }
        pipe.previous[e] = crop ? a : gaze_dlaa::Window{};
        ++eye.frames;
        out.color[e] = s.outTex[e].Get();
    }

    EndTimer(context, timerIdx);
    if (doReset) { ++s.w.resets; ++s.totResets; }
    s.pendingReset = false;
    ++s.w.evaluated;
    ++s.totEvaluated;
    out.ok = true;
    return out;
#else
    (void)context;
    (void)in;
    return out;
#endif
}

void NoteReset()
{
    std::lock_guard<std::mutex> lock(s.mutex);
    s.pendingReset = true;
}

void ReleaseFeatures()
{
    std::lock_guard<std::mutex> lock(s.mutex);
    s.pendingReset = true;
#ifdef RAPTURE_NGX
    s.window = {}; s.cropFailed = false;
    for (auto& e : s.eyes) ReleaseEyeLocked(e);
#endif
    s.outTex[0].Reset();
    s.outTex[1].Reset();
    s.outW = s.outH = 0;
    s.outFmt = DXGI_FORMAT_UNKNOWN;
    for (auto& t : s.timers) t = {};
}

void Report()
{
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.w.evaluated && !s.w.fallbacks && !s.w.errors) return;
    const char curPreset = (s.preset != 'K' && s.preset != 'F') ? s.preset : (vrsettings::DlssPreset() == 0 ? 'F' : 'K');
    Log("xr-dlss: evaluated=%u resets=%u fallbacks=%u errors=%u preset=%c(%s) jitter=%d size=%ux%u GPU pair mean/max %.2f/%.2f ms (n=%u)%s\n",
        s.w.evaluated, s.w.resets, s.w.fallbacks, s.w.errors, curPreset, curPreset == 'F' ? "Low" : "High", vrsettings::DlssJitter(),
        s.outW, s.outH, s.w.gpuN ? s.w.gpuSum / s.w.gpuN : 0.0, s.w.gpuMax, s.w.gpuN,
        s.failed.load(std::memory_order_relaxed) ? " DISABLED" : "");
    s.w = {};
}

Stats ReadStats()
{
    std::lock_guard<std::mutex> lock(s.mutex);
    Stats st{};
    st.compiled = Compiled();
    st.initialized = s.initialized;
    st.available = s.ready && !s.failed.load(std::memory_order_relaxed);
    st.failed = s.failed.load(std::memory_order_relaxed);
    st.preset = (s.preset != 'K' && s.preset != 'F') ? s.preset : (vrsettings::DlssPreset() == 0 ? 'F' : 'K');
    st.evaluated = s.totEvaluated;
    st.resets = s.totResets;
    st.fallbacks = s.totFallbacks;
    st.errors = s.totErrors;
    st.lastGpuMs = s.lastGpuMs;
    st.lastNgxResult = s.lastNgxResult;
    return st;
}
}
