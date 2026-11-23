// See vr_aim.h. Addresses are RVAs of the pinned Rapture_Release.exe (SHA256 4B9E527D...4C1FEF).
#include <Windows.h>
#include "vr_aim.h"
#include "pad_input.h"
#include "vr_settings.h"
#ifdef RAPTURE_OPENXR
#include "xr_screen.h"
#endif
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace vraim {
namespace {
std::filesystem::path logPath;
Options options;
std::atomic<int> mode{0};
std::atomic<bool> located{false};
std::atomic<int> requestedMode{0};   // VrAimMode / SetMode; takes effect once the location is verified
std::atomic<int> seenSetting{-1};    // last vrsettings::AimMode() value acted on
std::uint8_t* exe{};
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

// ---- latest game camera (main thread writes, probe thread reads) --------------------------
std::mutex cameraLock;
float lastCamera[12]{};
std::uint64_t cameraFrames{};
DWORD lastFrameTick{};
long sceneStreak{};   // main thread

bool Camera(float out[12], std::uint64_t* frame = nullptr)
{
    std::lock_guard<std::mutex> guard(cameraLock);
    if (!cameraFrames) return false;
    std::memcpy(out, lastCamera, sizeof lastCamera);
    if (frame) *frame = cameraFrames;
    return true;
}
float YawDeg(const float m[12]) { return vrm::YawOf(vrm::FromMatrix(m)) * 57.29578f; }
float PitchDeg(const float m[12]) { return vrm::PitchOf(vrm::FromMatrix(m)) * 57.29578f; }

// ---- pending write, executed on the main thread in OnFrame ------------------------------
struct PendingWrite { std::uint8_t* at{}; float values[12]{}; int count{}; bool armed{}; bool done{}; bool fault{}; };
std::mutex writeLock;
PendingWrite pending;

bool CopyGuarded(void* to, const void* from, std::size_t bytes)
{
    __try { std::memcpy(to, from, bytes); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void ExecutePending()
{
    std::lock_guard<std::mutex> guard(writeLock);
    if (!pending.armed) return;
    pending.armed = false;
    pending.fault = !CopyGuarded(pending.at, pending.values, sizeof(float) * pending.count);
    pending.done = true;
}
bool WriteOnMainThread(std::uint8_t* at, const float* values, int count)
{
    {
        std::lock_guard<std::mutex> guard(writeLock);
        pending = {};
        pending.at = at;
        std::memcpy(pending.values, values, sizeof(float) * count);
        pending.count = count;
        pending.armed = true;
    }
    for (int i = 0; i < 100; ++i) {
        Sleep(10);
        std::lock_guard<std::mutex> guard(writeLock);
        if (pending.done) return !pending.fault;
    }
    std::lock_guard<std::mutex> guard(writeLock);
    pending.armed = false;
    return false;
}

// ---- probe: representations of a rotation ---------------------------------------------------
enum Form { fQuat, fQuatNeg, fM33, fM34, fM33T, fAng3, fPitchYawRad, fYawPitchRad, fPitchYawDeg, fYawPitchDeg, fFwd, fYawQuat, fYawQuatNeg, formCount };
const char* const formNames[formCount] = {"quat", "-quat", "m33", "m34", "m33T", "ang3", "pitchYawRad", "yawPitchRad", "pitchYawDeg", "yawPitchDeg", "fwd", "yawQuat", "-yawQuat"};
const int formFloats[formCount] = {4, 4, 9, 11, 9, 3, 2, 2, 2, 2, 3, 4, 4};

struct Pattern { float v[12]; bool angle[12]; bool skip[12]; int n; float eps; };

void MakePatterns(const float m[12], Pattern p[formCount])
{
    const vrm::Q q = vrm::FromMatrix(m);
    const float yaw = vrm::YawOf(q), pitch = vrm::PitchOf(q);
    for (int f = 0; f < formCount; ++f) { p[f] = {}; p[f].n = formFloats[f]; p[f].eps = 4e-3f; }
    const float quat[4] = {q.x, q.y, q.z, q.w};
    for (int i = 0; i < 4; ++i) { p[fQuat].v[i] = quat[i]; p[fQuatNeg].v[i] = -quat[i]; }
    const float rows[9] = {m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]};
    for (int i = 0; i < 9; ++i) p[fM33].v[i] = rows[i];
    const float r34[11] = {m[0], m[1], m[2], 0, m[4], m[5], m[6], 0, m[8], m[9], m[10]};
    for (int i = 0; i < 11; ++i) { p[fM34].v[i] = r34[i]; p[fM34].skip[i] = (i == 3 || i == 7); }
    const float cols[9] = {m[0], m[4], m[8], m[1], m[5], m[9], m[2], m[6], m[10]};
    for (int i = 0; i < 9; ++i) p[fM33T].v[i] = cols[i];
    p[fAng3].v[0] = pitch; p[fAng3].v[1] = 0; p[fAng3].v[2] = yaw; p[fAng3].angle[2] = true;
    p[fPitchYawRad].v[0] = pitch; p[fPitchYawRad].v[1] = yaw; p[fPitchYawRad].angle[1] = true;
    p[fYawPitchRad].v[0] = yaw; p[fYawPitchRad].v[1] = pitch; p[fYawPitchRad].angle[0] = true;
    p[fPitchYawDeg].v[0] = pitch * 57.29578f; p[fPitchYawDeg].v[1] = yaw * 57.29578f; p[fPitchYawDeg].angle[1] = true; p[fPitchYawDeg].eps = 0.25f;
    p[fYawPitchDeg].v[0] = yaw * 57.29578f; p[fYawPitchDeg].v[1] = pitch * 57.29578f; p[fYawPitchDeg].angle[0] = true; p[fYawPitchDeg].eps = 0.25f;
    p[fFwd].v[0] = m[1]; p[fFwd].v[1] = m[5]; p[fFwd].v[2] = m[9];
    const vrm::Q y = vrm::YawQ(yaw);
    const float yq[4] = {y.x, y.y, y.z, y.w};
    for (int i = 0; i < 4; ++i) { p[fYawQuat].v[i] = yq[i]; p[fYawQuatNeg].v[i] = -yq[i]; }
}

bool AngleNear(float a, float b, float eps, bool degrees)
{
    const float period = degrees ? 360.f : 6.2831853f;
    float d = std::fmod(std::fabs(a - b), period);
    if (d > period / 2) d = period - d;
    return d < eps;
}
bool Matches(const float* x, const Pattern& p, int form)
{
    const bool degrees = form == fPitchYawDeg || form == fYawPitchDeg;
    for (int i = 0; i < p.n; ++i) {
        if (p.skip[i]) continue;
        if (!(x[i] == x[i])) return false;
        if (p.angle[i] ? !AngleNear(x[i], p.v[i], p.eps, degrees) : !(std::fabs(x[i] - p.v[i]) < p.eps)) return false;
    }
    return true;
}

struct Candidate { std::uint8_t* at; int form; };
std::vector<Candidate> candidates;

bool ReadFloats(const std::uint8_t* at, float* out, int n)
{
    __try { std::memcpy(out, at, sizeof(float) * n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Skip patterns that carry no information (pitch near zero makes the angle forms match many zeros).
bool FormUsable(int form, const float m[12])
{
    const float pitch = std::fabs(PitchDeg(m));
    if ((form == fAng3 || form == fPitchYawRad || form == fYawPitchRad || form == fPitchYawDeg || form == fYawPitchDeg) && pitch < 3) return false;
    return true;
}

void ScanRegion(const std::uint8_t* base, std::size_t size, const Pattern* p, const float m[12], std::size_t& found)
{
    const std::size_t count = size / 4;
    const float* f = reinterpret_cast<const float*>(base);
    __try {
        for (std::size_t i = 0; i + 12 <= count; ++i) {
            const float x = f[i];
            if (!(std::fabs(x) <= 360.f)) continue;
            for (int form = 0; form < formCount; ++form) {
                const Pattern& pf = p[form];
                const bool degrees = form == fPitchYawDeg || form == fYawPitchDeg;
                if (pf.angle[0] ? !AngleNear(x, pf.v[0], pf.eps, degrees) : !(std::fabs(x - pf.v[0]) < pf.eps)) continue;
                if (!FormUsable(form, m) || !Matches(f + i, pf, form)) continue;
                if (candidates.size() < 200000) candidates.push_back({const_cast<std::uint8_t*>(base) + 4 * i, form});
                ++found;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void FullScan(const float m[12])
{
    Pattern p[formCount];
    MakePatterns(m, p);
    candidates.clear();
    HMODULE self{};
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&FullScan), &self);
    const auto* selfBase = reinterpret_cast<const std::uint8_t*>(self);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(selfBase + reinterpret_cast<const IMAGE_DOS_HEADER*>(selfBase)->e_lfanew);
    const std::uint8_t* selfEnd = selfBase + nt->OptionalHeader.SizeOfImage;
    ULONG_PTR stackLow{}, stackHigh{};
    GetCurrentThreadStackLimits(&stackLow, &stackHigh);
    std::size_t found = 0, bytes = 0;
    int regions = 0;
    const DWORD start = GetTickCount();
    MEMORY_BASIC_INFORMATION info{};
    for (std::uint8_t* at = nullptr; VirtualQuery(at, &info, sizeof info) == sizeof info; at = static_cast<std::uint8_t*>(info.BaseAddress) + info.RegionSize) {
        if (reinterpret_cast<std::uintptr_t>(at) >= 0x7FFFFFFF0000ull) break;
        const DWORD protect = info.Protect & 0xFF;
        if (info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS | PAGE_NOCACHE | PAGE_WRITECOMBINE)) || info.Type == MEM_MAPPED ||
            !(protect == PAGE_READWRITE || protect == PAGE_WRITECOPY || protect == PAGE_EXECUTE_READWRITE)) continue;
        const auto* b = static_cast<const std::uint8_t*>(info.BaseAddress);
        if (b >= selfBase && b < selfEnd) continue;   // our own copies (vr_camera keeps the game camera)
        if (info.Type == MEM_IMAGE && !(b >= exe && b < exe + exeSize)) continue;   // other modules
        if (b <= reinterpret_cast<const std::uint8_t*>(stackHigh) && b + info.RegionSize > reinterpret_cast<const std::uint8_t*>(stackLow)) continue;   // this thread's stack
        ScanRegion(b, info.RegionSize, p, m, found);
        const std::size_t before = bytes >> 29;
        bytes += info.RegionSize;
        ++regions;
        if ((bytes >> 29) != before) Log("aim-probe: scan progress %zu MB, %d regions, %zu matches, %lu ms\n", bytes >> 20, regions, found, GetTickCount() - start);
        if (GetTickCount() - start > 45000) { Log("aim-probe: scan stopped at the 45 s budget\n"); break; }
    }
    // Our own candidate vector lives on the heap and holds pointers, not floats: no self-matches.
    std::size_t perForm[formCount]{};
    for (const auto& c : candidates) ++perForm[c.form];
    Log("aim-probe: scan yaw=%.2f pitch=%.2f: %d regions %zu MB in %lu ms, %zu matches;", YawDeg(m), PitchDeg(m), regions, bytes >> 20, GetTickCount() - start, found);
    for (int f = 0; f < formCount; ++f) if (perForm[f]) Log(" %s=%zu", formNames[f], perForm[f]);
    Log("\n");
}

void Filter(const float m[12], const char* what)
{
    Pattern p[formCount];
    MakePatterns(m, p);
    std::vector<Candidate> keep;
    for (const auto& c : candidates) {
        float x[12];
        if (!ReadFloats(c.at, x, formFloats[c.form])) continue;
        if (Matches(x, p[c.form], c.form)) keep.push_back(c);
    }
    candidates.swap(keep);
    std::size_t perForm[formCount]{};
    for (const auto& c : candidates) ++perForm[c.form];
    Log("aim-probe: filter %s yaw=%.2f pitch=%.2f: %zu left;", what, YawDeg(m), PitchDeg(m), candidates.size());
    for (int f = 0; f < formCount; ++f) if (perForm[f]) Log(" %s=%zu", formNames[f], perForm[f]);
    Log("\n");
}

std::uint64_t Rva(const void* p)
{
    const auto a = reinterpret_cast<std::uintptr_t>(p), b = reinterpret_cast<std::uintptr_t>(exe);
    return a >= b && a < b + exeSize ? a - b : 0;
}

void Describe(const Candidate& c, int index)
{
    MEMORY_BASIC_INFORMATION info{};
    VirtualQuery(c.at, &info, sizeof info);
    float x[12]{};
    ReadFloats(c.at, x, formFloats[c.form]);
    Log("aim-probe: cand %d at %p form=%s region=%p+0x%llX type=%lX exeRva=%llX values", index, c.at, formNames[c.form], info.AllocationBase,
        static_cast<unsigned long long>(c.at - static_cast<std::uint8_t*>(info.AllocationBase)), info.Type, Rva(c.at));
    for (int i = 0; i < formFloats[c.form]; ++i) Log(" %.4f", x[i]);
    Log("\n");
    // 0x100 bytes before the value: object header / vtable candidates.
    std::uint64_t q[32]{};
    __try { std::memcpy(q, c.at - 0x100, sizeof q); } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    Log("aim-probe: cand %d qwords before (-0x100..):", index);
    for (int i = 0; i < 32; ++i) {
        const std::uint64_t r = Rva(reinterpret_cast<void*>(q[i]));
        if (r) Log(" [-0x%X]=exe+%llX", 0x100 - 8 * i, r);
    }
    Log("\n");
}

// Pointers to the candidate's object: 8-byte values in [at-0x4000, at] anywhere in writable memory.
void PointerScan(const std::uint8_t* target, int index)
{
    const auto lo = reinterpret_cast<std::uintptr_t>(target) - 0x4000, hi = reinterpret_cast<std::uintptr_t>(target);
    int hits = 0;
    MEMORY_BASIC_INFORMATION info{};
    for (std::uint8_t* at = nullptr; VirtualQuery(at, &info, sizeof info) == sizeof info && hits < 40; at = static_cast<std::uint8_t*>(info.BaseAddress) + info.RegionSize) {
        if (reinterpret_cast<std::uintptr_t>(at) >= 0x7FFFFFFF0000ull) break;
        const DWORD protect = info.Protect & 0xFF;
        if (info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS | PAGE_NOCACHE | PAGE_WRITECOMBINE)) || info.Type == MEM_MAPPED ||
            !(protect == PAGE_READWRITE || protect == PAGE_WRITECOPY)) continue;
        const auto* b = static_cast<const std::uint8_t*>(info.BaseAddress);
        if (info.Type == MEM_IMAGE && !(b >= exe && b < exe + exeSize)) continue;
        const auto* v = reinterpret_cast<const std::uint64_t*>(b);
        __try {
            for (std::size_t i = 0; i < info.RegionSize / 8 && hits < 40; ++i) {
                if (v[i] < lo || v[i] > hi) continue;
                const std::uint64_t vt = *reinterpret_cast<const std::uint64_t*>(v[i]);
                Log("aim-probe: cand %d ptr at %p (exeRva=%llX) -> %llX (cand-0x%llX) objVtable=exe+%llX\n", index, &v[i], Rva(&v[i]), v[i],
                    hi - v[i], Rva(reinterpret_cast<void*>(vt)));
                ++hits;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}

bool WaitCamera(float m[12], DWORD settleMs)
{
    Sleep(settleMs);
    std::uint64_t f0{}, f1{};
    float a[12];
    if (!Camera(a, &f0)) return false;
    Sleep(150);
    if (!Camera(m, &f1) || f1 == f0) { Log("aim-probe: game camera not updating (frames %llu -> %llu)\n", f0, f1); return false; }
    float d = 0;
    for (int i : {0, 1, 2, 4, 5, 6, 8, 9, 10}) d = std::fmax(d, std::fabs(a[i] - m[i]));
    if (d > 1e-4f) Log("aim-probe: camera still moving over 150 ms (max change %.5f)\n", d);
    return true;
}

void PadFor(short rx, short ry, DWORD ms)
{
    pad::External e{};
    e.rx = rx; e.ry = ry;
    pad::SetExternal(true, e);
    Sleep(ms);
    pad::SetExternal(true, {});
}

void Encode(int form, const float m[12], float out[12])
{
    Pattern p[formCount];
    MakePatterns(m, p);
    std::memcpy(out, p[form].v, sizeof(float) * 12);
}

void Discover()
{
    Log("aim-probe: discover start tick=%lu\n", GetTickCount());
    pad::EnableExternal();
    Sleep(1500);
    float m[12];
    PadFor(0, 20000, 450);   // pitch up (the run must not use PadNoPitch)
    if (!WaitCamera(m, 1200)) return;
    FullScan(m);
    PadFor(20000, 0, 600);
    if (!WaitCamera(m, 1200)) return;
    Filter(m, "after turn right");
    PadFor(0, -20000, 700);
    if (!WaitCamera(m, 1200)) return;
    Filter(m, "after pitch down");
    PadFor(-20000, 0, 400);
    if (!WaitCamera(m, 1200)) return;
    Filter(m, "after turn left");
    const int shown = static_cast<int>(candidates.size() < 40 ? candidates.size() : 40);
    for (int i = 0; i < shown; ++i) Describe(candidates[i], i);
    // Write test: rotate each candidate by +20 deg yaw (world) and see whether the game camera follows.
    int effective = -1;
    for (int i = 0; i < shown && i < 24; ++i) {
        const Candidate& c = candidates[i];
        float before[12];
        if (!WaitCamera(before, 300)) return;
        float original[12]{};
        ReadFloats(c.at, original, formFloats[c.form]);
        const vrm::Q q0 = vrm::FromMatrix(before);
        float turned[12];
        vrm::ToMatrix(vrm::Normalize(vrm::Mul(vrm::YawQ(20.f / 57.29578f), q0)), {before[3], before[7], before[11]}, turned);
        float values[12];
        Encode(c.form, turned, values);
        if (c.form == fM34) { values[3] = original[3]; values[7] = original[7]; }
        const bool wrote = WriteOnMainThread(c.at, values, formFloats[c.form]);
        float after[12];
        if (!WaitCamera(after, 400)) return;
        const float delta = std::remainder(YawDeg(after) - YawDeg(before), 360.f);
        float now[12]{};
        ReadFloats(c.at, now, formFloats[c.form]);
        const bool kept = !std::memcmp(now, values, sizeof(float) * formFloats[c.form]);
        Log("aim-probe: write test cand %d form=%s wrote=%d camera yaw %.2f -> %.2f (delta %.2f) pitch %.2f -> %.2f valueKept=%d\n", i, formNames[c.form], wrote,
            YawDeg(before), YawDeg(after), delta, PitchDeg(before), PitchDeg(after), kept);
        if (std::fabs(delta - 20.f) < 3.f) {
            Log("aim-probe: EFFECTIVE cand %d at %p form=%s\n", i, c.at, formNames[c.form]);
            if (effective < 0) effective = i;
            // Turn back.
            float back[12];
            Encode(c.form, before, back);
            if (c.form == fM34) { back[3] = original[3]; back[7] = original[7]; }
            WriteOnMainThread(c.at, back, formFloats[c.form]);
            WaitCamera(after, 400);
        } else if (kept) {
            WriteOnMainThread(c.at, original, formFloats[c.form]);   // not read by the game: put the old value back
        }
    }
    if (effective >= 0) {
        // Pitch test on the effective candidate: +10 deg pitch.
        const Candidate& c = candidates[effective];
        float before[12], after[12], original[12]{};
        ReadFloats(c.at, original, formFloats[c.form]);
        if (WaitCamera(before, 300)) {
            const vrm::Q q0 = vrm::FromMatrix(before);
            float tilted[12], values[12];
            vrm::ToMatrix(vrm::YawPitchQ(vrm::YawOf(q0), vrm::PitchOf(q0) + 10.f / 57.29578f), {before[3], before[7], before[11]}, tilted);
            Encode(c.form, tilted, values);
            if (c.form == fM34) { values[3] = original[3]; values[7] = original[7]; }
            WriteOnMainThread(c.at, values, formFloats[c.form]);
            if (WaitCamera(after, 400))
                Log("aim-probe: pitch test cand %d: pitch %.2f -> %.2f yaw %.2f -> %.2f\n", effective, PitchDeg(before), PitchDeg(after), YawDeg(before), YawDeg(after));
        }
        PointerScan(c.at, effective);
    }
    for (int i = 0; i < shown && i < 6; ++i) if (i != effective) PointerScan(candidates[i].at, i);
    Log("aim-probe: discover done tick=%lu\n", GetTickCount());
}

// ---- aim mode (main thread) ----------------------------------------------------------------
std::atomic<bool> aimActive{false};
std::atomic<float> aimBody{0};
std::atomic<float> stickYaw{0};          // E072: target yaw relative to the game camera (mode 0 + requested 1/2), radians
std::atomic<ULONGLONG> stickTick{0};     // E072: GetTickCount64 of the scene frame that set stickYaw (0 = none)
std::atomic<float> pendingSnap{0};   // D028: radians (Cry yaw, + = left) to add once on the main thread
std::atomic<long> snapsApplied{0}, snapsDropped{0};
std::atomic<bool> synthOn{false};
std::atomic<float> synthYaw{0}, synthPitch{0}, synthSweep{0}, synthPeriod{1};
std::atomic<DWORD> synthStart{0};
constexpr float pitchLimit = 80.f / 57.29578f;

vrm::Q SynthTarget()
{
    float yaw = synthYaw.load();
    if (synthSweep.load() != 0) yaw = synthSweep.load() * std::sin(6.2831853f * ((GetTickCount() - synthStart.load()) / 1000.f) / synthPeriod.load());
    return vrm::YawPitchQ(yaw, synthPitch.load());
}

struct Location { std::uint8_t* at{}; int form{-1}; };
Location location;            // verified write location (main thread)
bool haveLastWrite{};
float lastWriteYaw{};
DWORD lastAimReport{};
struct AimStats { long frames{}, written{}, noTarget{}, refused{}; float maxBodyStep{}; } aimStats;

// Rotation from the stored floats of a form (quaternion and matrix forms only).
bool Decode(int form, const float* x, vrm::Q& q)
{
    if (form == fQuat || form == fQuatNeg) { q = vrm::Normalize({x[3], x[0], x[1], x[2]}); return true; }
    if (form == fAng3) { q = vrm::YawPitchQ(x[2], x[0]); return true; }
    float m[12]{};
    if (form == fM33) { const int idx[9] = {0, 1, 2, 4, 5, 6, 8, 9, 10}; for (int i = 0; i < 9; ++i) m[idx[i]] = x[i]; }
    else if (form == fM34) { for (int i = 0; i < 11; ++i) m[i] = x[i]; }
    else if (form == fM33T) { const int idx[9] = {0, 4, 8, 1, 5, 9, 2, 6, 10}; for (int i = 0; i < 9; ++i) m[idx[i]] = x[i]; }
    else return false;
    q = vrm::FromMatrix(m);
    return true;
}
bool UnitRotation(int form, const float* x)
{
    if (form == fQuat || form == fQuatNeg) {
        const float n = x[0] * x[0] + x[1] * x[1] + x[2] * x[2] + x[3] * x[3];
        return std::fabs(n - 1) < 1e-2f;
    }
    if (form == fAng3) return vrm::PlausibleViewAngles(x);   // E039: yaw compared modulo 360
    return form == fM33 || form == fM34 || form == fM33T;
}

// E032 (e32-aim6): the game's view-rotation state is an Ang3 (pitch, roll, yaw; radians) at +0xB18 of
// the player object, whose primary vtable is exe+0x1A6D2B0 and secondary vtable (at +8) exe+0x1A6D408.
// Writing it turns the game camera in the next frame (+20 deg yaw, +10 deg pitch followed exactly);
// the game's own stick turning adds to it. The object is on the heap: found by its two vtables, then
// accepted only if exactly one such object holds angles that match the game camera of this frame.
constexpr std::uint32_t rvaPlayerVtable = 0x1A6D2B0, rvaPlayerVtable2 = 0x1A6D408, viewAnglesOffset = 0xB18;
std::atomic<int> scanState{0};                 // 0 idle, 1 running, 2 finished
std::atomic<std::uint8_t*> scanResult{nullptr};

std::uint64_t locSig[2]{};                     // the 16 bytes at angles-0xB18 when the location was verified
std::atomic<bool> locIsObject{true};           // vtable path (signature check) or tracking fallback (angles check)
std::atomic<std::uint8_t*> badLocation{nullptr};   // dropped by the follow guard (main thread) -> rejected (probe thread)

// Every frame: the vtable path's object still carries its 16 signature bytes; a tracked triple still reads as
// plausible view angles (whether the game still uses it is the follow guard's job in AimFrame).
bool LocationValid(const std::uint8_t* at)
{
    if (!locIsObject.load()) {
        float x[3]{};
        return CopyGuarded(x, at, sizeof x) && vrm::PlausibleViewAngles(x);
    }
    std::uint64_t v[2]{};
    if (!CopyGuarded(v, at - viewAnglesOffset, sizeof v)) return false;
    return v[0] == locSig[0] && v[1] == locSig[1];
}

// E039: the Ang3 value scan + bisection fallback is gone. In the VR profile the game camera's pitch is ~0
// (PadNoPitch), so "pitch, 0, yaw" matched 199-4096 triples that are not angles (two zero floats plus any float
// near the yaw); every try nudged all of them by +1 deg on the main thread and wrote them back a frame later,
// whatever they were (engine, heap or driver memory). e34-watch1, e36-pd5 and e36-hmd1 froze right after such a
// batch ("game camera not updating"), two of them then crashed (Rapture_Release.exe, nvwgf2umx.dll). Now nothing is
// written to a location before it alone passed a one-triple write test (below), and candidates come from the
// player vtable pair or, failing that, from read-only tracking through camera turns (TrackValues).
//
// The objects are collected by one walk of private memory (4-7 s) and reused for 30 s. Matching reads the game
// camera right before each object's angles (the old code compared with the camera from before the walk, so a stick
// turn during the walk broke the match) and compares the yaw modulo 360 deg (the stored yaw goes beyond +-180 deg;
// vrm::PlausibleViewAngles bounds it at 100 rad). The same
// single object must match within 0.5 deg in two passes 300 ms apart, and then pass one write test: +1 deg yaw on
// that object alone, the game camera must follow by 1 +- 0.3 deg, the value is put back (e37-aim1: without the
// test a stale object of the player class, yaw 1497 rad = 0.97 deg off modulo 360, was accepted and written every
// frame, and the game froze). Objects that fail the test are never tried again in this process.
std::vector<std::uint8_t*> playerObjects;     // probe thread only
std::vector<std::uint8_t*> rejectedObjects;   // angle addresses that failed the write test or the follow guard
DWORD playerObjectsTick{};
long locateTries{};
constexpr float matchTolDeg = 0.5f;

void CollectPlayerObjects(std::uint64_t vt1, std::uint64_t vt2)
{
    playerObjects.clear();
    MEMORY_BASIC_INFORMATION info{};
    for (std::uint8_t* at = nullptr; VirtualQuery(at, &info, sizeof info) == sizeof info; at = static_cast<std::uint8_t*>(info.BaseAddress) + info.RegionSize) {
        if (reinterpret_cast<std::uintptr_t>(at) >= 0x7FFFFFFF0000ull) break;
        const DWORD protect = info.Protect & 0xFF;
        if (info.State != MEM_COMMIT || info.Type != MEM_PRIVATE || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS | PAGE_NOCACHE | PAGE_WRITECOMBINE)) ||
            protect != PAGE_READWRITE) continue;
        const auto* q = static_cast<const std::uint64_t*>(info.BaseAddress);
        const std::size_t count = info.RegionSize / 8;
        for (std::size_t i = 0; i + 1 < count && playerObjects.size() < 65536; ++i) {
            std::uint64_t a{}, b{};
            if (!CopyGuarded(&a, q + i, 8)) break;
            if (a != vt1) continue;
            if (!CopyGuarded(&b, q + i + 1, 8) || b != vt2) continue;
            playerObjects.push_back(reinterpret_cast<std::uint8_t*>(const_cast<std::uint64_t*>(q + i)));
        }
    }
    playerObjectsTick = GetTickCount();
}

// One write on the single candidate: +1 deg yaw; the game camera must follow (1 +- 0.3 deg). The nudged value is
// put back if it is still there; if the game rewrote it (stick turn on top), the 1 deg is taken off the new value
// only when the camera followed (it is then the game's view state).
// E043: L4 play1 rejected a candidate while the user turned with the stick (camera -58.56 -> -38.08 during the
// 120 ms test). A real view state is then rewritten by the game, so a big camera move with the value not kept says
// nothing: the test is inconclusive and the candidate stays. Returns 1 follows, 0 rejected, -1 inconclusive.
int NudgeTest3(std::uint8_t* at);
bool NudgeTest(std::uint8_t* at) { return NudgeTest3(at) == 1; }
int NudgeTest3(std::uint8_t* at)
{
    float original[3]{}, before[12], after[12];
    if (!CopyGuarded(original, at, sizeof original) || !WaitCamera(before, 50)) return -1;
    float nudged[3] = {original[0], original[1], original[2] + 1.f / 57.29578f};
    if (!WriteOnMainThread(at, nudged, 3)) { Log("vraim: write test at %p: main-thread write not done\n", at); return -1; }
    const bool seen = WaitCamera(after, 120);
    const float delta = seen ? std::remainder(YawDeg(after) - YawDeg(before), 360.f) : 0.f;
    const bool follows = seen && std::fabs(delta - 1.f) < 0.3f;
    float now[3]{};
    const bool readable = CopyGuarded(now, at, sizeof now);
    const bool kept = readable && !std::memcmp(now, nudged, sizeof now);
    if (kept) WriteOnMainThread(at, original, 3);
    else if (readable && follows) { now[2] -= 1.f / 57.29578f; WriteOnMainThread(at, now, 3); }
    const bool inconclusive = !follows && (!seen || (!kept && std::fabs(delta - 1.f) > 2.f));
    Log("vraim: write test at %p: camera yaw %.2f -> %.2f (delta %.2f, need 1.00 +- 0.30) valueKept=%d -> %s\n", at, YawDeg(before), seen ? YawDeg(after) : 0.f,
        delta, kept ? 1 : 0, follows ? "follows" : inconclusive ? "inconclusive (camera moved by input during the test; kept for a later try)" :
        "REJECTED (not the game's view state; never tried again)");
    return follows ? 1 : inconclusive ? -1 : 0;
}

struct MatchPass { int valid{}, implausible{}, matching{}; std::uint8_t* result{}; float camPitch{}, camYaw{}, best{1e9f}, bestX[3]{}; };

MatchPass MatchPlayerObjects(std::uint64_t vt1, std::uint64_t vt2, bool logMatches)
{
    MatchPass r;
    for (std::uint8_t* base : playerObjects) {
        std::uint64_t v[2]{};
        if (!CopyGuarded(v, base, sizeof v) || v[0] != vt1 || v[1] != vt2) continue;   // freed or reused since the walk
        ++r.valid;
        if (std::find(rejectedObjects.begin(), rejectedObjects.end(), base + viewAnglesOffset) != rejectedObjects.end()) continue;
        float m[12];
        if (!Camera(m)) break;
        const vrm::Q q = vrm::FromMatrix(m);
        r.camYaw = vrm::YawOf(q);
        r.camPitch = vrm::PitchOf(q);
        float x[3]{};
        if (!CopyGuarded(x, base + viewAnglesOffset, sizeof x)) continue;
        if (!vrm::PlausibleViewAngles(x)) { ++r.implausible; continue; }
        float dy{}, dp{};
        vrm::ViewAnglesDelta(x, r.camPitch, r.camYaw, dy, dp);
        if (dy < matchTolDeg && dp < matchTolDeg) {
            ++r.matching;
            r.result = base + viewAnglesOffset;
            if (logMatches) Log("vraim: player object %p angles pitch=%.2f roll=%.3f yaw=%.2f (mod 360: %.2f; camera %.2f %.2f)\n", base, x[0] * 57.29578f,
                x[1] * 57.29578f, x[2] * 57.29578f, vrm::WrapPi(x[2]) * 57.29578f, r.camPitch * 57.29578f, r.camYaw * 57.29578f);
        }
        if (dy + dp < r.best) { r.best = dy + dp; std::memcpy(r.bestX, x, sizeof x); }
    }
    return r;
}

// Read-only tracking fallback (E039; e38-aim2, e36-pd5, e36-hmd1, e34-watch1: no object with the vtable pair held
// the camera's angles; E032 e32-int12: the state then has floats, not vtables, at -0xB18, owner unknown). Ang3
// triples (pitch, 0, yaw) equal to the camera are collected once by a walk of private memory; on every later try
// in which the camera yaw has moved >= 5 deg since the last filter, triples that no longer equal the (fresh) camera
// are dropped. Nothing is written while more than 8 remain or before two such camera moves: garbage triples (zeros
// plus a float near the yaw, hundreds to thousands of them at pitch 0) cannot follow two turns. The survivors get
// the single-candidate write test (NudgeTest) one at a time. The old bisection wrote +1 deg into all of them at once.
std::vector<std::uint8_t*> trackCands;
float trackLastYaw{};
int trackMoves{};
DWORD trackTick{};

void TrackCollect(float camPitch, float camYaw)
{
    trackCands.clear();
    const float tol = matchTolDeg / 57.29578f;
    MEMORY_BASIC_INFORMATION info{};
    for (std::uint8_t* at = nullptr; VirtualQuery(at, &info, sizeof info) == sizeof info && trackCands.size() < 20000; at = static_cast<std::uint8_t*>(info.BaseAddress) + info.RegionSize) {
        if (reinterpret_cast<std::uintptr_t>(at) >= 0x7FFFFFFF0000ull) break;
        const DWORD protect = info.Protect & 0xFF;
        if (info.State != MEM_COMMIT || info.Type != MEM_PRIVATE || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS | PAGE_NOCACHE | PAGE_WRITECOMBINE)) ||
            protect != PAGE_READWRITE) continue;
        const auto* f = static_cast<const float*>(info.BaseAddress);
        const std::size_t count = info.RegionSize / 4;
        for (std::size_t i = 0; i + 3 <= count && trackCands.size() < 20000; ++i) {
            float x[3];
            if (!CopyGuarded(x, f + i, sizeof x)) break;
            if (x[1] != 0.f || !(std::fabs(x[0] - camPitch) < tol) || !vrm::PlausibleViewAngles(x)) continue;
            float dy{}, dp{};
            vrm::ViewAnglesDelta(x, camPitch, camYaw, dy, dp);
            if (dy < matchTolDeg) trackCands.push_back(reinterpret_cast<std::uint8_t*>(const_cast<float*>(f + i)));
        }
    }
    trackLastYaw = camYaw;
    trackMoves = 0;
    trackTick = GetTickCount();
}

// Keeps the triples that equal the game camera read right before each of them.
void TrackFilter()
{
    std::vector<std::uint8_t*> keep;
    for (std::uint8_t* at : trackCands) {
        if (std::find(rejectedObjects.begin(), rejectedObjects.end(), at) != rejectedObjects.end()) continue;
        float m[12], x[3]{};
        if (!Camera(m) || !CopyGuarded(x, at, sizeof x) || x[1] != 0.f || !vrm::PlausibleViewAngles(x)) continue;
        const vrm::Q q = vrm::FromMatrix(m);
        float dy{}, dp{};
        vrm::ViewAnglesDelta(x, vrm::PitchOf(q), vrm::YawOf(q), dy, dp);
        if (dy < matchTolDeg && dp < matchTolDeg) keep.push_back(at);
    }
    trackCands.swap(keep);
}

std::uint8_t* TrackValues(float camPitch, float camYaw, bool verbose)
{
    if (trackCands.empty()) {
        const DWORD t0 = GetTickCount();
        TrackCollect(camPitch, camYaw);
        TrackFilter();   // the walk takes seconds: drop what the camera has left since
        Log("vraim: tracking: %zu Ang3 triples equal to the camera %.2f %.2f (walk %lu ms); waiting for camera turns, nothing written\n", trackCands.size(),
            camPitch * 57.29578f, camYaw * 57.29578f, GetTickCount() - t0);
        return nullptr;
    }
    if (std::fabs(vrm::WrapPi(camYaw - trackLastYaw)) * 57.29578f >= 5.f) {
        const std::size_t before = trackCands.size();
        TrackFilter();
        ++trackMoves;
        trackLastYaw = camYaw;
        Log("vraim: tracking: camera turned to %.2f, %zu -> %zu triples follow (turn %d)\n", camYaw * 57.29578f, before, trackCands.size(), trackMoves);
    } else if (verbose) {
        Log("vraim: tracking: %zu triples, %d turns seen; turn the view (stick) by >= 5 deg\n", trackCands.size(), trackMoves);
    }
    if (trackCands.empty()) return nullptr;   // walk again next try
    if (trackMoves < 2 || trackCands.size() > 8) {
        if (GetTickCount() - trackTick > 120000 && trackMoves == 0) trackCands.clear();   // stale set: walk again
        return nullptr;
    }
    for (std::uint8_t* at : std::vector<std::uint8_t*>(trackCands)) {
        const int t = NudgeTest3(at);
        if (t == 1) return at;
        if (t < 0) return nullptr;   // camera moving: try again later with the same candidates
        rejectedObjects.push_back(at);
        trackCands.erase(std::find(trackCands.begin(), trackCands.end(), at));
    }
    return nullptr;
}

DWORD WINAPI PlayerScan(LPVOID)
{
    const DWORD start = GetTickCount();
    const long attempt = ++locateTries;
    const bool verbose = attempt <= 12 || attempt % 15 == 0;   // retries run every ~2 s until found: keep the log short
    std::uint64_t slot0{};
    // Pinned-exe checks: the image must contain both vtables and their first slots must point into it.
    if (exeSize <= rvaPlayerVtable2 + 8 || !CopyGuarded(&slot0, exe + rvaPlayerVtable, 8) ||
        slot0 < reinterpret_cast<std::uint64_t>(exe) || slot0 >= reinterpret_cast<std::uint64_t>(exe + exeSize)) {
        Log("vraim: write location refused (not the pinned exe: player vtable missing)\n");
        scanState.store(2);
        return 0;
    }
    float m[12]{};
    if (!Camera(m)) { Log("vraim: write location refused (no game camera yet)\n"); scanState.store(2); return 0; }
    {
        // E043: matching needs the camera at rest (0.5 deg in two passes); while the user turns or walks with the
        // stick the try is skipped instead of failing (L4 play1: 0/0 matching through the whole session).
        Sleep(250);
        float m2[12]{};
        if (Camera(m2)) {
            const float dyaw = std::fabs(std::remainder(YawDeg(m2) - YawDeg(m), 360.f));
            const float dpitch = std::fabs(PitchDeg(m2) - PitchDeg(m));
            if (dyaw > 0.2f || dpitch > 0.2f) {
                static long moving{};
                if (++moving <= 5 || moving % 30 == 0) Log("vraim: camera moving (%.2f deg yaw in 250 ms); try skipped (%ld)\n", dyaw, moving);
                --locateTries;
                scanResult.store(nullptr);
                scanState.store(2);
                return 0;
            }
            std::memcpy(m, m2, sizeof m);
        }
    }
    const std::uint64_t vt1 = reinterpret_cast<std::uint64_t>(exe + rvaPlayerVtable), vt2 = reinterpret_cast<std::uint64_t>(exe + rvaPlayerVtable2);
    bool walked = false;
    if (playerObjects.empty() || GetTickCount() - playerObjectsTick > 30000) { CollectPlayerObjects(vt1, vt2); walked = true; }
    if (std::uint8_t* bad = badLocation.exchange(nullptr)) rejectedObjects.push_back(bad);
    MatchPass a = MatchPlayerObjects(vt1, vt2, verbose);
    if (!walked && a.valid * 2 < static_cast<int>(playerObjects.size())) {   // cache stale (level change)
        CollectPlayerObjects(vt1, vt2);
        walked = true;
        a = MatchPlayerObjects(vt1, vt2, verbose);
    }
    MatchPass b{};
    std::uint8_t* result{};
    if (a.matching == 1) {
        Sleep(300);
        b = MatchPlayerObjects(vt1, vt2, false);
        if (b.matching == 1 && b.result == a.result) result = a.result;
    }
    if (result) {
        const int t = NudgeTest3(result);
        if (t == 0) rejectedObjects.push_back(result);
        if (t != 1) result = nullptr;
    }
    bool tracked = false;
    if (!result && a.matching == 0) {
        float c[12];
        Camera(c);
        result = TrackValues(vrm::PitchOf(vrm::FromMatrix(c)), vrm::YawOf(vrm::FromMatrix(c)), verbose);
        tracked = result != nullptr;
    }
    if (result) {
        locIsObject.store(!tracked);
        CopyGuarded(locSig, result - viewAnglesOffset, sizeof locSig);
        if (tracked) {
            std::uint64_t q[2]{};
            CopyGuarded(q, result - viewAnglesOffset, sizeof q);
            Log("vraim: tracked triple %p accepted; at-0xB18: %llX %llX (exe+%llX exe+%llX)\n", result, q[0], q[1], Rva(reinterpret_cast<void*>(q[0])),
                Rva(reinterpret_cast<void*>(q[1])));
        }
        float x[3]{};
        CopyGuarded(x, result, sizeof x);
        Log("vraim: write location %p (Ang3, %s) verified in %lu ms (try %ld, %zu vtable objects%s; stored yaw %.2f = %.2f mod 360, camera %.2f)\n", result,
            tracked ? "tracking fallback" : "vtable path", GetTickCount() - start, attempt, playerObjects.size(), walked ? ", memory walked" : ", cached", x[2] * 57.29578f, vrm::WrapPi(x[2]) * 57.29578f,
            YawDeg(m));
        scanResult.store(result);
    } else {
        if (verbose)
            Log("vraim: write location refused (try %ld: %zu vtable objects%s, %d valid, %d implausible, %d/%d matching the game camera %.2f %.2f; nearest pitch=%.2f "
                "roll=%.3f yaw=%.2f = %.2f mod 360) after %lu ms; mode stays 0, retrying\n",
                attempt, playerObjects.size(), walked ? " walked" : " cached", a.valid, a.implausible, a.matching, b.matching, a.camPitch * 57.29578f,
                a.camYaw * 57.29578f, a.bestX[0] * 57.29578f, a.bestX[1] * 57.29578f, a.bestX[2] * 57.29578f, vrm::WrapPi(a.bestX[2]) * 57.29578f,
                GetTickCount() - start);
        scanResult.store(nullptr);
    }
    scanState.store(2);
    return 0;
}

// Main thread, non-blocking: starts the scan, picks up its result later.
bool Locate(Location& out)
{
    if (scanState.load() == 2) {
        scanState.store(0);
        std::uint8_t* at = scanResult.exchange(nullptr);
        if (!at || !LocationValid(at)) return false;
        out = {at, fAng3};
        return true;
    }
    if (scanState.load() == 0) {
        scanState.store(1);
        if (HANDLE thread = CreateThread(nullptr, 0, PlayerScan, nullptr, 0, nullptr)) CloseHandle(thread);
        else scanState.store(0);
    }
    return false;
}

bool AimFrame(const float gameCamera[12], const vrm::Q* head, const vrm::Q* aim, float* bodyYaw)
{
    // The shared runtime setting (INI VrAimMode, VR panel) is read every frame; a change is a new request.
    if (const int setting = vrsettings::AimMode(); setting != seenSetting.load()) {
        seenSetting.store(setting);
        requestedMode.store(setting);
    }
    if (requestedMode.load() != mode.load()) {
        static DWORD lastTry{};
        if (!requestedMode.load()) mode.store(0);
        else if (location.at || (sceneStreak > 270 && GetTickCount() - lastTry >= 2000 && (lastTry = GetTickCount(), Locate(location)))) {
            located.store(true);
            mode.store(requestedMode.load());
            seenSetting.store(mode.load());
            vrsettings::SetAimMode(mode.load());   // the VR panel shows what is in effect
            Log("vraim: mode %d in effect (location %p form=%s)\n", mode.load(), location.at, formNames[location.form]);
        }
    }
    const int m = mode.load();
    // D028 snap turn in mode 0 needs the view-angle location too: locate it in the background while snap is on.
    if (m == 0 && requestedMode.load() == 0 && !location.at && vrsettings::SnapTurnDeg() > 0) {
        static DWORD lastSnapTry{};
        if (sceneStreak > 270 && GetTickCount() - lastSnapTry >= 2000 && (lastSnapTry = GetTickCount(), Locate(location))) {
            located.store(true);
            Log("vraim: view-angle location %p found for snap turn (mode 0)\n", location.at);
        }
    }
    if (m == 0) {
        haveLastWrite = false;
        aimActive.store(false);
        // E072: head (1) / controller (2) requested but the view-angle write is not in effect: hand the pad thread the
        // target's yaw relative to the body (= the game camera in mode 0, see vr_camera BuildEye) to rotate the stick by.
        if (const int want = requestedMode.load(); want == 1 || want == 2) {
            const vrm::Q* t = synthOn.load() ? nullptr : want == 1 ? head : aim;
            vrm::Q synth{};
            if (synthOn.load()) { synth = SynthTarget(); t = &synth; }
            if (t) { stickYaw.store(vrm::YawOf(*t)); stickTick.store(GetTickCount64()); }
        }
        // D028: in mode 0 the game's own view angles are the body: add the snap step to their yaw once.
        if (const float snapStep = pendingSnap.exchange(0); snapStep != 0) {
            float x[3]{};
            if (location.at && !LocationValid(location.at)) {
                Log("vraim: player object at %p no longer valid (mode 0); searching again\n", location.at - viewAnglesOffset);
                location = {};
                located.store(false);
            }
            if (location.at && CopyGuarded(x, location.at, sizeof x) && UnitRotation(fAng3, x)) {
                const float before = x[2];
                x[2] += snapStep;   // not wrapped: keep the game's own yaw continuity
                if (CopyGuarded(location.at, x, sizeof x)) {
                    ++snapsApplied;
                    Log("vraim: snap %+.0f deg (mode 0, game view angles) yaw %.2f -> %.2f gameCam=%.2f tick=%lu\n", -snapStep * 57.29578f,
                        before * 57.29578f, x[2] * 57.29578f, vrm::YawOf(vrm::FromMatrix(gameCamera)) * 57.29578f, GetTickCount());
                }
            } else {
                ++snapsDropped;
                Log("vraim: snap %+.0f deg dropped (mode 0, view angles not located yet)\n", -snapStep * 57.29578f);
            }
        }
        return false;
    }
    ++aimStats.frames;
    vrm::Q target{};
    bool haveTarget = false;
    if (synthOn.load()) {
        target = SynthTarget();
        haveTarget = true;
    } else if (m == 1 && head) { target = *head; haveTarget = true; }
    else if (m == 2 && aim) { target = *aim; haveTarget = true; }
    const float gameYaw = vrm::YawOf(vrm::FromMatrix(gameCamera));
    if (location.at && !LocationValid(location.at)) {
        // Player object gone (level change, reload): back to the game's camera until it is found again.
        Log("vraim: player object at %p no longer valid; mode %d suspended, searching again\n", location.at - viewAnglesOffset, m);
        location = {};
        located.store(false);
        mode.store(0);
        haveLastWrite = false;
        aimActive.store(false);
        return false;
    }
    float stored[12]{};
    if (!location.at || !CopyGuarded(stored, location.at, sizeof(float) * formFloats[location.form]) || !UnitRotation(location.form, stored)) {
        ++aimStats.refused;
        haveLastWrite = false;
        aimActive.store(false);
        return false;
    }
    vrm::Q storedQ{};
    Decode(location.form, stored, storedQ);
    static vrm::Q lastTarget{};
    static bool haveLastTarget{};
    if (!haveTarget) {
        // Tracking lost for a moment: hold the last target (stick turning still goes to the body).
        ++aimStats.noTarget;
        if (!haveLastTarget || !haveLastWrite) { haveLastWrite = false; aimActive.store(false); return false; }
        target = lastTarget;
    }
    lastTarget = target;
    haveLastTarget = true;
    // The stored state holds our last write plus whatever the game added since (stick, scripts): body turning.
    // D028 snap turn: the step goes straight into the own body yaw (eye cameras and the written game view follow).
    const float snapStep = pendingSnap.exchange(0);
    const float before = vrm::WrapPi(aimBody.load() + snapStep);
    if (snapStep != 0) {
        ++snapsApplied;
        Log("vraim: snap %+.0f deg (mode %d, body yaw) body %.2f -> %.2f tick=%lu\n", -snapStep * 57.29578f, m,
            aimBody.load() * 57.29578f, before * 57.29578f, GetTickCount());
    }
    const vrm::AimFrame f = vrm::AimStep(before, vrm::YawOf(storedQ), haveLastWrite, lastWriteYaw, target, pitchLimit);
    if (haveLastWrite) aimStats.maxBodyStep = std::fmax(aimStats.maxBodyStep, std::fabs(vrm::WrapPi(f.bodyYaw - before)));
    float values[12]{};
    float wm[12];
    vrm::ToMatrix(vrm::YawPitchQ(f.writeYaw, f.writePitch), {}, wm);
    Encode(location.form, wm, values);
    if (location.form == fQuatNeg || location.form == fQuat) {
        // Keep the stored sign (q and -q are the same rotation): pick the one nearer the stored value.
        const float dot = values[0] * stored[0] + values[1] * stored[1] + values[2] * stored[2] + values[3] * stored[3];
        if (dot < 0) for (int i = 0; i < 4; ++i) values[i] = -values[i];
    }
    if (location.form == fM34) { values[3] = stored[3]; values[7] = stored[7]; }
    if (location.form == fAng3) { values[0] = f.writePitch; values[1] = stored[1]; values[2] = f.writeYaw; }
    // Guard: the game camera must follow the previous write (plus a stick/snap step). If it does not for ~1 s the
    // location is wrong: stop writing, back to mode 0, never use that object again.
    static int followMisses{};
    if (haveLastWrite && snapStep == 0) {
        followMisses = std::fabs(vrm::WrapPi(gameYaw - lastWriteYaw)) > 10.f / 57.29578f ? followMisses + 1 : 0;
        if (followMisses > 90) {
            Log("vraim: game camera does not follow the writes at %p (gameCam %.2f, last write %.2f); location dropped, mode 0\n", location.at,
                gameYaw * 57.29578f, lastWriteYaw * 57.29578f);
            badLocation.store(location.at);
            followMisses = 0;
            location = {};
            located.store(false);
            mode.store(0);
            vrsettings::SetAimMode(0);
            seenSetting.store(0);
            haveLastWrite = false;
            aimActive.store(false);
            return false;
        }
    } else followMisses = 0;
    if (CopyGuarded(location.at, values, sizeof(float) * formFloats[location.form])) {
        ++aimStats.written;
        haveLastWrite = true;
        lastWriteYaw = f.writeYaw;
    } else {
        haveLastWrite = false;
    }
    aimBody.store(f.bodyYaw);
    *bodyYaw = f.bodyYaw;
    aimActive.store(true);
    const DWORD now = GetTickCount();
    if (!lastAimReport) lastAimReport = now;
    if (now - lastAimReport >= (synthOn.load() ? 1000u : 10000u)) {
        Log("vraim: mode=%d frames=%ld written=%ld noTarget=%ld refused=%ld body=%.2f write=(%.2f,%.2f) gameCam=(%.2f,%.2f) pos=(%.1f,%.1f,%.1f) maxBodyStep=%.3f deg%s\n",
            m, aimStats.frames, aimStats.written, aimStats.noTarget, aimStats.refused, f.bodyYaw * 57.29578f, f.writeYaw * 57.29578f,
            f.writePitch * 57.29578f, gameYaw * 57.29578f, PitchDeg(gameCamera), gameCamera[3], gameCamera[7], gameCamera[11], aimStats.maxBodyStep * 57.29578f, synthOn.load() ? " (synthetic target)" : "");
        aimStats = {};
        lastAimReport = now;
    }
    return true;
}

DWORD WINAPI ProbeThread(LPVOID)
{
    Sleep(3000);   // the proxy holds RaptureVR.log during input init
    Log("vraim: requested mode=%d probe=%d (mode in effect %d)\n", options.mode, options.probe ? 1 : 0, mode.load());
    if (!options.probe) return 0;
    Log("aim-probe: armed; waiting for request file\n");
    wchar_t local[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return 0;
    const auto request = std::filesystem::path(local) / L"RaptureVR" / L"captures" / (L"aim-" + std::to_wstring(GetCurrentProcessId()) + L".req");
    for (int done = 0; done < 8;) {
        Sleep(200);
        std::error_code error;
        if (!std::filesystem::exists(request, error)) continue;
        char line[128]{};
        if (FILE* file{}; !_wfopen_s(&file, request.c_str(), L"r") && file) {
            if (!fgets(line, sizeof line, file)) line[0] = 0;
            fclose(file);
        }
        std::filesystem::remove(request, error);
        ++done;
        float a{}, b{};
        int n{};
        if (!std::strncmp(line, "aim discover", 12)) Discover();
        else if (sscanf_s(line, "aim mode %d", &n) == 1) Log("aim-probe: mode request %d -> in effect %d\n", n, SetMode(n));
        else if (sscanf_s(line, "aim target %f %f", &a, &b) == 2) {
            // L3 stand-in for a head turn: the head-mode target relative to the body (degrees).
            synthYaw.store(a / 57.29578f); synthPitch.store(b / 57.29578f); synthSweep.store(0); synthOn.store(true);
            Log("aim-probe: synthetic head target yaw=%.1f pitch=%.1f (relative to the body)\n", a, b);
        } else if (sscanf_s(line, "aim sweep %f %f", &a, &b) == 2) {
            // Head sweeping +-a degrees with period b seconds: body yaw must not drift.
            synthYaw.store(0); synthPitch.store(0); synthSweep.store(a / 57.29578f); synthPeriod.store(b > 0.2f ? b : 1.f);
            synthStart.store(GetTickCount()); synthOn.store(true);
            Log("aim-probe: synthetic head sweep +-%.1f deg period %.1f s\n", a, b);
        } else if (!std::strncmp(line, "aim real", 8)) { synthOn.store(false); Log("aim-probe: synthetic target off\n"); }
        else Log("aim-probe: unknown request '%s'\n", line);
    }
    return 0;
}
}

int SetMode(int requested)
{
    const int m = requested < 0 || requested > 2 ? 0 : requested;
    requestedMode.store(m);
    if (m == 0 || located.load()) mode.store(m);
    seenSetting.store(mode.load());   // the shared setting shows what is in effect; not a new request
    vrsettings::SetAimMode(mode.load());
    return mode.load();
}
int Mode() { return mode.load(); }
int WalkMode()
{
    const int m = mode.load();
    return m ? m : requestedMode.load();   // E072: a requested 1/2 walks by stick rotation until the write is in effect
}

bool StickYaw(float* yaw, const char** why)
{
    const char* reason = nullptr;
    const int want = requestedMode.load();
    if (want != 1 && want != 2) reason = "mode game";
    else if (mode.load() != 0) reason = "view-angle write in effect";
    else if (const ULONGLONG t = stickTick.load(); !t || GetTickCount64() - t > 250) reason = "no scene frame";
    if (why) *why = reason;
    if (reason) return false;
    *yaw = stickYaw.load();
    return true;
}

bool GameCamera(float m[12]) { return Camera(m); }

bool RequestSnap(int turnDeg)
{
    // Stick right (+) turns right = negative Cry yaw. Applied on the next main-thread frame (AimFrame).
    if (!turnDeg) return false;
    if (mode.load() != 0 && !aimActive.load()) {
        ++snapsDropped;
        Log("vraim: snap %+d deg dropped (mode %d not active this frame)\n", turnDeg, mode.load());
        return false;
    }
    if (mode.load() == 0 && !located.load()) {
        ++snapsDropped;
        Log("vraim: snap %+d deg dropped (mode 0, view angles not located yet)\n", turnDeg);
        return false;
    }
    float expected = pendingSnap.load();
    while (!pendingSnap.compare_exchange_weak(expected, expected - turnDeg / 57.29578f)) {}
    return true;
}

bool OnFrame(const float gameCamera[12], const vrm::Q* head, const vrm::Q* aim, float* bodyYaw)
{
    {
        std::lock_guard<std::mutex> guard(cameraLock);
        std::memcpy(lastCamera, gameCamera, sizeof lastCamera);
        ++cameraFrames;
    }
    // Scene frames in a row (no gap > 0.5 s): locating starts only in a running scene (e32-int10 scanned during loading).
    const DWORD now = GetTickCount();
    sceneStreak = now - lastFrameTick > 500 ? 0 : sceneStreak + 1;
    lastFrameTick = now;
    ExecutePending();
    return AimFrame(gameCamera, head, aim, bodyYaw);
}

bool SyntheticHead(vrm::Q* head)
{
    if (!synthOn.load()) return false;
    *head = SynthTarget();
    return true;
}

bool BodyYaw(float* yaw)
{
    if (!aimActive.load()) return false;
    *yaw = aimBody.load();
    return true;
}

void Arm(const std::filesystem::path& log, const Options& o)
{
    logPath = log;
    options = o;
    exe = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    exeSize = nt->OptionalHeader.SizeOfImage;
    requestedMode.store(options.mode < 0 || options.mode > 2 ? 0 : options.mode);
    if (HANDLE thread = CreateThread(nullptr, 0, ProbeThread, nullptr, 0, nullptr)) CloseHandle(thread);
}
}
