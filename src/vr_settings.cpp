// See vr_settings.h.
#include "vr_settings.h"
#include <Windows.h>
#include <atomic>

namespace vrsettings {
namespace {
std::atomic<int> aimMode{AimGame};
int Clamp(int v) { return v < AimGame ? AimGame : v > AimController ? AimController : v; }
std::atomic<int> foveationMode{FoveaOff};
std::atomic<bool> foveationAvailable{false};
std::atomic<int> walkSpeed{100};
std::atomic<int> snapTurn{0};
}
int ClampWalkSpeed(int percent)
{
    const int v = percent < WalkSpeedMin ? WalkSpeedMin : percent > WalkSpeedMax ? WalkSpeedMax : percent;
    return (v + WalkSpeedStep / 2) / WalkSpeedStep * WalkSpeedStep;
}
int ClampSnapTurn(int degrees) { return degrees == 30 || degrees == 45 || degrees == 60 ? degrees : 0; }
void Load(const std::filesystem::path& ini)
{
    aimMode.store(Clamp(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrAimMode", 0, ini.c_str()))));
    foveationMode.store(Clamp(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"FoveatedRendering", 0, ini.c_str()))));
    walkSpeed.store(ClampWalkSpeed(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrWalkSpeed", 100, ini.c_str()))));
    snapTurn.store(ClampSnapTurn(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrSnapTurnDeg", 0, ini.c_str()))));
}
int AimMode() { return aimMode.load(); }
void SetAimMode(int mode) { aimMode.store(Clamp(mode)); }
int FoveationMode() { return foveationMode.load(); }
void SetFoveationMode(int mode) { foveationMode.store(Clamp(mode)); }
bool FoveationAvailable() { return foveationAvailable.load(); }
void SetFoveationAvailable(bool available) { foveationAvailable.store(available); }
int WalkSpeedPercent() { return walkSpeed.load(); }
void SetWalkSpeedPercent(int percent) { walkSpeed.store(ClampWalkSpeed(percent)); }
int SnapTurnDeg() { return snapTurn.load(); }
void SetSnapTurnDeg(int degrees) { snapTurn.store(ClampSnapTurn(degrees)); }
}
