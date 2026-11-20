// See xr_icon.h.
#include "xr_icon.h"
#include <atomic>

namespace xricon {
namespace {
std::atomic<bool> promptShown{false}, actionHeld{false};
}
void SetPrompt(bool shown) { promptShown.store(shown); }
void SetActive(bool held) { actionHeld.store(held); }
}

#ifdef RAPTURE_OPENXR
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <vector>
#include <wrl/client.h>
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr_platform.h>
#include "icon_data.h"

namespace xricon {
namespace {
using Microsoft::WRL::ComPtr;
struct State {
    std::filesystem::path log;
    bool enabled{}, test{}, ready{};
    float sizeDeg{3.8f}, pitchDeg{6.f}, distance{2.f};
    PFN_xrCreateSwapchain CreateSwapchain{};
    PFN_xrEnumerateSwapchainImages EnumerateImages{};
    PFN_xrAcquireSwapchainImage Acquire{};
    PFN_xrWaitSwapchainImage Wait{};
    PFN_xrReleaseSwapchainImage Release{};
    std::array<XrSwapchain, 2> chains{};
    std::array<std::vector<XrSwapchainImageD3D11KHR>, 2> images;
    std::array<ComPtr<ID3D11Texture2D>, 2> sources;
    std::array<bool, 2> uploaded{};
    bool wasShown{};
    long shownFrames{}, trackedFrames{}, shows{};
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

float IniFloat(const std::filesystem::path& ini, const wchar_t* key, float fallback, float lo, float hi)
{
    wchar_t text[32]{};
    GetPrivateProfileStringW(L"RaptureVR", key, L"", text, 32, ini.c_str());
    if (!text[0]) return fallback;
    const float v = static_cast<float>(_wtof(text));
    return v >= lo && v <= hi ? v : fallback;
}

bool Upload(ID3D11DeviceContext* context, int img)
{
    uint32_t index{};
    XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(s.Acquire(s.chains[img], &acquire, &index))) return false;
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = XR_INFINITE_DURATION;
    const bool waited = XR_SUCCEEDED(s.Wait(s.chains[img], &wait));
    if (waited) {
        context->UpdateSubresource(s.sources[img].Get(), 0, nullptr, img ? icondata::Active : icondata::Idle, icondata::Size * 4, 0);
        context->CopyResource(s.images[img][index].texture, s.sources[img].Get());
    }
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    s.Release(s.chains[img], &release);
    if (waited) s.uploaded[img] = true;
    return waited;
}
}

void Configure(const std::filesystem::path& log)
{
    s.log = log;
    const auto ini = log.parent_path() / L"RaptureVR.ini";
    if (!GetPrivateProfileIntW(L"RaptureVR", L"InteractionIcon", 0, ini.c_str())) return;
    s.enabled = true;
    s.test = GetPrivateProfileIntW(L"RaptureVR", L"InteractionIconTest", 0, ini.c_str()) != 0;
    s.sizeDeg = IniFloat(ini, L"InteractionIconSizeDeg", 3.8f, 0.5f, 20.f);
    s.pitchDeg = IniFloat(ini, L"InteractionIconPitchDeg", 6.f, -30.f, 45.f);
    s.distance = IniFloat(ini, L"InteractionIconDistance", 2.f, 0.4f, 15.f);
    Log("xr-icon: requested (size %.1f deg, %.1f deg below gaze, %.2f m, test=%d)\n", s.sizeDeg, s.pitchDeg, s.distance, s.test);
}

bool Enabled() { return s.enabled; }

bool Create(PFN_xrGetInstanceProcAddr get, XrInstance instance, XrSession session, ID3D11Device* device, int64_t format)
{
    if (!s.enabled) return false;
#define LOADFN(var, name) if (XR_FAILED(get(instance, name, reinterpret_cast<PFN_xrVoidFunction*>(&s.var))) || !s.var) { Log("xr-icon: %s missing; icon off\n", name); s.enabled = false; return false; }
    LOADFN(CreateSwapchain, "xrCreateSwapchain") LOADFN(EnumerateImages, "xrEnumerateSwapchainImages")
    LOADFN(Acquire, "xrAcquireSwapchainImage") LOADFN(Wait, "xrWaitSwapchainImage") LOADFN(Release, "xrReleaseSwapchainImage")
#undef LOADFN
    for (int img = 0; img < 2; ++img) {
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        info.format = format;
        info.sampleCount = 1;
        info.width = info.height = icondata::Size;
        info.faceCount = info.arraySize = info.mipCount = 1;
        uint32_t count{};
        if (XR_FAILED(s.CreateSwapchain(session, &info, &s.chains[img])) || XR_FAILED(s.EnumerateImages(s.chains[img], 0, &count, nullptr))) {
            Log("xr-icon: layer image %d failed; icon off\n", img); s.enabled = false; return false;
        }
        s.images[img].resize(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
        if (XR_FAILED(s.EnumerateImages(s.chains[img], count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(s.images[img].data())))) {
            Log("xr-icon: layer images %d failed; icon off\n", img); s.enabled = false; return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = icondata::Size;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = static_cast<DXGI_FORMAT>(format);
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &s.sources[img]))) { Log("xr-icon: source texture %d failed; icon off\n", img); s.enabled = false; return false; }
    }
    s.ready = true;
    Log("xr-icon: ready (hand idle/active %dpx, format %lld)\n", icondata::Size, static_cast<long long>(format));
    return true;
}

int Frame(ID3D11DeviceContext* context, XrSpace view, bool tracked, XrCompositionLayerQuad* out)
{
    if (!s.ready) return 0;
    for (int img = 0; img < 2; ++img) if (!s.uploaded[img]) Upload(context, img);
    const bool shown = tracked && (s.test || promptShown.load()) && s.uploaded[0] && s.uploaded[1];
    if (tracked) ++s.trackedFrames;
    if (shown && !s.wasShown) ++s.shows;
    s.wasShown = shown;
    const DWORD now = GetTickCount();
    if (!s.lastReport) s.lastReport = now;
    if (now - s.lastReport >= 10000) {
        Log("xr-icon: shownFrames=%ld trackedFrames=%ld shows=%ld prompt=%d active=%d\n", s.shownFrames, s.trackedFrames, s.shows,
            promptShown.load() ? 1 : 0, actionHeld.load() ? 1 : 0);
        s.shownFrames = s.trackedFrames = s.shows = 0;
        s.lastReport = now;
    }
    if (!shown) return 0;
    ++s.shownFrames;
    const int img = actionHeld.load() ? 1 : 0;
    const float pitch = -s.pitchDeg * 3.14159265f / 180.f;   // below the gaze: rotate about +X by a negative angle
    *out = {XR_TYPE_COMPOSITION_LAYER_QUAD};
    out->layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;   // premultiplied data
    out->space = view;
    out->eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    out->subImage.swapchain = s.chains[img];
    out->subImage.imageRect.extent = {icondata::Size, icondata::Size};
    // Quad faces the eye: orientation = the same pitch, so it stays perpendicular to the line of sight.
    out->pose.orientation = {std::sin(pitch * 0.5f), 0.f, 0.f, std::cos(pitch * 0.5f)};
    out->pose.position = {0.f, s.distance * std::sin(pitch), -s.distance * std::cos(pitch)};
    const float side = 2.f * s.distance * std::tan(s.sizeDeg * 0.5f * 3.14159265f / 180.f);
    out->size = {side, side};
    return 1;
}
}
#endif
