// Standalone hardware query. Creates no XR session, swapchain or rendered layer.
// Uses the existing process/runtime selection; changes no global settings.
#include <Windows.h>
#include <d3d11.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <algorithm>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <vector>

namespace {
struct Instance {
    XrInstance value{XR_NULL_HANDLE};
    ~Instance() { if (value) xrDestroyInstance(value); }
};
bool Check(XrResult result, const char* call, XrInstance instance = XR_NULL_HANDLE)
{
    if (XR_SUCCEEDED(result)) return true;
    char name[XR_MAX_RESULT_STRING_SIZE]{};
    if (instance) xrResultToString(instance, result, name);
    std::cerr << call << " failed: " << result << ' ' << name << '\n';
    return false;
}
}

int main()
{
    uint32_t count{};
    if (!Check(xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr), "enumerate extensions")) return 2;
    std::vector<XrExtensionProperties> extensions(count, {XR_TYPE_EXTENSION_PROPERTIES});
    if (!Check(xrEnumerateInstanceExtensionProperties(nullptr, count, &count, extensions.data()), "enumerate extensions")) return 2;
    const bool d3d = std::any_of(extensions.begin(), extensions.end(), [](const auto& e) {
        return !std::strcmp(e.extensionName, XR_KHR_D3D11_ENABLE_EXTENSION_NAME);
    });
    if (!d3d) { std::cerr << "Runtime does not advertise XR_KHR_D3D11_enable\n"; return 2; }
    const char* enabled[]{XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
    XrInstanceCreateInfo create{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(create.applicationInfo.applicationName, "RaptureVR hardware inventory");
    create.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    create.enabledExtensionCount = 1;
    create.enabledExtensionNames = enabled;
    Instance instance;
    if (!Check(xrCreateInstance(&create, &instance.value), "xrCreateInstance")) return 2;
    XrInstanceProperties runtime{XR_TYPE_INSTANCE_PROPERTIES};
    if (!Check(xrGetInstanceProperties(instance.value, &runtime), "xrGetInstanceProperties", instance.value)) return 2;
    XrSystemGetInfo get{XR_TYPE_SYSTEM_GET_INFO};
    get.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system{};
    if (!Check(xrGetSystem(instance.value, &get, &system), "xrGetSystem", instance.value)) return 3;
    XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
    if (!Check(xrGetSystemProperties(instance.value, system, &properties), "xrGetSystemProperties", instance.value)) return 2;
    PFN_xrGetD3D11GraphicsRequirementsKHR requirementsFn{};
    if (!Check(xrGetInstanceProcAddr(instance.value, "xrGetD3D11GraphicsRequirementsKHR",
        reinterpret_cast<PFN_xrVoidFunction*>(&requirementsFn)), "get graphics requirements function", instance.value)) return 2;
    XrGraphicsRequirementsD3D11KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    if (!Check(requirementsFn(instance.value, system, &requirements), "graphics requirements", instance.value)) return 2;
    if (!Check(xrEnumerateViewConfigurationViews(instance.value, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
        0, &count, nullptr), "enumerate view count", instance.value)) return 2;
    std::vector<XrViewConfigurationView> views(count, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    if (!Check(xrEnumerateViewConfigurationViews(instance.value, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
        count, &count, views.data()), "enumerate views", instance.value)) return 2;
    if (count != 2) { std::cerr << "Expected two primary stereo views\n"; return 2; }
    std::cout << "{\n  \"runtime\": " << std::quoted(runtime.runtimeName)
        << ",\n  \"system\": " << std::quoted(properties.systemName)
        << ",\n  \"adapterLuidHigh\": " << requirements.adapterLuid.HighPart
        << ",\n  \"adapterLuidLow\": " << requirements.adapterLuid.LowPart
        << ",\n  \"minimumD3DFeatureLevel\": " << requirements.minFeatureLevel
        << ",\n  \"views\": [\n";
    for (uint32_t i = 0; i < count; ++i) {
        const auto& v = views[i];
        if (!v.recommendedImageRectWidth || !v.recommendedImageRectHeight) {
            std::cerr << "Runtime returned an invalid recommended view size\n"; return 2;
        }
        const uint32_t targetHeight = static_cast<uint32_t>((uint64_t{v.recommendedImageRectHeight} * 2560 +
            v.recommendedImageRectWidth / 2) / v.recommendedImageRectWidth);
        std::cout << "    {\"eye\": " << i << ", \"recommendedWidth\": " << v.recommendedImageRectWidth
            << ", \"recommendedHeight\": " << v.recommendedImageRectHeight
            << ", \"maxWidth\": " << v.maxImageRectWidth << ", \"maxHeight\": " << v.maxImageRectHeight
            << ", \"fiveKTargetWidth\": 2560, \"fiveKTargetHeight\": " << targetHeight << '}'
            << (i + 1 == count ? "\n" : ",\n");
    }
    std::cout << "  ],\n  \"displayRefreshRateExtension\": " <<
        (std::any_of(extensions.begin(), extensions.end(), [](const auto& e) {
            return !std::strcmp(e.extensionName, "XR_FB_display_refresh_rate");
        }) ? "true" : "false") << ",\n  \"sessionCreated\": false\n}\n";
    return 0;
}
