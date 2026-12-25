// See vr_settings.h.
#include "vr_settings.h"
#include <Windows.h>
#include <KnownFolders.h>
#include <ShlObj.h>
#include <atomic>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace vrsettings {
namespace {
std::atomic<int> aimMode{AimGame};
std::atomic<int> profileCurrent{0};   // E056: VrSettingsProfile written with every save
std::atomic<int> aimChoice{AimGame};
int Clamp(int v) { return v < AimGame ? AimGame : v > AimController ? AimController : v; }
std::atomic<int> foveationMode{FoveaOff};
std::atomic<bool> foveationAvailable{false};
std::atomic<int> walkSpeed{100};
std::atomic<int> snapTurn{0};
std::atomic<int> turnSpeed{100};
std::atomic<int> screenFov{52};
std::atomic<int> sharpen{-1};
std::atomic<int> vignette{0};
std::atomic<int> colourBoost{0};   // E078
std::atomic<int> seatedMode{0};    // E079
std::atomic<int> cantedMode{0}, cantedStart{-1};   // E085
std::atomic<int> tiltMode{0};
std::atomic<int> leftHanded{0}, swapSticks{0};   // D034
std::atomic<int> renderScale{100};
std::atomic<int> antiAliasing{0};
std::atomic<int> dlaaWindow{0}, dlaaArea{42};
std::atomic<int> dlssPreset{1};    // E086: 0 Low (F), 1 High (K)
std::atomic<int> dlssJitter{1};    // E086: 0 Off, 1 On
std::atomic<int> adaptiveTriggers{1};   // E064
std::atomic<int> hapticsStrength{1};
std::atomic<int> frameGen{0};   // E066
std::atomic<int> upscaleChoice{0};   // E073
int ValidUpscale(int v) { return v == 67 || v == 50 ? v : 0; }
int ClampHaptics(int v) { return v < 0 ? 0 : v > 3 ? 3 : v; }
std::atomic<int> overscanQ{8}, overscanP{0}, startChoice{-1};   // E069 overscan (%), choice at the first load
std::atomic<bool> engineSharpen{false};   // E069 VrSharpenEngine
std::atomic<int> sharpenQ{0}, overshootQ{0}, kneeQ{0};   // E071 VrSharpeningQuality / VrSharpenOvershootQuality
int ClampScale(int v) { return v == 0 || v == RenderScaleQuality ? v : v < 25 ? 25 : v > 200 ? 200 : v; }   // E051: 0 = Auto; E060: 1 = Quality
int ClampVignette(int v) { return v < 0 ? 0 : v > 2 ? 2 : v; }
int ClampSharpen(int v) { return v < -1 ? -1 : v > 100 ? 100 : v; }
std::mutex fileLock;   // defaults + path + file writes
Values defaults;
std::filesystem::path userFile;

int ClampStep(int v, int lo, int hi, int step)
{
    const int c = v < lo ? lo : v > hi ? hi : v;
    return lo + (c - lo + step / 2) / step * step;
}

void Apply(const Values& v)
{
    aimChoice.store(Clamp(v.aim));
    aimMode.store(Clamp(v.aim));
    foveationMode.store(Clamp(v.fovea));
    walkSpeed.store(ClampWalkSpeed(v.walk));
    snapTurn.store(ClampSnapTurn(v.snap));
    turnSpeed.store(ClampStep(v.turn, TurnSpeedMin, TurnSpeedMax, TurnSpeedStep));
    screenFov.store(v.screen < ScreenFovMin ? ScreenFovMin : v.screen > ScreenFovMax ? ScreenFovMax : v.screen);
    sharpen.store(ClampSharpen(v.sharpen));
    vignette.store(ClampVignette(v.vignette));
    colourBoost.store(ClampVignette(v.colour));
    seatedMode.store(v.seated ? 1 : 0);
    cantedMode.store(v.canted ? 1 : 0);
    tiltMode.store(v.tilt == 1 ? 1 : 0);
    leftHanded.store(v.leftHanded ? 1 : 0);
    swapSticks.store(v.swapSticks ? 1 : 0);
    renderScale.store(ClampScale(v.scale));
    antiAliasing.store(v.aa >= 0 && v.aa <= 3 ? v.aa : 0);
    SetDlaaWindow(v.dlaaWindow, v.dlaaArea);
    dlssPreset.store(v.dlssPreset ? 1 : 0);
    dlssJitter.store(v.dlssJitter ? 1 : 0);
    adaptiveTriggers.store(v.triggers ? 1 : 0);
    hapticsStrength.store(ClampHaptics(v.haptics));
    frameGen.store(v.framegen >= 0 && v.framegen <= 3 ? v.framegen : 0);   // E068: 2 = extrap, 3 = native-first Auto
    upscaleChoice.store(ValidUpscale(v.upscale));
}

std::filesystem::path DefaultUserFile()
{
    PWSTR saved{};
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_SavedGames, KF_FLAG_DONT_VERIFY, nullptr, &saved)) && saved) base = saved;
    if (saved) CoTaskMemFree(saved);
    if (base.empty()) {
        wchar_t profile[MAX_PATH]{};
        if (!GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH)) return {};
        base = std::filesystem::path(profile) / L"Saved Games";
    }
    return base / L"Rapture" / L"RaptureVR" / L"settings.ini";
}

bool ReadText(const std::filesystem::path& path, std::string& text)
{
    FILE* file{};
    if (_wfopen_s(&file, path.c_str(), L"rb") || !file) return false;
    char buffer[1024];
    size_t n;
    while ((n = fread(buffer, 1, sizeof buffer, file)) > 0 && text.size() < 65536) text.append(buffer, n);
    fclose(file);
    return true;
}

struct Key { const char* name; int Values::*field; };
const Key kKeys[] = {{"VrAimMode", &Values::aim}, {"FoveatedRendering", &Values::fovea}, {"VrWalkSpeed", &Values::walk},
                     {"VrSnapTurnDeg", &Values::snap}, {"VrTurnSpeed", &Values::turn}, {"XrScreenFovDegrees", &Values::screen}, {"VrSharpening", &Values::sharpen}, {"VrVignette", &Values::vignette}, {"VrTiltMode", &Values::tilt}, {"VrRenderScale", &Values::scale}, {"VrAntiAliasing", &Values::aa}, {"VrAdaptiveTriggers", &Values::triggers}, {"VrHaptics", &Values::haptics}, {"XrFrameGen", &Values::framegen}, {"XrUpscale", &Values::upscale}, {"VrColourBoost", &Values::colour}, {"VrSeated", &Values::seated}, {"VrCameraCanted", &Values::canted}, {"XrFoveatedDLAA", &Values::dlaaWindow}, {"XrFoveatedDLAAArea", &Values::dlaaArea}, {"VrDlssPreset", &Values::dlssPreset}, {"XrDlssJitter", &Values::dlssJitter}, {"VrLeftHanded", &Values::leftHanded}, {"VrSwapSticks", &Values::swapSticks}, {"VrSettingsProfile", &Values::profile}};

std::string Trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// Strict: optional sign, 1..6 decimal digits, nothing else.
bool ParseInt(const std::string& s, int& out)
{
    if (s.empty() || s.size() > 7) return false;
    size_t i = s[0] == '-' || s[0] == '+' ? 1 : 0;
    if (i == s.size()) return false;
    for (size_t k = i; k < s.size(); ++k) if (s[k] < '0' || s[k] > '9') return false;
    out = std::atoi(s.c_str());
    return true;
}
}

int ClampWalkSpeed(int percent) { return ClampStep(percent, WalkSpeedMin, WalkSpeedMax, WalkSpeedStep); }
int ClampSnapTurn(int degrees) { return degrees == 30 || degrees == 45 || degrees == 60 ? degrees : 0; }

bool Valid(const char* key, int v)
{
    if (!std::strcmp(key, "VrAimMode") || !std::strcmp(key, "FoveatedRendering")) return v >= 0 && v <= 2;
    if (!std::strcmp(key, "VrWalkSpeed")) return v >= WalkSpeedMin && v <= WalkSpeedMax && v % WalkSpeedStep == 0;
    if (!std::strcmp(key, "VrSnapTurnDeg")) return v == 0 || v == 30 || v == 45 || v == 60;
    if (!std::strcmp(key, "VrTurnSpeed")) return v >= TurnSpeedMin && v <= TurnSpeedMax && v % TurnSpeedStep == 0;
    if (!std::strcmp(key, "XrScreenFovDegrees")) return v >= ScreenFovMin && v <= ScreenFovMax;
    if (!std::strcmp(key, "VrSharpening")) return v >= 0 && v <= 100;
    if (!std::strcmp(key, "VrVignette")) return v >= 0 && v <= 2;
    if (!std::strcmp(key, "VrColourBoost")) return v >= 0 && v <= 2;
    if (!std::strcmp(key, "VrSeated")) return v >= 0 && v <= 1;
    if (!std::strcmp(key, "VrCameraCanted")) return v >= 0 && v <= 1;
    if (!std::strcmp(key, "XrFoveatedDLAA")) return v == 0 || v == 1;
    if (!std::strcmp(key, "XrFoveatedDLAAArea")) return v >= 20 && v <= 60;
    if (!std::strcmp(key, "VrDlssPreset")) return v == 0 || v == 1;
    if (!std::strcmp(key, "XrDlssJitter")) return v == 0 || v == 1;
    if (!std::strcmp(key, "VrLeftHanded") || !std::strcmp(key, "VrSwapSticks")) return v == 0 || v == 1;
    if (!std::strcmp(key, "VrTiltMode")) return v == 0 || v == 1;
    if (!std::strcmp(key, "VrRenderScale")) return v == 0 || v == RenderScaleQuality || (v >= 25 && v <= 200);
    if (!std::strcmp(key, "VrAntiAliasing")) return v >= 0 && v <= 3;
    if (!std::strcmp(key, "VrAdaptiveTriggers")) return v == 0 || v == 1;
    if (!std::strcmp(key, "VrHaptics")) return v >= 0 && v <= 3;
    if (!std::strcmp(key, "XrFrameGen")) return v >= 0 && v <= 3;
    if (!std::strcmp(key, "XrUpscale")) return v == 0 || v == 50 || v == 67;
    if (!std::strcmp(key, "VrSettingsProfile")) return v >= 0 && v <= 1000;
    return false;
}

Values ParseOver(const Values& base, const std::string& text, std::vector<std::string>* rejected)
{
    Values out = base;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = Trim(text.substr(start, end - start));
        start = end + 1;
        if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF && static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) line = Trim(line.substr(3));   // UTF-8 BOM
        if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') continue;
        const size_t eq = line.find('=');
        const std::string key = Trim(eq == std::string::npos ? line : line.substr(0, eq));
        const std::string value = eq == std::string::npos ? std::string() : Trim(line.substr(eq + 1));
        const Key* known{};
        for (const Key& k : kKeys) if (key == k.name) known = &k;
        int v{};
        if (known && ParseInt(value, v) && Valid(known->name, v)) out.*(known->field) = v;
        else if (rejected) rejected->push_back(line.substr(0, 80));
        if (end == text.size()) break;
    }
    return out;
}

std::string Serialize(const Values& v)
{
    char text[1024];
    sprintf_s(text,
              "; RaptureVR settings chosen in the in-headset VR panel. Loaded at start over RaptureVR.ini.\r\n"
              "; Delete this file (or use \"Reset to defaults\" in the panel) to go back to the INI values.\r\n"
              "[RaptureVR]\r\nVrAimMode=%d\r\nFoveatedRendering=%d\r\nVrWalkSpeed=%d\r\nVrSnapTurnDeg=%d\r\nVrTurnSpeed=%d\r\n"
              "XrScreenFovDegrees=%d\r\nVrVignette=%d\r\nVrTiltMode=%d\r\nVrRenderScale=%d\r\nVrAntiAliasing=%d\r\nVrAdaptiveTriggers=%d\r\nVrHaptics=%d\r\nXrFrameGen=%d\r\nXrUpscale=%d\r\nVrColourBoost=%d\r\nVrSeated=%d\r\nVrCameraCanted=%d\r\nXrFoveatedDLAA=%d\r\nXrFoveatedDLAAArea=%d\r\nVrDlssPreset=%d\r\nXrDlssJitter=%d\r\nVrLeftHanded=%d\r\nVrSwapSticks=%d\r\nVrSettingsProfile=%d\r\n%s",
              v.aim, v.fovea, v.walk, v.snap, v.turn, v.screen, v.vignette, v.tilt, v.scale, v.aa, v.triggers, v.haptics, v.framegen, v.upscale, v.colour, v.seated, v.canted, v.dlaaWindow, v.dlaaArea, v.dlssPreset, v.dlssJitter, v.leftHanded, v.swapSticks, v.profile,
              v.sharpen >= 0 ? ("VrSharpening=" + std::to_string(v.sharpen) + "\r\n").c_str() : "");
    return text;
}

void Load(const std::filesystem::path& ini, std::string* log)
{
    Values d;
    d.aim = Clamp(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrAimMode", 0, ini.c_str())));
    d.fovea = Clamp(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"FoveatedRendering", 0, ini.c_str())));
    d.walk = ClampWalkSpeed(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrWalkSpeed", 100, ini.c_str())));
    d.snap = ClampSnapTurn(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrSnapTurnDeg", 0, ini.c_str())));
    d.turn = ClampStep(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrTurnSpeed", 100, ini.c_str())), TurnSpeedMin, TurnSpeedMax, TurnSpeedStep);
    const int fov = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"XrScreenFovDegrees", 52, ini.c_str()));
    d.screen = fov < ScreenFovMin ? ScreenFovMin : fov > ScreenFovMax ? ScreenFovMax : fov;   // same clamp as xr_screen
    {
        wchar_t t[32]{};
        GetPrivateProfileStringW(L"RaptureVR", L"RenderScale", L"1.0", t, 32, ini.c_str());
        const double v = _wtof(t);
        d.scale = ClampScale(v >= 0.25 && v <= 2.0 ? static_cast<int>(v * 100 + 0.5) : 100);
        const int iniChoice = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrRenderScale", -1, ini.c_str()));   // E051: 0 = Auto
        if (iniChoice == 0 || iniChoice == RenderScaleQuality || (iniChoice >= 25 && iniChoice <= 200)) d.scale = iniChoice;
    }
    {
        const int a = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrAntiAliasing", 0, ini.c_str()));
        d.aa = a >= 0 && a <= 3 ? a : 0;
        {   // E086: VrDlssPreset (0 Low/F, 1 High/K); falls back to XrDlssPreset letter
            wchar_t ps[16]{};
            GetPrivateProfileStringW(L"RaptureVR", L"XrDlssPreset", L"K", ps, 16, ini.c_str());
            const int fromLetter = (ps[0] == L'F' || ps[0] == L'f' || ps[0] == L'0') ? 0 : 1;
            d.dlaaWindow = GetPrivateProfileIntW(L"RaptureVR", L"XrFoveatedDLAA", 0, ini.c_str()) == 1;
            d.dlaaArea = std::clamp(int(GetPrivateProfileIntW(L"RaptureVR", L"XrFoveatedDLAAArea", 42, ini.c_str())),20,60);
            d.dlssPreset = GetPrivateProfileIntW(L"RaptureVR", L"VrDlssPreset", fromLetter, ini.c_str()) ? 1 : 0;
            d.dlssJitter = GetPrivateProfileIntW(L"RaptureVR", L"XrDlssJitter", 1, ini.c_str()) ? 1 : 0;
        }   // E063: 2 = FXAA + temporal accumulation (TAA)
    }
    d.tilt = GetPrivateProfileIntW(L"RaptureVR", L"VrTiltMode", 0, ini.c_str()) == 1 ? 1 : 0;
    d.leftHanded = GetPrivateProfileIntW(L"RaptureVR", L"VrLeftHanded", 0, ini.c_str()) == 1 ? 1 : 0;   // D034
    d.swapSticks = GetPrivateProfileIntW(L"RaptureVR", L"VrSwapSticks", 0, ini.c_str()) == 1 ? 1 : 0;
    d.triggers = GetPrivateProfileIntW(L"RaptureVR", L"VrAdaptiveTriggers", 1, ini.c_str()) ? 1 : 0;   // E064
    d.haptics = ClampHaptics(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrHaptics", 1, ini.c_str())));
    {   // E066; E068: 2 = extrapolation, also XrFrameGen=1 with XrFrameGenMode=extrap (default interp)
        const UINT f = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGen", 0, ini.c_str());
        wchar_t mode[16]{};
        GetPrivateProfileStringW(L"RaptureVR", L"XrFrameGenMode", L"interp", mode, 16, ini.c_str());
        d.framegen = f == 3 ? 3 : f == 2 ? 2 : f == 1 ? (_wcsicmp(mode, L"extrap") == 0 ? 2 : 1) : 0;
    }
    d.upscale = ValidUpscale(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"XrUpscale", 0, ini.c_str())));   // E073
    d.seated = GetPrivateProfileIntW(L"RaptureVR", L"VrSeated", 0, ini.c_str()) ? 1 : 0;   // E079
    d.canted = GetPrivateProfileIntW(L"RaptureVR", L"VrCameraCanted", 0, ini.c_str()) ? 1 : 0;   // E085
    d.colour = ClampVignette(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrColourBoost", 0, ini.c_str())));   // E078
    d.vignette = ClampVignette(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrVignette", 0, ini.c_str())));
    d.sharpen = ClampSharpen(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrSharpening", -1, ini.c_str())));
    d.profile = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrSettingsProfile", 0, ini.c_str()));
    wchar_t custom[MAX_PATH]{};
    GetPrivateProfileStringW(L"RaptureVR", L"VrSettingsFile", L"", custom, MAX_PATH, ini.c_str());
    std::lock_guard<std::mutex> guard(fileLock);
    defaults = d;
    userFile = custom[0] ? std::filesystem::path(custom) : DefaultUserFile();
    std::string text;
    std::vector<std::string> rejected;
    const bool found = !userFile.empty() && ReadText(userFile, text);
    Values base = d;
    base.profile = 0;   // E056: a file without VrSettingsProfile is profile 0 (older than any INI profile)
    Values v = found ? ParseOver(base, text, &rejected) : d;
    std::string profileNote;
    if (found && v.profile < d.profile) {
        // E056: the default resolution changed (Auto for 90 fps); an older file's resolution choice is not carried over.
        profileNote = "vr-settings: file profile " + std::to_string(v.profile) + " < INI profile " + std::to_string(d.profile) +
                      ": VrRenderScale " + std::to_string(v.scale) + " -> INI " + std::to_string(d.scale) + " (other choices kept)\n";
        v.scale = d.scale;
        if (v.profile < 4 && d.profile >= 4) {
            // E063: own TAA replaces FXAA, and the engine's sharpening multiplies the shimmer it removes; a choice saved
            // before profile 4 (FXAA, sharpening 100 in the user's file) returns once to the INI values.
            profileNote += "vr-settings: profile 4 (E063): VrAntiAliasing " + std::to_string(v.aa) + " -> INI " + std::to_string(d.aa) +
                           ", VrSharpening " + std::to_string(v.sharpen) + " -> INI " + std::to_string(d.sharpen) + "\n";
            v.aa = d.aa; v.sharpen = d.sharpen;
        }
    }
    v.profile = d.profile;
    profileCurrent = d.profile;
    Apply(v);
    overscanQ.store(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"XrOverscanQuality", 0, ini.c_str())));   // E069; E070: default 0 (user: no visible gain)
    overscanP.store(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"XrOverscanPerf", 0, ini.c_str())));
    if (startChoice.load() < 0) startChoice.store(v.scale);
    if (cantedStart.load() < 0) cantedStart.store(v.canted ? 1 : 0);   // E085: the frustum keeps the start choice
    engineSharpen.store(GetPrivateProfileIntW(L"RaptureVR", L"VrSharpenEngine", 0, ini.c_str()) != 0);
    {   // E071
        const int q = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrSharpeningQuality", 0, ini.c_str()));
        const int o = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrSharpenOvershootQuality", 0, ini.c_str()));
        sharpenQ.store(q < 0 ? 0 : q > 500 ? 500 : q);
        overshootQ.store(o < 0 ? 0 : o > 50 ? 50 : o);
        const int k = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrSharpenKneeQuality", 0, ini.c_str()));
        kneeQ.store(k < 0 ? 0 : k > 100 ? 100 : k);
    }
    if (log) {
        char line[1024];
        sprintf_s(line, "vr-settings: user file %ls %s; aim=%d fovea=%d walk=%d snap=%d turn=%d screen=%d (INI aim=%d fovea=%d walk=%d snap=%d turn=%d screen=%d)%s\n",
                  userFile.c_str(), found ? "loaded" : "absent (INI values)", v.aim, v.fovea, v.walk, v.snap, v.turn, v.screen, d.aim, d.fovea,
                  d.walk, d.snap, d.turn, d.screen, rejected.empty() ? "" : "; rejected:");
        *log = line;
        for (const std::string& r : rejected) *log += "vr-settings:   ignored '" + r + "' (INI value kept)\n";
        *log += profileNote;
    }
}

int AimMode() { return aimMode.load(); }
void SetAimMode(int mode) { aimMode.store(Clamp(mode)); }
int AimChoice() { return aimChoice.load(); }
void SetAimChoice(int mode) { aimChoice.store(Clamp(mode)); }
int FoveationMode() { return foveationMode.load(); }
void SetFoveationMode(int mode) { foveationMode.store(Clamp(mode)); }
bool FoveationAvailable() { return foveationAvailable.load(); }
void SetFoveationAvailable(bool available) { foveationAvailable.store(available); }
int WalkSpeedPercent() { return walkSpeed.load(); }
void SetWalkSpeedPercent(int percent) { walkSpeed.store(ClampWalkSpeed(percent)); }
int SnapTurnDeg() { return snapTurn.load(); }
void SetSnapTurnDeg(int degrees) { snapTurn.store(ClampSnapTurn(degrees)); }
int TurnSpeedPercent() { return turnSpeed.load(); }
void SetTurnSpeedPercent(int percent) { turnSpeed.store(ClampStep(percent, TurnSpeedMin, TurnSpeedMax, TurnSpeedStep)); }
int AntiAliasing() { return antiAliasing.load(); }
void SetAntiAliasing(int mode) { antiAliasing.store(mode >= 0 && mode <= 3 ? mode : 0); }
int DlaaWindow() { return dlaaWindow.load(); }
int DlaaArea() { return dlaaArea.load(); }
void SetDlaaWindow(int on, int area) { dlaaArea.store(std::clamp(area,20,60)); dlaaWindow.store(on == 1); }
int DlssPreset() { return dlssPreset.load(); }
void SetDlssPreset(int mode) { dlssPreset.store(mode ? 1 : 0); }
int DlssJitter() { return dlssJitter.load(); }
void SetDlssJitter(int on) { dlssJitter.store(on ? 1 : 0); }
int RenderScalePercent() { return renderScale.load(); }
double Overscan(int choice)
{
    const int pct = choice == RenderScaleQuality ? overscanQ.load() : choice == 0 ? overscanP.load() : 0;
    return 1.0 + (pct < 0 ? 0 : pct > 30 ? 30 : pct) / 100.0;
}

bool EngineSharpen() { return engineSharpen.load(); }
int SharpenQualityPercent() { return sharpenQ.load(); }
float SharpenAmount(bool quality)
{
    if (engineSharpen.load()) return 0.f;   // E069: the engine sharpens instead
    int p = sharpen.load();
    if (p < 0) p = 0;
    if (quality && sharpenQ.load() > p) p = sharpenQ.load();
    return p * 0.006f;
}
float SharpenOvershoot(bool quality) { return quality ? overshootQ.load() / 100.f : 0.f; }
float SharpenKnee(bool quality) { return quality ? kneeQ.load() / 100.f : 0.f; }
double StartOverscan() { const int c = startChoice.load(); return c < 0 ? 1.0 : Overscan(c); }
void SetRenderScalePercent(int percent) { renderScale.store(ClampScale(percent)); }
int AdaptiveTriggers() { return adaptiveTriggers.load(); }
void SetAdaptiveTriggers(int on) { adaptiveTriggers.store(on ? 1 : 0); }
int HapticsStrength() { return hapticsStrength.load(); }
void SetHapticsStrength(int strength) { hapticsStrength.store(ClampHaptics(strength)); }
int FrameGen() { return frameGen.load(); }
int Upscale() { return upscaleChoice.load(); }
void SetUpscale(int percent) { upscaleChoice.store(ValidUpscale(percent)); }
int StartUpscalePercent(const std::filesystem::path& ini)
{
    int v = ValidUpscale(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"XrUpscale", 0, ini.c_str())));
    wchar_t custom[MAX_PATH]{};
    GetPrivateProfileStringW(L"RaptureVR", L"VrSettingsFile", L"", custom, MAX_PATH, ini.c_str());
    const std::filesystem::path file = custom[0] ? std::filesystem::path(custom) : DefaultUserFile();
    const int f = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"XrUpscale", -1, file.c_str()));
    if (f == 0 || f == 50 || f == 67) v = f;
    return v;
}
void SetFrameGen(int mode) { frameGen.store(mode >= 0 && mode <= 3 ? mode : 0); }
int LeftHanded() { return leftHanded.load(); }
void SetLeftHanded(int on) { leftHanded.store(on ? 1 : 0); }
int SwapSticks() { return swapSticks.load(); }
void SetSwapSticks(int on) { swapSticks.store(on ? 1 : 0); }
int TiltMode() { return tiltMode.load(); }
void SetTiltMode(int mode) { tiltMode.store(mode == 1 ? 1 : 0); }
int VignetteMode() { return vignette.load(); }
void SetVignetteMode(int mode) { vignette.store(ClampVignette(mode)); }
int ColourBoost() { return colourBoost.load(); }
void SetColourBoost(int mode) { colourBoost.store(ClampVignette(mode)); }
std::atomic<bool> synthPacing{false};
bool SynthPacing() { return synthPacing.load(); }
void SetSynthPacing(bool on) { synthPacing.store(on); }
int Seated() { return seatedMode.load(); }
int Canted() { return cantedMode.load(); }
void SetCanted(int mode) { cantedMode.store(mode ? 1 : 0); }
int CantedStart() { const int c = cantedStart.load(); return c < 0 ? cantedMode.load() : c; }
void SetSeated(int mode) { seatedMode.store(mode ? 1 : 0); }
int SharpenPercent() { return sharpen.load(); }
void SetSharpenPercent(int percent) { sharpen.store(ClampSharpen(percent)); }
int ScreenFovDeg() { return screenFov.load(); }
void SetScreenFovDeg(int degrees) { screenFov.store(degrees < ScreenFovMin ? ScreenFovMin : degrees > ScreenFovMax ? ScreenFovMax : degrees); }

Values Defaults() { std::lock_guard<std::mutex> guard(fileLock); return defaults; }
Values Choices()
{
    Values v;
    v.aim = aimChoice.load(); v.fovea = foveationMode.load(); v.walk = walkSpeed.load(); v.snap = snapTurn.load();
    v.turn = turnSpeed.load(); v.screen = screenFov.load(); v.sharpen = sharpen.load(); v.vignette = vignette.load(); v.tilt = tiltMode.load(); v.scale = renderScale.load(); v.aa = antiAliasing.load();
    v.triggers = adaptiveTriggers.load(); v.haptics = hapticsStrength.load(); v.framegen = frameGen.load();
    v.upscale = upscaleChoice.load();
    v.colour = colourBoost.load();
    v.seated = seatedMode.load();
    v.canted = cantedMode.load();
    v.dlaaWindow = DlaaWindow(); v.dlaaArea = DlaaArea();
    v.dlssPreset = dlssPreset.load();
    v.dlssJitter = dlssJitter.load();
    v.leftHanded = leftHanded.load(); v.swapSticks = swapSticks.load();
    v.profile = profileCurrent.load();
    return v;
}
std::filesystem::path UserFile() { std::lock_guard<std::mutex> guard(fileLock); return userFile; }

bool SaveUser(std::string* error)
{
    const std::string text = Serialize(Choices());
    std::lock_guard<std::mutex> guard(fileLock);
    if (userFile.empty()) { if (error) *error = "no settings path"; return false; }
    std::error_code ec;
    std::filesystem::create_directories(userFile.parent_path(), ec);
    std::filesystem::path temp = userFile;
    temp += L".tmp";
    FILE* file{};
    if (_wfopen_s(&file, temp.c_str(), L"wb") || !file) { if (error) *error = "cannot write " + temp.string(); return false; }
    const bool written = fwrite(text.data(), 1, text.size(), file) == text.size();
    const bool closed = fclose(file) == 0;
    if (!written || !closed || !MoveFileExW(temp.c_str(), userFile.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        if (error) *error = "cannot replace " + userFile.string();
        return false;
    }
    return true;
}

bool ResetToDefaults(std::string* error)
{
    std::lock_guard<std::mutex> guard(fileLock);
    Apply(defaults);
    if (userFile.empty()) return true;
    if (!DeleteFileW(userFile.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND) {
        if (error) *error = "cannot remove " + userFile.string();
        return false;
    }
    return true;
}

void SetForTest(const Values& d, const std::filesystem::path& file)
{
    std::lock_guard<std::mutex> guard(fileLock);
    defaults = d;
    userFile = file;
    Apply(d);
}
}
