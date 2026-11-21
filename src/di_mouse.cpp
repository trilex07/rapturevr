// See di_mouse.h.
#define DIRECTINPUT_VERSION 0x0800
#include "di_mouse.h"
#include <dinput.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <mutex>
#include <string>

namespace dimouse {
namespace {
std::filesystem::path logPath;
std::atomic<bool> armed{false}, hooked{false};
std::atomic<void*> mouse{nullptr};
std::atomic<long> pendX{0}, pendY{0};
std::atomic<DWORD> pendTick{0};
std::atomic<long> polls{0}, stateCalls{0}, injected{0}, failedPolls{0};
std::atomic<DWORD> sequence{0};
std::atomic<UINT_PTR> appData{0};
std::mutex patchLock;
// GUID_SysMouse (dinput.h), defined here so the DLL does not need dxguid.lib.
constexpr GUID kSysMouse{0x6F1D2B60, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};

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

// IDirectInput8 slot 3 = CreateDevice; IDirectInputDevice8 slot 9 = GetDeviceState, 10 = GetDeviceData (A and W alike).
using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE*)(void*, REFGUID, void**, IUnknown*);
using GetStateFn = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, void*);
using GetDataFn = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, DIDEVICEOBJECTDATA*, DWORD*, DWORD);

// Originals per vtable (A and W objects may use different vtables; keyboard and mouse share one).
struct Original { void** vtable{}; void* fn{}; };
Original createOriginals[4], stateOriginals[4], dataOriginals[4];
template <size_t N> void* Find(Original (&table)[N], void** vtable)
{
    for (Original& o : table) if (o.vtable == vtable) return o.fn;
    return nullptr;
}

bool InDinput(void* address)
{
    HMODULE owner{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &owner) || !owner) return false;
    wchar_t name[MAX_PATH]{};
    if (!GetModuleFileNameW(owner, name, MAX_PATH)) return false;
    wchar_t system[MAX_PATH]{};
    const UINT n = GetSystemDirectoryW(system, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    return !_wcsicmp(name, (std::wstring(system) + L"\\dinput8.dll").c_str());
}

// Replaces vtable[index] with `hook` after checking that it holds an address inside the system dinput8.dll.
template <size_t N> bool Patch(void** vtable, int index, void* hook, Original (&table)[N], const char* what)
{
    std::lock_guard<std::mutex> guard(patchLock);
    if (Find(table, vtable)) return true;   // already done for this vtable
    Original* free{};
    for (Original& o : table) if (!o.vtable) { free = &o; break; }
    if (!free) { Log("di-mouse: %s: no room for another vtable; refused\n", what); return false; }
    void* current = vtable[index];
    if (current == hook) return true;
    if (!InDinput(current)) { Log("di-mouse: %s slot holds %p outside the system dinput8.dll; refused\n", what, current); return false; }
    DWORD old{};
    if (!VirtualProtect(&vtable[index], sizeof(void*), PAGE_READWRITE, &old)) { Log("di-mouse: %s: VirtualProtect failed; refused\n", what); return false; }
    free->vtable = vtable;
    free->fn = current;   // before the swap: a call on another thread right after it finds its original
    const bool swapped = InterlockedCompareExchangePointer(&vtable[index], hook, current) == current;
    VirtualProtect(&vtable[index], sizeof(void*), old, &old);
    if (!swapped) { free->vtable = nullptr; free->fn = nullptr; Log("di-mouse: %s slot changed during the write; refused\n", what); return false; }
    Log("di-mouse: %s hooked (vtable %p slot %d, dinput8 original %p)\n", what, static_cast<void*>(vtable), index, current);
    return true;
}

// Takes pending movement (dropped when older than 250 ms: the game did not read the mouse meanwhile).
bool TakePending(long& dx, long& dy)
{
    dx = pendX.exchange(0);
    dy = pendY.exchange(0);
    if (!dx && !dy) return false;
    if (GetTickCount() - pendTick.load() > 250) return false;
    return true;
}

void Append(void* records, DWORD recordSize, DWORD& count, DWORD capacity, long dx, long dy)
{
    auto put = [&](DWORD offset, long value) {
        if (!value || count >= capacity) return;
        auto* r = reinterpret_cast<DIDEVICEOBJECTDATA*>(static_cast<std::uint8_t*>(records) + static_cast<size_t>(count) * recordSize);
        std::memset(r, 0, recordSize);
        r->dwOfs = offset;
        r->dwData = static_cast<DWORD>(value);
        r->dwTimeStamp = GetTickCount();
        r->dwSequence = sequence.fetch_add(1) + 1;
        if (recordSize >= sizeof(DIDEVICEOBJECTDATA)) r->uAppData = appData.load();
        ++count;
        injected.fetch_add(1);
    };
    put(DIMOFS_X, dx);
    put(DIMOFS_Y, dy);
}

HRESULT STDMETHODCALLTYPE HookGetDeviceData(void* self, DWORD size, DIDEVICEOBJECTDATA* data, DWORD* inOut, DWORD flags)
{
    const auto real = reinterpret_cast<GetDataFn>(Find(dataOriginals, *reinterpret_cast<void***>(self)));
    if (!real) return DIERR_GENERIC;
    const DWORD capacity = inOut ? *inOut : 0;
    const HRESULT hr = real(self, size, data, inOut, flags);
    if (self != mouse.load()) return hr;
    polls.fetch_add(1);
    if (FAILED(hr)) { failedPolls.fetch_add(1); return hr; }
    if (!data || !inOut || (flags & DIGDD_PEEK) || size < 16 || capacity == 0) return hr;
    if (*inOut) {   // remember the sequence / app data the real records carry
        auto* last = reinterpret_cast<DIDEVICEOBJECTDATA*>(reinterpret_cast<std::uint8_t*>(data) + static_cast<size_t>(*inOut - 1) * size);
        sequence.store(last->dwSequence);
        if (size >= sizeof(DIDEVICEOBJECTDATA)) appData.store(last->uAppData);
    }
    long dx, dy;
    if (TakePending(dx, dy)) Append(data, size, *inOut, capacity, dx, dy);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookGetDeviceState(void* self, DWORD size, void* state)
{
    const auto real = reinterpret_cast<GetStateFn>(Find(stateOriginals, *reinterpret_cast<void***>(self)));
    if (!real) return DIERR_GENERIC;
    const HRESULT hr = real(self, size, state);
    if (self != mouse.load()) return hr;
    stateCalls.fetch_add(1);
    long dx, dy;
    if (SUCCEEDED(hr) && state && size >= sizeof(DIMOUSESTATE) && TakePending(dx, dy)) {
        auto* s = static_cast<DIMOUSESTATE*>(state);
        s->lX += dx;
        s->lY += dy;
        injected.fetch_add(1);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookCreateDevice(void* self, REFGUID guid, void** device, IUnknown* outer)
{
    const auto real = reinterpret_cast<CreateDeviceFn>(Find(createOriginals, *reinterpret_cast<void***>(self)));
    if (!real) return DIERR_GENERIC;
    const HRESULT hr = real(self, guid, device, outer);
    if (SUCCEEDED(hr) && device && *device && IsEqualGUID(guid, kSysMouse)) {
        void** vtable = *reinterpret_cast<void***>(*device);
        const bool data = Patch(vtable, 10, reinterpret_cast<void*>(&HookGetDeviceData), dataOriginals, "mouse GetDeviceData");
        const bool state = Patch(vtable, 9, reinterpret_cast<void*>(&HookGetDeviceState), stateOriginals, "mouse GetDeviceState");
        if (data || state) {
            mouse.store(*device);
            hooked.store(true);
            Log("di-mouse: game's system mouse %p hooked (laser movement reaches the menus as mouse movement)\n", *device);
        }
    }
    return hr;
}

std::atomic<DWORD> lastReport{0};
}

void Arm(const std::filesystem::path& log)
{
    logPath = log;
    armed.store(true);
}

void OnCreate(void* object)
{
    if (!armed.load() || !object) return;
    Patch(*reinterpret_cast<void***>(object), 3, reinterpret_cast<void*>(&HookCreateDevice), createOriginals, "IDirectInput8::CreateDevice");
}

bool Hooked() { return hooked.load(); }

void AddMove(long dx, long dy)
{
    auto clamp = [](long v) { return v < -64 ? -64 : v > 64 ? 64 : v; };
    // Fresh movement replaces movement the game has not read yet (only the latest direction matters for hover).
    pendTick.store(GetTickCount());
    pendX.store(clamp(dx));
    pendY.store(clamp(dy));
    const DWORD now = GetTickCount();
    if (hooked.load() && now - lastReport.load() >= 10000) {
        lastReport.store(now);
        Log("di-mouse: polls=%ld stateCalls=%ld failedPolls=%ld injected=%ld (last 10 s)\n", polls.exchange(0), stateCalls.exchange(0),
            failedPolls.exchange(0), injected.exchange(0));
    }
}

void InjectForTest(void* records, DWORD recordSize, DWORD& count, DWORD capacity)
{
    long dx, dy;
    if (TakePending(dx, dy)) Append(records, recordSize, count, capacity, dx, dy);
}
}
