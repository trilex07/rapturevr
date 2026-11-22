// See hud_hide.h.
#include "hud_hide.h"
#include <Windows.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <mutex>
#include <atomic>

namespace hud {
namespace {
constexpr std::uintptr_t rvaConsoleGlobal = 0x1EBCDA8;   // IConsole* (E023)
constexpr int maxVars = 16;   // E067: 8 silently dropped the 9th entry (lab g_crosshair)
struct Var { char name[48]{}; int value{}; void* cvar{}; long sets{}; bool reported{}; bool unlock{}; };
Var vars[maxVars];
std::atomic<bool> cursorHideSuspended{false};   // E031 VR laser holds the menu mouse
int varCount{};
std::filesystem::path logPath;
std::uint8_t* exe{};
std::uintptr_t textBegin{}, textEnd{}, rdataBegin{}, rdataEnd{};

// The proxy keeps RaptureVR.log open (no write sharing) during input init; lines that cannot be
// written then are kept and written before the next line that can.
std::string pendingLog;
std::mutex logLock;
void Log(const char* format, ...)
{
    char line[1024];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    std::lock_guard<std::mutex> guard(logLock);
    FILE* file{};
    if (_wfopen_s(&file, logPath.c_str(), L"a") || !file) { if (pendingLog.size() < 16384) pendingLog += line; return; }
    if (!pendingLog.empty()) { fputs(pendingLog.c_str(), file); pendingLog.clear(); }
    fputs(line, file);
    fclose(file);
}

// Writes lines kept while the log was locked (holding loops may log nothing else for the whole run).
void FlushPending()
{
    std::lock_guard<std::mutex> guard(logLock);
    if (pendingLog.empty()) return;
    FILE* file{};
    if (_wfopen_s(&file, logPath.c_str(), L"a") || !file) return;
    fputs(pendingLog.c_str(), file);
    pendingLog.clear();
    fclose(file);
}

void Sections()
{
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exe);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        const std::uintptr_t b = reinterpret_cast<std::uintptr_t>(exe) + section->VirtualAddress;
        if (!std::memcmp(section->Name, ".text\0\0\0", 8)) { textBegin = b; textEnd = b + section->Misc.VirtualSize; }
        if (!std::memcmp(section->Name, ".rdata\0\0", 8)) { rdataBegin = b; rdataEnd = b + section->Misc.VirtualSize; }
    }
}

// ICVar: GetIVal +0x10, Set(int) +0x38 (seen in live code, E023/E024).
int GetI(void* var) { using Fn = int(__fastcall*)(void*); return reinterpret_cast<Fn>((*reinterpret_cast<void***>(var))[0x10 / 8])(var); }
void SetI(void* var, int v) { using Fn = void(__fastcall*)(void*, int); reinterpret_cast<Fn>((*reinterpret_cast<void***>(var))[0x38 / 8])(var, v); }

bool dumpCvars = false;   // E061 VrHoldCvarsDump=1
DWORD WINAPI Hold(LPVOID)
{
    void* console{};
    for (int wait = 0; wait < 600 && !console; ++wait) {
        std::memcpy(&console, exe + rvaConsoleGlobal, 8);
        if (!console) Sleep(500);
    }
    if (!console) { Log("hud: console never appeared; nothing set\n"); return 0; }
    void** table = *reinterpret_cast<void***>(console);
    const auto t = reinterpret_cast<std::uintptr_t>(table);
    const auto getCVar = reinterpret_cast<std::uintptr_t>(table[0xB8 / 8]);
    if (t < rdataBegin || t >= rdataEnd || getCVar < textBegin || getCVar >= textEnd) {
        Log("hud: console vtable %p / GetCVar %p outside the exe image; refused (nothing set)\n", table, reinterpret_cast<void*>(getCVar));
        return 0;
    }
    using GetCVarFn = void*(__fastcall*)(void*, const char*);
    const auto get = reinterpret_cast<GetCVarFn>(getCVar);
    for (unsigned long tick = 0;; ++tick) {
        for (int i = 0; i < varCount; ++i) {
            Var& v = vars[i];
            if (!v.cvar) {
                v.cvar = get(console, v.name);
                if (!v.cvar) {
                    if (!v.reported && tick > 120) { v.reported = true; Log("hud: %s not found after 2 min; skipped\n", v.name); }
                    continue;
                }
                const auto vt = reinterpret_cast<std::uintptr_t>(*reinterpret_cast<void**>(v.cvar));
                if (vt < rdataBegin || vt >= rdataEnd) { Log("hud: %s vtable outside .rdata; refused\n", v.name); v.cvar = nullptr; v.reported = true; v.name[0] = 0; continue; }
                if (dumpCvars) {   // E061 read-only: vtable slots (first code bytes) and object bytes of each held variable
                    void** vtab = *reinterpret_cast<void***>(v.cvar);
                    Log("hud-dump: %s object %p vtable exe+0x%llX\n", v.name, v.cvar, static_cast<unsigned long long>(vt - reinterpret_cast<std::uintptr_t>(exe)));
                    for (int slot = 0; slot < 20; ++slot) {
                        const auto fn = reinterpret_cast<std::uintptr_t>(vtab[slot]);
                        if (fn < textBegin || fn >= textEnd) { Log("hud-dump:   slot 0x%02X outside .text\n", slot * 8); break; }
                        const auto* b = reinterpret_cast<const unsigned char*>(fn);
                        char hex[3 * 24 + 1]{}; for (int k = 0; k < 24; ++k) std::snprintf(hex + 3 * k, 4, "%02X ", b[k]);
                        Log("hud-dump:   slot 0x%02X exe+0x%llX %s\n", slot * 8, static_cast<unsigned long long>(fn - reinterpret_cast<std::uintptr_t>(exe)), hex);
                    }
                    const auto* o = reinterpret_cast<const unsigned char*>(v.cvar);
                    for (int row = 0; row < 6; ++row) {
                        char hex[3 * 16 + 1]{}; for (int k = 0; k < 16; ++k) std::snprintf(hex + 3 * k, 4, "%02X ", o[row * 16 + k]);
                        Log("hud-dump:   +0x%02X %s\n", row * 16, hex);
                    }
                }
            }
            const int before = GetI(v.cvar);
            if (before == v.value) continue;
            if (v.unlock && (*reinterpret_cast<const unsigned*>(static_cast<const unsigned char*>(v.cvar) + 0x18) & 0x800000u)) {
                // E061: the engine refuses Set on a VF_CONST_CVAR (0x800000) variable outside dev mode. ICVar::ClearFlags is
                // vtable slot 0x58 = `not edx; and [rcx+18h],edx; ret` in this exe; checked byte for byte before the call.
                void** vtab = *reinterpret_cast<void***>(v.cvar);
                const auto* code = reinterpret_cast<const unsigned char*>(vtab[0x58 / 8]);
                static const unsigned char clearFlags[] = {0xF7, 0xD2, 0x21, 0x51, 0x18, 0xC3};
                const auto fn = reinterpret_cast<std::uintptr_t>(code);
                const unsigned flagsBefore = *reinterpret_cast<const unsigned*>(static_cast<const unsigned char*>(v.cvar) + 0x18);
                if (fn >= textBegin && fn < textEnd && !std::memcmp(code, clearFlags, sizeof clearFlags)) {
                    using ClearFn = void(__fastcall*)(void*, int);
                    reinterpret_cast<ClearFn>(code)(v.cvar, 0x800000);
                    Log("hud: %s flags 0x%X -> 0x%X (VF_CONST_CVAR cleared)\n", v.name, flagsBefore,
                        *reinterpret_cast<const unsigned*>(static_cast<const unsigned char*>(v.cvar) + 0x18));
                } else Log("hud: %s ClearFlags slot does not match; left const\n", v.name);
            }
            SetI(v.cvar, v.value);
            const int after = GetI(v.cvar);
            ++v.sets;
            if (v.sets <= 20 || (v.sets % 100) == 0)
                Log("hud: %s %d -> %d (requested %d)%s set#%ld tick=%llu\n", v.name, before, after, v.value,
                    after == v.value ? "" : " NOT applied", v.sets, GetTickCount64());
        }
        FlushPending();
        Sleep(1000);
    }
}
}

namespace {
// E029 read-only probe: functions that reference the hardware-mouse strings, saved for offline reading.
void SaveFunction(std::uintptr_t site, const char* why)
{
    DWORD64 imageBase{};
    const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(site, &imageBase, nullptr);
    if (!entry) { Log("hud-probe: %s site exe+0x%llX has no unwind entry\n", why, static_cast<unsigned long long>(site - reinterpret_cast<std::uintptr_t>(exe))); return; }
    const DWORD begin = entry->BeginAddress, end = entry->EndAddress;
    if (end <= begin || end - begin > 0x20000) return;
    wchar_t local[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return;
    wchar_t name[96]{};
    swprintf_s(name, L"code-%lu-%08lX.bin", GetCurrentProcessId(), begin);
    const auto path = std::filesystem::path(local) / L"RaptureVR" / L"captures" / name;
    FILE* file{};
    if (_wfopen_s(&file, path.c_str(), L"wb") || !file) return;
    fwrite(exe + begin, 1, end - begin, file);
    fclose(file);
    Log("hud-probe: %s site exe+0x%llX in function exe+0x%lX..0x%lX saved %ls\n", why,
        static_cast<unsigned long long>(site - reinterpret_cast<std::uintptr_t>(exe)), begin, end, name);
}

DWORD WINAPI CursorProbe(LPVOID)
{
    Sleep(90000);   // code is decrypted long before; wait until the scene runs
    const char* const strings[] = {"EngineAssets/Textures/Cursor_Green.tif", "HM: ConfineCursor = %d", "HM:   Releasing cursor"};
    for (const char* text : strings) {
        const std::size_t length = std::strlen(text) + 1;
        const std::uint8_t* found{};
        for (std::uintptr_t p = rdataBegin; p + length <= rdataEnd; ++p)
            if (!std::memcmp(reinterpret_cast<const void*>(p), text, length)) { found = reinterpret_cast<const std::uint8_t*>(p); break; }
        if (!found) { Log("hud-probe: '%s' not in .rdata\n", text); continue; }
        int sites = 0;
        for (std::uintptr_t p = textBegin; p + 7 <= textEnd && sites < 6; ++p) {
            const auto* b = reinterpret_cast<const std::uint8_t*>(p);
            if (!((b[0] == 0x48 || b[0] == 0x4C) && b[1] == 0x8D && (b[2] & 0xC7) == 0x05)) continue;
            std::int32_t d{};
            std::memcpy(&d, b + 3, 4);
            if (b + 7 + d != found) continue;
            ++sites;
            SaveFunction(p, text);
        }
        Log("hud-probe: '%s' at exe+0x%llX, %d lea sites\n", text,
            static_cast<unsigned long long>(found - exe), sites);
    }
    // IHardwareMouse vtable of CHardwareMouse (object +0x10, exe+0x1C80760): save each slot's function.
    for (int slot = 0; slot < 26; ++slot) {
        std::uintptr_t target{};
        std::memcpy(&target, exe + 0x1C80760 + 8 * slot, 8);
        if (target < textBegin || target >= textEnd) { Log("hud-probe: vtable slot %d not code; stop\n", slot); break; }
        char why[32];
        sprintf_s(why, "IHardwareMouse slot %d", slot);
        SaveFunction(target, why);
    }
    return 0;
}
}

namespace {
// E029: CHardwareMouse (constructor exe+0xF3ABD0, read live in e29-cur1). Object layout from the
// constructor: +0x00/+0x08/+0x10/+0x18 vtables, +0x30 cursor texture (Cursor_Green.tif), +0x38
// reference counter, +0x4E allow-confine, +0x4F/+0x50 system-cursor flags, +0x51 hide flag.
constexpr std::uint32_t rvaMouseCtorCheck = 0xF3AC43;
constexpr unsigned char mouseCtorBytes[] = {0x66, 0xC7, 0x47, 0x4E, 0x01, 0x01, 0xC6, 0x47, 0x50, 0x01, 0x44, 0x89, 0x77, 0x54};
constexpr std::uint32_t rvaMouseVt0 = 0x1C80820, rvaMouseVt2 = 0x1C80760;
constexpr std::uint32_t rvaEnvBegin = 0x1EBCC00, rvaEnvEnd = 0x1EBCF00;   // engine globals (gEnv fields)
constexpr std::uint32_t offHide = 0x51, offCounter = 0x38, offSystemCursor = 0x50;

bool Readable(const void* p, std::size_t n)
{
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(p, &info, sizeof info) || info.State != MEM_COMMIT) return false;
    if (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    return static_cast<const std::uint8_t*>(p) + n <= static_cast<const std::uint8_t*>(info.BaseAddress) + info.RegionSize;
}

std::uint8_t* FindMouse(std::uint32_t& globalRva)
{
    const auto vt0 = reinterpret_cast<std::uintptr_t>(exe + rvaMouseVt0), vt2 = reinterpret_cast<std::uintptr_t>(exe + rvaMouseVt2);
    for (std::uint32_t rva = rvaEnvBegin; rva < rvaEnvEnd; rva += 8) {
        std::uint8_t* p{};
        std::memcpy(&p, exe + rva, 8);
        if (!p || !Readable(p, 8)) continue;
        std::uintptr_t first{};
        std::memcpy(&first, p, 8);
        std::uint8_t* object = first == vt2 ? p - 0x10 : first == vt0 ? p : nullptr;
        if (!object || !Readable(object, 0x58)) continue;
        std::uintptr_t a{}, b{};
        std::memcpy(&a, object, 8);
        std::memcpy(&b, object + 0x10, 8);
        if (a == vt0 && b == vt2 && object[0x4E] <= 1 && object[offHide] <= 1) { globalRva = rva; return object; }
    }
    return nullptr;
}

DWORD WINAPI HideCursor(LPVOID)
{
    // .text is decrypted by the store wrapper shortly after start; wait up to 2 min for the bytes.
    for (int wait = 0; wait < 240 && std::memcmp(exe + rvaMouseCtorCheck, mouseCtorBytes, sizeof mouseCtorBytes); ++wait) Sleep(500);
    if (std::memcmp(exe + rvaMouseCtorCheck, mouseCtorBytes, sizeof mouseCtorBytes)) {
        Log("hud-cursor: CHardwareMouse constructor bytes differ at exe+0x%X; refused (no change made)\n", rvaMouseCtorCheck);
        return 0;
    }
    std::uint8_t* mouse{};
    std::uint32_t globalRva{};
    for (int wait = 0; wait < 240 && !mouse; ++wait) { mouse = FindMouse(globalRva); if (!mouse) Sleep(500); }
    if (!mouse) { Log("hud-cursor: hardware mouse object not found among the engine globals; refused (no change made)\n"); return 0; }
    Log("hud-cursor: hardware mouse at global exe+0x%X (vtables verified) counter=%d systemCursor=%d hide=%d; holding hide=1\n",
        globalRva, *reinterpret_cast<int*>(mouse + offCounter), mouse[offSystemCursor], mouse[offHide]);
    long restored = 0;
    bool wasSuspended = false;
    for (;;) {
        // E031: while the VR laser drives the menu mouse the hide flag is released (hover needs it, e31-laser5);
        // the cursor is then drawn under the laser dot on the cinema screen. Held at 1 again afterwards.
        const bool suspended = cursorHideSuspended.load();
        if (suspended != wasSuspended) {
            Log("hud-cursor: hide hold %s for the VR laser (hide was %d) tick=%llu\n", suspended ? "released" : "resumed", mouse[offHide], GetTickCount64());
            if (suspended) mouse[offHide] = 0;
            wasSuspended = suspended;
        }
        if (suspended) { FlushPending(); Sleep(50); continue; }
        if (mouse[offHide] != 1) {
            const int before = mouse[offHide];
            mouse[offHide] = 1;
            if (++restored <= 20 || restored % 100 == 0)
                Log("hud-cursor: hide %d -> 1 (set#%ld counter=%d systemCursor=%d) tick=%llu\n", before, restored,
                    *reinterpret_cast<int*>(mouse + offCounter), mouse[offSystemCursor], GetTickCount64());
        }
        FlushPending();
        Sleep(50);
    }
}
}

void SuspendCursorHide(bool on) { cursorHideSuspended.store(on); }

void ArmHideCursor(const std::filesystem::path& log)
{
    logPath = log;
    exe = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    Sections();
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < rvaEnvEnd || !textEnd || !rdataEnd) { Log("hud-cursor: not the pinned exe; refused (no change made)\n"); return; }
    if (HANDLE thread = CreateThread(nullptr, 0, HideCursor, nullptr, 0, nullptr)) CloseHandle(thread);
}

void ArmCursorProbe(const std::filesystem::path& log)
{
    logPath = log;
    exe = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    Sections();
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < rvaConsoleGlobal + 8 || !textEnd || !rdataEnd) { Log("hud-probe: not the pinned exe; refused\n"); return; }
    if (HANDLE thread = CreateThread(nullptr, 0, CursorProbe, nullptr, 0, nullptr)) CloseHandle(thread);
}

void SetDump(bool on) { dumpCvars = on; }

void Arm(const std::filesystem::path& log, const wchar_t* list)
{
    logPath = log;
    exe = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    Sections();
    // "name value;name value" (ASCII names).
    char text[512]{};
    WideCharToMultiByte(CP_UTF8, 0, list, -1, text, sizeof text, nullptr, nullptr);
    char* context{};
    for (char* item = strtok_s(text, ";", &context); item; item = strtok_s(nullptr, ";", &context)) {
        if (varCount >= maxVars) { Log("hud: more than %d entries, '%s' and later ignored\n", maxVars, item); break; }
        Var v;
        while (*item == ' ') ++item;
        if (*item == '!') { v.unlock = true; ++item; }   // E061: '!name value' = clear VF_CONST_CVAR first (r_DepthOfField)
        if (sscanf_s(item, " %47[A-Za-z0-9_.] %d", v.name, static_cast<unsigned>(sizeof v.name), &v.value) == 2) vars[varCount++] = v;
        else Log("hud: unreadable entry '%s'\n", item);
    }
    if (!varCount) return;
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < rvaConsoleGlobal + 8 || !textEnd || !rdataEnd) {
        Log("hud: image too small for the pinned console global (not the pinned exe); refused (nothing set)\n");
        return;
    }
    Log("hud: holding");
    for (int i = 0; i < varCount; ++i) Log(" %s=%d", vars[i].name, vars[i].value);
    Log("\n");
    if (HANDLE thread = CreateThread(nullptr, 0, Hold, nullptr, 0, nullptr)) CloseHandle(thread);
}
}
