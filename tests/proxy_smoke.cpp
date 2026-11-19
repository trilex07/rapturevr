#include <Windows.h>
#include <dinput.h>
#include <cstdio>

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) return 2;
    const auto proxy = LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!proxy) return 3;
    const char* exports[] = {"DirectInput8Create", "DllCanUnloadNow", "DllGetClassObject", "DllRegisterServer", "DllUnregisterServer"};
    for (auto name : exports) if (!GetProcAddress(proxy, name)) return 4;
    using Fn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    const auto create = reinterpret_cast<Fn>(GetProcAddress(proxy, "DirectInput8Create"));
    IDirectInput8W* input{};
    const auto result = create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W,
                               reinterpret_cast<void**>(&input), nullptr);
    if (FAILED(result) || !input) return 5;
    DIDEVICEINSTANCEW instance{};
    instance.dwSize = sizeof(instance);
    // Releasing a valid native interface verifies that the proxy returned a real object.
    input->Release();
    FreeLibrary(proxy);
    printf("PASS: five exports and native DirectInput8Create/Release\n");
    return 0;
}
