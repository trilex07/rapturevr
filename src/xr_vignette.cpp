// See xr_vignette.h.
#include "xr_vignette.h"
#include <cmath>

namespace xrvignette {
unsigned char AlphaAt(int mode, float tx, float ty)
{
    if (mode <= 0) return 0;
    // Low keeps ~38 deg around the centre clear and reaches 80 % black at 58 deg; High 28 / 48 deg, 95 %.
    const float inner = mode == 1 ? 38.f : 28.f, outer = mode == 1 ? 58.f : 48.f, peak = mode == 1 ? 0.80f : 0.95f;
    const float deg = std::atan(std::sqrt(tx * tx + ty * ty)) * 57.29578f;
    float t = (deg - inner) / (outer - inner);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    const float s = t * t * (3 - 2 * t);   // smoothstep
    return static_cast<unsigned char>(s * peak * 255.f + 0.5f);
}
}

#ifdef RAPTURE_OPENXR
#include <array>
#include <cstdarg>
#include <cstdio>
#include <vector>
#include <wrl/client.h>
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr_platform.h>
#include "pad_input.h"
#include "vr_settings.h"

namespace xrvignette {
namespace {
using Microsoft::WRL::ComPtr;
constexpr int kSize = 512;             // texture side
constexpr float kHalfTan = 2.0f;       // quad covers view tangents -2..2 (PSVR2 rendered FOV reaches ~1.84)
constexpr float kDistance = 1.0f;      // metres
constexpr int kSteps = 6;              // strength steps, one swapchain each
struct State {
    std::filesystem::path log;
    bool ready{};
    PFN_xrCreateSwapchain CreateSwapchain{};
    PFN_xrEnumerateSwapchainImages EnumerateImages{};
    PFN_xrAcquireSwapchainImage Acquire{};
    PFN_xrWaitSwapchainImage Wait{};
    PFN_xrReleaseSwapchainImage Release{};
    std::array<XrSwapchain, kSteps> chains{};
    std::array<std::vector<XrSwapchainImageD3D11KHR>, kSteps> images;
    ComPtr<ID3D11Texture2D> source;
    int uploadedMode{-1};
    float amount{};
    ULONGLONG lastTick{};
    long shownFrames{}, trackedFrames{};
    float peakAmount{};
    DWORD lastReport{};
};
State& s = *new State;   // process lifetime

void Log(const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, s.log.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

bool UploadMode(ID3D11DeviceContext* context, int mode)
{
    std::vector<unsigned char> base(static_cast<size_t>(kSize) * kSize);
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            const float tx = ((x + 0.5f) / kSize * 2 - 1) * kHalfTan, ty = ((y + 0.5f) / kSize * 2 - 1) * kHalfTan;
            base[static_cast<size_t>(y) * kSize + x] = AlphaAt(mode, tx, ty);
        }
    std::vector<unsigned char> rgba(static_cast<size_t>(kSize) * kSize * 4, 0);
    for (int step = 0; step < kSteps; ++step) {
        for (size_t i = 0; i < base.size(); ++i) rgba[i * 4 + 3] = static_cast<unsigned char>(base[i] * (step + 1) / kSteps);   // premultiplied black
        uint32_t index{};
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (XR_FAILED(s.Acquire(s.chains[step], &acquire, &index))) return false;
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = XR_INFINITE_DURATION;
        const bool waited = XR_SUCCEEDED(s.Wait(s.chains[step], &wait));
        if (waited) {
            context->UpdateSubresource(s.source.Get(), 0, nullptr, rgba.data(), kSize * 4, 0);
            context->CopyResource(s.images[step][index].texture, s.source.Get());
        }
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        s.Release(s.chains[step], &release);
        if (!waited) return false;
    }
    s.uploadedMode = mode;
    Log("xr-vignette: mode %d uploaded (%d steps)\n", mode, kSteps);
    return true;
}
}

void Configure(const std::filesystem::path& log) { s.log = log; }

bool Create(PFN_xrGetInstanceProcAddr get, XrInstance instance, XrSession session, ID3D11Device* device, int64_t format)
{
#define LOADFN(var, name) if (XR_FAILED(get(instance, name, reinterpret_cast<PFN_xrVoidFunction*>(&s.var))) || !s.var) { Log("xr-vignette: %s missing; vignette off\n", name); return false; }
    LOADFN(CreateSwapchain, "xrCreateSwapchain") LOADFN(EnumerateImages, "xrEnumerateSwapchainImages")
    LOADFN(Acquire, "xrAcquireSwapchainImage") LOADFN(Wait, "xrWaitSwapchainImage") LOADFN(Release, "xrReleaseSwapchainImage")
#undef LOADFN
    for (int step = 0; step < kSteps; ++step) {
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        info.format = format;
        info.sampleCount = 1;
        info.width = info.height = kSize;
        info.faceCount = info.arraySize = info.mipCount = 1;
        uint32_t count{};
        if (XR_FAILED(s.CreateSwapchain(session, &info, &s.chains[step])) || XR_FAILED(s.EnumerateImages(s.chains[step], 0, &count, nullptr))) {
            Log("xr-vignette: swapchain %d failed; vignette off\n", step); return false;
        }
        s.images[step].resize(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
        if (XR_FAILED(s.EnumerateImages(s.chains[step], count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(s.images[step].data())))) {
            Log("xr-vignette: swapchain images %d failed; vignette off\n", step); return false;
        }
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = kSize;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = static_cast<DXGI_FORMAT>(format);
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &s.source))) { Log("xr-vignette: source texture failed; vignette off\n"); return false; }
    s.ready = true;
    Log("xr-vignette: ready (%dpx, %d steps, start mode %d)\n", kSize, kSteps, vrsettings::VignetteMode());
    return true;
}

int Frame(ID3D11DeviceContext* context, XrSpace view, bool tracked, XrCompositionLayerQuad* out)
{
    if (!s.ready) return 0;
    const int mode = vrsettings::VignetteMode();
    const ULONGLONG now = GetTickCount64();
    const float dt = s.lastTick ? static_cast<float>(now - s.lastTick) / 1000.f : 0.f;
    s.lastTick = now;
    // Fade in within ~0.12 s, out within ~0.4 s.
    const float target = tracked && mode > 0 ? pad::LocomotionAmount() : 0.f;
    const float tau = target > s.amount ? 0.12f : 0.4f;
    const float k = dt > 0 ? 1.f - std::exp(-dt / tau) : 1.f;
    s.amount += (target - s.amount) * k;
    if (s.amount > s.peakAmount) s.peakAmount = s.amount;
    if (tracked) ++s.trackedFrames;
    const DWORD tick = GetTickCount();
    if (!s.lastReport) s.lastReport = tick;
    if (tick - s.lastReport >= 10000) {
        if (mode > 0 || s.shownFrames) Log("xr-vignette: mode=%d shownFrames=%ld trackedFrames=%ld peak=%.2f\n", mode, s.shownFrames, s.trackedFrames, s.peakAmount);
        s.shownFrames = s.trackedFrames = 0;
        s.peakAmount = 0;
        s.lastReport = tick;
    }
    if (mode <= 0 || !tracked) return 0;
    if (s.uploadedMode != mode && !UploadMode(context, mode)) return 0;
    const int step = static_cast<int>(s.amount * kSteps + 0.5f);
    if (step <= 0) return 0;
    ++s.shownFrames;
    *out = {XR_TYPE_COMPOSITION_LAYER_QUAD};
    out->layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;   // premultiplied data
    out->space = view;
    out->eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    out->subImage.swapchain = s.chains[(step > kSteps ? kSteps : step) - 1];
    out->subImage.imageRect.extent = {kSize, kSize};
    out->pose.orientation = {0.f, 0.f, 0.f, 1.f};
    out->pose.position = {0.f, 0.f, -kDistance};
    out->size = {2 * kHalfTan * kDistance, 2 * kHalfTan * kDistance};
    return 1;
}
}
#endif
