// See xr_input.h.
#include <iterator>
#include "xr_input.h"
#ifdef RAPTURE_OPENXR
#include <Windows.h>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include "pad_input.h"

namespace xrinput {
namespace {
std::filesystem::path logPath;
XrInstance instance{XR_NULL_HANDLE};
XrSession session{XR_NULL_HANDLE};
XrActionSet set{XR_NULL_HANDLE};
XrAction aMove{}, aTurn{}, aUse{}, aBack{}, aTilt{}, aFaster{}, aMenu{}, aX{}, aAim{}, aStickL{}, aStickR{};
std::atomic<bool> recentreEdge{false};   // E031 L3+R3 pressed together
XrSpace aimSpace{XR_NULL_HANDLE};   // E031 right-hand aim pose (laser)
bool gazeEnabled{};                 // D027: XR_EXT_eye_gaze_interaction enabled on the instance
XrAction aGaze{};
XrSpace gazeSpace{XR_NULL_HANDLE};
bool gazeSuggested{};
long gazeLocates{}, gazeTracked{};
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

bool MakeAction(XrAction& action, const char* name, const char* localized, XrActionType type, bool bothHands)
{
    XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
    strcpy_s(info.actionName, name);
    strcpy_s(info.localizedActionName, localized);
    info.actionType = type;
    const XrPath hands[2] = {handLeft, handRight};
    if (bothHands) { info.countSubactionPaths = 2; info.subactionPaths = hands; }
    const XrResult r = CreateAction(set, &info, &action);
    if (XR_FAILED(r)) { Log("xr-input: create action %s failed %d\n", name, r); return false; }
    return true;
}

struct Binding { XrAction* action; const char* path; };
bool SuggestFor(const char* profile, const Binding* bindings, int count)
{
    XrActionSuggestedBinding list[24]{};
    for (int i = 0; i < count; ++i) list[i] = {*bindings[i].action, P(bindings[i].path)};
    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.interactionProfile = P(profile);
    suggested.suggestedBindings = list;
    suggested.countSuggestedBindings = static_cast<uint32_t>(count);
    const XrResult r = Suggest(instance, &suggested);
    Log("xr-input: suggested %d bindings for %s result=%d\n", count, profile, r);
    return XR_SUCCEEDED(r);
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
        !MakeAction(aStickL, "stick_left_click", "Recentre (L3, with R3)", XR_ACTION_TYPE_BOOLEAN_INPUT, false) ||
        !MakeAction(aStickR, "stick_right_click", "Recentre (R3, with L3)", XR_ACTION_TYPE_BOOLEAN_INPUT, false)) return false;
    const Binding touch[] = {
        {&aMove, "/user/hand/left/input/thumbstick"}, {&aTurn, "/user/hand/right/input/thumbstick"},
        {&aUse, "/user/hand/right/input/trigger/value"}, {&aFaster, "/user/hand/right/input/a/click"},
        {&aBack, "/user/hand/right/input/b/click"}, {&aTilt, "/user/hand/left/input/trigger/value"},
        {&aMenu, "/user/hand/left/input/y/click"}, {&aMenu, "/user/hand/left/input/menu/click"},
        {&aX, "/user/hand/left/input/x/click"}, {&aAim, "/user/hand/right/input/aim/pose"},
        // E047 (user, play2): the left trigger is L2 only (tilt / resonance with the right stick); interacting through
        // it as well (e31-hmd1) sent A together with L2. Interact = right trigger.
        {&aStickL, "/user/hand/left/input/thumbstick/click"}, {&aStickR, "/user/hand/right/input/thumbstick/click"}};
    const Binding index[] = {
        {&aMove, "/user/hand/left/input/thumbstick"}, {&aTurn, "/user/hand/right/input/thumbstick"},
        {&aUse, "/user/hand/right/input/trigger/value"}, {&aFaster, "/user/hand/right/input/a/click"},
        {&aBack, "/user/hand/right/input/b/click"}, {&aTilt, "/user/hand/left/input/trigger/value"},
        {&aMenu, "/user/hand/left/input/b/click"},
        {&aX, "/user/hand/left/input/a/click"}, {&aAim, "/user/hand/right/input/aim/pose"},
        {&aStickL, "/user/hand/left/input/thumbstick/click"}, {&aStickR, "/user/hand/right/input/thumbstick/click"}};
    const Binding simple[] = {{&aUse, "/user/hand/right/input/select/click"}, {&aMenu, "/user/hand/left/input/menu/click"},
                              {&aAim, "/user/hand/right/input/aim/pose"}};
    if (gazeEnabled) {
        // D027: eye gaze pose (XR_EXT_eye_gaze_interaction). A failure only loses eye-tracked foveation.
        if (MakeAction(aGaze, "eye_gaze", "Eye gaze (foveation)", XR_ACTION_TYPE_POSE_INPUT, false)) {
            const Binding gaze[] = {{&aGaze, "/user/eyes_ext/input/gaze_ext/pose"}};
            gazeSuggested = SuggestFor("/interaction_profiles/ext/eye_gaze_interaction", gaze, static_cast<int>(std::size(gaze)));
        }
    }
    // E048: counts from the arrays (E047 removed one binding from each and the fixed 13/12 read past the end: crash at start).
    const bool any = SuggestFor("/interaction_profiles/oculus/touch_controller", touch, static_cast<int>(std::size(touch))) |
                     SuggestFor("/interaction_profiles/valve/index_controller", index, static_cast<int>(std::size(index))) |
                     SuggestFor("/interaction_profiles/khr/simple_controller", simple, static_cast<int>(std::size(simple)));
    if (!any) return false;
    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &set;
    const XrResult r = Attach(session, &attach);
    if (XR_FAILED(r)) { Log("xr-input: attach failed %d\n", r); return false; }
    XrActionSpaceCreateInfo spaceInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    spaceInfo.action = aAim;
    spaceInfo.poseInActionSpace.orientation.w = 1;
    if (XR_FAILED(CreateActionSpace(session, &spaceInfo, &aimSpace))) { Log("xr-input: aim space failed; no laser\n"); aimSpace = XR_NULL_HANDLE; }
    if (gazeSuggested) {
        XrActionSpaceCreateInfo gazeInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        gazeInfo.action = aGaze;
        gazeInfo.poseInActionSpace.orientation.w = 1;
        if (XR_FAILED(CreateActionSpace(session, &gazeInfo, &gazeSpace))) { Log("xr-input: gaze space failed; no eye tracking\n"); gazeSpace = XR_NULL_HANDLE; }
        else Log("xr-input: eye gaze action ready (XR_EXT_eye_gaze_interaction)\n");
    }
    ready = true;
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

bool LocateRightAim(XrSpace base, XrTime time, XrPosef& pose)
{
    if (!ready || !aimSpace || sessionState.load() != XR_SESSION_STATE_FOCUSED) return false;
    XrActionStatePose state{XR_TYPE_ACTION_STATE_POSE};
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = aAim;
    if (XR_FAILED(GetPose(session, &info, &state)) || !state.isActive) return false;
    XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
    if (XR_FAILED(LocateSpace(aimSpace, base, time, &location))) return false;
    const XrSpaceLocationFlags need = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if ((location.locationFlags & need) != need) return false;
    pose = location.pose;
    return true;
}
void EnableGaze(bool on) { gazeEnabled = on; }
bool LocateGaze(XrSpace base, XrTime time, float direction[3])
{
    if (!ready || !gazeSpace || sessionState.load() != XR_SESSION_STATE_FOCUSED) return false;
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

void Sync()
{
    if (!ready) return;
    const DWORD now = GetTickCount();
    if (!lastReport) lastReport = now;
    pad::External out{};
    bool active = false;
    if (sessionState.load() == XR_SESSION_STATE_FOCUSED) {
        if (profileDirty.exchange(false)) LogProfiles();
        XrActiveActionSet activeSet{set, XR_NULL_PATH};
        XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
        sync.countActiveActionSets = 1;
        sync.activeActionSets = &activeSet;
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
            vec(aMove, out.lx, out.ly);
            vec(aTurn, out.rx, out.ry);
            const float tilt = flt(aTilt), faster = flt(aFaster);
            out.lt = static_cast<unsigned char>(std::lround((tilt < 0 ? 0 : tilt > 1 ? 1 : tilt) * 255));
            out.rt = static_cast<unsigned char>(std::lround((faster < 0 ? 0 : faster > 1 ? 1 : faster) * 255));
            const bool use = btn(aUse);
            pointerTrigger.store(use);
            // E031: while the laser points at the menu the trigger clicks there and never reaches the game as A
            // (A is also interact); after the laser lets go, A stays withheld until the trigger is released.
            static bool pointerWas{};
            const bool pointer = pointerMode.load();
            if (pointerWas && !pointer && use) holdUse = true;
            pointerWas = pointer;
            if (use && !pointer) out.buttons |= 0x1000;    // XINPUT_GAMEPAD_A
            if (btn(aBack)) out.buttons |= 0x2000;   // B
            if (btn(aX)) out.buttons |= 0x4000;      // X
            // E031: L3+R3 together (rising edge of "both held") recentres the view and the cinema screen.
            static bool bothWas{};
            const bool both = btn(aStickL) && btn(aStickR);
            if (both && !bothWas) { recentreEdge.store(true); Log("xr-input: recentre (L3+R3) tick=%llu\n", GetTickCount64()); }
            bothWas = both;
            const bool menu = btn(aMenu);
            if (menu) out.buttons |= 0x0010;         // START
            // e30-hmd1: the game quit 2 s after the pause menu opened — a stick held while pausing moves the
            // menu selection (ui_up/down repeat every 0.15 s) and the trigger (A = ui_click) confirms it.
            // After a pause press, sticks and the trigger reach the game only once each is back at rest.
            static bool menuWas{}, holdSticks{};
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
    if (now - lastReport >= 10000) {
        Log("xr-input: state=%d syncs=%ld fails=%ld (last %d) activeFrames=%ld pauseLatches=%ld\n", sessionState.load(), syncs, syncFails, lastFail, activeFrames, menuLatches);
        if (gazeSpace) { Log("xr-input: gaze locates=%ld tracked=%ld\n", gazeLocates, gazeTracked); gazeLocates = gazeTracked = 0; }
        syncs = syncFails = activeFrames = menuLatches = 0;
        lastReport = now;
    }
}
}
#endif
