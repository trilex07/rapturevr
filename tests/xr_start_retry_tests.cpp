// Start policy, then (with the path of openxr_loader.dll as argument) the real x64 loader with a fake runtime whose
// headset appears late. No headset, game or GPU. The registry is only read.
#include "xr_start_retry.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
using xr_start::Outcome; using xr_start::Retry; using xr_start::Runtime; using xr_start::Selection;

static PFN_xrGetInstanceProcAddr g_proc;
template <class F> static F Resolve(XrInstance instance, const char* name) {
    PFN_xrVoidFunction fn{}; g_proc(instance, name, &fn); return reinterpret_cast<F>(fn);
}
static XrResult Create(XrInstance* instance) {
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(info.applicationInfo.applicationName, "start-test");
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    return Resolve<PFN_xrCreateInstance>(XR_NULL_HANDLE, "xrCreateInstance")(&info, instance);
}
static XrResult System(XrInstance instance) {
    XrSystemGetInfo info{XR_TYPE_SYSTEM_GET_INFO}; info.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId id{}; return Resolve<PFN_xrGetSystem>(instance, "xrGetSystem")(instance, &info, &id);
}
static void Destroy(XrInstance instance) { Resolve<PFN_xrDestroyInstance>(instance, "xrDestroyInstance")(instance); }

int main(int argc, char** argv) {
    const std::vector<Runtime> two{{L"C:\\vr\\steamxr_win64.json", true}, {L"C:\\vr\\oculus_openxr_64.json", false}};
    {   // Timing: at once, every 3 s, then every 10 s, then the end.
        Retry r; CHECK(r.Due(1000)); r.Failed(Outcome::NoHeadset, true, 1000);
        CHECK(!r.Due(3999) && r.Due(4000)); r.Failed(Outcome::NoHeadset, true, 62000); CHECK(!r.Due(71999) && r.Due(72000));
        r.Failed(Outcome::NoHeadset, true, 1000 + Retry::kGiveUpMs); CHECK(!r.Pending() && !r.Due(~0ull));
    }
    {   // A sleeping headset: the first choice keeps its turns; only a neighbour that already runs is ever tried.
        Retry r; int own = 0, steam = 0;
        for (int i = 0; i < 12; ++i) {
            const auto m = r.Choose(two); CHECK(m != two[1].manifest);
            if (i < 3) CHECK(m.empty());
            m.empty() ? ++own : ++steam; r.Failed(Outcome::NoHeadset, m.empty(), 1000);
        }
        CHECK(own >= 6 && steam >= 4);
    }
    for (const auto outcome : {Outcome::NoHeadset, Outcome::NoRuntime}) { // nothing else runs: never start a second VR system
        Retry r; for (int i = 0; i < 12; ++i) { CHECK(r.Choose({{two[0].manifest, false}, two[1]}).empty()); r.Failed(outcome, true, 1000); }
    }
    {   // The first choice does not even start: a running neighbour gets its turn at once.
        Retry r; CHECK(r.Choose(two).empty()); r.Failed(Outcome::NoRuntime, true, 1000);
        CHECK(r.Choose(two) == two[0].manifest); r.Failed(Outcome::NoHeadset, false, 1000); CHECK(r.Choose(two).empty());
    }
    {   // A refused session is tried a few times only.
        Retry r; for (unsigned i = 0; i < Retry::kMaxRefused; ++i) { CHECK(r.Pending()); r.Failed(Outcome::Refused, true, 1000); }
        CHECK(!r.Pending());
    }
    CHECK(!std::wcscmp(xr_start::HeadsetProcess(L"X:/SteamVR/STEAMXR_WIN64.json"), L"vrserver.exe") && !xr_start::HeadsetProcess(L"other.json"));
    CHECK(xr_start::NameText(L"C:\\Users\\someone\\a.json") == "a.json" && xr_start::NameText(L"") == "system default");
    CHECK(!std::strcmp(xr_start::ResultText(XR_ERROR_FORM_FACTOR_UNAVAILABLE), "headset not connected or asleep"));
    std::printf("active: %s, %s\n", xr_start::NameText(xr_start::ActiveRuntime()).c_str(), xr_start::SoftwareText().c_str());
    for (const auto& other : xr_start::OtherRuntimes(xr_start::ActiveRuntime()))
        std::printf("other: %s running=%d\n", xr_start::NameText(other.manifest).c_str(), other.running);
    if (argc < 2) { std::printf("XR start retry policy PASS (no loader given)\n"); return 0; }

    // Real loader. The fake runtime sits beside this program. Virtual Desktop installs an API layer for every OpenXR
    // program, which needs more of a runtime than the fake one has.
    SetEnvironmentVariableA("DISABLE_XR_APILAYER_VIRTUALDESKTOP_OCULUS_COMPATIBILITY", "1");
    const HMODULE loader = LoadLibraryA(argv[1]); CHECK(loader);
    g_proc = reinterpret_cast<PFN_xrGetInstanceProcAddr>(GetProcAddress(loader, "xrGetInstanceProcAddr")); CHECK(g_proc);
    wchar_t self[MAX_PATH]{}; GetModuleFileNameW(nullptr, self, MAX_PATH); std::wstring dir(self); dir.resize(dir.find_last_of(L'\\') + 1);
    const std::wstring good = dir + L"fake_runtime.json", missing = dir + L"fake_missing.json";
    std::ofstream(good) << "{\"file_format_version\":\"1.0.0\",\"runtime\":{\"library_path\":\".\\\\fake_xr_runtime.dll\"}}";
    std::ofstream(missing) << "{\"file_format_version\":\"1.0.0\",\"runtime\":{\"library_path\":\".\\\\not_there.dll\"}}";
    {   // One attempt that keeps its instance: a second try can never work.
        SetEnvironmentVariableW(L"XR_RUNTIME_JSON", good.c_str());
        XrInstance first{}, second{}; CHECK(XR_SUCCEEDED(Create(&first)) && System(first) == XR_ERROR_FORM_FACTOR_UNAVAILABLE);
        CHECK(XR_FAILED(Create(&second))); Destroy(first);
    }
    {   // Broken first choice, then the running neighbour, whose headset appears later.
        SetEnvironmentVariableW(L"XR_RUNTIME_JSON", missing.c_str());
        Selection respected; Retry failed; failed.Failed(Outcome::NoRuntime, true, 1);
        CHECK(respected.Apply(failed).empty()); // a preset value wins
        wchar_t kept[MAX_PATH]{}; GetEnvironmentVariableW(L"XR_RUNTIME_JSON", kept, MAX_PATH); CHECK(missing == kept);
        XrInstance instance{}; CHECK(XR_FAILED(Create(&instance)));
        Retry r; r.Failed(Outcome::NoRuntime, true, 1000); int attempts = 1; bool ready = false;
        for (ULONGLONG now = 1000; r.Pending() && !ready; now += 500) {
            if (!r.Due(now)) continue;
            if (attempts == 3) SetEnvironmentVariableA("FAKE_XR_HEADSET", "1");
            const auto m = r.Choose({{good, true}});
            SetEnvironmentVariableW(L"XR_RUNTIME_JSON", m.empty() ? missing.c_str() : m.c_str());
            const bool created = XR_SUCCEEDED(Create(&instance)); ready = created && XR_SUCCEEDED(System(instance)); ++attempts;
            if (!ready) { if (created) Destroy(instance); r.Failed(created ? Outcome::NoHeadset : Outcome::NoRuntime, m.empty(), now); }
        }
        CHECK(ready && attempts >= 4 && attempts <= 5); Destroy(instance);
    }
    {   // What a mod does with one Starter: the headset appears after two attempts, and the log says why.
        SetEnvironmentVariableA("FAKE_XR_HEADSET", nullptr); SetEnvironmentVariableW(L"XR_RUNTIME_JSON", good.c_str());
        xr_start::Starter start; XrInstance instance{}; int attempts = 0; std::string line; bool ready = false;
        for (ULONGLONG now = 5000; start.Pending(); now += 1000) {
            if (!start.Due(now)) continue;
            start.Before(); ++attempts;
            CHECK(XR_SUCCEEDED(Create(&instance))); // nothing left over from the last attempt
            const XrResult result = System(instance);
            if (XR_SUCCEEDED(result)) { line = start.Succeeded(); ready = true; break; }
            Destroy(instance); line = start.Failed(Outcome::NoHeadset, result, "headset", now);
            CHECK(line.find("fake_runtime.json") != std::string::npos && line.find("asleep") != std::string::npos);
            CHECK(line.find("Trying again") != std::string::npos);
            if (attempts == 2) SetEnvironmentVariableA("FAKE_XR_HEADSET", "1");
        }
        CHECK(ready && attempts == 3 && line.find("attempt 3: VR session created") != std::string::npos);
        std::printf("%s\n", line.c_str()); Destroy(instance);
    }
    std::printf("XR start retry PASS\n");
    return 0;
}
