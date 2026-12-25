#pragma once
// When, and with which OpenXR runtime, the mod tries again to reach the headset.
//
// One attempt is not enough: the game often starts before SteamVR, Meta Link or Virtual Desktop has the headset. A
// failed attempt is repeated every 3 s in the first minute, then every 10 s, for 3 minutes. The caller destroys the
// instance after each failure, because the Khronos loader allows one instance at a time.
//
// The first choice stays the first choice. Another registered runtime gets a turn only while its own headset software
// already runs, so the mod never starts a second VR system for a player whose headset is only asleep. The choice lives
// in this process' XR_RUNTIME_JSON; the registry is only read.
#include <windows.h>
#include <tlhelp32.h>
#include <openxr/openxr.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>
#pragma comment(lib, "advapi32.lib")

namespace xr_start {

struct Runtime {
    std::wstring manifest;
    bool running{}; // its headset software runs already
};

enum class Outcome {
    NoRuntime, // no instance: the runtime is missing, broken or still starting
    NoHeadset, // instance, but no headset (XR_ERROR_FORM_FACTOR_UNAVAILABLE)
    Refused    // a headset, but no session with the game's graphics device
};

class Retry {
public:
    static constexpr ULONGLONG kFirstMinuteMs = 3000, kLaterMs = 10000, kGiveUpMs = 3ull * 60 * 1000;
    static constexpr unsigned kPatience = 3;   // attempts before a neighbour runtime gets a turn
    static constexpr unsigned kMaxRefused = 6; // a refused session rarely heals, do not disturb the game for long

    bool Due(ULONGLONG now) const { return !finished_ && (!attempts_ || now >= next_); }
    bool Pending() const { return !finished_; }
    unsigned Attempts() const { return attempts_; }
    void Finish() { finished_ = true; }

    // Manifest for this attempt. Empty: the first choice.
    std::wstring Choose(const std::vector<Runtime>& others) const {
        const unsigned first = primary_ == Outcome::NoRuntime ? 1 : kPatience;
        if (attempts_ < first) return {};
        std::vector<std::wstring> usable;
        for (const auto& other : others) if (other.running) usable.push_back(other.manifest);
        if (usable.empty()) return {};
        const std::size_t turn = (attempts_ - first) % (usable.size() + 1); // take turns, the first choice included
        return turn < usable.size() ? usable[turn] : std::wstring();
    }

    // firstChoice: Choose returned empty for this attempt.
    void Failed(Outcome outcome, bool firstChoice, ULONGLONG now) {
        if (!attempts_++) first_ = now;
        if (firstChoice) primary_ = outcome;
        if (outcome == Outcome::Refused && ++refused_ >= kMaxRefused) finished_ = true;
        if (now - first_ >= kGiveUpMs) finished_ = true;
        next_ = now + (now - first_ < 60000 ? kFirstMinuteMs : kLaterMs);
    }

private:
    unsigned attempts_{}, refused_{};
    ULONGLONG first_{}, next_{};
    Outcome primary_{Outcome::NoHeadset};
    bool finished_{};
};

inline std::wstring FileName(const std::wstring& path) {
    const auto at = path.find_last_of(L"/\\");
    return at == std::wstring::npos ? path : path.substr(at + 1);
}
inline bool Named(const std::wstring& path, const wchar_t* name) { return !_wcsicmp(FileName(path).c_str(), name); }

// The process that proves this runtime's headset software is in use, or null if unknown. OVRServer_x64.exe is only a
// background service, so it proves nothing about the headset; the Dash does.
inline const wchar_t* HeadsetProcess(const std::wstring& manifest) {
    if (Named(manifest, L"steamxr_win64.json")) return L"vrserver.exe";
    if (Named(manifest, L"oculus_openxr_64.json")) return L"OculusDash.exe";
    if (Named(manifest, L"virtualdesktop-openxr.json")) return L"VirtualDesktop.Server.exe";
    return nullptr;
}
inline bool ProcessRunning(const wchar_t* name) {
    if (!name) return false;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry))
        found = !_wcsicmp(entry.szExeFile, name);
    CloseHandle(snapshot);
    return found;
}

// HKLM ActiveRuntime of the x64 loader, empty if unreadable.
inline std::wstring ActiveRuntime() {
    wchar_t active[1024]{};
    DWORD size = sizeof(active);
    return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1", L"ActiveRuntime",
                        RRF_SUBKEY_WOW6464KEY | RRF_RT_REG_SZ, nullptr, active, &size) == ERROR_SUCCESS ? active : L"";
}
// Registered, enabled x64 runtimes other than the given first choice.
inline std::vector<Runtime> OtherRuntimes(const std::wstring& firstChoice) {
    std::vector<Runtime> result;
    HKEY key{};
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1\\AvailableRuntimes", 0,
                      KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return result;
    for (DWORD i = 0; i < 32; ++i) {
        wchar_t path[1024]{};
        DWORD length = _countof(path), type{}, disabled = 1, size = sizeof(disabled);
        const LSTATUS status = RegEnumValueW(key, i, path, &length, nullptr, &type, reinterpret_cast<BYTE*>(&disabled), &size);
        if (status == ERROR_NO_MORE_ITEMS) break;
        if (status != ERROR_SUCCESS || type != REG_DWORD || disabled || !length) continue;
        if (Named(firstChoice, FileName(path).c_str()) || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) continue;
        result.push_back({path, ProcessRunning(HeadsetProcess(path))});
    }
    RegCloseKey(key);
    return result;
}

// Owns XR_RUNTIME_JSON for the attempts. A value set by the player, a launcher or a lab run always wins.
class Selection {
public:
    // Call before the first OpenXR loader call of an attempt. Returns the neighbour's manifest, or empty.
    std::wstring Apply(const Retry& retry) {
        if (!checked_) {
            checked_ = true;
            foreign_ = GetEnvironmentVariableW(L"XR_RUNTIME_JSON", nullptr, 0) != 0;
        }
        if (foreign_) return {};
        const std::wstring manifest = retry.Attempts() ? retry.Choose(OtherRuntimes(ActiveRuntime())) : std::wstring();
        SetEnvironmentVariableW(L"XR_RUNTIME_JSON", manifest.empty() ? nullptr : manifest.c_str());
        return manifest;
    }
private:
    bool checked_{}, foreign_{};
};

inline const char* ResultText(XrResult result) {
    switch (result) {
    case XR_SUCCESS: return "success";
    case XR_ERROR_FORM_FACTOR_UNAVAILABLE: return "headset not connected or asleep";
    case XR_ERROR_FORM_FACTOR_UNSUPPORTED: return "runtime has no headset support";
    case XR_ERROR_RUNTIME_UNAVAILABLE: return "runtime cannot be loaded or is not running";
    case XR_ERROR_RUNTIME_FAILURE: return "runtime failure";
    case XR_ERROR_INSTANCE_LOST: return "runtime restarted";
    case XR_ERROR_INITIALIZATION_FAILED: return "runtime did not initialise";
    case XR_ERROR_LIMIT_REACHED: return "another OpenXR instance or session exists in the game";
    case XR_ERROR_EXTENSION_NOT_PRESENT: return "runtime does not support the game's graphics API";
    case XR_ERROR_GRAPHICS_DEVICE_INVALID: return "headset is on another graphics card, or the device was refused";
    case XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED: return "no usable image format";
    default: return "see the number";
    }
}
inline const char* OutcomeText(Outcome outcome) {
    return outcome == Outcome::NoRuntime ? "OpenXR runtime did not start"
         : outcome == Outcome::NoHeadset ? "runtime found, no headset" : "headset found, session refused";
}
inline const char* AdviceText(Outcome outcome) {
    return outcome == Outcome::Refused ? "the game stays flat, send this log"
                                       : "the game stays flat, connect the headset first and restart the game";
}
// Which headset software runs now, for the log.
inline std::string SoftwareText() {
    const auto word = [](const wchar_t* process) { return ProcessRunning(process) ? "yes" : "no"; };
    char text[160];
    std::snprintf(text, sizeof(text), "SteamVR=%s MetaService=%s MetaDash=%s VirtualDesktop=%s", word(L"vrserver.exe"),
                  word(L"OVRServer_x64.exe"), word(L"OculusDash.exe"), word(L"VirtualDesktop.Server.exe"));
    return text;
}
// File name only: a full path could hold a user name.
inline std::string NameText(const std::wstring& manifest) {
    std::string text;
    for (const wchar_t c : FileName(manifest)) text += c < 128 ? static_cast<char>(c) : '?';
    return text.empty() ? "system default" : text;
}

// Retry, selection and log line in one object, for a mod that takes the system's runtime as it is. One per process,
// used only on the thread that creates the session. Every text is one line without a line break.
class Starter {
public:
    bool Due(ULONGLONG now) const { return retry_.Due(now); }
    bool Pending() const { return retry_.Pending(); }
    void Finish() { retry_.Finish(); }
    // Call before the first OpenXR loader call of an attempt, after a lab setting may have set XR_RUNTIME_JSON.
    void Before() { neighbour_ = !selection_.Apply(retry_).empty(); }
    // Call after the failed attempt destroyed its instance.
    std::string Failed(Outcome outcome, XrResult result, const char* step, ULONGLONG now) {
        retry_.Failed(outcome, !neighbour_, now);
        return Line(retry_.Attempts(), OutcomeText(outcome), result, step,
                    retry_.Pending() ? "Trying again" : AdviceText(outcome));
    }
    std::string Succeeded() {
        retry_.Finish();
        return Line(retry_.Attempts() + 1, "VR session created", XR_SUCCESS, "ready", "VR starts");
    }
private:
    std::string Line(unsigned attempt, const char* what, XrResult result, const char* step, const char* next) const {
        wchar_t set[1024]{};
        const DWORD size = GetEnvironmentVariableW(L"XR_RUNTIME_JSON", set, _countof(set));
        const std::wstring used = size && size < _countof(set) ? std::wstring(set) : ActiveRuntime();
        char text[640];
        std::snprintf(text, sizeof(text), "[XRStart] attempt %u: %s. runtime=%s (%s) step=%s result=%d (%s) %s. %s",
                      attempt, what, NameText(used).c_str(),
                      neighbour_ ? "other headset software is running" : size ? "set for this process" : "system choice",
                      step, static_cast<int>(result), ResultText(result), SoftwareText().c_str(), next);
        return text;
    }
    Retry retry_;
    Selection selection_;
    bool neighbour_{};
};

}  // namespace xr_start
