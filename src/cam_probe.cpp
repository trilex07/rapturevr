// See cam_probe.h. Read-only: nothing in the game is written.
#include "cam_probe.h"
#include <TlHelp32.h>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace camprobe {
namespace {
std::filesystem::path logPath;
const std::uint8_t* exeBase{};
std::size_t exeSize{};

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

struct Span { const std::uint8_t* begin{}; std::size_t size{}; };
Span text, rdata, data;

bool LoadSections()
{
    exeBase = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exeBase);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exeBase + dos->e_lfanew);
    exeSize = nt->OptionalHeader.SizeOfImage;
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        const Span span{exeBase + section->VirtualAddress, section->Misc.VirtualSize};
        if (!std::memcmp(section->Name, ".text\0\0\0", 8)) text = span;
        else if (!std::memcmp(section->Name, ".rdata\0\0", 8)) rdata = span;
        else if (!std::memcmp(section->Name, ".data\0\0\0", 8)) data = span;
    }
    return text.size && rdata.size && data.size;
}

std::uint64_t Rva(std::uint64_t address)
{
    const auto base = reinterpret_cast<std::uint64_t>(exeBase);
    return address >= base && address < base + exeSize ? address - base : 0;
}

bool IsRipLea(const std::uint8_t* p)
{
    return (p[0] == 0x48 || p[0] == 0x4C) && p[1] == 0x8D && (p[2] & 0xC7) == 0x05;
}
const std::uint8_t* RipTarget(const std::uint8_t* p)
{
    std::int32_t displacement{};
    std::memcpy(&displacement, p + 3, 4);
    return p + 7 + displacement;
}
const std::uint8_t* FindString(const char* name)
{
    const std::size_t length = std::strlen(name) + 1;
    for (std::size_t i = 1; i + length <= rdata.size; ++i)
        if (rdata.begin[i - 1] == 0 && !std::memcmp(rdata.begin + i, name, length)) return rdata.begin + i;
    return nullptr;
}

// ---- function bounds and dumps ----------------------------------------------
std::set<DWORD> dumped;
std::filesystem::path captureFolder;
unsigned dumpBudget = 64;

const RUNTIME_FUNCTION* RootOf(const RUNTIME_FUNCTION* entry)
{
    for (int depth = 0; entry && depth < 8; ++depth) {
        const auto* info = exeBase + entry->UnwindData;
        if (!((info[0] >> 3) & UNW_FLAG_CHAININFO)) return entry;
        const unsigned codes = info[2];
        entry = reinterpret_cast<const RUNTIME_FUNCTION*>(info + 4 + ((codes + 1) & ~1u) * 2);
    }
    return entry;
}

bool CopyGuarded(void* destination, const void* source, size_t bytes)
{
    __try { memcpy(destination, source, bytes); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void DumpRange(DWORD begin, DWORD end, const char* why, std::uint64_t forRva)
{
    if (dumped.count(begin)) return;
    if (!dumpBudget) { Log("camprobe: dump budget exhausted, %s rva=%llX not saved\n", why, forRva); return; }
    if (end <= begin || end - begin > 0x20000) return;
    dumped.insert(begin);
    --dumpBudget;
    std::vector<unsigned char> copy(end - begin);
    if (!CopyGuarded(copy.data(), exeBase + begin, copy.size())) { Log("camprobe: read fault at %lX\n", begin); return; }
    wchar_t name[96]{};
    swprintf_s(name, L"code-%lu-%08lX.bin", GetCurrentProcessId(), begin);
    FILE* file{};
    if (_wfopen_s(&file, (captureFolder / name).c_str(), L"wb") || !file) return;
    fwrite(copy.data(), 1, copy.size(), file);
    fclose(file);
    Log("camprobe: saved %s for rva=%llX begin=%lX end=%lX file=%ls\n", why, forRva, begin, end, name);
}

void DumpFunctionAt(std::uint64_t rva, const char* why)
{
    if (!rva) return;
    DWORD64 imageBase = 0;
    const auto base = reinterpret_cast<DWORD64>(exeBase);
    const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(base + rva, &imageBase, nullptr);
    if (!entry || imageBase != base) { Log("camprobe: rva=%llX has no function entry (%s)\n", rva, why); return; }
    DumpRange(entry->BeginAddress, entry->EndAddress, why, rva);
    const RUNTIME_FUNCTION* root = RootOf(entry);
    if (root && root != entry) DumpRange(root->BeginAddress, root->EndAddress, "root", rva);
}

// ---- watchpoints --------------------------------------------------------------
constexpr int maxSlots = 4, chainDepth = 14, maxRecords = 96, peekBytes = 0x100;
struct Record {
    int slot{};
    DWORD thread{};
    std::uint64_t chain[chainDepth]{};   // [0] = address after the accessing instruction (absolute)
    std::uint64_t regs[16]{};            // rax rcx rdx rbx rsp rbp rsi rdi r8..r15 at the trap
    unsigned char peek[4][peekBytes]{};  // memory at rcx rdx r8 rbx when readable
    bool peekOk[4]{};
    std::atomic<long> hits{0};
};
Record* records = new Record[maxRecords];
std::atomic<int> recordCount{0};
std::atomic<long> overflow{0}, totalHits{0};
std::atomic_flag recordLock = ATOMIC_FLAG_INIT;
std::uint64_t slotAddress[maxSlots]{};
int slotCount = 0;
bool writeOnly = false;   // viewcam request: RW=01 (writes only) instead of read/write
std::atomic<bool> handlerInstalled{false};

void Unwind(CONTEXT context, std::uint64_t* out)
{
    out[0] = context.Rip;
    for (int i = 1; i < chainDepth; ++i) {
        DWORD64 imageBase = 0;
        const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr);
        __try {
            if (!entry) {
                context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
                context.Rsp += 8;
            } else {
                PVOID handlerData{};
                DWORD64 establisher{};
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, const_cast<RUNTIME_FUNCTION*>(entry),
                                 &context, &handlerData, &establisher, nullptr);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
        if (!context.Rip) return;
        out[i] = context.Rip;
    }
}

// Threads this probe armed (written only while no watch is armed). Traps on other threads (for
// example the D020 execute breakpoint on the main thread) are not ours and are passed on.
constexpr int maxArmed = 512;
DWORD armedThreads[maxArmed]{};
std::atomic<int> armedCount{0};
bool IsArmedThread(DWORD id)
{
    const int n = armedCount.load();
    for (int i = 0; i < n; ++i) if (armedThreads[i] == id) return true;
    return false;
}

LONG CALLBACK Handler(EXCEPTION_POINTERS* info)
{
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* context = info->ContextRecord;
    int slot = -1;
    for (int i = 0; i < slotCount; ++i) if (context->Dr6 & (1ull << i)) { slot = i; break; }
    if (slot < 0 || !IsArmedThread(GetCurrentThreadId())) return EXCEPTION_CONTINUE_SEARCH;
    // A peek below may itself touch a watched variable: that nested trap must not take the lock again.
    static thread_local bool inside = false;
    if (inside) { context->Dr6 &= ~0xFull; return EXCEPTION_CONTINUE_EXECUTION; }
    inside = true;
    totalHits.fetch_add(1);
    std::uint64_t chain[chainDepth]{};
    Unwind(*context, chain);
    while (recordLock.test_and_set(std::memory_order_acquire)) {}
    int found = -1;
    const int count = recordCount.load();
    for (int i = 0; i < count && found < 0; ++i)
        if (records[i].slot == slot && !std::memcmp(records[i].chain, chain, sizeof chain)) found = i;
    if (found < 0 && count < maxRecords) {
        Record& r = records[count];
        r.slot = slot;
        r.thread = GetCurrentThreadId();
        std::memcpy(r.chain, chain, sizeof chain);
        std::memcpy(r.regs, &context->Rax, sizeof r.regs);   // CONTEXT keeps Rax..R15 contiguous in this order
        const std::uint64_t peekAt[4]{context->Rcx, context->Rdx, context->R8, context->Rbx};
        for (int k = 0; k < 4; ++k) r.peekOk[k] = peekAt[k] > 0x10000 && CopyGuarded(r.peek[k], reinterpret_cast<const void*>(peekAt[k]), peekBytes);
        recordCount.store(count + 1);
        found = count;
    }
    if (found >= 0) records[found].hits.fetch_add(1); else overflow.fetch_add(1);
    recordLock.clear(std::memory_order_release);
    inside = false;
    context->Dr6 &= ~0xFull;
    return EXCEPTION_CONTINUE_EXECUTION;
}

// Sets (enable=true) or clears our Dr7 enables on every other thread of the process.
int ApplyToThreads(bool enable, int* skipped)
{
    int applied = 0;
    *skipped = 0;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 entry{sizeof entry};
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == GetCurrentThreadId()) continue;
        if (!enable && !IsArmedThread(entry.th32ThreadID)) continue;   // never touch threads we did not arm
        const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, entry.th32ThreadID);
        if (!thread) { ++*skipped; continue; }
        if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
            CONTEXT context{};
            context.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(thread, &context)) {
                bool ok = true;
                if (enable) {
                    if (context.Dr7 & 0xFF) ok = false;   // thread already uses debug registers: leave it alone
                    else {
                        DWORD64* dr[4]{&context.Dr0, &context.Dr1, &context.Dr2, &context.Dr3};
                        for (int i = 0; i < slotCount; ++i) {
                            *dr[i] = slotAddress[i];
                            context.Dr7 |= 1ull << (2 * i);
                            context.Dr7 &= ~(0xFull << (16 + 4 * i));
                            context.Dr7 |= (writeOnly ? 0xDull : 0xFull) << (16 + 4 * i);   // LEN=11 four bytes; RW=01 write or 11 read/write
                        }
                    }
                } else {
                    for (int i = 0; i < slotCount; ++i) context.Dr7 &= ~((3ull << (2 * i)) | (0xFull << (16 + 4 * i)));
                }
                context.Dr6 = 0;
                if (ok && SetThreadContext(thread, &context)) {
                    ++applied;
                    if (enable && armedCount.load() < maxArmed) { armedThreads[armedCount.load()] = entry.th32ThreadID; armedCount.fetch_add(1); }
                } else ++*skipped;
            } else ++*skipped;
            ResumeThread(thread);
        } else ++*skipped;
        CloseHandle(thread);
    }
    CloseHandle(snapshot);
    return applied;
}

const char* const regNames[16]{"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
                               "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};
// Follow-up request: watch <register of an earlier record> + offsets (heap object members).
std::vector<std::uint64_t> staticSites;
struct Follow { bool viewcam{}; bool rcam{}; bool sunpos{}; bool skymat{}; bool vars{}; bool byRva{}; bool on{}; int record{}; int reg{}; unsigned offsets[maxSlots]{}; int count{}; };

void WatchWindow(unsigned windowMs);
void WatchCandidates(const char* what);

// ---- sunpos (E028): points about 1 m from the camera whose direction is also stored as a unit vector
struct SunCandidate { std::uint64_t address{}; float v[3]{}; float dir[3]{}; float distance{}; int cam{}; int unitCopies{}; std::uint64_t firstCopy{}; };

template <class Visit> void ScanWritableMemory(Visit visit)
{
    static float chunk[0x10000 / 4 + 4];
    const std::uint64_t self = reinterpret_cast<std::uint64_t>(chunk);
    std::uint64_t address = 0x10000;
    MEMORY_BASIC_INFORMATION info{};
    while (address < 0x7FFFFFFF0000ull && VirtualQuery(reinterpret_cast<void*>(address), &info, sizeof info)) {
        const std::uint64_t begin = reinterpret_cast<std::uint64_t>(info.BaseAddress), end = begin + info.RegionSize;
        const DWORD p = info.Protect;
        const bool writable = info.State == MEM_COMMIT && !(p & (PAGE_GUARD | PAGE_NOACCESS)) &&
                              (p & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE));
        if (writable && (info.Type == MEM_PRIVATE || (info.Type == MEM_IMAGE && Rva(begin))))
            for (std::uint64_t at = begin; at < end; at += 0x10000) {
                const std::size_t bytes = static_cast<std::size_t>(end - at < 0x10000 ? end - at : 0x10000);
                if (self >= at && self < at + bytes) continue;   // our own buffer
                if (!CopyGuarded(chunk, reinterpret_cast<void*>(at), bytes)) continue;
                const std::size_t words = bytes / 4;
                chunk[words] = chunk[words + 1] = 0;
                for (std::size_t w = 0; w + 2 < words; ++w) visit(at + 4 * w, chunk + w);
            }
        address = end > address ? end : address + 0x1000;
    }
}

void SunPosRequest()
{
    std::uint64_t renderer{};
    CopyGuarded(&renderer, exeBase + 0x1F1A0D0, 8);
    float cam[2][3]{};
    bool have[2]{};
    for (int t = 0; t < 2 && renderer; ++t) {
        float m[12]{};
        have[t] = CopyGuarded(m, reinterpret_cast<void*>(renderer + 0x4BC0 + t * 0x300), sizeof m);
        cam[t][0] = m[3]; cam[t][1] = m[7]; cam[t][2] = m[11];
        if (have[t]) Log("camprobe: sunpos renderer cam%d pos %.4f %.4f %.4f fwd %.4f %.4f %.4f\n", t, m[3], m[7], m[11], m[1], m[5], m[9]);
    }
    if (!have[0] && !have[1]) { Log("camprobe: sunpos no renderer camera\n"); return; }
    constexpr int maxCandidates = 64;
    static SunCandidate candidates[maxCandidates];
    int count = 0, more = 0;
    const std::uint64_t camBegin = renderer + 0x4BC0, camEnd = renderer + 0x4BC0 + 0x600;
    const ULONGLONG t0 = GetTickCount64();
    ScanWritableMemory([&](std::uint64_t address, const float* f) {
        for (int t = 0; t < 2; ++t) {
            if (!have[t]) continue;
            const float dx = f[0] - cam[t][0];
            if (dx > 1.15f || dx < -1.15f) continue;
            const float dy = f[1] - cam[t][1], dz = f[2] - cam[t][2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (!(d2 > 0.85f * 0.85f && d2 < 1.15f * 1.15f)) continue;
            if (address >= camBegin && address < camEnd) return;
            if (count && candidates[count - 1].address + 12 > address) return;   // overlapping triple
            if (count >= maxCandidates) { ++more; return; }
            SunCandidate& c = candidates[count++];
            const float d = std::sqrt(d2);
            c = SunCandidate{address, {f[0], f[1], f[2]}, {dx / d, dy / d, dz / d}, d, t};
            return;
        }
    });
    Log("camprobe: sunpos scan 1: %d candidates (+%d not kept) in %llu ms\n", count, more, GetTickCount64() - t0);
    // Second pass: unit vectors equal to a candidate's direction (the engine's normalized sun direction).
    ScanWritableMemory([&](std::uint64_t address, const float* f) {
        const float l2 = f[0] * f[0] + f[1] * f[1] + f[2] * f[2];
        if (!(l2 > 0.996f && l2 < 1.004f)) return;
        for (int i = 0; i < count; ++i) {
            SunCandidate& c = candidates[i];
            if (std::fabs(f[0] - c.dir[0]) < 2e-3f && std::fabs(f[1] - c.dir[1]) < 2e-3f && std::fabs(f[2] - c.dir[2]) < 2e-3f) {
                if (!c.unitCopies++) c.firstCopy = address;
                if (c.unitCopies <= 4) Log("camprobe: sunpos unit copy of cand %d at %llX%s%llX = %.5f %.5f %.5f\n", i, address,
                                           Rva(address) ? " exe+" : " heap ", Rva(address) ? Rva(address) : address, f[0], f[1], f[2]);
            }
        }
    });
    for (int i = 0; i < count; ++i) {
        const SunCandidate& c = candidates[i];
        Log("camprobe: sunpos cand %d at %llX%s%llX cam%d dist %.4f v %.4f %.4f %.4f dir %.5f %.5f %.5f unitCopies %d\n", i, c.address,
            Rva(c.address) ? " exe+" : " heap ", Rva(c.address) ? Rva(c.address) : c.address, c.cam, c.distance,
            c.v[0], c.v[1], c.v[2], c.dir[0], c.dir[1], c.dir[2], c.unitCopies);
    }
    // Watch the best four: most unit copies, then distance closest to 1.
    slotCount = 0;
    bool used[maxCandidates]{};
    while (slotCount < maxSlots) {
        int best = -1;
        for (int i = 0; i < count; ++i) {
            if (used[i] || (candidates[i].address & 3)) continue;
            if (best < 0 || candidates[i].unitCopies > candidates[best].unitCopies ||
                (candidates[i].unitCopies == candidates[best].unitCopies &&
                 std::fabs(candidates[i].distance - 1) < std::fabs(candidates[best].distance - 1))) best = i;
        }
        if (best < 0) break;
        used[best] = true;
        slotAddress[slotCount++] = candidates[best].address;
        Log("camprobe: sunpos slot %d = cand %d (%llX)\n", slotCount - 1, best, candidates[best].address);
    }
    if (!slotCount) return;
    WatchCandidates("sunpos");
}

// E028 step 2: the sun disc behaves like geometry ~0.96 m from the eyes (sky dome centred on the
// centre camera?). Find world matrices with a uniform scale 0.3..3 and the camera as translation:
// row-major 3x4 (translation at +0x0C/+0x1C/+0x2C) or 4x4 with the translation row at +0x30.
void SkyMatRequest()
{
    std::uint64_t renderer{};
    CopyGuarded(&renderer, exeBase + 0x1F1A0D0, 8);
    float cam[2][3]{};
    bool have[2]{};
    for (int t = 0; t < 2 && renderer; ++t) {
        float m[12]{};
        have[t] = CopyGuarded(m, reinterpret_cast<void*>(renderer + 0x4BC0 + t * 0x300), sizeof m);
        cam[t][0] = m[3]; cam[t][1] = m[7]; cam[t][2] = m[11];
        if (have[t]) Log("camprobe: skymat renderer cam%d pos %.4f %.4f %.4f\n", t, m[3], m[7], m[11]);
    }
    if (!have[0] && !have[1]) return;
    auto nearCam = [&](float x, float y, float z) {
        for (int t = 0; t < 2; ++t)
            if (have[t] && std::fabs(x - cam[t][0]) < 0.3f && std::fabs(y - cam[t][1]) < 0.3f && std::fabs(z - cam[t][2]) < 0.3f) return true;
        return false;
    };
    auto zero = [](float v) { return std::fabs(v) < 1e-3f; };
    std::uint64_t found[32]{};
    bool exact[32]{};
    int count = 0, more = 0;
    const ULONGLONG t0 = GetTickCount64();
    static float window[16];
    ScanWritableMemory([&](std::uint64_t address, const float* f) {
        const float r = f[0];
        if (!(r > 0.3f && r < 3.f)) return;
        // Needs 16 floats; the visitor guarantees only 3, so copy guarded.
        if (!CopyGuarded(window, reinterpret_cast<const void*>(address), sizeof window)) return;
        const float* m = window;
        int kind = 0;
        if (zero(m[1]) && zero(m[2]) && zero(m[4]) && std::fabs(m[5] - r) < 1e-3f && zero(m[6]) && zero(m[8]) && zero(m[9]) &&
            std::fabs(m[10] - r) < 1e-3f && nearCam(m[3], m[7], m[11])) kind = 1;
        else if (zero(m[1]) && zero(m[2]) && zero(m[3]) && zero(m[4]) && std::fabs(m[5] - r) < 1e-3f && zero(m[6]) && zero(m[7]) &&
                 zero(m[8]) && zero(m[9]) && std::fabs(m[10] - r) < 1e-3f && zero(m[11]) && nearCam(m[12], m[13], m[14]) && std::fabs(m[15] - 1) < 1e-3f) kind = 2;
        if (!kind) return;
        if (count >= 32) { ++more; return; }
        const float* t = kind == 1 ? nullptr : m + 12;
        const float tx = t ? t[0] : m[3], ty = t ? t[1] : m[7], tz = t ? t[2] : m[11];
        for (int c = 0; c < 2; ++c)
            if (have[c] && std::fabs(tx - cam[c][0]) < 1e-3f && std::fabs(ty - cam[c][1]) < 1e-3f && std::fabs(tz - cam[c][2]) < 1e-3f) exact[count] = true;
        found[count++] = kind == 1 ? address : address + 0x30 - 0xC;   // so that +0xC is the translation x
        Log("camprobe: skymat cand %d at %llX%s%llX kind=%s scale=%.5f t=%.4f %.4f %.4f\n", count - 1, address,
            Rva(address) ? " exe+" : " heap ", Rva(address) ? Rva(address) : address, kind == 1 ? "3x4" : "4x4", r,
            t ? t[0] : m[3], t ? t[1] : m[7], t ? t[2] : m[11]);
    });
    Log("camprobe: skymat scan: %d candidates (+%d not kept) in %llu ms\n", count, more, GetTickCount64() - t0);
    // Candidates exactly at a renderer camera first (the sky object is placed at the pass camera):
    // watch their translation x; then fill with the others.
    slotCount = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < count && slotCount < maxSlots; ++i)
            if (exact[i] == (pass == 0)) {
                slotAddress[slotCount++] = found[i] + 0xC;
                Log("camprobe: skymat slot %d = cand %d translation x%s\n", slotCount - 1, i, exact[i] ? " (exact camera)" : "");
            }
    if (slotCount) WatchCandidates("skymat");
}

void WatchCandidates(const char* what)
{
    Log("camprobe: %s window 1: writes only\n", what);
    writeOnly = true;
    WatchWindow(2000);
    Log("camprobe: %s window 2: reads and writes\n", what);
    writeOnly = false;
    WatchWindow(2000);
    slotCount = 0;
}

// ---- one request ---------------------------------------------------------------
const char* const watchNames[] = {"r_StereoEyeDist", "r_StereoScreenDist", "cl_fov", "r_StereoStrength"};
const char* const listNames[] = {"r_StereoEyeDist", "r_StereoScreenDist", "r_StereoStrength", "r_StereoFlipEyes",
                                 "cl_fov", "sys_CurrentHMDType", "r_StereoMode", "r_StereoOutput", "g_stereoFrameworkEnable"};

void WatchWindow(unsigned windowMs)
{
    if (slotCount) {
        if (!handlerInstalled.exchange(true) && !AddVectoredExceptionHandler(1, Handler)) {
            Log("camprobe: handler not installed; no watch\n");
            slotCount = 0;
        }
    }
    if (slotCount) {
        recordCount = 0; overflow = 0; totalHits = 0;
        int skipped = 0;
        armedCount = 0;
        const int armed = ApplyToThreads(true, &skipped);
        Log("camprobe: armed on %d threads (skipped %d)\n", armed, skipped);
        Sleep(windowMs);
        const int cleared = ApplyToThreads(false, &skipped);
        Log("camprobe: disarmed %d threads (skipped %d); handler stays installed for late traps\n", cleared, skipped);
        Sleep(100);
        // Snapshot under the lock; the handler only adds while armed.
        while (recordLock.test_and_set(std::memory_order_acquire)) {}
        const int count = recordCount.load();
        recordLock.clear(std::memory_order_release);
        Log("camprobe: hits=%ld records=%d overflow=%ld\n", totalHits.load(), count, overflow.load());
        for (int i = 0; i < count; ++i) {
            const Record& r = records[i];
            float value{}; std::memcpy(&value, reinterpret_cast<const void*>(slotAddress[r.slot]), 4);
            Log("camprobe: rec %d slot=%d var=%llX thread=%lu hits=%ld valueNow=%g chain", i, r.slot, Rva(slotAddress[r.slot]), r.thread, r.hits.load(), value);
            for (int k = 0; k < chainDepth && r.chain[k]; ++k) {
                const auto rva = Rva(r.chain[k]);
                if (rva) Log(" %llX", rva); else Log(" ext:%llX", r.chain[k]);
            }
            Log("\ncamprobe: rec %d regs", i);
            for (int k = 0; k < 16; ++k) Log(" %s=%llX", regNames[k], r.regs[k]);
            Log("\n");
            static const char* const regName[4]{"rcx", "rdx", "r8", "rbx"};
            for (int k = 0; k < 4; ++k) {
                if (!r.peekOk[k]) continue;
                Log("camprobe: rec %d %s floats", i, regName[k]);
                for (int w = 0; w < peekBytes / 4; ++w) {
                    float f{}; std::memcpy(&f, r.peek[k] + 4 * w, 4);
                    std::uint32_t u{}; std::memcpy(&u, r.peek[k] + 4 * w, 4);
                    if (u && (u & 0xFFFF0000) == 0 ) Log(" [%X]=i%u", 4 * w, u);
                    else if (std::isfinite(f) && f != 0 && std::fabs(f) < 1e7f && std::fabs(f) > 1e-6f) Log(" [%X]=%g", 4 * w, f);
                    else if (u) Log(" [%X]=x%08X", 4 * w, u);
                }
                Log("\n");
            }
            for (int k = 0; k < 4 && r.chain[k]; ++k) DumpFunctionAt(Rva(r.chain[k]), k ? "caller" : "accessor");
        }
    }
}

void RunOnce(unsigned windowMs, const Follow& follow)
{
    if (!LoadSections()) { Log("camprobe: sections not found\n"); return; }
    Log("camprobe: start window=%u ms tick=%llu\n", windowMs, GetTickCount64());
    writeOnly = false;
    if (follow.on && follow.viewcam) {
        // Find copies of the renderer's centre camera matrix (renderer+0x4BC0+tid*0x300, E023) in the
        // objects behind the engine globals near the console pointer, then watch writes to them.
        std::uint64_t renderer{};
        CopyGuarded(&renderer, exeBase + 0x1F1A0D0, 8);
        float m[2][12]{};
        bool have[2]{};
        for (int t = 0; t < 2 && renderer; ++t) have[t] = CopyGuarded(m[t], reinterpret_cast<void*>(renderer + 0x4BC0 + t * 0x300), sizeof m[t]);
        for (int t = 0; t < 2; ++t) if (have[t]) Log("camprobe: viewcam renderer cam%d pos %.3f %.3f %.3f\n", t, m[t][3], m[t][7], m[t][11]);
        slotCount = 0;
        int hitsLogged = 0;
        for (unsigned g = 0x1EBCD00; g < 0x1EBCF00; g += 8) {
            std::uint64_t object{};
            if (!CopyGuarded(&object, exeBase + g, 8) || object < 0x10000) continue;
            static float chunk[0x1000 / 4 + 12];
            for (unsigned page = 0; page < 0x40000; page += 0x1000) {
                if (!CopyGuarded(chunk, reinterpret_cast<void*>(object + page), 0x1000 + 48)) {
                    if (!CopyGuarded(chunk, reinterpret_cast<void*>(object + page), 0x1000)) break;
                    std::memset(chunk + 0x400, 0, 48);
                }
                for (unsigned w = 0; w < 0x400; ++w) {
                    for (int t = 0; t < 2; ++t) {
                        if (!have[t]) continue;
                        bool same = true;
                        for (int k = 0; k < 12 && same; ++k) same = std::fabs(chunk[w + k] - m[t][k]) < 1e-3f && (k == 3 || k == 7 || k == 11 || std::fabs(m[t][k]) <= 1.001f);
                        if (!same) continue;
                        std::uint64_t vt{};
                        CopyGuarded(&vt, reinterpret_cast<void*>(object), 8);
                        const std::uint64_t address = object + page + 4 * w;
                        if (++hitsLogged <= 24) Log("camprobe: viewcam hit global=%X object=%llX vtable rva=%llX offset=%X (cam%d)\n", g, object, Rva(vt), page + 4 * w, t);
                        bool dup = false;
                        for (int i = 0; i < slotCount; ++i) dup = dup || slotAddress[i] == address;
                        if (!dup && slotCount < maxSlots) slotAddress[slotCount++] = address;
                        break;
                    }
                }
            }
        }
        Log("camprobe: viewcam %d hits, watching writes to %d\n", hitsLogged, slotCount);
        writeOnly = true;
        goto watch;
    }
    if (follow.on && follow.sunpos) {
        if (follow.skymat) SkyMatRequest(); else SunPosRequest();
        Log("camprobe: done tick=%llu\n", GetTickCount64());
        return;
    }
    if (follow.on && follow.rcam) {
        // E027: who reads the renderer's per-thread CCamera (renderer+0x4BC0+tid*0x300) — the eye
        // cameras are written there by SetCamera on the main thread; render-thread readers of it see
        // only the last camera set in a frame. Offsets are camera members (e.g. 30 = FOV, 68 = asymL),
        // watched in both thread slots (offset + 0x300 * t), up to the slot limit.
        std::uint64_t renderer{};
        CopyGuarded(&renderer, exeBase + 0x1F1A0D0, 8);
        slotCount = 0;
        for (int t = 0; t < 2 && renderer; ++t)
            for (int i = 0; i < follow.count && slotCount < maxSlots; ++i) {
                const std::uint64_t address = renderer + 0x4BC0 + t * 0x300 + follow.offsets[i];
                if (address & 3) continue;
                slotAddress[slotCount++] = address;
                float value{};
                CopyGuarded(&value, reinterpret_cast<void*>(address), 4);
                Log("camprobe: rcam slot %d = renderer cam%d +%X (now %g)\n", slotCount - 1, t, follow.offsets[i], value);
            }
        goto watch;
    }
    if (follow.on && follow.vars) {
        // Direct watch of executable data RVAs (e.g. console variables registered by value).
        slotCount = 0;
        for (int i = 0; i < follow.count; ++i) {
            const std::uint64_t address = reinterpret_cast<std::uint64_t>(exeBase) + follow.offsets[i];
            if ((address & 3) || follow.offsets[i] >= exeSize) continue;
            slotAddress[slotCount++] = address;
            Log("camprobe: vars slot %d = exe+%X\n", slotCount - 1, follow.offsets[i]);
        }
        goto watch;
    }
    if (follow.on) {
        // Uses the records of the previous request (kept until this one arms).
        if (follow.byRva) {
            const unsigned rva = static_cast<unsigned>(follow.record);
            int found = -1;
            for (int i = 0; i < recordCount.load() && found < 0; ++i) if (Rva(records[i].chain[0]) == rva) found = i;
            if (found < 0) { Log("camprobe: follow rva %X not among records\n", rva); return; }
            Log("camprobe: follow rva %X is record %d\n", rva, found);
            const_cast<Follow&>(follow).record = found;
        }
        if (follow.record >= recordCount.load()) { Log("camprobe: follow record %d missing\n", follow.record); return; }
        const std::uint64_t base = records[follow.record].regs[follow.reg];
        slotCount = 0;
        for (int i = 0; i < follow.count; ++i) {
            const std::uint64_t address = base + follow.offsets[i];
            if (address & 3) continue;
            slotAddress[slotCount++] = address;
            Log("camprobe: follow slot %d = rec%d.%s(%llX)+%X\n", slotCount - 1, follow.record, regNames[follow.reg], base, follow.offsets[i]);
        }
        goto watch;
    }
    {
    // 1. every LEA of each name string; registration = LEA of a .data variable 7 bytes before.
    std::uint64_t backing[sizeof listNames / sizeof *listNames]{};
    std::vector<std::uint64_t>& sites = staticSites;
    for (std::size_t n = 0; n < sizeof listNames / sizeof *listNames; ++n) {
        const std::uint8_t* string = FindString(listNames[n]);
        if (!string) { Log("camprobe: name %s missing\n", listNames[n]); continue; }
        int refs = 0;
        for (std::size_t i = 7; i + 7 <= text.size; ++i) {
            const std::uint8_t* p = text.begin + i;
            if (p[1] != 0x8D || !IsRipLea(p) || RipTarget(p) != string) continue;
            ++refs;
            const std::uint8_t* variable = IsRipLea(p - 7) ? RipTarget(p - 7) : nullptr;
            const bool reg = variable && variable >= data.begin && variable + 4 <= data.begin + data.size;
            if (reg && !backing[n]) backing[n] = reinterpret_cast<std::uint64_t>(variable);
            Log("camprobe: name %s ref rva=%llX%s", listNames[n], Rva(reinterpret_cast<std::uint64_t>(p)), reg ? " registration" : "");
            if (reg) {
                float f{}; std::int32_t v{}; std::memcpy(&f, variable, 4); std::memcpy(&v, variable, 4);
                Log(" var=%llX float=%g int=%d", Rva(reinterpret_cast<std::uint64_t>(variable)), f, v);
            } else sites.push_back(Rva(reinterpret_cast<std::uint64_t>(p)));
            Log("\n");
        }
        Log("camprobe: name %s refs=%d backing=%llX\n", listNames[n], refs, backing[n] ? Rva(backing[n]) : 0ull);
    }
    // 2. static readers of the backing variables (any RIP-relative disp32 that lands on them).
    for (std::size_t n = 0; n < sizeof listNames / sizeof *listNames; ++n) {
        if (!backing[n]) continue;
        int readers = 0;
        for (std::size_t i = 0; i + 4 <= text.size; ++i) {
            std::int32_t d{}; std::memcpy(&d, text.begin + i, 4);
            for (int tail = 0; tail <= 4; ++tail) {
                if (reinterpret_cast<std::uint64_t>(text.begin + i + 4 + tail) + d != backing[n]) continue;
                if (tail == 2 || tail == 3) continue;   // no common x64 form has a 2/3-byte immediate after a RIP disp
                if (++readers <= 24) {
                    Log("camprobe: var %s disp rva=%llX tail=%d\n", listNames[n], Rva(reinterpret_cast<std::uint64_t>(text.begin + i)), tail);
                    sites.push_back(Rva(reinterpret_cast<std::uint64_t>(text.begin + i)));
                }
            }
        }
        Log("camprobe: var %s static disp refs=%d\n", listNames[n], readers);
    }
    // 3. watch the four named backing variables on all threads.
    slotCount = 0;
    for (const char* name : watchNames)
        for (std::size_t n = 0; n < sizeof listNames / sizeof *listNames; ++n)
            if (!std::strcmp(name, listNames[n]) && backing[n] && !(backing[n] & 3) && slotCount < maxSlots) {
                slotAddress[slotCount] = backing[n];
                Log("camprobe: slot %d = %s var=%llX\n", slotCount, name, Rva(backing[n]));
                ++slotCount;
            }
    }
watch:
    WatchWindow(windowMs);
    for (auto rva : staticSites) DumpFunctionAt(rva, "static-ref");
    staticSites.clear();
    Log("camprobe: done tick=%llu\n", GetTickCount64());
}

DWORD WINAPI Poll(LPVOID)
{
    wchar_t local[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return 0;
    captureFolder = std::filesystem::path(local) / L"RaptureVR" / L"captures";
    std::error_code error;
    std::filesystem::create_directories(captureFolder, error);
    const auto request = captureFolder / (L"camprobe-" + std::to_wstring(GetCurrentProcessId()) + L".req");
    for (int done = 0; done < 6;) {
        Sleep(500);
        if (!std::filesystem::exists(request, error)) continue;
        unsigned windowMs = 3000;
        Follow follow;
        bool dumpOnly = false;
        // Format: "<ms>" or "<ms> follow <record> <register> <hex offset>..." (up to 4 offsets).
        if (FILE* file{}; !_wfopen_s(&file, request.c_str(), L"r") && file) {
            char line[256]{};
            if (fgets(line, sizeof line, file)) {
                char word[16]{}, reg[8]{};
                unsigned value{}, record{}, o[4]{};
                const int got = sscanf_s(line, "%u %15s %x %7s %x %x %x %x", &value, word, 16, &record, reg, 8, &o[0], &o[1], &o[2], &o[3]);
                if (got >= 1 && value >= 100 && value <= 10000) windowMs = value;
                if (!std::strcmp(word, "vars")) {   // "<ms> vars <rva> [<rva>...]"
                    unsigned v[4]{};
                    const int n = sscanf_s(line, "%*u %*s %x %x %x %x", &v[0], &v[1], &v[2], &v[3]);
                    follow.on = follow.vars = n >= 1;
                    follow.count = n > 0 ? n : 0;
                    for (int k = 0; k < follow.count; ++k) follow.offsets[k] = v[k];
                }
                if (!std::strcmp(word, "dump")) {   // "<ms> dump <rva>..." : save functions only, no watch
                    unsigned v[8]{};
                    const int n = sscanf_s(line, "%*u %*s %x %x %x %x %x %x %x %x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
                    LoadSections();
                    for (int k = 0; k < n; ++k) DumpFunctionAt(v[k], "requested");
                    dumpOnly = true;
                }
                if (!std::strcmp(word, "viewcam")) { follow.on = follow.viewcam = true; }
                if (!std::strcmp(word, "sunpos")) { follow.on = follow.sunpos = true; }   // "<ms> sunpos" (E028)
                if (!std::strcmp(word, "skymat")) { follow.on = follow.sunpos = follow.skymat = true; }   // "<ms> skymat" (E028)
                if (!std::strcmp(word, "rcam")) {   // "<ms> rcam <off> [<off>...]" : read/write watch of renderer cameras (E027)
                    unsigned v[4]{};
                    const int n = sscanf_s(line, "%*u %*s %x %x %x %x", &v[0], &v[1], &v[2], &v[3]);
                    follow.on = follow.rcam = n >= 1;
                    follow.count = n > 0 ? n : 0;
                    for (int k = 0; k < follow.count; ++k) follow.offsets[k] = v[k];
                }
                if (!std::strcmp(word, "vt")) {   // "<ms> vt <rva of object pointer global> <slot offset>..." : log + save slot targets
                    unsigned v[8]{};
                    const int n = sscanf_s(line, "%*u %*s %x %x %x %x %x %x %x %x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
                    LoadSections();
                    std::uint64_t object{}, table{};
                    if (n >= 2 && CopyGuarded(&object, exeBase + v[0], 8) && object && CopyGuarded(&table, reinterpret_cast<void*>(object), 8)) {
                        Log("camprobe: vt global=%X object=%llX vtable rva=%llX\n", v[0], object, Rva(table));
                        for (int k = 1; k < n; ++k) {
                            std::uint64_t target{};
                            if (!CopyGuarded(&target, reinterpret_cast<void*>(table + v[k]), 8)) continue;
                            Log("camprobe: vt slot +%X -> rva=%llX\n", v[k], Rva(target));
                            DumpFunctionAt(Rva(target), "vtable-slot");
                        }
                    } else Log("camprobe: vt global=%X unreadable\n", v[0]);
                    dumpOnly = true;
                }
                const bool byRva = !std::strcmp(word, "followrva");   // record named by its accessor RVA
                if (got >= 5 && (byRva || !std::strcmp(word, "follow"))) {
                    follow.byRva = byRva;
                    for (int k = 0; k < 16; ++k) if (!std::strcmp(reg, regNames[k])) { follow.reg = k; follow.on = true; }
                    follow.record = static_cast<int>(record);
                    follow.count = got - 4;
                    for (int k = 0; k < follow.count; ++k) follow.offsets[k] = o[k] & 0xFFFFF;
                    follow.vars = false;
                }
            }
            fclose(file);
        }
        std::filesystem::remove(request, error);
        ++done;
        if (dumpOnly) { Log("camprobe: done tick=%llu\n", GetTickCount64()); continue; }
        RunOnce(windowMs, follow);
    }
    return 0;
}
}

void Arm(const std::filesystem::path& log)
{
    logPath = log;
    if (HANDLE thread = CreateThread(nullptr, 0, Poll, nullptr, 0, nullptr)) {
        CloseHandle(thread);
        Log("camprobe: armed; waiting for request file\n");
    }
}
}
