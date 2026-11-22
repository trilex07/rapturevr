// See movie_watch.h.
#include "movie_watch.h"
#include "haptics_policy.h"
#include "pad_input.h"
#include "xr_screen.h"
#include <Windows.h>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace moviewatch {
namespace {
constexpr std::uintptr_t rvaMovieGlobal = 0x1EBCDE8;      // gEnv->pMovieSystem (e64-mov2)
constexpr std::uintptr_t rvaMovieVtable = 0x1C472C0;      // CMovieSystem vtable (e64-mov2)
// e64-vt1 live code: vtable[16] = mov rax,[rcx+0x48]; sub rax,[rcx+0x40]; sar rax,5 (GetNumPlayingSequences),
// vtable[15] = [[rcx+0x40] + i*0x20] (GetPlayingSequence). Sequence name: char* at +0x48 (e64-mov2, 99/99 names).
constexpr std::uintptr_t offSequences = 0x28, offPlaying = 0x40, playingStride = 0x20, offName = 0x48;
constexpr unsigned slotPlaySequenceByName = 0xD0 / 8;     // e64-vt1, lab test only
std::filesystem::path logPath;
char prefix[64] = "VO_SEQ_";
char testSequence[96] = "";                               // lab only: MovieTestSequence (runner -Set)
unsigned testAfterMs = 20000;
std::atomic<unsigned long long> memoryStarts{0};
std::atomic<int> memoryPlaying{0};
std::mutex nameLock;
std::string lastMemory;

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

// SEH-guarded copy (no C++ objects in this frame).
bool Read(std::uintptr_t address, void* out, size_t size)
{
    if (address < 0x10000) return false;
    __try { std::memcpy(out, reinterpret_cast<const void*>(address), size); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool ReadName(std::uintptr_t sequence, char* out, size_t size)
{
    std::uintptr_t text{};
    if (!Read(sequence + offName, &text, 8) || !Read(text, out, size - 1)) return false;
    out[size - 1] = 0;
    for (size_t i = 0; out[i]; ++i) if (out[i] < 0x20 || out[i] > 0x7E) return false;
    return out[0] != 0;
}

struct Playing { std::uintptr_t seq; char name[64]; };

// Playing list: every element's sequence must be one of the movie system's own sequences (else: not trusted, empty).
std::vector<Playing> PlayingNow(std::uintptr_t movie, const std::vector<std::uintptr_t>& known)
{
    std::uintptr_t p[3]{};
    if (!Read(movie + offPlaying, p, sizeof p) || !p[0] || p[1] <= p[0] || p[2] < p[1] || p[1] - p[0] > playingStride * 32 || (p[1] - p[0]) % playingStride) return {};
    const size_t bytes = p[1] - p[0];
    std::vector<std::uint8_t> raw(bytes);
    if (!Read(p[0], raw.data(), bytes)) return {};
    std::vector<Playing> found;
    for (size_t o = 0; o < bytes; o += playingStride) {
        std::uintptr_t s{};
        std::memcpy(&s, raw.data() + o, 8);
        bool isKnown = false;
        for (std::uintptr_t k : known) if (k == s) { isKnown = true; break; }
        if (!isKnown) return {};
        Playing e{s, {}};
        if (!ReadName(s, e.name, sizeof e.name)) strcpy_s(e.name, "?");
        found.push_back(e);
    }
    return found;
}

// Lab only (MovieTestSequence): the game plays a sequence by name through CMovieSystem::PlaySequence(const char*, parent,
// bResetFX, bTracked, start, end) = vtable +0xD0 (e64-vt1: FindSequence via +0x58, then PlaySequence(IAnimSequence*)
// +0xC8). Runs on the game's polling (main) thread through the pad hook. Never in the shipped profile.
// (e64-mem1: the console route `#Movie.PlaySequence(...)` through IConsole::ExecuteString +0x118 ran nothing here.)
using PlayFn = void(__fastcall*)(void*, const char*, void*, bool, bool, float, float);
std::uintptr_t testBase{};
void CallPlay(PlayFn fn, void* movie, const char* name)
{
    __try { fn(movie, name, nullptr, true, false, -3.402823466e+38F, -3.402823466e+38F); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("movie: test play faulted\n"); }
}
void PlayOnPollThread()
{
    std::uintptr_t movie{}, vtable{};
    if (!Read(testBase + rvaMovieGlobal, &movie, 8) || !movie || !Read(movie, &vtable, 8) || vtable != testBase + rvaMovieVtable) { Log("movie: test play refused\n"); return; }
    const PlayFn fn = reinterpret_cast<PlayFn*>(vtable)[slotPlaySequenceByName];
    Log("movie: TEST (MovieTestSequence) PlaySequence(\"%s\") on thread %lu tick=%llu\n", testSequence, GetCurrentThreadId(), GetTickCount64());
    CallPlay(fn, reinterpret_cast<void*>(movie), testSequence);
}
void PlayForTest(std::uintptr_t base)
{
    testBase = base;
    if (!pad::RunOnceOnPollThread(&PlayOnPollThread)) Log("movie: test play not queued\n");
}

DWORD WINAPI Poll(LPVOID)
{
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < rvaMovieGlobal + 8) { Log("movie: not the pinned exe; watcher off\n"); return 0; }
    std::vector<std::uintptr_t> known;
    std::vector<Playing> was;
    bool loggedReady{};
    unsigned long long polls{}, gameplaySince{};
    bool testDone = testSequence[0] == 0;
    for (;;) {
        Sleep(100);
        ++polls;
        std::uintptr_t movie{}, vtable{};
        if (!Read(base + rvaMovieGlobal, &movie, 8) || !movie || !Read(movie, &vtable, 8)) continue;
        if (vtable != base + rvaMovieVtable) {
            Log("movie: object at gEnv+0x1EBCDE8 has vtable exe+0x%llX, not CMovieSystem; watcher off\n", static_cast<unsigned long long>(vtable - base));
            return 0;
        }
        // All sequences (re-read every second: a level load replaces them).
        if (known.empty() || polls % 10 == 0) {
            std::uintptr_t v[3]{};
            if (!Read(movie + offSequences, v, sizeof v) || v[1] < v[0] || v[1] - v[0] > 8 * 4096 || (v[1] - v[0]) % 8) continue;
            std::vector<std::uintptr_t> list((v[1] - v[0]) / 8);
            if (!list.empty() && !Read(v[0], list.data(), list.size() * 8)) continue;
            if (list != known) {
                known = list;
                char first[64]{};
                if (!known.empty() && ReadName(known[0], first, sizeof first))
                    Log("movie: %zu sequences in the movie system (first '%s')%s\n", known.size(), first, loggedReady ? "" : "; watching the playing list");
                loggedReady = true;
            }
        }
        if (known.empty()) continue;
        if (!testDone) {
            const unsigned long long t = GetTickCount64();
            if (xrdiag::FrameClass() == 0) { if (!gameplaySince) gameplaySince = t; } else gameplaySince = 0;
            if (gameplaySince && t - gameplaySince >= testAfterMs) { testDone = true; PlayForTest(base); }
        }
        const std::vector<Playing> now = PlayingNow(movie, known);
        int memory = 0;
        for (const Playing& e : now) {
            const bool isMemory = haptics::IsMemorySequence(e.name, prefix);
            memory += isMemory ? 1 : 0;
            bool old = false;
            for (const Playing& w : was) if (w.seq == e.seq) { old = true; break; }
            if (old) continue;
            unsigned long long serial = memoryStarts.load();
            if (isMemory) {
                {
                    std::lock_guard<std::mutex> guard(nameLock);
                    lastMemory = e.name;
                }
                serial = ++memoryStarts;
            }
            Log("movie: start %s memory=%d serial=%llu playing=%zu tick=%llu\n", e.name, isMemory ? 1 : 0, serial, now.size(), GetTickCount64());
        }
        for (const Playing& w : was) {
            bool still = false;
            for (const Playing& e : now) if (e.seq == w.seq) { still = true; break; }
            if (!still) Log("movie: stop %s tick=%llu\n", w.name, GetTickCount64());
        }
        memoryPlaying.store(memory);
        was = now;
    }
}
}

void Start(const std::filesystem::path& log, const std::filesystem::path& ini)
{
    logPath = log;
    if (!GetPrivateProfileIntW(L"RaptureVR", L"MovieWatch", 1, ini.c_str())) { Log("movie: MovieWatch=0, watcher off\n"); return; }
    wchar_t text[96]{};
    GetPrivateProfileStringW(L"RaptureVR", L"MemorySequencePrefix", L"VO_SEQ_", text, 64, ini.c_str());
    WideCharToMultiByte(CP_ACP, 0, text, -1, prefix, sizeof prefix, nullptr, nullptr);
    GetPrivateProfileStringW(L"RaptureVR", L"MovieTestSequence", L"", text, 96, ini.c_str());
    WideCharToMultiByte(CP_ACP, 0, text, -1, testSequence, sizeof testSequence, nullptr, nullptr);
    for (char* c = testSequence; *c; ++c) if (!((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_')) { testSequence[0] = 0; break; }
    testAfterMs = GetPrivateProfileIntW(L"RaptureVR", L"MovieTestAfterMs", 20000, ini.c_str());
    Log("movie: watcher armed (gEnv+0x1EBCDE8 movie system, memory prefix '%s')%s%s\n", prefix, testSequence[0] ? "; LAB TEST sequence " : "", testSequence);
    if (HANDLE thread = CreateThread(nullptr, 0, &Poll, nullptr, 0, nullptr)) CloseHandle(thread);
}
unsigned long long MemoryStarts() { return memoryStarts.load(); }
std::string LastMemory() { std::lock_guard<std::mutex> guard(nameLock); return lastMemory; }
bool MemoryPlaying() { return memoryPlaying.load() > 0; }
}
