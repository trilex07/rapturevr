// See icon_probe.h.
#include "icon_probe.h"
#include <Windows.h>
#include <TlHelp32.h>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace iconprobe {
namespace {
std::filesystem::path logPath;
std::uint8_t* exe{};
std::uintptr_t textBegin{}, textEnd{}, rdataBegin{}, rdataEnd{}, dataBegin{}, dataEnd{};
std::string pending;
std::mutex lock;

void Log(const char* format, ...)
{
    char line[1024];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    std::lock_guard<std::mutex> guard(lock);
    FILE* file{};
    if (_wfopen_s(&file, logPath.c_str(), L"a") || !file) { if (pending.size() < 32768) pending += line; return; }
    if (!pending.empty()) { fputs(pending.c_str(), file); pending.clear(); }
    fputs(line, file);
    fclose(file);
}

unsigned long long Rva(std::uintptr_t p) { return static_cast<unsigned long long>(p - reinterpret_cast<std::uintptr_t>(exe)); }

void Sections()
{
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exe);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        const auto begin = reinterpret_cast<std::uintptr_t>(exe) + section->VirtualAddress;
        const auto end = begin + section->Misc.VirtualSize;
        if (!std::memcmp(section->Name, ".text", 6)) { textBegin = begin; textEnd = end; }
        if (!std::memcmp(section->Name, ".rdata", 7)) { rdataBegin = begin; rdataEnd = end; }
        if (!std::memcmp(section->Name, ".data", 6)) { dataBegin = begin; dataEnd = end; }
    }
}

int saved{};
std::uint32_t savedBegins[64]{};
void SaveFunction(std::uintptr_t site, const char* why)
{
    DWORD64 imageBase{};
    const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(site, &imageBase, nullptr);
    if (!entry) { Log("prompt-probe: %s site exe+0x%llX has no unwind entry\n", why, Rva(site)); return; }
    const DWORD begin = entry->BeginAddress, end = entry->EndAddress;
    Log("prompt-probe: %s site exe+0x%llX in function exe+0x%lX..0x%lX\n", why, Rva(site), begin, end);
    for (int i = 0; i < saved; ++i) if (savedBegins[i] == begin) return;
    if (end <= begin || end - begin > 0x20000 || saved >= 64) return;
    savedBegins[saved++] = begin;
    wchar_t local[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return;
    wchar_t name[96]{};
    swprintf_s(name, L"code-%lu-%08lX.bin", GetCurrentProcessId(), begin);
    const auto path = std::filesystem::path(local) / L"RaptureVR" / L"captures" / name;
    FILE* file{};
    if (_wfopen_s(&file, path.c_str(), L"wb") || !file) return;
    fwrite(exe + begin, 1, end - begin, file);
    fclose(file);
}

DWORD WINAPI Probe(LPVOID)
{
    Sleep(90000);
    const char* const names[] = {"OnSetInteractionMsg", "OnClearInteractionMsg", "OnSetInteractionMsg3D",
                                 "OnClearInteractionMsg3D", "OnInteractionRequest", "OnInteractiveHintDraw",
                                 "hideInteractionPrompts", "OnLookAtChanged"};
    for (const char* text : names) {
        const std::size_t length = std::strlen(text) + 1;
        std::uintptr_t found{};
        for (std::uintptr_t p = rdataBegin + 1; p + length <= rdataEnd; ++p)
            if (!*reinterpret_cast<const char*>(p - 1) && !std::memcmp(reinterpret_cast<const void*>(p), text, length)) { found = p; break; }
        if (!found) { Log("prompt-probe: '%s' not in .rdata\n", text); continue; }
        int sites = 0;
        for (std::uintptr_t p = textBegin; p + 7 <= textEnd && sites < 8; ++p) {
            const auto* b = reinterpret_cast<const std::uint8_t*>(p);
            // lea/mov r64, [rip+disp32] (REX.W 8D/8B modrm 00 reg 101)
            if (!((b[0] & 0xF8) == 0x48 && (b[1] == 0x8D || b[1] == 0x8B) && (b[2] & 0xC7) == 0x05)) continue;
            std::int32_t d{};
            std::memcpy(&d, b + 3, 4);
            if (reinterpret_cast<std::uintptr_t>(b) + 7 + d != found) continue;
            ++sites;
            SaveFunction(p, text);
        }
        int pointers = 0;
        for (std::uintptr_t p = dataBegin; p + 8 <= dataEnd && pointers < 8; p += 8) {
            if (*reinterpret_cast<const std::uintptr_t*>(p) != found) continue;
            ++pointers;
            Log("prompt-probe: '%s' pointer at .data exe+0x%llX\n", text, Rva(p));
        }
        Log("prompt-probe: '%s' at exe+0x%llX, %d code sites, %d data pointers\n", text, Rva(found), sites, pointers);
    }
    // E034: the name table maps EHUDEventType ids (OnInteractionRequest 0x6B, OnSetInteractionMsg 0x6C,
    // OnClearInteractionMsg 0x6D, ...3D 0x6E/0x6F). Find code that stores those ids into a stack SHUDEvent
    // (mov dword [rsp/rbp+disp], id) and log the calls that follow: the dispatcher is the call target
    // shared by every id.
    for (std::uint32_t id = 0x6B; id <= 0x6F; ++id) {
        int stores = 0;
        for (std::uintptr_t p = textBegin; p + 16 <= textEnd && stores < 12; ++p) {
            const auto* b = reinterpret_cast<const std::uint8_t*>(p);
            int len = 0;
            if (b[0] == 0xC7 && b[1] == 0x44 && b[2] == 0x24) len = 8;            // [rsp+disp8]
            else if (b[0] == 0xC7 && b[1] == 0x45) len = 7;                        // [rbp+disp8]
            else if (b[0] == 0xC7 && b[1] == 0x84 && b[2] == 0x24) len = 11;       // [rsp+disp32]
            else if (b[0] == 0xC7 && b[1] == 0x85) len = 10;                       // [rbp+disp32]
            else continue;
            std::uint32_t imm{};
            std::memcpy(&imm, b + len - 4, 4);
            if (imm != id) continue;
            ++stores;
            char calls[512]{};
            int used = 0, found = 0;
            for (const std::uint8_t* q = b + len; q < b + len + 260 && q + 5 <= reinterpret_cast<const std::uint8_t*>(textEnd) && found < 8; ++q) {
                if (*q != 0xE8) continue;
                std::int32_t d{};
                std::memcpy(&d, q + 1, 4);
                const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(q) + 5 + d;
                if (target < textBegin || target >= textEnd) continue;
                used += sprintf_s(calls + used, sizeof calls - used, " +%lld:0x%llX", static_cast<long long>(q - b), Rva(target));
                ++found;
                if (used > 440) break;
            }
            Log("prompt-probe: id 0x%X store exe+0x%llX calls%s\n", id, Rva(p), calls);
            if (stores <= 3) SaveFunction(p, "hud event store");
        }
        Log("prompt-probe: id 0x%X %d stores\n", id, stores);
    }
    Log("prompt-probe: done, %d functions saved\n", saved);
    return 0;
}
}

void Arm(const std::filesystem::path& log)
{
    logPath = log;
    exe = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    Sections();
    if (!textEnd || !rdataEnd || !dataEnd) { Log("prompt-probe: sections not found; refused\n"); return; }
    Log("prompt-probe: armed (read-only, starts in 90 s)\n");
    if (HANDLE thread = CreateThread(nullptr, 0, Probe, nullptr, 0, nullptr)) CloseHandle(thread);
}

// E034 step 2: who uses the UI name-table entry of "OnInteractiveHintDraw" (id 0x15 at exe+0x1E99578,
// name pointer at exe+0x1E99580, written by the static initializer exe+0x19D7600)? A read/write data
// watchpoint (Dr3, 8 bytes) on that entry, on every thread with Dr3 free; the handler records the
// instruction after the access and the first return addresses into .text, the log thread prints them.
namespace {
constexpr std::uint32_t rvaHintEntry = 0x1E99578;
struct Hit { std::uint64_t rip, ret[4], rcx, rdx; DWORD thread; };
Hit hits[256];
std::atomic<long> hitHead{0};
long hitTail{0};
std::atomic<long> hitCount{0};

LONG CALLBACK Watch(EXCEPTION_POINTERS* info)
{
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = info->ContextRecord;
    if (!(c->Dr6 & 0x8)) return EXCEPTION_CONTINUE_SEARCH;   // not our Dr3
    c->Dr6 &= ~0x8ull;
    hitCount.fetch_add(1);
    const long h = hitHead.fetch_add(1);
    if (h - hitTail < 200) {
        Hit e{c->Rip, {}, c->Rcx, c->Rdx, GetCurrentThreadId()};
        int n = 0;
        __try {
            const auto* sp = reinterpret_cast<const std::uint64_t*>(c->Rsp);
            for (int i = 0; i < 64 && n < 4; ++i) if (sp[i] >= textBegin && sp[i] < textEnd) e.ret[n++] = sp[i];
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        hits[h & 255] = e;
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}

int ArmAllThreads(std::uintptr_t address)
{
    int armed = 0;
    const DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 te{sizeof te};
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
        HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, te.th32ThreadID);
        if (!t) continue;
        if (SuspendThread(t) != static_cast<DWORD>(-1)) {
            CONTEXT c{};
            c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(t, &c) && !(c.Dr7 & 0xC0)) {
                c.Dr3 = address;
                c.Dr7 = (c.Dr7 & ~0xF0000000ull) | 0xB0000000ull | 0x40ull;   // L3; RW3=11 read/write, LEN3=10 (8 bytes)
                if (SetThreadContext(t, &c)) ++armed;
            }
            ResumeThread(t);
        }
        CloseHandle(t);
    }
    CloseHandle(snap);
    return armed;
}

DWORD WINAPI WatchThread(LPVOID)
{
    Sleep(60000);
    const auto entry = reinterpret_cast<std::uintptr_t>(exe) + rvaHintEntry;
    int id{};
    const char* name{};
    bool ok = false;
    __try {
        id = *reinterpret_cast<const int*>(entry);
        name = *reinterpret_cast<const char* const*>(entry + 8);
        ok = id == 0x15 && name && !std::strcmp(name, "OnInteractiveHintDraw");
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) { Log("prompt-watch: entry exe+0x%X is not {0x15, \"OnInteractiveHintDraw\"} (id=0x%X); refused\n", rvaHintEntry, id); return 0; }
    if (!AddVectoredExceptionHandler(1, Watch)) { Log("prompt-watch: no exception handler; refused\n"); return 0; }
    Log("prompt-watch: Dr3 read/write watch on exe+0x%X armed on %d threads\n", rvaHintEntry, ArmAllThreads(entry));
    DWORD lastArm = GetTickCount(), lastReport = GetTickCount();
    for (;;) {
        Sleep(250);
        const long head = hitHead.load();
        for (; hitTail < head; ++hitTail) {
            if (head - hitTail > 200) { hitTail = head - 200; continue; }
            const Hit e = hits[hitTail & 255];
            Log("prompt-watch: hit thread %lu rip exe+0x%llX ret exe+0x%llX exe+0x%llX exe+0x%llX exe+0x%llX rcx=%llX rdx=%llX\n",
                e.thread, Rva(e.rip), e.ret[0] ? Rva(e.ret[0]) : 0, e.ret[1] ? Rva(e.ret[1]) : 0, e.ret[2] ? Rva(e.ret[2]) : 0,
                e.ret[3] ? Rva(e.ret[3]) : 0, e.rcx, e.rdx);
            if (e.rip) SaveFunction(static_cast<std::uintptr_t>(e.rip), "hint entry access");
        }
        if (GetTickCount() - lastArm > 20000) { lastArm = GetTickCount(); ArmAllThreads(entry); }   // threads started later
        if (GetTickCount() - lastReport > 10000) { lastReport = GetTickCount(); Log("prompt-watch: hits=%ld\n", hitCount.exchange(0)); }
    }
}
}

void ArmWatch(const std::filesystem::path& log)
{
    logPath = log;
    exe = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    Sections();
    if (!textEnd) { Log("prompt-watch: sections not found; refused\n"); return; }
    Log("prompt-watch: armed (read-only data watch, starts in 60 s)\n");
    if (HANDLE thread = CreateThread(nullptr, 0, WatchThread, nullptr, 0, nullptr)) CloseHandle(thread);
}
}
