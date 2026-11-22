// See psvr2_triggers.h.
#include "psvr2_triggers.h"
#include <Windows.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace psvr2 {
namespace {
using LoaderGetModuleFn = void* (*)();
using InitFn = int (*)();
using DriverActiveFn = bool (*)();
using SetTriggerFn = int (*)(uint8_t controller, const haptics::TriggerCommand& command);   // 0 left, 1 right

std::filesystem::path logPath;
std::wstring loaderPath = L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\PlayStation VR2 App\\PSVR2Toolkit\\CAPIApps-Windows\\psvr2_toolkit_capi_loader.dll";
bool enabled{true};
std::atomic<bool> started{false};
std::atomic<int> status{0};
InitFn initFn{};
DriverActiveFn activeFn{};
SetTriggerFn setFn{};

std::mutex wantLock;
haptics::TriggerCommand want[2]{};
const char* wantWhy[2]{"start", "start"};
unsigned long long wantSerial{1};
haptics::TriggerCommand burst{};
unsigned long long burstUntil{}, burstSerial{};

void Log(const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, logPath.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

// The toolkit may fault when its driver side is gone: never let that reach the game.
int SafeInit() { __try { return initFn(); } __except (EXCEPTION_EXECUTE_HANDLER) { return -100; } }
bool SafeActive() { __try { return activeFn(); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
int SafeSet(uint8_t controller, const haptics::TriggerCommand& c) { __try { return setFn(controller, c); } __except (EXCEPTION_EXECUTE_HANDLER) { return -100; } }

bool Load()
{
    HMODULE loader = LoadLibraryExW(loaderPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!loader) {
        Log("triggers: PSVR2 Toolkit loader not found (%ls, error %lu); adaptive triggers off, everything else unchanged\n", loaderPath.c_str(), GetLastError());
        return false;
    }
    const auto getModule = reinterpret_cast<LoaderGetModuleFn>(GetProcAddress(loader, "psvr2_toolkit_loader_get_module_handle"));
    void* module{};
    if (getModule) { __try { module = getModule(); } __except (EXCEPTION_EXECUTE_HANDLER) { module = nullptr; } }
    const HMODULE capi = static_cast<HMODULE>(module);
    if (!capi) { Log("triggers: PSVR2 Toolkit C API module unavailable; adaptive triggers off\n"); return false; }
    initFn = reinterpret_cast<InitFn>(GetProcAddress(capi, "psvr2_toolkit_init"));
    activeFn = reinterpret_cast<DriverActiveFn>(GetProcAddress(capi, "psvr2_toolkit_get_driver_active"));
    setFn = reinterpret_cast<SetTriggerFn>(GetProcAddress(capi, "psvr2_toolkit_set_trigger_effect"));
    if (!initFn || !activeFn || !setFn) { Log("triggers: PSVR2 Toolkit exports missing; adaptive triggers off\n"); return false; }
    const int r = SafeInit();
    Log("triggers: PSVR2 Toolkit loaded in-process, init -> %d (0 = ok)\n", r);
    return r == 0;
}

const char* ModeName(int mode) { return mode == 0 ? "off" : mode == 1 ? "feedback" : mode == 2 ? "weapon" : mode == 3 ? "vibration" : "?"; }

DWORD WINAPI Worker(LPVOID)
{
    if (!Load()) { status.store(-1); return 0; }
    bool waitingLogged{};
    haptics::TriggerCommand applied[2]{};
    bool known{};
    unsigned long long lastSend{}, appliedSerial{}, appliedBurst{};
    unsigned long long sends{}, fails{}, lastReport = GetTickCount64();
    for (;;) {
        Sleep(30);
        const unsigned long long now = GetTickCount64();
        if (!SafeActive()) {
            if (!waitingLogged) Log("triggers: PSVR2 driver not active (SteamVR + PSVR2 Toolkit driver); waiting\n");
            waitingLogged = true;
            status.store(2);
            known = false;
            Sleep(1970);
            continue;
        }
        if (waitingLogged || status.load() != 1) { Log("triggers: PSVR2 driver active\n"); waitingLogged = false; status.store(1); }
        haptics::TriggerCommand target[2];
        const char* why[2];
        unsigned long long serial, bSerial;
        bool inBurst;
        {
            std::lock_guard<std::mutex> guard(wantLock);
            inBurst = burstUntil && now < burstUntil;
            for (int i = 0; i < 2; ++i) { target[i] = inBurst ? burst : want[i]; why[i] = inBurst ? "memory scene" : wantWhy[i]; }
            serial = wantSerial;
            bSerial = burstSerial;
            if (burstUntil && now >= burstUntil) burstUntil = 0;
        }
        const bool changed = !known || target[0] != applied[0] || target[1] != applied[1];
        if (!changed && now - lastSend < 2000) continue;
        const int rl = SafeSet(0, target[0]), rr = SafeSet(1, target[1]);
        ++sends;
        if (rl != 0 || rr != 0) ++fails;
        if (changed || serial != appliedSerial || bSerial != appliedBurst)
            Log("triggers: L2 %s (%d,%d) R2 %s (%d,%d) [%s / %s] -> %d,%d tick=%llu\n", ModeName(target[0].mode), target[0].data[0], target[0].data[1],
                ModeName(target[1].mode), target[1].data[0], target[1].data[1], why[0], why[1], rl, rr, now);
        applied[0] = target[0];
        applied[1] = target[1];
        appliedSerial = serial;
        appliedBurst = bSerial;
        known = true;
        lastSend = now;
        if (now - lastReport >= 60000) { Log("triggers: %llu sends in 60 s, %llu failed\n", sends, fails); sends = fails = 0; lastReport = now; }
    }
}
}

void Configure(const std::filesystem::path& log, const std::filesystem::path& ini)
{
    logPath = log;
    enabled = GetPrivateProfileIntW(L"RaptureVR", L"AdaptiveTriggers", 1, ini.c_str()) != 0;
    wchar_t path[MAX_PATH]{};
    GetPrivateProfileStringW(L"RaptureVR", L"Psvr2ToolkitLoader", L"", path, MAX_PATH, ini.c_str());
    if (path[0]) loaderPath = path;
}
void Start()
{
    if (!enabled) { Log("triggers: AdaptiveTriggers=0, PSVR2 Toolkit not loaded\n"); status.store(-1); return; }
    if (started.exchange(true)) return;
    Log("triggers: adaptive triggers requested (interact trigger light feedback with the prompt)\n");
    if (HANDLE thread = CreateThread(nullptr, 0, &Worker, nullptr, 0, nullptr)) CloseHandle(thread);
}
void Want(int controller, const haptics::TriggerCommand& command, const char* why)
{
    if (controller < 0 || controller > 1) return;
    std::lock_guard<std::mutex> guard(wantLock);
    if (want[controller] == command) return;
    want[controller] = command;
    wantWhy[controller] = why ? why : "";
    ++wantSerial;
}
void Burst(const haptics::TriggerCommand& command, int ms)
{
    std::lock_guard<std::mutex> guard(wantLock);
    burst = command;
    burstUntil = GetTickCount64() + static_cast<unsigned long long>(ms > 0 ? ms : 0);
    ++burstSerial;
}
int Status() { return status.load(); }
}
