#include "sampler.h"

#include <Psapi.h>
#include <TlHelp32.h>

#include <intrin.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sampler {
namespace {
// ---------------------------------------------------------------------------
// Module table, captured before a window. Function lookup is a binary search
// in each module's own .pdata, so no loader or function-table lock is taken
// while a target thread is suspended (that thread could hold one).
struct Module {
    std::uintptr_t base{}, size{};
    const RUNTIME_FUNCTION* pdata{};
    DWORD pdataCount{};
    char name[64]{};
};
std::vector<Module> modules;   // index 0 is the main executable
SRWLOCK modulesLock = SRWLOCK_INIT;

void AddModule(HMODULE handle)
{
    Module module;
    __try {
        const auto base = reinterpret_cast<const std::uint8_t*>(handle);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return;
        module.base = reinterpret_cast<std::uintptr_t>(base);
        module.size = nt->OptionalHeader.SizeOfImage;
        const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
        if (directory.VirtualAddress && directory.Size >= sizeof(RUNTIME_FUNCTION)) {
            module.pdata = reinterpret_cast<const RUNTIME_FUNCTION*>(base + directory.VirtualAddress);
            module.pdataCount = directory.Size / sizeof(RUNTIME_FUNCTION);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    wchar_t wide[MAX_PATH]{};
    if (K32GetModuleBaseNameW(GetCurrentProcess(), handle, wide, MAX_PATH))
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, module.name, sizeof module.name - 1, nullptr, nullptr);
    else
        strcpy_s(module.name, "?");
    modules.push_back(module);
}

void SnapshotModules()
{
    AcquireSRWLockExclusive(&modulesLock);
    modules.clear();
    AddModule(GetModuleHandleW(nullptr));
    HMODULE handles[1024]{};
    DWORD needed = 0;
    if (K32EnumProcessModules(GetCurrentProcess(), handles, sizeof handles, &needed)) {
        const DWORD count = (std::min<DWORD>)(needed / sizeof(HMODULE), 1024);
        for (DWORD i = 0; i < count; ++i)
            if (handles[i] != GetModuleHandleW(nullptr)) AddModule(handles[i]);
    }
    ReleaseSRWLockExclusive(&modulesLock);
}

int ModuleIndex(std::uint64_t address)
{
    for (size_t i = 0; i < modules.size(); ++i)
        if (address >= modules[i].base && address < modules[i].base + modules[i].size) return static_cast<int>(i);
    return -1;
}

// Lock-free RtlLookupFunctionEntry replacement for the snapshot modules.
const RUNTIME_FUNCTION* Lookup(std::uint64_t address, std::uint64_t* imageBase, int* moduleIndex)
{
    const int index = ModuleIndex(address);
    *moduleIndex = index;
    if (index < 0) return nullptr;
    const Module& module = modules[index];
    *imageBase = module.base;
    if (!module.pdata) return nullptr;
    const DWORD rva = static_cast<DWORD>(address - module.base);
    DWORD low = 0, high = module.pdataCount;
    while (low < high) {
        const DWORD middle = (low + high) / 2;
        const RUNTIME_FUNCTION& entry = module.pdata[middle];
        if (rva < entry.BeginAddress) high = middle;
        else if (rva >= entry.EndAddress) low = middle + 1;
        else {
            // Chained entries (UNW_FLAG_CHAININFO) are resolved by RtlVirtualUnwind itself.
            return &entry;
        }
    }
    return nullptr;
}

// Function start for an address: follow chained unwind info back to the primary entry.
std::uint64_t PrimaryBegin(const Module& module, const RUNTIME_FUNCTION* entry)
{
    for (int guard = 0; guard < 8 && entry; ++guard) {
        DWORD unwind = entry->UnwindData;
        if (unwind & 1) {   // indirect entry (rare, ARM-style); treat as primary
            return entry->BeginAddress;
        }
        const auto* info = reinterpret_cast<const std::uint8_t*>(module.base + unwind);
        const std::uint8_t flags = info[0] >> 3;
        if (!(flags & UNW_FLAG_CHAININFO)) return entry->BeginAddress;
        const std::uint8_t codes = info[2];
        const DWORD offset = 4 + ((codes + 1) & ~1u) * 2;
        entry = reinterpret_cast<const RUNTIME_FUNCTION*>(info + offset);
    }
    return entry ? entry->BeginAddress : 0;
}

// Unwinds a suspended thread's context. No allocation, no locks; a fault ends the walk.
int Unwind(CONTEXT context, std::uint64_t* out, int max)
{
    int count = 0;
    __try {
        while (count < max) {
            const std::uint64_t rip = context.Rip;
            if (!rip) break;
            out[count++] = rip;
            std::uint64_t imageBase = 0;
            int moduleIndex = -1;
            const RUNTIME_FUNCTION* entry = Lookup(rip, &imageBase, &moduleIndex);
            if (!entry) {
                // Leaf code without unwind data: only valid for the interrupted frame.
                if (count != 1 || moduleIndex < 0) break;
                context.Rip = *reinterpret_cast<const std::uint64_t*>(context.Rsp);
                context.Rsp += 8;
                continue;
            }
            void* handlerData{};
            DWORD64 establisher{};
            const std::uint64_t rsp = context.Rsp;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, rip, const_cast<PRUNTIME_FUNCTION>(entry), &context,
                             &handlerData, &establisher, nullptr);
            if (context.Rip == rip && context.Rsp == rsp) break;
            if (context.Rsp < rsp) break;   // stacks grow down; unwinding must move up
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return count;
}

// --- Names -----------------------------------------------------------------
const char* ExportNameRaw(const Module& module, std::uint64_t rva, std::uint64_t* exportRva)
{
    const char* bestName = nullptr;
    std::uint64_t bestRva = 0;
    __try {
        const auto base = reinterpret_cast<const std::uint8_t*>(module.base);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (!directory.VirtualAddress) return nullptr;
        const auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + directory.VirtualAddress);
        const auto* names = reinterpret_cast<const DWORD*>(base + exports->AddressOfNames);
        const auto* ordinals = reinterpret_cast<const WORD*>(base + exports->AddressOfNameOrdinals);
        const auto* functions = reinterpret_cast<const DWORD*>(base + exports->AddressOfFunctions);
        for (DWORD i = 0; i < exports->NumberOfNames; ++i) {
            const DWORD function = functions[ordinals[i]];
            // Skip forwarders (they point inside the export directory).
            if (function >= directory.VirtualAddress && function < directory.VirtualAddress + directory.Size) continue;
            if (function <= rva && function >= bestRva) {
                bestRva = function;
                bestName = reinterpret_cast<const char*>(base + names[i]);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
    *exportRva = bestRva;
    return bestName;
}

std::string ExportName(const Module& module, std::uint64_t rva, std::uint64_t* exportRva)
{
    const char* name = ExportNameRaw(module, rva, exportRva);
    return name ? std::string(name) : std::string();
}

bool StartsWith(const std::string& text, const char* prefix) { return text.rfind(prefix, 0) == 0; }

bool IsDriverModule(const char* name)
{
    char lower[64]{};
    for (int i = 0; i < 63 && name[i]; ++i) lower[i] = static_cast<char>(tolower(static_cast<unsigned char>(name[i])));
    return strstr(lower, "d3d11") || strstr(lower, "dxgi") || strstr(lower, "nvwgf") || strstr(lower, "nvldumd") ||
           strstr(lower, "nvd3dum") || strstr(lower, "aticfx") || strstr(lower, "amdxx") || strstr(lower, "igd10") ||
           strstr(lower, "igdumd") || strstr(lower, "d3d10warp") || strstr(lower, "gdi32") || strstr(lower, "win32u");
}

struct Resolved {
    std::string name;
    int module{-1};
    bool wait{};       // kernel wait/delay/yield system call or a known spin-yield
    bool driver{};
};
std::unordered_map<std::uint64_t, Resolved> nameCache;

const Resolved& Resolve(std::uint64_t key)
{
    auto found = nameCache.find(key);
    if (found != nameCache.end()) return found->second;
    Resolved resolved;
    const int index = static_cast<int>(key >> 40) - 1;
    const std::uint64_t rva = key & ((std::uint64_t{1} << 40) - 1);
    char text[256]{};
    if (index < 0 || index >= static_cast<int>(modules.size())) {
        sprintf_s(text, "?0x%llX", static_cast<unsigned long long>(rva));
    } else {
        const Module& module = modules[index];
        resolved.module = index;
        resolved.driver = IsDriverModule(module.name);
        std::uint64_t exportRva = 0;
        const std::string exported = index == 0 ? std::string() : ExportName(module, rva, &exportRva);
        if (!exported.empty() && rva - exportRva < 0x2000) {
            if (rva == exportRva) sprintf_s(text, "%s!%s", module.name, exported.c_str());
            else sprintf_s(text, "%s!%s+0x%llX", module.name, exported.c_str(), static_cast<unsigned long long>(rva - exportRva));
            // Wait-like system calls and spin-yields. A thread inside one of these is
            // either blocked in the kernel or giving its time slice away.
            static const char* const waits[] = {"NtWaitFor", "ZwWaitFor", "NtDelayExecution", "ZwDelayExecution",
                "NtYieldExecution", "ZwYieldExecution", "NtRemoveIoCompletion", "ZwRemoveIoCompletion",
                "NtSignalAndWait", "ZwSignalAndWait", "NtReplyWaitReceivePort", "NtWaitForAlertByThreadId",
                "NtWaitForWorkViaWorkerFactory", "NtUserMsgWaitForMultipleObjectsEx", "NtGdiDdDDIWaitFor",
                "NtUserWaitMessage", "SwitchToThread", "NtAlertThreadByThreadId"};
            for (const char* prefix : waits) if (StartsWith(exported, prefix) && strcmp(prefix, "NtAlertThreadByThreadId")) resolved.wait = true;
        } else if (index == 0) {
            sprintf_s(text, "exe+0x%llX", static_cast<unsigned long long>(rva));
        } else {
            sprintf_s(text, "%s+0x%llX", module.name, static_cast<unsigned long long>(rva));
        }
    }
    resolved.name = text;
    return nameCache.emplace(key, std::move(resolved)).first->second;
}

std::uint64_t KeyForUnguarded(std::uint64_t address)
{
    std::uint64_t imageBase = 0;
    int index = -1;
    const RUNTIME_FUNCTION* entry = Lookup(address, &imageBase, &index);
    if (index < 0) return address & ((std::uint64_t{1} << 40) - 1);
    const Module& module = modules[index];
    const std::uint64_t begin = entry ? PrimaryBegin(module, entry) : address - module.base;
    return (static_cast<std::uint64_t>(index) + 1) << 40 | begin;
}

// A module unloaded after the snapshot must not fault the game's process.
std::uint64_t KeyFor(std::uint64_t address)
{
    __try {
        return KeyForUnguarded(address);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return address & ((std::uint64_t{1} << 40) - 1);
    }
}

const RUNTIME_FUNCTION* LookupGuarded(std::uint64_t address, std::uint64_t* imageBase, int* index)
{
    __try {
        const RUNTIME_FUNCTION* entry = Lookup(address, imageBase, index);
        if (entry) { volatile DWORD probe = entry->UnwindData; (void)probe; }
        return entry;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *index = -1;
        return nullptr;
    }
}

// A leaf frame's key uses the exact function start; for syscall stubs that is the export.
std::uint64_t LeafKey(std::uint64_t address)
{
    std::uint64_t imageBase = 0;
    int index = -1;
    const RUNTIME_FUNCTION* entry = LookupGuarded(address, &imageBase, &index);
    if (index > 0 && !entry) {
        // System-call stubs in ntdll/win32u have no unwind entry: key them by nearest export.
        std::uint64_t exportRva = 0;
        const std::uint64_t rva = address - modules[index].base;
        if (!ExportName(modules[index], rva, &exportRva).empty() && rva - exportRva < 0x40)
            return (static_cast<std::uint64_t>(index) + 1) << 40 | exportRva;
    }
    return KeyFor(address);
}

void AppendLog(const std::filesystem::path& path, const char* format, ...)
{
    if (path.empty()) return;
    FILE* file{};
    if (_wfopen_s(&file, path.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

ULONGLONG ThreadCpu(HANDLE thread)
{
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetThreadTimes(thread, &created, &exited, &kernel, &user)) return 0;
    return (ULONGLONG{kernel.dwHighDateTime} << 32 | kernel.dwLowDateTime) +
           (ULONGLONG{user.dwHighDateTime} << 32 | user.dwLowDateTime);
}

struct Sample {
    std::uint8_t thread{}, depth{};
    std::uint64_t frames[maxDepth]{};
};

using Counts = std::vector<std::pair<std::uint64_t, unsigned>>;
Counts Sorted(const std::unordered_map<std::uint64_t, unsigned>& map)
{
    Counts counts(map.begin(), map.end());
    std::sort(counts.begin(), counts.end(), [](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    return counts;
}
}  // namespace

std::uint64_t FunctionKey(std::uint64_t address)
{
    AcquireSRWLockShared(&modulesLock);
    const std::uint64_t key = KeyFor(address);
    ReleaseSRWLockShared(&modulesLock);
    return key;
}

std::string KeyName(std::uint64_t key)
{
    AcquireSRWLockShared(&modulesLock);
    std::string name = Resolve(key).name;
    ReleaseSRWLockShared(&modulesLock);
    return name;
}

bool Run(const Options& options, const DWORD* ids, const char* const* roles, int count, Summary* out)
{
    Summary summary;
    count = (std::min)(count, maxThreads);
    const unsigned durationMs = (std::clamp)(options.durationMs, 1000u, 30000u);
    const unsigned intervalUs = (std::clamp)(options.intervalUs, 250u, 20000u);
    SnapshotModules();
    nameCache.clear();

    HANDLE handles[maxThreads]{};
    int opened = 0;
    for (int i = 0; i < count; ++i) {
        summary.thread[i].id = ids[i];
        summary.thread[i].role = roles ? roles[i] : "";
        if (ids[i] == GetCurrentThreadId()) continue;   // never suspend ourselves
        handles[i] = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, ids[i]);
        if (handles[i]) ++opened;
        if (handles[i]) {
            using QueryFn = LONG(NTAPI*)(HANDLE, int, PVOID, ULONG, PULONG);
            static const auto query = reinterpret_cast<QueryFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
            PVOID start{};
            if (query && query(handles[i], 9 /* ThreadQuerySetWin32StartAddress */, &start, sizeof start, nullptr) >= 0)
                summary.thread[i].startAddress = reinterpret_cast<std::uint64_t>(start);
        }
    }
    summary.threads = count;
    if (!opened) {
        if (out) *out = summary;
        return false;
    }

    const size_t capacity = static_cast<size_t>(durationMs) * 1000 / intervalUs * count + 64;
    std::vector<Sample> samples(capacity);   // allocated before any thread is suspended
    size_t used = 0;
    // Pacing: spin to a jittered target time (0.5..1.5 x interval). No timer object:
    // a high-resolution timer phase-locks samples to the target's own timer wakeups
    // (measured offline: 50% sampled vs 38% true wait share) and also changes the
    // expiry granularity of the game's timers. Costs one logical CPU while sampling.
    summary.highResolutionTimer = false;
    std::uint64_t random = 0x9E3779B97F4A7C15ull ^ __rdtsc();
    LARGE_INTEGER frequency{}, begin{}, end{};
    QueryPerformanceFrequency(&frequency);
    ULONGLONG cpuBefore[maxThreads]{};
    for (int i = 0; i < count; ++i) if (handles[i]) cpuBefore[i] = ThreadCpu(handles[i]);
    double suspendTotal = 0, suspendMax = 0;
    unsigned suspendCount = 0, ticks = 0;
    QueryPerformanceCounter(&begin);
    const LONGLONG stop = begin.QuadPart + frequency.QuadPart * durationMs / 1000;
    for (;;) {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        if (now.QuadPart >= stop) break;
        ++ticks;
        for (int i = 0; i < count && used < capacity; ++i) {
            if (!handles[i]) continue;
            LARGE_INTEGER s0{}, s1{};
            QueryPerformanceCounter(&s0);
            if (SuspendThread(handles[i]) == static_cast<DWORD>(-1)) { ++summary.thread[i].failed; continue; }
            CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
            Sample& sample = samples[used];
            if (GetThreadContext(handles[i], &context)) {
                sample.thread = static_cast<std::uint8_t>(i);
                sample.depth = static_cast<std::uint8_t>(Unwind(context, sample.frames, maxDepth));
                if (sample.depth) ++used;
                else ++summary.thread[i].failed;
            } else {
                ++summary.thread[i].failed;
            }
            ResumeThread(handles[i]);
            QueryPerformanceCounter(&s1);
            const double us = (s1.QuadPart - s0.QuadPart) * 1e6 / frequency.QuadPart;
            suspendTotal += us;
            suspendMax = (std::max)(suspendMax, us);
            ++suspendCount;
        }
        random ^= random << 13; random ^= random >> 7; random ^= random << 17;
        const double factor = 0.5 + static_cast<double>(random >> 11) / 9007199254740992.0;
        LARGE_INTEGER target{};
        QueryPerformanceCounter(&target);
        target.QuadPart += static_cast<LONGLONG>(frequency.QuadPart * (intervalUs * factor) / 1e6);
        for (unsigned spin = 0;; ++spin) {
            QueryPerformanceCounter(&now);
            if (now.QuadPart >= target.QuadPart) break;
            _mm_pause();
            if ((spin & 63) == 63) SwitchToThread();
        }
    }
    QueryPerformanceCounter(&end);
    const double wallMs = (end.QuadPart - begin.QuadPart) * 1000.0 / frequency.QuadPart;
    for (int i = 0; i < count; ++i) {
        if (!handles[i]) continue;
        summary.thread[i].cpuMs = (ThreadCpu(handles[i]) - cpuBefore[i]) / 10000.0;
        summary.thread[i].wallMs = wallMs;
        CloseHandle(handles[i]);
    }
    summary.meanSuspendUs = suspendCount ? suspendTotal / suspendCount : 0;
    summary.maxSuspendUs = suspendMax;
    summary.achievedIntervalUs = ticks ? wallMs * 1000.0 / ticks : 0;

    // --- Aggregate (all threads resumed; allocation is safe again) -----------
    AcquireSRWLockShared(&modulesLock);
    FILE* report{};
    if (!options.report.empty()) _wfopen_s(&report, options.report.c_str(), L"w");
    if (report) {
        fprintf(report, "# RaptureVR sampler report (N1). Read-only; executable addresses are RVAs of the main module.\n");
        fprintf(report, "# window %.1f ms, requested interval %u us, achieved %.1f us, suspend mean %.1f us max %.1f us, high-res timer %d\n",
                wallMs, intervalUs, summary.achievedIntervalUs, summary.meanSuspendUs, summary.maxSuspendUs, summary.highResolutionTimer);
    }
    for (int t = 0; t < count; ++t) {
        ThreadSummary& ts = summary.thread[t];
        std::unordered_map<std::uint64_t, unsigned> self, inclusiveExe, firstExe, waitCaller, categories;
        std::map<std::vector<std::uint64_t>, unsigned> stacks;
        double depthTotal = 0;
        for (size_t s = 0; s < used; ++s) {
            const Sample& sample = samples[s];
            if (sample.thread != t) continue;
            ++ts.samples;
            depthTotal += sample.depth;
            const std::uint64_t leaf = LeafKey(sample.frames[0]);
            ++self[leaf];
            const Resolved& leafInfo = Resolve(leaf);
            if (leafInfo.wait) ++ts.waitSamples;
            if (leafInfo.module == 0) ++ts.exeSamples;
            if (leafInfo.driver) ++ts.driverSamples;
            // Category of the leaf: exe / wait / driver / our proxy / other system code.
            std::uint64_t category = leafInfo.wait ? 1 : leafInfo.module == 0 ? 0 : leafInfo.driver ? 2 : 3;
            ++categories[category];
            std::unordered_set<std::uint64_t> seen;
            std::vector<std::uint64_t> keys;
            bool first = true;
            for (int f = 0; f < sample.depth; ++f) {
                const std::uint64_t key = f == 0 ? leaf : KeyFor(sample.frames[f] - 1);
                keys.push_back(key);
                if ((key >> 40) != 1) continue;   // module index 0 -> stored as 1
                if (seen.insert(key).second) ++inclusiveExe[key];
                if (first) {
                    ++firstExe[key];
                    if (leafInfo.wait) ++waitCaller[key];
                    first = false;
                }
            }
            if (keys.size() > 12) keys.resize(12);
            ++stacks[keys];
        }
        ts.meanDepth = ts.samples ? depthTotal / ts.samples : 0;
        const Counts selfSorted = Sorted(self);
        if (!selfSorted.empty()) { ts.topSelfKey = selfSorted[0].first; ts.topSelfCount = selfSorted[0].second; }
        if (!report) continue;
        const double n = ts.samples ? ts.samples : 1;
        fprintf(report, "\n## thread %lu role=%s start=%s samples=%u failed=%u cpuMs=%.1f wallMs=%.1f busy=%.1f%% meanDepth=%.1f\n",
                ts.id, ts.role, ts.startAddress ? Resolve(KeyFor(ts.startAddress)).name.c_str() : "-", ts.samples, ts.failed, ts.cpuMs, ts.wallMs,
                ts.wallMs ? 100.0 * ts.cpuMs / ts.wallMs : 0, ts.meanDepth);
        fprintf(report, "leaf categories: exe=%.1f%% wait/yield=%.1f%% d3d/driver=%.1f%% other=%.1f%%\n",
                100.0 * categories[0] / n, 100.0 * categories[1] / n, 100.0 * categories[2] / n, 100.0 * categories[3] / n);
        const auto table = [&](const char* title, const Counts& counts, size_t limit) {
            fprintf(report, "\n### %s\n", title);
            for (size_t i = 0; i < counts.size() && i < limit; ++i)
                fprintf(report, "%6u %5.1f%%  %s\n", counts[i].second, 100.0 * counts[i].second / n, Resolve(counts[i].first).name.c_str());
        };
        table("self (leaf function)", selfSorted, 40);
        table("inclusive (executable functions on the stack)", Sorted(inclusiveExe), 60);
        table("nearest executable frame", Sorted(firstExe), 40);
        table("nearest executable frame of waiting samples", Sorted(waitCaller), 25);
        std::vector<std::pair<std::vector<std::uint64_t>, unsigned>> stackList(stacks.begin(), stacks.end());
        std::sort(stackList.begin(), stackList.end(), [](auto& a, auto& b) { return a.second > b.second; });
        fprintf(report, "\n### top stacks (leaf first, up to 12 frames)\n");
        for (size_t i = 0; i < stackList.size() && i < 60; ++i) {
            fprintf(report, "%6u %5.1f%% ", stackList[i].second, 100.0 * stackList[i].second / n);
            for (const auto key : stackList[i].first) fprintf(report, " %s", Resolve(key).name.c_str());
            fprintf(report, "\n");
        }
    }
    if (report) fclose(report);
    for (int t = 0; t < count; ++t) {
        const ThreadSummary& ts = summary.thread[t];
        const double n = ts.samples ? ts.samples : 1;
        AppendLog(options.log, "sampler: thread=%lu role=%s start=%s samples=%u failed=%u busy=%.1f%% wait=%.1f%% exe=%.1f%% driver=%.1f%% depth=%.1f top=%s (%.1f%%)\n",
                  ts.id, ts.role, ts.startAddress ? Resolve(KeyFor(ts.startAddress)).name.c_str() : "-", ts.samples, ts.failed,
                  ts.wallMs ? 100.0 * ts.cpuMs / ts.wallMs : 0, 100.0 * ts.waitSamples / n,
                  100.0 * ts.exeSamples / n, 100.0 * ts.driverSamples / n, ts.meanDepth,
                  ts.topSelfCount ? Resolve(ts.topSelfKey).name.c_str() : "-", 100.0 * ts.topSelfCount / n);
    }
    ReleaseSRWLockShared(&modulesLock);
    AppendLog(options.log, "sampler: window=%.0f ms interval=%.0f us suspendMean=%.1f us suspendMax=%.1f us hiresTimer=%d report=%ls\n",
              wallMs, summary.achievedIntervalUs, summary.meanSuspendUs, summary.maxSuspendUs, summary.highResolutionTimer,
              options.report.c_str());
    if (out) *out = summary;
    return true;
}

namespace {
struct ArmState {
    std::filesystem::path log;
    std::function<DWORD()> presentThread;
    DWORD initialThread{};
    std::function<void()> onStart;
} arm;

// Two busiest threads (CPU over ~1 s) that are not already chosen. Read-only queries.
int BusiestOthers(const DWORD* exclude, int excludeCount, DWORD* out, int max)
{
    std::vector<std::pair<DWORD, HANDLE>> threads;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 entry{sizeof entry};
    for (BOOL ok = Thread32First(snapshot, &entry); ok; ok = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == GetCurrentThreadId()) continue;
        if (std::find(exclude, exclude + excludeCount, entry.th32ThreadID) != exclude + excludeCount) continue;
        if (HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID))
            threads.emplace_back(entry.th32ThreadID, h);
    }
    CloseHandle(snapshot);
    std::vector<ULONGLONG> before(threads.size());
    for (size_t i = 0; i < threads.size(); ++i) before[i] = ThreadCpu(threads[i].second);
    Sleep(1000);
    std::vector<std::pair<ULONGLONG, DWORD>> ranked;
    for (size_t i = 0; i < threads.size(); ++i) {
        ranked.emplace_back(ThreadCpu(threads[i].second) - before[i], threads[i].first);
        CloseHandle(threads[i].second);
    }
    std::sort(ranked.rbegin(), ranked.rend());
    int n = 0;
    for (size_t i = 0; i < ranked.size() && n < max; ++i) {
        AppendLog(arm.log, "sampler: candidate thread=%lu cpuMs/s=%.1f\n", ranked[i].second, ranked[i].first / 10000.0);
        out[n++] = ranked[i].second;
    }
    return n;
}

DWORD WINAPI Watcher(LPVOID)
{
    try {
        wchar_t local[MAX_PATH]{};
        const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
        if (!length || length >= MAX_PATH) return 0;
        const auto folder = std::filesystem::path(local) / L"RaptureVR" / L"captures";
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        wchar_t name[64]{};
        swprintf_s(name, L"sample-%lu.req", GetCurrentProcessId());
        const auto request = folder / name;
        for (int done = 0; done < 3;) {
            Sleep(250);
            if (!std::filesystem::exists(request, error)) continue;
            unsigned seconds = 10;
            if (FILE* file{}; !_wfopen_s(&file, request.c_str(), L"r") && file) {
                if (fscanf_s(file, "%u", &seconds) != 1) seconds = 10;
                fclose(file);
            }
            std::filesystem::remove(request, error);
            ++done;
            AppendLog(arm.log, "sampler: request %d accepted, %u s, tick=%llu\n", done, seconds, GetTickCount64());
            if (arm.onStart) arm.onStart();
            DWORD ids[maxThreads]{};
            const char* roles[maxThreads]{};
            int count = 0;
            const DWORD present = arm.presentThread ? arm.presentThread() : 0;
            if (present) { ids[count] = present; roles[count++] = "present"; }
            if (arm.initialThread && arm.initialThread != present) { ids[count] = arm.initialThread; roles[count++] = "initial"; }
            DWORD others[maxThreads]{};
            const int extra = BusiestOthers(ids, count, others, maxThreads - count);
            for (int i = 0; i < extra; ++i) { ids[count] = others[i]; roles[count++] = "busy-other"; }
            Options options;
            options.durationMs = seconds * 1000;
            options.log = arm.log;
            wchar_t reportName[96]{};
            swprintf_s(reportName, L"profile-%lu-%llu.txt", GetCurrentProcessId(), GetTickCount64());
            options.report = folder / reportName;
            const ULONGLONG start = GetTickCount64();
            Summary summary;
            const bool ok = Run(options, ids, roles, count, &summary);
            AppendLog(arm.log, "sampler: done ok=%d threads=%d startTick=%llu endTick=%llu\n", ok, count, start, GetTickCount64());
        }
    } catch (...) {
    }
    return 0;
}
}  // namespace

void Arm(const std::filesystem::path& log, std::function<DWORD()> presentThread, DWORD initialThread,
         std::function<void()> onStart)
{
    arm.log = log;
    arm.presentThread = std::move(presentThread);
    arm.initialThread = initialThread;
    arm.onStart = std::move(onStart);
    const HANDLE thread = CreateThread(nullptr, 0, Watcher, nullptr, 0, nullptr);
    AppendLog(log, "sampler: %s; waiting for %%LOCALAPPDATA%%\\RaptureVR\\captures\\sample-%lu.req\n",
              thread ? "armed" : "thread creation FAILED", GetCurrentProcessId());
    if (thread) CloseHandle(thread);
}
}  // namespace sampler
