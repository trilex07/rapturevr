// Minimal OpenXR runtime for tests/xr_start_retry_tests.cpp. The headset exists while FAKE_XR_HEADSET is set.
#include <windows.h>
#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <cstring>
static XrResult XRAPI_CALL Extensions(const char*, uint32_t, uint32_t* count, XrExtensionProperties*) { *count = 0; return XR_SUCCESS; }
static XrResult XRAPI_CALL Create(const XrInstanceCreateInfo*, XrInstance* out) { *out = (XrInstance)1; return XR_SUCCESS; }
static XrResult XRAPI_CALL Destroy(XrInstance) { return XR_SUCCESS; }
static XrResult XRAPI_CALL System(XrInstance, const XrSystemGetInfo*, XrSystemId* id) {
    if (!GetEnvironmentVariableA("FAKE_XR_HEADSET", nullptr, 0)) return XR_ERROR_FORM_FACTOR_UNAVAILABLE;
    *id = 7; return XR_SUCCESS;
}
static XrResult XRAPI_CALL Resolve(XrInstance, const char* name, PFN_xrVoidFunction* out) {
    struct { const char* name; PFN_xrVoidFunction fn; } table[] = {
        {"xrEnumerateInstanceExtensionProperties", reinterpret_cast<PFN_xrVoidFunction>(Extensions)},
        {"xrCreateInstance", reinterpret_cast<PFN_xrVoidFunction>(Create)},
        {"xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction>(Destroy)},
        {"xrGetSystem", reinterpret_cast<PFN_xrVoidFunction>(System)},
        {"xrGetInstanceProcAddr", reinterpret_cast<PFN_xrVoidFunction>(Resolve)}};
    for (auto& entry : table) if (!std::strcmp(entry.name, name)) { *out = entry.fn; return XR_SUCCESS; }
    *out = nullptr; return XR_ERROR_FUNCTION_UNSUPPORTED;
}
extern "C" __declspec(dllexport) XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(const XrNegotiateLoaderInfo*, XrNegotiateRuntimeRequest* request) {
    request->runtimeInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
    request->runtimeApiVersion = XR_CURRENT_API_VERSION;
    request->getInstanceProcAddr = Resolve;
    return XR_SUCCESS;
}
