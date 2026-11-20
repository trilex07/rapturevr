// See prompt_hook.h.
#include "prompt_hook.h"
#include "xr_icon.h"
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace prompthook {
namespace {
constexpr std::uint32_t rvaCallEvent = 0x1357890;
constexpr std::uint32_t rvaCallSites[] = {0x1358E29, 0x135BAAF};   // call CallEvent in SetInteractionMsg / ClearInteractionMsg
constexpr int idFirst = 0x6B, idLast = 0x6F;

std::filesystem::path logPath;
const std::uint8_t* exe{};
Options options;
std::atomic<long> hist[256]{};
std::atomic<long> calls{0}, hidden{0}, faults{0};
// Ring of interaction-range events for the logging thread (handler must not do file I/O).
struct Ev { int type; int count; std::uint64_t v[3]; std::uint8_t t[3]; };
Ev ring[64];
std::atomic<long> ringHead{0};
long ringTail{0};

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

LONG CALLBACK Breakpoint(EXCEPTION_POINTERS* info)
{
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP ||
        info->ContextRecord->Rip != reinterpret_cast<DWORD64>(exe + rvaCallEvent)) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = info->ContextRecord;
    calls.fetch_add(1);
    bool skip = false;
    __try {
        const auto* ev = reinterpret_cast<const std::uint8_t*>(c->Rcx);
        const int type = *reinterpret_cast<const int*>(ev);
        if (type >= 0 && type < 256) hist[type].fetch_add(1);
        if (type >= idFirst && type <= idLast) {
            Ev e{type, 0, {}, {}};
            const auto* data = *reinterpret_cast<const std::uint8_t* const*>(ev + 8);
            if (data) {
                e.count = *reinterpret_cast<const int*>(data + 8);
                for (int i = 0; i < 3 && i < e.count; ++i) {
                    e.v[i] = *reinterpret_cast<const std::uint64_t*>(data + 0x10 + 16 * i);
                    e.t[i] = data[0x10 + 16 * i + 8];
                }
            }
            const long h = ringHead.fetch_add(1);
            ring[h & 63] = e;
            // Signal: SetInteractionMsg(3D) shows, ClearInteractionMsg(3D) clears.
            const bool show = type == 0x6C || type == 0x6E, clear = type == 0x6D || type == 0x6F;
            if (options.icon && (show || clear)) xricon::SetPrompt(show);
            if (options.hide && show) skip = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { faults.fetch_add(1); }
    c->Dr6 &= ~0x4ull;
    if (skip) {   // CallEvent returns void: emulate `ret` before its first instruction
        c->Rip = *reinterpret_cast<const DWORD64*>(c->Rsp);
        c->Rsp += 8;
        hidden.fetch_add(1);
    } else c->EFlags |= 0x10000;   // RF
    return EXCEPTION_CONTINUE_EXECUTION;
}

const char* Name(int type)
{
    switch (type) {
    case 0x6B: return "OnInteractionRequest";
    case 0x6C: return "OnSetInteractionMsg";
    case 0x6D: return "OnClearInteractionMsg";
    case 0x6E: return "OnSetInteractionMsg3D";
    case 0x6F: return "OnClearInteractionMsg3D";
    }
    return "?";
}

void Arg(char* out, std::size_t size, std::uint64_t v, std::uint8_t t)
{
    if (t == 4 && v) {   // string
        char text[48]{};
        __try { for (int i = 0; i < 47; ++i) { const char ch = reinterpret_cast<const char*>(v)[i]; if (!ch) break; text[i] = (ch >= 32 && ch < 127) ? ch : '.'; } }
        __except (EXCEPTION_EXECUTE_HANDLER) { strcpy_s(text, "<bad>"); }
        sprintf_s(out, size, "str'%s'", text);
    } else if (t == 2) {
        float f{}; std::memcpy(&f, &v, 4);
        sprintf_s(out, size, "f%.2f", f);
    } else sprintf_s(out, size, "t%u:%llu", t, static_cast<unsigned long long>(v & 0xFFFFFFFF));
}

DWORD WINAPI Install(LPVOID)
{
    exe = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    bool match = false;
    for (int i = 0; i < 600 && !match; ++i) {
        __try {
            match = true;
            for (std::uint32_t site : rvaCallSites) {
                std::int32_t d{};
                std::memcpy(&d, exe + site + 1, 4);
                if (exe[site] != 0xE8 || site + 5 + d != rvaCallEvent) match = false;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { match = false; }
        if (!match) Sleep(500);
    }
    if (!match) { Log("prompt-hook: call sites do not reach exe+0x%X; refused (game prompt unchanged)\n", rvaCallEvent); return 0; }
    DWORD64 imageBase{};
    const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(exe + rvaCallEvent), &imageBase, nullptr);
    if (!entry || entry->BeginAddress != rvaCallEvent) { Log("prompt-hook: exe+0x%X is not a function start; refused\n", rvaCallEvent); return 0; }
    if (!AddVectoredExceptionHandler(1, Breakpoint)) { Log("prompt-hook: no exception handler; refused\n"); return 0; }
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, options.mainThread);
    bool armed = false;
    const char* why = "thread not opened";
    if (thread && SuspendThread(thread) != static_cast<DWORD>(-1)) {
        CONTEXT c{};
        c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        if (!GetThreadContext(thread, &c)) why = "context not read";
        else if (c.Dr7 & 0x30) why = "Dr2 already in use";
        else {
            c.Dr2 = reinterpret_cast<DWORD64>(exe + rvaCallEvent);
            c.Dr7 = (c.Dr7 & ~0xF000000ull & ~0x30ull) | 0x10ull;   // L2; RW2/LEN2 (bits 24-27) = 00 execute
            armed = SetThreadContext(thread, &c) != FALSE;
            why = armed ? "" : "context not written";
        }
        ResumeThread(thread);
    }
    if (thread) CloseHandle(thread);
    Log("prompt-hook: CallEvent exe+0x%X (call sites verified) breakpoint Dr2 on main thread %lu %s%s (trace=%d icon=%d hide=%d)\n",
        rvaCallEvent, options.mainThread, armed ? "armed" : "NOT armed: ", why, options.trace, options.icon, options.hide);
    if (!armed) return 0;
    DWORD lastReport = GetTickCount();
    for (;;) {
        Sleep(200);
        const long head = ringHead.load();
        if (head - ringTail > 64) ringTail = head - 64;
        for (; ringTail < head; ++ringTail) {
            const Ev e = ring[ringTail & 63];
            char a[3][80]{};
            for (int i = 0; i < 3; ++i) if (i < e.count) Arg(a[i], sizeof a[i], e.v[i], e.t[i]);
            Log("prompt-hook: %s (0x%X) args=%d %s %s %s\n", Name(e.type), e.type, e.count, a[0], a[1], a[2]);
        }
        if (GetTickCount() - lastReport >= 10000) {
            lastReport = GetTickCount();
            char text[900]{};
            int used = 0;
            for (int i = 0; i < 256 && used < 860; ++i) {
                const long n = hist[i].exchange(0);
                if (n && options.trace) used += sprintf_s(text + used, sizeof text - used, " 0x%X:%ld", i, n);
            }
            Log("prompt-hook: calls=%ld hidden=%ld faults=%ld%s%s\n", calls.exchange(0), hidden.load(), faults.load(),
                options.trace ? " types" : "", text);
        }
    }
}
}

void Arm(const std::filesystem::path& log, const Options& o)
{
    logPath = log;
    options = o;
    if (!options.mainThread) { Log("prompt-hook: no main thread; off\n"); return; }
    if (HANDLE thread = CreateThread(nullptr, 0, Install, nullptr, 0, nullptr)) CloseHandle(thread);
}
}
