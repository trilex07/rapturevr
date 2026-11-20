// See sky_fix.h.
#include "sky_fix.h"
#include <Windows.h>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace skyfix {
namespace {
// E028: C3DEngine::RenderSkyBox, HDR-sky branch (pinned exe). From exe+0x1B34F6:
//   mov rcx,[r15+0x18] (pass camera); xor ebx,ebx; load camera translation (+0x0C/+0x1C/+0x2C);
//   object matrix = identity with that translation; or dword [rax+0x50],4 (FOB_TRANS_TRANSLATE);
// the breakpoint sits on the next instruction (exe+0x1B3545, mov [rax+0x80],rbx), rax = object.
constexpr std::uint32_t rvaBlock = 0x1B34F6, rvaTrap = 0x1B3545;
constexpr unsigned char blockBytes[] = {
    0x49, 0x8B, 0x4F, 0x18, 0x33, 0xDB, 0xF3, 0x0F, 0x10, 0x41, 0x0C, 0xF3, 0x0F, 0x10, 0x49, 0x1C, 0xF3, 0x0F,
    0x10, 0x51, 0x2C, 0x48, 0x8B, 0x0D, 0x86, 0x7F, 0x1F, 0x02, 0x89, 0x58, 0x08, 0x89, 0x58, 0x10, 0x48, 0x89,
    0x58, 0x20, 0x48, 0xC7, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x48, 0xC7, 0x40, 0x14, 0x00, 0x00, 0x80, 0x3F, 0xF3,
    0x0F, 0x11, 0x40, 0x0C, 0xF3, 0x0F, 0x11, 0x48, 0x1C, 0xF3, 0x0F, 0x11, 0x50, 0x2C, 0xC7, 0x40, 0x28, 0x00,
    0x00, 0x80, 0x3F, 0x83, 0x48, 0x50, 0x04, 0x48, 0x89, 0x98, 0x80, 0x00, 0x00, 0x00};
static_assert(sizeof blockBytes == rvaTrap + 7 - rvaBlock);

std::filesystem::path logPath;
const std::uint8_t* exe{};
Options options;
std::atomic<long> hits{0}, scaled{0}, refused{0};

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
        info->ContextRecord->Rip != reinterpret_cast<DWORD64>(exe + rvaTrap)) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = info->ContextRecord;
    hits.fetch_add(1);
    auto* m = reinterpret_cast<float*>(c->Rax);
    // Only an object exactly as the block above leaves it: identity rotation, unit scale.
    __try {
        if (m && m[0] == 1.f && m[5] == 1.f && m[10] == 1.f && m[1] == 0.f && m[4] == 0.f && m[8] == 0.f) {
            m[0] = m[5] = m[10] = options.scale;
            if (options.scaleFlag) reinterpret_cast<std::uint32_t*>(m)[0x50 / 4] |= 2;   // FOB_TRANS_SCALE (inferred)
            scaled.fetch_add(1);
        } else refused.fetch_add(1);
    } __except (EXCEPTION_EXECUTE_HANDLER) { refused.fetch_add(1); }
    c->Dr6 &= ~0x2ull;
    c->EFlags |= 0x10000;   // RF: run the instruction without trapping again
    return EXCEPTION_CONTINUE_EXECUTION;
}

DWORD WINAPI Install(LPVOID)
{
    exe = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    // The code is decrypted at start-up; wait until the block reads as expected (up to 5 minutes).
    bool match = false;
    for (int i = 0; i < 600 && !match; ++i) {
        __try { match = !std::memcmp(exe + rvaBlock, blockBytes, sizeof blockBytes); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (!match) Sleep(500);
    }
    if (!match) { Log("skyfix: RenderSkyBox bytes at exe+0x%X do not match; refused (sky unchanged)\n", rvaBlock); return 0; }
    if (!AddVectoredExceptionHandler(1, Breakpoint)) { Log("skyfix: no exception handler; refused\n"); return 0; }
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, options.mainThread);
    bool armed = false;
    const char* why = "thread not opened";
    if (thread && SuspendThread(thread) != static_cast<DWORD>(-1)) {
        CONTEXT c{};
        c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        if (!GetThreadContext(thread, &c)) why = "context not read";
        else if (c.Dr7 & 0xC) why = "Dr1 already in use";
        else {
            c.Dr1 = reinterpret_cast<DWORD64>(exe + rvaTrap);
            c.Dr7 = (c.Dr7 & ~0xF00000ull & ~0xCull) | 0x4ull;   // L1; RW1/LEN1 (bits 20-23) = 00 execute
            armed = SetThreadContext(thread, &c) != FALSE;
            why = armed ? "" : "context not written";
        }
        ResumeThread(thread);
    }
    if (thread) CloseHandle(thread);
    Log("skyfix: sky dome scale %.1f%s: execute breakpoint at exe+0x%X on main thread %lu %s%s\n", options.scale,
        options.scaleFlag ? " (+scale flag)" : "", rvaTrap, options.mainThread, armed ? "armed" : "NOT armed: ", why);
    if (!armed) return 0;
    for (;;) {
        Sleep(10000);
        Log("skyfix: hits=%ld scaled=%ld refused=%ld\n", hits.load(), scaled.load(), refused.load());
    }
}
}

void Arm(const std::filesystem::path& log, const Options& o)
{
    logPath = log;
    options = o;
    if (!(options.scale >= 1.f && options.scale <= 100000.f) || !options.mainThread) { Log("skyfix: bad options; off\n"); return; }
    if (HANDLE thread = CreateThread(nullptr, 0, Install, nullptr, 0, nullptr)) {
        CloseHandle(thread);
        Log("skyfix: requested scale %.1f\n", options.scale);
    }
}
}
