// See xr_input.h.
#include <iterator>
#include "vr_settings.h"
#include "xr_screen.h"
#include "xr_input.h"
#ifdef RAPTURE_OPENXR
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>
#include "hand_roles.h"
#include "haptics_policy.h"
#include "movie_watch.h"
#include "pad_input.h"
#include "psvr2_triggers.h"
#include "vr_camera.h"
#include "xr_icon.h"

namespace xrinput {
namespace {
std::filesystem::path logPath;
XrInstance instance{XR_NULL_HANDLE};
XrSession session{XR_NULL_HANDLE};
XrActionSet set{XR_NULL_HANDLE};
XrAction aMove{}, aTurn{}, aUse{}, aBack{}, aTilt{}, aFaster{}, aMenu{}, aX{}, aAim{}, aStickL{}, aStickR{};
// D034 left-handed mode: a second action set with the same roles on the mirrored inputs, synced only while the mode is on.
// The first set and its bindings stay as they were (also a player's own SteamVR bindings of it).
XrActionSet leftSet{XR_NULL_HANDLE};
XrAction aLeftUse{}, aLeftBack{}, aLeftTilt{}, aLeftMenu{}, aLeftX{}, aLeftAim{};
XrSpace leftAimSpace{XR_NULL_HANDLE};
std::atomic<bool> leftReady{false};
std::atomic<bool> recentreEdge{false};   // E031 L3+R3 pressed together
XrSpace aimSpace{XR_NULL_HANDLE};   // E031 right-hand aim pose (laser; tilt by hand when left-handed)
XrAction aAimL{};                   // E049 left-hand aim pose (tilt by hand)
XrAction aHaptic{};                 // E064 controller vibration (both hands)
bool hapticReady{};
bool memoryTriggerVibration{true};  // E064 INI MemoryTriggerVibration: trigger vibration effect at a memory start
XrSpace aimLSpace{XR_NULL_HANDLE};
bool gazeEnabled{};                 // D027: XR_EXT_eye_gaze_interaction enabled on the instance
XrAction aGaze{};
XrSpace gazeSpace{XR_NULL_HANDLE};
bool gazeSuggested{};
long gazeLocates{}, gazeTracked{};
struct ActionCs { CRITICAL_SECTION cs; ActionCs() { InitializeCriticalSection(&cs); } ~ActionCs() { DeleteCriticalSection(&cs); } } actionCs;
struct ActionLock { ActionLock() { EnterCriticalSection(&actionCs.cs); } ~ActionLock() { LeaveCriticalSection(&actionCs.cs); } };
std::atomic<bool> pointerMode{false}, pointerTrigger{false};
XrPath handLeft{}, handRight{};
bool ready{};
bool holdUse{};
std::atomic<int> sessionState{0};
std::atomic<bool> profileDirty{true};
DWORD lastReport{};
long syncs{}, syncFails{}, activeFrames{}, menuLatches{};
XrResult lastFail{XR_SUCCESS};

PFN_xrStringToPath StringToPath{};
PFN_xrPathToString PathToString{};
PFN_xrCreateActionSet CreateActionSet{};
PFN_xrCreateAction CreateAction{};
PFN_xrSuggestInteractionProfileBindings Suggest{};
PFN_xrAttachSessionActionSets Attach{};
PFN_xrSyncActions SyncActions{};
PFN_xrGetActionStateBoolean GetBool{};
PFN_xrGetActionStateFloat GetFloat{};
PFN_xrGetActionStateVector2f GetVec{};
PFN_xrGetCurrentInteractionProfile GetProfile{};
PFN_xrCreateActionSpace CreateActionSpace{};
PFN_xrLocateSpace LocateSpace{};
PFN_xrGetActionStatePose GetPose{};
PFN_xrApplyHapticFeedback ApplyHaptic{};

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

XrPath P(const char* text) { XrPath p{}; StringToPath(instance, text, &p); return p; }

bool MakeAction(XrAction& action, const char* name, const char* localized, XrActionType type, bool bothHands, XrActionSet owner = XR_NULL_HANDLE)
{
    XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
    strcpy_s(info.actionName, name);
    strcpy_s(info.localizedActionName, localized);
    info.actionType = type;
    const XrPath hands[2] = {handLeft, handRight};
    if (bothHands) { info.countSubactionPaths = 2; info.subactionPaths = hands; }
    const XrResult r = CreateAction(owner ? owner : set, &info, &action);
    if (XR_FAILED(r)) { Log("xr-input: create action %s failed %d\n", name, r); return false; }
    return true;
}

XrAction ActionOf(hands::Act act)
{
    switch (act) {
    case hands::MoveStick: return aMove;
    case hands::TurnStick: return aTurn;
    case hands::Use: return aUse;
    case hands::Back: return aBack;
    case hands::Tilt: return aTilt;
    case hands::Menu: return aMenu;
    case hands::ButtonX: return aX;
    case hands::Aim: return aAim;
    case hands::AimLeft: return aAimL;
    case hands::StickL: return aStickL;
    case hands::StickR: return aStickR;
    case hands::Haptic: return aHaptic;
    case hands::LeftUse: return aLeftUse;
    case hands::LeftBack: return aLeftBack;
    case hands::LeftTilt: return aLeftTilt;
    case hands::LeftMenu: return aLeftMenu;
    case hands::LeftX: return aLeftX;
    case hands::LeftAim: return aLeftAim;
    default: return XR_NULL_HANDLE;
    }
}
bool SuggestList(const char* profile, const std::vector<XrActionSuggestedBinding>& list)
{
    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.interactionProfile = P(profile);
    suggested.suggestedBindings = list.data();
    suggested.countSuggestedBindings = static_cast<uint32_t>(list.size());
    const XrResult r = Suggest(instance, &suggested);
    Log("xr-input: suggested %d bindings for %s result=%d\n", static_cast<int>(list.size()), profile, r);
    return XR_SUCCEEDED(r);
}
// `count` right-handed bindings, plus the left-handed ones while that set is wanted. A profile the runtime refuses with
// both is suggested again with the right-handed ones alone (`leftOk` = false: no left-handed mode this session).
bool SuggestFor(const char* profile, const hands::Bind* bindings, int count, const hands::Bind* left, int leftCount, bool& leftOk)
{
    std::vector<XrActionSuggestedBinding> list;
    for (int i = 0; i < count; ++i) list.push_back({ActionOf(bindings[i].act), P(bindings[i].path)});
    if (leftOk && leftCount > 0) {
        std::vector<XrActionSuggestedBinding> both = list;
        for (int i = 0; i < leftCount; ++i) both.push_back({ActionOf(left[i].act), P(left[i].path)});
        if (SuggestList(profile, both)) return true;
        if (!SuggestList(profile, list)) return false;   // the runtime does not know this profile: says nothing about the left-handed set
        leftOk = false;
        return true;
    }
    return SuggestList(profile, list);
}

void LogProfiles()
{
    for (XrPath hand : {handLeft, handRight}) {
        XrInteractionProfileState state{XR_TYPE_INTERACTION_PROFILE_STATE};
        if (XR_FAILED(GetProfile(session, hand, &state))) continue;
        char text[XR_MAX_PATH_LENGTH]{"(none)"};
        uint32_t length{};
        if (state.interactionProfile != XR_NULL_PATH) PathToString(instance, state.interactionProfile, sizeof text, &length, text);
        Log("xr-input: %s hand profile %s\n", hand == handLeft ? "left" : "right", text);
    }
}

short Axis(float v)
{
    const float a = std::fabs(v) < 0.08f ? 0.f : v;   // small radial-free deadzone against stick drift
    const float c = a > 1.f ? 1.f : a < -1.f ? -1.f : a;
    return static_cast<short>(std::lround(c * 32767.f));
}
}

bool Create(PFN_xrGetInstanceProcAddr get, XrInstance inst, XrSession sess, const std::filesystem::path& log)
{
    logPath = log;
    instance = inst;
    session = sess;
#define LOADFN(var, name) if (XR_FAILED(get(instance, name, reinterpret_cast<PFN_xrVoidFunction*>(&var))) || !var) { Log("xr-input: %s missing\n", name); return false; }
    LOADFN(StringToPath, "xrStringToPath") LOADFN(PathToString, "xrPathToString") LOADFN(CreateActionSet, "xrCreateActionSet")
    LOADFN(CreateAction, "xrCreateAction") LOADFN(Suggest, "xrSuggestInteractionProfileBindings")
    LOADFN(Attach, "xrAttachSessionActionSets") LOADFN(SyncActions, "xrSyncActions") LOADFN(GetBool, "xrGetActionStateBoolean")
    LOADFN(GetFloat, "xrGetActionStateFloat") LOADFN(GetVec, "xrGetActionStateVector2f") LOADFN(GetProfile, "xrGetCurrentInteractionProfile")
    LOADFN(CreateActionSpace, "xrCreateActionSpace") LOADFN(LocateSpace, "xrLocateSpace") LOADFN(GetPose, "xrGetActionStatePose")
#undef LOADFN
    if (XR_FAILED(get(instance, "xrApplyHapticFeedback", reinterpret_cast<PFN_xrVoidFunction*>(&ApplyHaptic)))) ApplyHaptic = nullptr;
    {
        const std::filesystem::path ini = logPath.parent_path() / L"RaptureVR.ini";
        memoryTriggerVibration = GetPrivateProfileIntW(L"RaptureVR", L"MemoryTriggerVibration", 1, ini.c_str()) != 0;
        psvr2::Configure(logPath, ini);
        moviewatch::Start(logPath, ini);
    }
    handLeft = P("/user/hand/left");
    handRight = P("/user/hand/right");
    XrActionSetCreateInfo setInfo{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy_s(setInfo.actionSetName, "rapture_pad");
    strcpy_s(setInfo.localizedActionSetName, "Rapture gamepad");
    if (XR_FAILED(CreateActionSet(instance, &setInfo, &set))) { Log("xr-input: create action set failed\n"); return false; }
    if (!MakeAction(aMove, "move", "Walk", XR_ACTION_TYPE_VECTOR2F_INPUT, false) ||
        !MakeAction(aTurn, "turn", "Turn / tilt", XR_ACTION_TYPE_VECTOR2F_INPUT, false) ||
        !MakeAction(aUse, "use", "Interact", XR_ACTION_TYPE_BOOLEAN_INPUT, false) ||
        !MakeAction(aBack, "back", "Back", XR_ACTION_TYPE_BOOLEAN_INPUT, false) ||
        !MakeAction(aTilt, "tilt", "Tilt enable", XR_ACTION_TYPE_FLOAT_INPUT, false) ||
        !MakeAction(aFaster, "faster", "Walk faster", XR_ACTION_TYPE_FLOAT_INPUT, false) ||
        !MakeAction(aMenu, "menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, false) ||
        !MakeAction(aX, "button_x", "Button X", XR_ACTION_TYPE_BOOLEAN_INPUT, false) ||
        !MakeAction(aAim, "aim", "Menu laser (right hand aim)", XR_ACTION_TYPE_POSE_INPUT, false) ||
        !MakeAction(aAimL, "aim_left", "Tilt by hand (left hand aim)", XR_ACTION_TYPE_POSE_INPUT, false) ||
        !MakeAction(aStickL, "stick_left_click", "Recentre (L3, with R3)", XR_ACTION_TYPE_BOOLEAN_INPUT, false) ||
        !MakeAction(aStickR, "stick_right_click", "Recentre (R3, with L3)", XR_ACTION_TYPE_BOOLEAN_INPUT, false)) return false;
    // E064: vibration output on both hands (memory-scene pulse). A failure only loses the pulse.
    hapticReady = ApplyHaptic && MakeAction(aHaptic, "haptic", "Vibration", XR_ACTION_TYPE_VIBRATION_OUTPUT, true);
    // D034: the left-handed set. A failure only loses the left-handed mode.
    bool leftOk = false;
    {
        XrActionSetCreateInfo leftInfo{XR_TYPE_ACTION_SET_CREATE_INFO};
        strcpy_s(leftInfo.actionSetName, "rapture_pad_left");
        strcpy_s(leftInfo.localizedActionSetName, "Rapture gamepad (left-handed)");
        if (XR_FAILED(CreateActionSet(instance, &leftInfo, &leftSet))) { Log("xr-input: create left-handed action set failed\n"); leftSet = XR_NULL_HANDLE; }
        else leftOk = MakeAction(aLeftUse, "left_use", "Interact", XR_ACTION_TYPE_BOOLEAN_INPUT, false, leftSet) &&
                      MakeAction(aLeftBack, "left_back", "Back", XR_ACTION_TYPE_BOOLEAN_INPUT, false, leftSet) &&
                      MakeAction(aLeftTilt, "left_tilt", "Tilt enable", XR_ACTION_TYPE_FLOAT_INPUT, false, leftSet) &&
                      MakeAction(aLeftMenu, "left_menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, false, leftSet) &&
                      MakeAction(aLeftX, "left_button_x", "Button X", XR_ACTION_TYPE_BOOLEAN_INPUT, false, leftSet) &&
                      MakeAction(aLeftAim, "left_aim", "Menu laser (left hand aim)", XR_ACTION_TYPE_POSE_INPUT, false, leftSet);
    }
    if (gazeEnabled) {
        // D027: eye gaze pose (XR_EXT_eye_gaze_interaction). A failure only loses eye-tracked foveation.
        if (MakeAction(aGaze, "eye_gaze", "Eye gaze (foveation)", XR_ACTION_TYPE_POSE_INPUT, false)) {
            gazeSuggested = SuggestList("/interaction_profiles/ext/eye_gaze_interaction", {{aGaze, P("/user/eyes_ext/input/gaze_ext/pose")}});
        }
    }
    // E048: counts from the arrays (E047 removed one binding from each and the fixed 13/12 read past the end: crash at start).
    // E064: the two haptic bindings are the last entries of each list; left out when the vibration action does not exist.
    const int noHaptic = hapticReady ? 0 : 2;
    const auto suggest = [&](const char* profile, const auto& right, const auto& left) {
        return SuggestFor(profile, right, static_cast<int>(std::size(right)) - noHaptic, left, static_cast<int>(std::size(left)), leftOk);
    };
    const bool any = suggest(hands::kTouchProfile, hands::kTouch, hands::kTouchLeft) |
                     suggest(hands::kIndexProfile, hands::kIndex, hands::kIndexLeft) |
                     suggest(hands::kSimpleProfile, hands::kSimple, hands::kSimpleLeft);
    if (!any) return false;
    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    const XrActionSet sets[2] = {set, leftSet};
    attach.countActionSets = leftOk ? 2 : 1;
    attach.actionSets = sets;
    const XrResult r = Attach(session, &attach);
    if (XR_FAILED(r)) { Log("xr-input: attach failed %d\n", r); return false; }
    XrActionSpaceCreateInfo spaceInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    spaceInfo.action = aAim;
    spaceInfo.poseInActionSpace.orientation.w = 1;
    if (XR_FAILED(CreateActionSpace(session, &spaceInfo, &aimSpace))) { Log("xr-input: aim space failed; no laser\n"); aimSpace = XR_NULL_HANDLE; }
    spaceInfo.action = aAimL;
    if (XR_FAILED(CreateActionSpace(session, &spaceInfo, &aimLSpace))) { Log("xr-input: left aim space failed; no tilt by hand\n"); aimLSpace = XR_NULL_HANDLE; }
    if (leftOk) {
        spaceInfo.action = aLeftAim;
        if (XR_FAILED(CreateActionSpace(session, &spaceInfo, &leftAimSpace))) { leftAimSpace = XR_NULL_HANDLE; leftOk = false; }
    }
    leftReady.store(leftOk);
    Log("xr-input: left-handed mode %s (VrLeftHanded=%d VrSwapSticks=%d)\n", leftOk ? "available" : "not available, right-handed only",
        vrsettings::LeftHanded(), vrsettings::SwapSticks());
    if (gazeSuggested) {
        XrActionSpaceCreateInfo gazeInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        gazeInfo.action = aGaze;
        gazeInfo.poseInActionSpace.orientation.w = 1;
        if (XR_FAILED(CreateActionSpace(session, &gazeInfo, &gazeSpace))) { Log("xr-input: gaze space failed; no eye tracking\n"); gazeSpace = XR_NULL_HANDLE; }
        else Log("xr-input: eye gaze action ready (XR_EXT_eye_gaze_interaction)\n");
    }
    ready = true;
    psvr2::Start();   // E064: adaptive triggers (own thread; nothing happens without the user's PSVR2 Toolkit)
    Log("xr-input: vibration action %s\n", hapticReady ? "ready (memory-scene pulse)" : "not available");
    pad::EnableExternal();
    Log("xr-input: action set attached; Sense/Touch-style controllers drive pad slot 0 (XrPad)\n");
    return true;
}

void OnSessionState(XrSessionState state)
{
    sessionState.store(static_cast<int>(state));
    if (state != XR_SESSION_STATE_FOCUSED) pad::SetExternal(false, {});
}
void OnProfileChanged() { profileDirty.store(true); }

hands::Roles CurrentRoles() { return hands::RolesFor(leftReady.load() && vrsettings::LeftHanded() != 0, vrsettings::SwapSticks() != 0); }

namespace {
bool LocateAim(XrAction action, XrSpace space, XrSpaceLocationFlags need, XrSpace base, XrTime time, XrPosef& pose)
{
    if (!ready || !space || sessionState.load() != XR_SESSION_STATE_FOCUSED) return false;
    ActionLock lk;
    XrActionStatePose state{XR_TYPE_ACTION_STATE_POSE};
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = action;
    if (XR_FAILED(GetPose(session, &info, &state)) || !state.isActive) return false;
    XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
    if (XR_FAILED(LocateSpace(space, base, time, &location))) return false;
    if ((location.locationFlags & need) != need) return false;
    pose = location.pose;
    return true;
}
}
bool LocateOffAim(XrSpace base, XrTime time, XrPosef& pose)
{
    const bool left = CurrentRoles().leftHanded();
    return LocateAim(left ? aAim : aAimL, left ? aimSpace : aimLSpace, XR_SPACE_LOCATION_ORIENTATION_VALID_BIT, base, time, pose);
}
bool LocateMainAim(XrSpace base, XrTime time, XrPosef& pose)
{
    const bool left = CurrentRoles().leftHanded();
    return LocateAim(left ? aLeftAim : aAim, left ? leftAimSpace : aimSpace,
                     XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT, base, time, pose);
}
void EnableGaze(bool on) { gazeEnabled = on; }
bool LocateGaze(XrSpace base, XrTime time, float direction[3])
{
    if (!ready || !gazeSpace || sessionState.load() != XR_SESSION_STATE_FOCUSED) return false;
    ActionLock lk;
    ++gazeLocates;
    XrActionStatePose state{XR_TYPE_ACTION_STATE_POSE};
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = aGaze;
    if (XR_FAILED(GetPose(session, &info, &state)) || !state.isActive) return false;
    XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
    if (XR_FAILED(LocateSpace(gazeSpace, base, time, &location))) return false;
    if (!(location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) ||
        !(location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT)) return false;
    // Forward (-Z) rotated by the gaze orientation.
    const XrQuaternionf q = location.pose.orientation;
    direction[0] = -2.f * (q.x * q.z + q.w * q.y);
    direction[1] = -2.f * (q.y * q.z - q.w * q.x);
    direction[2] = -(1.f - 2.f * (q.x * q.x + q.y * q.y));
    ++gazeTracked;
    return true;
}
void SetPointerMode(bool on) { pointerMode.store(on); }
bool TakeRecentre() { return recentreEdge.exchange(false); }
void RequestRecentre() { recentreEdge.store(true); }
bool PointerTrigger() { return pointerMode.load() && pointerTrigger.load(); }

namespace {
// E064: controller feedback for this frame (render thread). Adaptive trigger wish -> psvr2 worker; memory-scene start ->
// one soft OpenXR pulse per hand (+ optional trigger vibration). Every change is logged once.
void Pulse(XrPath hand, const haptics::Pulse& p, XrResult& r)
{
    XrHapticActionInfo info{XR_TYPE_HAPTIC_ACTION_INFO};
    info.action = aHaptic;
    info.subactionPath = hand;
    XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION};
    v.amplitude = p.amplitude;
    v.duration = static_cast<XrDuration>(p.durationMs) * 1000000;
    v.frequency = XR_FREQUENCY_UNSPECIFIED;
    r = ApplyHaptic(session, &info, reinterpret_cast<const XrHapticBaseHeader*>(&v));
}
void Feedback(bool focused, bool pointer, const hands::Roles& roles)
{
    haptics::State hs;
    hs.triggersOn = vrsettings::AdaptiveTriggers() != 0;
    hs.strength = vrsettings::HapticsStrength();
    hs.focused = focused;
    hs.gameplay = xrdiag::FrameClass() == 0;
    hs.cutscene = vrcam::CutsceneActive();
    hs.pointer = pointer;
    hs.prompt = xricon::PromptShown() && xricon::PromptKind() == 1;
    const haptics::TriggerCommand interact = haptics::InteractTrigger(hs);
    const char* reason = interact.mode ? "prompt" : haptics::OffReason(hs);
    static const char* lastReason{};
    if (reason != lastReason) {
        lastReason = reason;
        Log("haptics: interact trigger %s (%s) strength=%d triggers=%d tick=%llu\n", interact.mode ? "feedback" : "off", reason, hs.strength, hs.triggersOn ? 1 : 0, GetTickCount64());
    }
    psvr2::Want(roles.main, interact, reason);
    psvr2::Want(roles.off, haptics::TriggerOff(), roles.leftHanded() ? "R2 not used" : "L2 not used");
    // Memory scene start.
    static haptics::MemoryEdge edge;
    const bool allowed = focused && hs.strength > 0 && hs.gameplay && !hs.cutscene;
    const unsigned long long serial = moviewatch::MemoryStarts();
    static unsigned long long seenSerial{};
    if (serial == seenSerial) return;
    seenSerial = serial;
    if (!edge.Take(serial, GetTickCount64(), allowed)) {
        Log("haptics: memory scene '%s' start #%llu not pulsed (%s)\n", moviewatch::LastMemory().c_str(), serial,
            !allowed ? (hs.strength <= 0 ? "haptics off" : !focused ? "not focused" : "not gameplay") : "within 8 s of the last pulse");
        return;
    }
    const haptics::Pulse p = haptics::MemoryPulse(hs.strength);
    XrResult rl = XR_ERROR_RUNTIME_FAILURE, rr = XR_ERROR_RUNTIME_FAILURE;
    if (hapticReady && p.active()) { Pulse(handLeft, p, rl); Pulse(handRight, p, rr); }
    const bool trig = memoryTriggerVibration && hs.triggersOn;
    if (trig) psvr2::Burst(haptics::MemoryTrigger(hs.strength), haptics::kMemoryTriggerMs);
    Log("haptics: memory scene '%s' start #%llu -> pulse amp %.2f %d ms (left %d, right %d)%s tick=%llu\n", moviewatch::LastMemory().c_str(), serial,
        p.amplitude, p.durationMs, rl, rr, trig ? ", trigger vibration" : "", GetTickCount64());
}
}

// E078 lab tool (INI LabAutopilot=x,y;x,y;... in game-world metres; off when empty): walks the listed waypoints with the
// pad the game sees - left stick forward, right stick turn towards the waypoint, sprint held - from the eye position and
// forward axis vr_camera matched for the last frame. For simulator runs only (a timed stick script ends somewhere else at
// every frame rate). Extras: LabAutopilotUse=1 presses A for 0.3 s at the end; LabAutopilotFace=x,y turns to that point there.
struct LabPilot {
    bool read{}, on{}, done{}, face{};
    float wp[48][2]{}, faceXY[2]{};
    int count{}, at{}, use{}, pause{}, useAt{};
    ULONGLONG useFrom{};
    ULONGLONG lastLog{}, doneAt{};
} pilot;
void LabPilotStep(pad::External& out)
{
    if (!pilot.read) {
        pilot.read = true;
        const auto ini = logPath.parent_path() / L"RaptureVR.ini";
        char text[2048]{};
        GetPrivateProfileStringA("RaptureVR", "LabAutopilot", "", text, sizeof text, ini.string().c_str());
        for (const char* p = text; *p && pilot.count < 48;) {
            float x{}, y{}; int n{};
            if (sscanf_s(p, " %f , %f%n", &x, &y, &n) != 2) break;
            pilot.wp[pilot.count][0] = x; pilot.wp[pilot.count][1] = y; ++pilot.count;
            p += n; while (*p == ';' || *p == ' ') ++p;
        }
        char face[64]{};
        GetPrivateProfileStringA("RaptureVR", "LabAutopilotFace", "", face, sizeof face, ini.string().c_str());
        pilot.face = sscanf_s(face, " %f , %f", &pilot.faceXY[0], &pilot.faceXY[1]) == 2;
        pilot.use = GetPrivateProfileIntA("RaptureVR", "LabAutopilotUse", 0, ini.string().c_str());
        pilot.useAt = GetPrivateProfileIntA("RaptureVR", "LabAutopilotUseAt", 0, ini.string().c_str());   // A for 0.3 s at this waypoint (1-based), then 2.5 s rest
        pilot.pause = GetPrivateProfileIntA("RaptureVR", "LabAutopilotPause", 0, ini.string().c_str());
        pilot.on = pilot.count > 0;
        if (pilot.on) Log("lab-pilot: %d waypoint(s), first %.1f,%.1f (E078 lab tool)\n", pilot.count, pilot.wp[0][0], pilot.wp[0][1]);
    }
    if (!pilot.on) return;
    // LabAutopilotPause=1: LabAutopilotPause=N: pause menu in N s after the route ended and out 7 s later (START held 0.25 s each); before the
    // view check, because menu frames have no matched eye views.
    if (pilot.done && pilot.pause) {
        const ULONGLONG since = GetTickCount64() - pilot.doneAt;
        const ULONGLONG t0 = 1000ull * pilot.pause;   // LabAutopilotPause = seconds after the route ended
        if ((since > t0 && since < t0 + 250) || (since > t0 + 7000 && since < t0 + 7250)) out.buttons |= 0x0010;
    }
    float rot[2][9]; bool ok[2]; float pos[2][3];
    if (vrcam::CutsceneActive() || !vrcam::RenderedWorldRotation(rot, ok, pos)) return;
    const ULONGLONG now = GetTickCount64();
    const float fx = -rot[0][6], fy = -rot[0][7];   // eye forward in the game world (x east, y north)
    const float tx = pilot.done ? pilot.faceXY[0] : pilot.wp[pilot.at][0], ty = pilot.done ? pilot.faceXY[1] : pilot.wp[pilot.at][1];
    const float dx = tx - pos[0][0], dy = ty - pos[0][1];
    const float dist = std::sqrt(dx * dx + dy * dy);
    const float err = std::atan2(fx * dy - fy * dx, fx * dx + fy * dy);   // + = target to the left
    auto axis = [](float v) { v = v < -1 ? -1 : v > 1 ? 1 : v; return static_cast<short>(std::lround(v * 32767)); };
    if (now - pilot.lastLog >= 2000) {
        pilot.lastLog = now;
        Log("lab-pilot: pos %.1f,%.1f,%.1f wp %d/%d dist %.1f err %.0f deg%s tick=%llu\n", pos[0][0], pos[0][1], pos[0][2], pilot.at + 1, pilot.count, dist,
            err * 57.29578f, pilot.done ? " (done)" : "", now);
    }
    if (pilot.done) {
        out.lx = out.ly = 0; out.rx = 0;
        if (pilot.face && std::fabs(err) > 0.03f) { const float t = -err * 1.2f; out.rx = axis(t > 0 ? (std::max)(t, 0.35f) : (std::min)(t, -0.35f)); }
        if (pilot.use && now - pilot.doneAt > 3000 && now - pilot.doneAt < 3300) out.buttons |= 0x1000;
        return;
    }
    if (pilot.useFrom && now - pilot.useFrom < 2500) {
        out.lx = out.ly = out.rx = 0;
        if (now - pilot.useFrom < 300) out.buttons |= 0x1000;
        return;
    }
    if (dist < 0.8f) {
        if (pilot.at + 1 == pilot.useAt) pilot.useFrom = now;
        Log("lab-pilot: waypoint %d reached at %.1f,%.1f tick=%llu\n", pilot.at + 1, pos[0][0], pos[0][1], now);
        if (++pilot.at >= pilot.count) { pilot.done = true; pilot.doneAt = now; out.lx = out.ly = out.rx = 0; }
        return;
    }
    // stuck (no progress for 4 s): give up on this waypoint and take the next one
    static float stuckX{}, stuckY{}; static ULONGLONG stuckSince{};
    if (std::fabs(pos[0][0] - stuckX) > 0.5f || std::fabs(pos[0][1] - stuckY) > 0.5f || !stuckSince) { stuckX = pos[0][0]; stuckY = pos[0][1]; stuckSince = now; }
    else if (now - stuckSince > 4000) {
        Log("lab-pilot: stuck at %.1f,%.1f on the way to waypoint %d; skipping it tick=%llu\n", pos[0][0], pos[0][1], pilot.at + 1, now);
        stuckSince = 0;
        if (++pilot.at >= pilot.count) { pilot.done = true; pilot.doneAt = now; }
        return;
    }
    const float turn = -err * 1.5f;
    out.rx = std::fabs(err) < 0.03f ? 0 : axis(turn > 0 ? (std::max)(turn, 0.15f) : (std::min)(turn, -0.15f));
    out.lx = 0;
    out.ly = std::fabs(err) < 0.5f ? axis(dist < 3.f ? 0.6f : 1.f) : 0;
    out.rt = dist > 6.f && std::fabs(err) < 0.3f ? 255 : 0;
}

void Sync()
{
    if (!ready) return;
    const DWORD now = GetTickCount();
    if (!lastReport) lastReport = now;
    pad::External out{};
    bool active = false;
    const hands::Roles roles = CurrentRoles();   // one choice for the whole frame
    const bool leftHanded = roles.leftHanded();
    if (sessionState.load() == XR_SESSION_STATE_FOCUSED) {
        ActionLock lk;
        if (profileDirty.exchange(false)) LogProfiles();
        const XrActiveActionSet activeSets[2] = {{set, XR_NULL_PATH}, {leftSet, XR_NULL_PATH}};
        XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
        sync.countActiveActionSets = leftHanded ? 2 : 1;
        sync.activeActionSets = activeSets;
        const XrResult r = SyncActions(session, &sync);
        if (XR_FAILED(r)) { ++syncFails; lastFail = r; }
        else {
            ++syncs;
            XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
            auto vec = [&](XrAction a, short& x, short& y) {
                info.action = a; XrActionStateVector2f s{XR_TYPE_ACTION_STATE_VECTOR2F};
                if (XR_SUCCEEDED(GetVec(session, &info, &s)) && s.isActive) { x = Axis(s.currentState.x); y = Axis(s.currentState.y); active = true; }
            };
            auto flt = [&](XrAction a) -> float {
                info.action = a; XrActionStateFloat s{XR_TYPE_ACTION_STATE_FLOAT};
                if (XR_SUCCEEDED(GetFloat(session, &info, &s)) && s.isActive) { active = true; return s.currentState; }
                return 0.f;
            };
            auto btn = [&](XrAction a) -> bool {
                info.action = a; XrActionStateBoolean s{XR_TYPE_ACTION_STATE_BOOLEAN};
                if (XR_SUCCEEDED(GetBool(session, &info, &s)) && s.isActive) { active = true; return s.currentState != 0; }
                return false;
            };
            // D034: the inputs by role (hand_roles.h). Changing the roles clears every latch below and withholds all
            // input until it is at rest once.
            static hands::SwitchGuard guard;
            static bool ltWas{}, sprint{}, l3Was{}, chord{}, tiltRef{}, pointerWas{}, bothWas{}, menuWas{}, holdSticks{};
            static ULONGLONG restSince{};
            if (guard.Changed(roles)) {
                sprint = l3Was = chord = tiltRef = pointerWas = bothWas = menuWas = holdSticks = holdUse = false;
                restSince = 0;
                Log("xr-input: controller roles changed: %s-handed, walk on the %s stick; input held until released tick=%llu\n",
                    leftHanded ? "left" : "right", roles.swapSticks() ? "right" : "left", GetTickCount64());
            }
            hands::Input in;
            vec(aMove, in.stick[hands::Left].x, in.stick[hands::Left].y);
            vec(aTurn, in.stick[hands::Right].x, in.stick[hands::Right].y);
            in.stick[hands::Left].click = btn(aStickL);
            in.stick[hands::Right].click = btn(aStickR);
            // E049: dead zone on L2 (play3: after the tilt tutorial the right stick no longer turned until snap was used;
            // a resting trigger that never reads exactly 0 keeps the game's tilt mode on). Below 0.12 = released.
            const float tilt = flt(leftHanded ? aLeftTilt : aTilt);
            in.tilt = tilt < 0.12f ? 0.f : tilt > 0.9f ? 1.f : (tilt - 0.12f) / 0.78f;
            in.use = btn(leftHanded ? aLeftUse : aUse);
            in.back = btn(leftHanded ? aLeftBack : aBack);
            in.x = btn(leftHanded ? aLeftX : aX);
            in.menu = btn(leftHanded ? aLeftMenu : aMenu);
            hands::Pad ctl = hands::Map(roles, in);
            guard.Filter(ctl);
            // The game's own layout never changes: left stick walks, right stick turns.
            out.lx = ctl.walk.x; out.ly = ctl.walk.y; out.rx = ctl.turn.x; out.ry = ctl.turn.y;
            out.lt = static_cast<unsigned char>(std::lround(ctl.tilt * 255));
            if ((out.lt > 0) != ltWas) { ltWas = out.lt > 0; Log("xr-input: %s %s tick=%llu\n", leftHanded ? "R2" : "L2", ltWas ? "down" : "up", GetTickCount64()); }
            // E049 sprint: L3 (the walk stick's click) toggles the game's walk-faster (R2) on; it turns off after 1 s with
            // the walk stick at rest. Not when it is part of the L3+R3 recentre chord.
            const bool l3 = ctl.walk.click, r3 = ctl.turn.click;
            if (l3 && r3) chord = true;
            if (!l3 && l3Was) { if (!chord) { sprint = !sprint; Log("xr-input: sprint %s (%s)\n", sprint ? "on" : "off", roles.swapSticks() ? "R3" : "L3"); } chord = false; }
            l3Was = l3;
            const bool moving = out.lx < -6000 || out.lx > 6000 || out.ly < -6000 || out.ly > 6000;
            const ULONGLONG nowMs = GetTickCount64();
            if (moving) restSince = 0; else if (!restSince) restSince = nowMs;
            if (sprint && restSince && nowMs - restSince > 1000) { sprint = false; Log("xr-input: sprint off (stopped)\n"); }
            out.rt = sprint ? 255 : 0;
            // E049 tilt by hand: with VrTiltMode 1, while L2 is held the off hand's (left) controller tilt relative to the
            // moment L2 went down drives the right stick (30 deg = full). The game's tilt still needs L2 held.
            static XrQuaternionf ref{};
            if (vrsettings::TiltMode() == 1 && out.lt > 0 && (leftHanded ? aimSpace : aimLSpace)) {
                XrSpace local{}; XrTime time{};
                XrPosef pose{};
                if (xrdiag::AheadTime(0, &local, &time) && LocateOffAim(local, time, pose)) {
                    if (!tiltRef) { ref = pose.orientation; tiltRef = true; }
                    // relative rotation q = inverse(ref) * now, then pitch (about X) and roll (about Z) in the controller frame
                    const XrQuaternionf a2{-ref.x, -ref.y, -ref.z, ref.w}, b2 = pose.orientation;
                    const float w = a2.w * b2.w - a2.x * b2.x - a2.y * b2.y - a2.z * b2.z;
                    const float x = a2.w * b2.x + a2.x * b2.w + a2.y * b2.z - a2.z * b2.y;
                    const float y = a2.w * b2.y - a2.x * b2.z + a2.y * b2.w + a2.z * b2.x;
                    const float z = a2.w * b2.z + a2.x * b2.y - a2.y * b2.x + a2.z * b2.w;
                    const float pitch = std::atan2(2.f * (w * x + y * z), 1.f - 2.f * (x * x + y * y));
                    const float roll = std::atan2(2.f * (w * z + x * y), 1.f - 2.f * (y * y + z * z));
                    auto axis = [](float rad) { float v = rad / (30.f / 57.29578f); v = v < -1 ? -1 : v > 1 ? 1 : v; return static_cast<short>(std::lround(v * 32767)); };
                    // E056 (user, L4): hand roll went to right-stick X = the game turns the character/camera (yaw).
                    // Only the hand's pitch drives the tilt axis (Y); X keeps the real right stick, so turning stays on it.
                    (void)roll;
                    out.ry = axis(pitch);
                }
            } else tiltRef = false;
            const bool use = ctl.use;
            pointerTrigger.store(use);
            // E031: while the laser points at the menu the trigger clicks there and never reaches the game as A
            // (A is also interact); after the laser lets go, A stays withheld until the trigger is released.
            const bool pointer = pointerMode.load();
            if (pointerWas && !pointer && use) holdUse = true;
            pointerWas = pointer;
            if (use && !pointer) out.buttons |= 0x1000;    // XINPUT_GAMEPAD_A
            LabPilotStep(out);   // E078 lab tool: off unless LabAutopilot is set
            if (ctl.back) out.buttons |= 0x2000;   // B
            if (ctl.x) out.buttons |= 0x4000;      // X
            // E031: L3+R3 together (rising edge of "both held") recentres the view and the cinema screen.
            const bool both = l3 && r3;
            if (both && !bothWas) { recentreEdge.store(true); Log("xr-input: recentre (L3+R3) tick=%llu\n", GetTickCount64()); }
            bothWas = both;
            const bool menu = ctl.menu;
            if (menu) out.buttons |= 0x0010;         // START
            // e30-hmd1: the game quit 2 s after the pause menu opened — a stick held while pausing moves the
            // menu selection (ui_up/down repeat every 0.15 s) and the trigger (A = ui_click) confirms it.
            // After a pause press, sticks and the trigger reach the game only once each is back at rest.
            if (menu && !menuWas) { holdSticks = true; holdUse = true; ++menuLatches; }
            menuWas = menu;
            const auto rest = [](short v) { return v > -6000 && v < 6000; };
            if (holdSticks) {
                if (rest(out.lx) && rest(out.ly) && rest(out.rx) && rest(out.ry)) holdSticks = false;
                else { out.lx = out.ly = out.rx = out.ry = 0; }
            }
            if (holdUse) {
                if (!(out.buttons & 0x1000)) holdUse = false;
                else out.buttons &= ~0x1000;
            }
            if (active) ++activeFrames;
        }
    }
    pad::SetExternal(active, out);
    Feedback(sessionState.load() == XR_SESSION_STATE_FOCUSED, pointerMode.load(), roles);
    if (now - lastReport >= 10000) {
        Log("xr-input: state=%d syncs=%ld fails=%ld (last %d) activeFrames=%ld pauseLatches=%ld\n", sessionState.load(), syncs, syncFails, lastFail, activeFrames, menuLatches);
        if (gazeSpace) { Log("xr-input: gaze locates=%ld tracked=%ld\n", gazeLocates, gazeTracked); gazeLocates = gazeTracked = 0; }
        syncs = syncFails = activeFrames = menuLatches = 0;
        lastReport = now;
    }
}
}
#endif
