// Diagnostic entry only. No render hooks, camera writes, or XR initialization.
#include <Windows.h>
#include <dinput.h>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>

namespace {
HMODULE selfModule{};
std::once_flag realOnce, diagnosticOnce;
HMODULE realModule{};

FARPROC Resolve(const char* name)
{
    std::call_once(realOnce, [] {
        wchar_t directory[MAX_PATH]{};
        const UINT size = GetSystemDirectoryW(directory, MAX_PATH);
        if (size && size < MAX_PATH) {
            const auto path = std::filesystem::path(directory) / L"dinput8.dll";
            realModule = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
    });
    return realModule ? GetProcAddress(realModule, name) : nullptr;
}

void Diagnose()
{
    std::call_once(diagnosticOnce, [] {
        // Called from an exported input function, after loader initialization.
        // Best-effort diagnostics must never prevent native input forwarding.
        try {
            wchar_t path[32768]{};
            const DWORD count = GetModuleFileNameW(selfModule, path, 32768);
            if (!count || count >= 32768) return;
            const auto folder = std::filesystem::path(path).parent_path();
            const auto ini = folder / L"RaptureVR.ini";
            const int safeMode = GetPrivateProfileIntW(L"RaptureVR", L"SafeMode", 1, ini.c_str());
            FILE* file{};
            if (_wfopen_s(&file, (folder / L"RaptureVR.log").c_str(), L"a") || !file) return;
            SYSTEMTIME now{};
            GetSystemTime(&now);
            fprintf(file, "%04u-%02u-%02uT%02u:%02u:%02uZ RaptureVR 0.0.1 diagnostic entry pid=%lu SafeMode=%d\n",
                    now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
                    GetCurrentProcessId(), safeMode);
            fprintf(file, "No hooks enabled; native input forwarded; stereo/tracking NOT implemented.\n");
            const wchar_t* names[] = {L"Rapture_Release.exe", L"d3d11.dll", L"dxgi.dll", L"openxr_loader.dll"};
            for (const auto name : names) {
                const HMODULE handle = GetModuleHandleW(name);
                fprintf(file, "module=%ls loaded=%d\n", name, handle != nullptr);
            }
            fprintf(file, "SafeMode=0 does not activate any experimental feature in this build.\n");
            fclose(file);
        } catch (...) {
            // Logging failure is non-fatal for the game.
        }
    });
}
}

extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE instance, DWORD version, REFIID iid,
                                             LPVOID* output, LPUNKNOWN outer)
{
    using Fn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    const auto fn = reinterpret_cast<Fn>(Resolve("DirectInput8Create"));
    Diagnose();
    return fn ? fn(instance, version, iid, output, outer) : E_FAIL;
}
extern "C" HRESULT WINAPI DllCanUnloadNow()
{
    using Fn = HRESULT(WINAPI*)();
    const auto fn = reinterpret_cast<Fn>(Resolve("DllCanUnloadNow"));
    return fn ? fn() : S_FALSE;
}
extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, LPVOID* output)
{
    using Fn = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);
    const auto fn = reinterpret_cast<Fn>(Resolve("DllGetClassObject"));
    return fn ? fn(clsid, iid, output) : CLASS_E_CLASSNOTAVAILABLE;
}
extern "C" HRESULT WINAPI DllRegisterServer()
{
    using Fn = HRESULT(WINAPI*)();
    const auto fn = reinterpret_cast<Fn>(Resolve("DllRegisterServer"));
    return fn ? fn() : E_NOTIMPL;
}
extern "C" HRESULT WINAPI DllUnregisterServer()
{
    using Fn = HRESULT(WINAPI*)();
    const auto fn = reinterpret_cast<Fn>(Resolve("DllUnregisterServer"));
    return fn ? fn() : E_NOTIMPL;
}
BOOL WINAPI DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) selfModule = module;
    return TRUE;
}
