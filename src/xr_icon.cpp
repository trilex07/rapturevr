// See xr_icon.h.
#include "xr_icon.h"
#include <atomic>

namespace xricon {
namespace {
std::atomic<bool> promptShown{false}, actionHeld{false};
std::atomic<int> promptKind{1};
}
void SetPrompt(bool shown) { promptShown.store(shown); }
void SetActive(bool held) { actionHeld.store(held); }
void SetPromptKind(int kind) { promptKind.store(kind); }
bool PromptShown() { return promptShown.load(); }
int PromptKind() { return promptKind.load(); }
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
#include "vr_panel.h"
#include "xr_input.h"

namespace xricon {
namespace {
using Microsoft::WRL::ComPtr;
struct State {
    std::filesystem::path log;
    bool enabled{}, test{}, ready{};
    float sizeDeg{3.8f}, pitchDeg{12.f}, distance{2.f};   // E049: 12 deg below the gaze (user: "a bit lower")
    bool hintReady{}, hintFailed{};
    int hintRoles{-1};                 // D034: hands/sticks the hint text was drawn for
    bool mirrored{};                   // D034: the hand pictures show a left hand
    int hintW{}, hintH{};
    PFN_xrCreateSwapchain CreateSwapchain{};
    PFN_xrEnumerateSwapchainImages EnumerateImages{};
    PFN_xrAcquireSwapchainImage Acquire{};
    PFN_xrWaitSwapchainImage Wait{};
    PFN_xrReleaseSwapchainImage Release{};
    std::array<XrSwapchain, 3> chains{};   // E049: [2] = button hint (vrpanel::RenderHint)
    std::array<std::vector<XrSwapchainImageD3D11KHR>, 3> images;
    std::array<ComPtr<ID3D11Texture2D>, 3> sources;
    std::array<bool, 3> uploaded{};
    bool wasShown{};
    long shownFrames{}, trackedFrames{}, shows{};
    DWORD lastReport{};
};
State& s = *new State;   // process lifetime
PFN_xrCreateSwapchain hintCreate{};
XrSession hintSession{};
ID3D11Device* hintDevice{};
int64_t hintFormat{};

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
        const unsigned char* picture = img ? icondata::Active : icondata::Idle;
        std::vector<std::uint8_t> flipped;
        if (s.mirrored) { flipped = hands::MirrorPicture(picture, icondata::Size, icondata::Size); picture = flipped.data(); }   // D034
        context->UpdateSubresource(s.sources[img].Get(), 0, nullptr, picture, icondata::Size * 4, 0);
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
    s.pitchDeg = IniFloat(ini, L"InteractionIconPitchDeg", 12.f, -30.f, 45.f);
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
    hintCreate = s.CreateSwapchain; hintSession = session; hintDevice = device; hintFormat = format;
    s.ready = true;
    Log("xr-icon: ready (hand idle/active %dpx, format %lld)\n", icondata::Size, static_cast<long long>(format));
    return true;
}

// E049: the hint image (720x180) is rendered and its swapchain created on first use (the panel skin must be loaded).
// D034: drawn again when the hands or the sticks change.
bool EnsureHint(ID3D11DeviceContext* context, const hands::Roles& roles)
{
    if (s.hintFailed || !vrpanel::SkinLoaded()) return false;
    const int key = (roles.leftHanded() ? 1 : 0) | (roles.swapSticks() ? 2 : 0);
    if (s.hintReady && s.hintRoles == key) return true;
    s.hintReady = false;
    std::vector<std::uint8_t> rgba;
    if (!vrpanel::RenderHint(roles.leftHanded() ? vrpanel::HintR2 : vrpanel::HintL2, vrpanel::TextsFor(roles.leftHanded(), roles.swapSticks()).tiltHint, rgba)) {
        s.hintFailed = true; Log("xr-icon: hint render failed\n"); return false;
    }
    s.hintW = vrpanel::HintWidth; s.hintH = vrpanel::HintHeight;
    uint32_t count{};
    if (s.chains[2] == XR_NULL_HANDLE) {
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        info.format = hintFormat; info.sampleCount = 1; info.width = s.hintW; info.height = s.hintH;
        info.faceCount = info.arraySize = info.mipCount = 1;
        if (XR_FAILED(s.CreateSwapchain(hintSession, &info, &s.chains[2])) || XR_FAILED(s.EnumerateImages(s.chains[2], 0, &count, nullptr))) { s.hintFailed = true; return false; }
        s.images[2].resize(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
        if (XR_FAILED(s.EnumerateImages(s.chains[2], count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(s.images[2].data())))) { s.hintFailed = true; return false; }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = s.hintW; desc.Height = s.hintH; desc.MipLevels = desc.ArraySize = 1; desc.Format = static_cast<DXGI_FORMAT>(hintFormat);
        desc.SampleDesc.Count = 1; desc.Usage = D3D11_USAGE_DEFAULT;
        if (FAILED(hintDevice->CreateTexture2D(&desc, nullptr, &s.sources[2]))) { s.hintFailed = true; return false; }
    }
    uint32_t index{};
    XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(s.Acquire(s.chains[2], &acquire, &index))) { s.hintFailed = true; return false; }
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wait.timeout = XR_INFINITE_DURATION;
    const bool waited = XR_SUCCEEDED(s.Wait(s.chains[2], &wait));
    if (waited) {
        context->UpdateSubresource(s.sources[2].Get(), 0, nullptr, rgba.data(), s.hintW * 4, 0);
        context->CopyResource(s.images[2][index].texture, s.sources[2].Get());
    }
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    s.Release(s.chains[2], &release);
    s.hintReady = waited;
    s.hintRoles = key;
    Log("xr-icon: button hint ready (%dx%d, %s-handed, tilt stick %s) %s\n", s.hintW, s.hintH, roles.leftHanded() ? "left" : "right",
        roles.swapSticks() ? "left" : "right", waited ? "" : "(upload wait failed)");
    return s.hintReady;
}

int Frame(ID3D11DeviceContext* context, XrSpace view, bool tracked, XrCompositionLayerQuad* out)
{
    if (!s.ready) return 0;
    const hands::Roles roles = xrinput::CurrentRoles();
    if (roles.leftHanded() != s.mirrored) { s.mirrored = roles.leftHanded(); s.uploaded[0] = s.uploaded[1] = false; }   // D034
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
    const bool hint = promptKind.load() == 2 && !s.test && EnsureHint(context, roles);
    const int img = hint ? 2 : actionHeld.load() ? 1 : 0;
    const float pitch = -s.pitchDeg * 3.14159265f / 180.f;   // below the gaze: rotate about +X by a negative angle
    *out = {XR_TYPE_COMPOSITION_LAYER_QUAD};
    out->layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;   // premultiplied data
    out->space = view;
    out->eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    out->subImage.swapchain = s.chains[img];
    out->subImage.imageRect.extent = hint ? XrExtent2Di{s.hintW, s.hintH} : XrExtent2Di{icondata::Size, icondata::Size};
    // Quad faces the eye: orientation = the same pitch, so it stays perpendicular to the line of sight.
    out->pose.orientation = {std::sin(pitch * 0.5f), 0.f, 0.f, std::cos(pitch * 0.5f)};
    out->pose.position = {0.f, s.distance * std::sin(pitch), -s.distance * std::cos(pitch)};
    const float side = 2.f * s.distance * std::tan(s.sizeDeg * 0.5f * 3.14159265f / 180.f);
    out->size = hint ? XrExtent2Df{side * 3.2f, side * 3.2f * s.hintH / s.hintW} : XrExtent2Df{side, side};
    return 1;
}
}
#endif
