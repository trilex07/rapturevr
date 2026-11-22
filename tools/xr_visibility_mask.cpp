// E059: read the runtime's visibility mask (XR_KHR_visibility_mask) for both PRIMARY_STEREO views and print it as
// JSON (view-space tangents on the z = -1 plane, as the extension defines them). Creates an XR session on a D3D11
// device (no swapchain, no frame loop, never begun) only because the extension call needs a session handle.
// Used to check the foveation lens-ellipse cull (FoveationLensCull) against the area the headset really shows.
#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <algorithm>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <vector>

namespace {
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
    const auto has = [&](const char* name) {
        return std::any_of(extensions.begin(), extensions.end(), [&](const auto& e) { return !std::strcmp(e.extensionName, name); });
    };
    if (!has(XR_KHR_D3D11_ENABLE_EXTENSION_NAME)) { std::cerr << "no XR_KHR_D3D11_enable\n"; return 2; }
    if (!has(XR_KHR_VISIBILITY_MASK_EXTENSION_NAME)) { std::cout << "{\"visibilityMask\": false}\n"; return 4; }
    const char* enabled[]{XR_KHR_D3D11_ENABLE_EXTENSION_NAME, XR_KHR_VISIBILITY_MASK_EXTENSION_NAME};
    XrInstanceCreateInfo create{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(create.applicationInfo.applicationName, "RaptureVR visibility mask");
    create.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    create.enabledExtensionCount = 2;
    create.enabledExtensionNames = enabled;
    XrInstance instance{};
    if (!Check(xrCreateInstance(&create, &instance), "xrCreateInstance")) return 2;
    int rc = 2;
    XrSession session{};
    ID3D11Device* device{};
    do {
        XrInstanceProperties runtime{XR_TYPE_INSTANCE_PROPERTIES};
        xrGetInstanceProperties(instance, &runtime);
        XrSystemGetInfo get{XR_TYPE_SYSTEM_GET_INFO};
        get.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        XrSystemId system{};
        if (!Check(xrGetSystem(instance, &get, &system), "xrGetSystem", instance)) { rc = 3; break; }
        XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
        xrGetSystemProperties(instance, system, &properties);
        PFN_xrGetD3D11GraphicsRequirementsKHR requirementsFn{};
        PFN_xrGetVisibilityMaskKHR maskFn{};
        if (!Check(xrGetInstanceProcAddr(instance, "xrGetD3D11GraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&requirementsFn)), "proc", instance)) break;
        if (!Check(xrGetInstanceProcAddr(instance, "xrGetVisibilityMaskKHR", reinterpret_cast<PFN_xrVoidFunction*>(&maskFn)), "proc", instance)) break;
        XrGraphicsRequirementsD3D11KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
        if (!Check(requirementsFn(instance, system, &requirements), "graphics requirements", instance)) break;
        IDXGIFactory1* factory{};
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) break;
        IDXGIAdapter1* adapter{};
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 d{};
            adapter->GetDesc1(&d);
            if (std::memcmp(&d.AdapterLuid, &requirements.adapterLuid, sizeof d.AdapterLuid) == 0) break;
            adapter->Release(); adapter = nullptr;
        }
        factory->Release();
        if (FAILED(D3D11CreateDevice(adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                     D3D11_SDK_VERSION, &device, nullptr, nullptr))) { if (adapter) adapter->Release(); break; }
        if (adapter) adapter->Release();
        XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
        binding.device = device;
        XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO};
        sessionInfo.next = &binding;
        sessionInfo.systemId = system;
        if (!Check(xrCreateSession(instance, &sessionInfo, &session), "xrCreateSession", instance)) break;
        std::cout << "{\n  \"runtime\": " << std::quoted(runtime.runtimeName) << ",\n  \"system\": " << std::quoted(properties.systemName)
                  << ",\n  \"visibilityMask\": true,\n  \"views\": [\n";
        bool ok = true;
        for (uint32_t view = 0; view < 2 && ok; ++view) {
            std::cout << "    {\"view\": " << view;
            const XrVisibilityMaskTypeKHR types[]{XR_VISIBILITY_MASK_TYPE_LINE_LOOP_KHR, XR_VISIBILITY_MASK_TYPE_VISIBLE_TRIANGLE_MESH_KHR,
                                                  XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR};
            const char* names[]{"lineLoop", "visibleMesh", "hiddenMesh"};
            for (int t = 0; t < 3 && ok; ++t) {
                XrVisibilityMaskKHR mask{XR_TYPE_VISIBILITY_MASK_KHR};
                if (!Check(maskFn(session, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, view, types[t], &mask), "xrGetVisibilityMaskKHR count", instance)) { ok = false; break; }
                std::vector<XrVector2f> vertices(mask.vertexCountOutput);
                std::vector<uint32_t> indices(mask.indexCountOutput);
                mask.vertexCapacityInput = mask.vertexCountOutput; mask.vertices = vertices.data();
                mask.indexCapacityInput = mask.indexCountOutput; mask.indices = indices.data();
                if (mask.vertexCountOutput && !Check(maskFn(session, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, view, types[t], &mask), "xrGetVisibilityMaskKHR", instance)) { ok = false; break; }
                std::cout << ", \"" << names[t] << "\": {\"vertices\": [";
                for (size_t i = 0; i < vertices.size(); ++i) std::cout << (i ? "," : "") << '[' << vertices[i].x << ',' << vertices[i].y << ']';
                std::cout << "], \"indices\": [";
                for (size_t i = 0; i < indices.size(); ++i) std::cout << (i ? "," : "") << indices[i];
                std::cout << "]}";
            }
            std::cout << '}' << (view == 0 ? ",\n" : "\n");
        }
        std::cout << "  ]\n}\n";
        rc = ok ? 0 : 2;
    } while (false);
    if (session) xrDestroySession(session);
    if (device) device->Release();
    xrDestroyInstance(instance);
    return rc;
}
