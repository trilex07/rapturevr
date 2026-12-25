// D034 L1: src/xr_input.cpp against a small fake OpenXR runtime (actions, bindings, action sets, aim poses): what the game's
// pad gets for the same controller input right-handed, left-handed and with the sticks exchanged, live changes included.
// The right-handed run is compared with a digest recorded with the source from before D034 (commit 1c3b206).
#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>
#include "xr_input.h"
#include "movie_watch.h"
#include "pad_input.h"
#include "psvr2_triggers.h"
#include "vr_camera.h"
#include "vr_settings.h"
#include "xr_icon.h"
#include "xr_screen.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

// ---- the rest of the mod, as far as xr_input uses it ----
static pad::External padOut;
static bool padActive{};
static int wantMode[2]{};
static bool prompt{};
namespace pad {
void EnableExternal() {}
void SetExternal(bool active, const External& state) { padActive = active; padOut = active ? state : External{}; }
}
namespace psvr2 {
void Configure(const std::filesystem::path&, const std::filesystem::path&) {}
void Start() {}
void Want(int controller, const haptics::TriggerCommand& command, const char*) { wantMode[controller] = command.mode; }
void Burst(const haptics::TriggerCommand&, int) {}
}
namespace moviewatch {
void Start(const std::filesystem::path&, const std::filesystem::path&) {}
unsigned long long MemoryStarts() { return 0; }
std::string LastMemory() { return {}; }
}
namespace vrcam {
bool CutsceneActive() { return false; }
bool RenderedWorldRotation(float (*)[9], bool*, float (*)[3]) { return false; }
}
namespace xricon {
bool PromptShown() { return prompt; }
int PromptKind() { return 1; }
}
namespace xrdiag {
int FrameClass() { return 0; }
bool AheadTime(int, XrSpace* local, XrTime* time) { *local = reinterpret_cast<XrSpace>(uintptr_t{0x7777}); *time = 1; return true; }
}

// ---- fake runtime: one Touch (or Index / simple) controller pair ----
struct FakeAction { XrActionType type; uintptr_t set; std::vector<std::string> paths; };
static std::vector<std::string> paths{""};
static std::vector<FakeAction> actions(1);
static std::vector<std::string> setNames{""};
static std::vector<uintptr_t> spaces{0};      // action per space
static std::vector<uintptr_t> attached, activeSets;
static std::string profile = "/interaction_profiles/oculus/touch_controller";
static bool refuseLeft{};                      // the runtime refuses the left-handed bindings
static std::map<std::string, float> value;     // path -> trigger / button
static std::map<std::string, XrVector2f> stick;
static float handPitch[2]{};

template <class H> uintptr_t Id(H h) { return reinterpret_cast<uintptr_t>(h); }
static XrResult XRAPI_PTR FStringToPath(XrInstance, const char* s, XrPath* p)
{
    for (size_t i = 1; i < paths.size(); ++i) if (paths[i] == s) { *p = i; return XR_SUCCESS; }
    paths.push_back(s); *p = paths.size() - 1; return XR_SUCCESS;
}
static XrResult XRAPI_PTR FPathToString(XrInstance, XrPath p, uint32_t cap, uint32_t* n, char* out) { strcpy_s(out, cap, paths[size_t(p)].c_str()); *n = uint32_t(paths[size_t(p)].size() + 1); return XR_SUCCESS; }
static XrResult XRAPI_PTR FCreateActionSet(XrInstance, const XrActionSetCreateInfo* i, XrActionSet* o) { setNames.push_back(i->actionSetName); *o = reinterpret_cast<XrActionSet>(setNames.size() - 1); return XR_SUCCESS; }
static XrResult XRAPI_PTR FCreateAction(XrActionSet s, const XrActionCreateInfo* i, XrAction* o) { actions.push_back({i->actionType, Id(s), {}}); *o = reinterpret_cast<XrAction>(actions.size() - 1); return XR_SUCCESS; }
static XrResult XRAPI_PTR FSuggest(XrInstance, const XrInteractionProfileSuggestedBinding* b)
{
    for (uint32_t i = 0; i < b->countSuggestedBindings; ++i) {
        CHECK(Id(b->suggestedBindings[i].action) != 0);
        if (refuseLeft && setNames[actions[Id(b->suggestedBindings[i].action)].set] == "rapture_pad_left") return XR_ERROR_PATH_UNSUPPORTED;
    }
    if (paths[size_t(b->interactionProfile)] != profile) return XR_SUCCESS;
    for (uint32_t i = 0; i < b->countSuggestedBindings; ++i) actions[Id(b->suggestedBindings[i].action)].paths.push_back(paths[size_t(b->suggestedBindings[i].binding)]);
    return XR_SUCCESS;
}
static XrResult XRAPI_PTR FAttach(XrSession, const XrSessionActionSetsAttachInfo* i) { for (uint32_t k = 0; k < i->countActionSets; ++k) attached.push_back(Id(i->actionSets[k])); return XR_SUCCESS; }
static XrResult XRAPI_PTR FSync(XrSession, const XrActionsSyncInfo* i)
{
    activeSets.clear();
    for (uint32_t k = 0; k < i->countActiveActionSets; ++k) {
        bool known = false;
        for (uintptr_t a : attached) known |= a == Id(i->activeActionSets[k].actionSet);
        if (!known) return XR_ERROR_ACTIONSET_NOT_ATTACHED;
        activeSets.push_back(Id(i->activeActionSets[k].actionSet));
    }
    return XR_SUCCESS;
}
static const FakeAction* Live(XrAction a)
{
    const FakeAction& f = actions[Id(a)];
    for (uintptr_t s : activeSets) if (s == f.set && !f.paths.empty()) return &f;
    return nullptr;
}
static XrResult XRAPI_PTR FBool(XrSession, const XrActionStateGetInfo* i, XrActionStateBoolean* s)
{
    CHECK(actions[Id(i->action)].type == XR_ACTION_TYPE_BOOLEAN_INPUT);
    if (const FakeAction* f = Live(i->action)) { s->isActive = XR_TRUE; for (const auto& p : f->paths) if (value[p] >= 0.5f) s->currentState = XR_TRUE; }
    return XR_SUCCESS;
}
static XrResult XRAPI_PTR FFloat(XrSession, const XrActionStateGetInfo* i, XrActionStateFloat* s)
{
    CHECK(actions[Id(i->action)].type == XR_ACTION_TYPE_FLOAT_INPUT);
    if (const FakeAction* f = Live(i->action)) { s->isActive = XR_TRUE; for (const auto& p : f->paths) s->currentState = (std::max)(s->currentState, value[p]); }
    return XR_SUCCESS;
}
static XrResult XRAPI_PTR FVec(XrSession, const XrActionStateGetInfo* i, XrActionStateVector2f* s)
{
    if (const FakeAction* f = Live(i->action)) { s->isActive = XR_TRUE; s->currentState = stick[f->paths[0]]; }
    return XR_SUCCESS;
}
static XrResult XRAPI_PTR FProfile(XrSession, XrPath, XrInteractionProfileState* s) { s->interactionProfile = XR_NULL_PATH; return XR_SUCCESS; }
static XrResult XRAPI_PTR FPose(XrSession, const XrActionStateGetInfo* i, XrActionStatePose* s) { s->isActive = Live(i->action) ? XR_TRUE : XR_FALSE; return XR_SUCCESS; }
static XrResult XRAPI_PTR FSpace(XrSession, const XrActionSpaceCreateInfo* i, XrSpace* o) { spaces.push_back(Id(i->action)); *o = reinterpret_cast<XrSpace>(spaces.size() - 1); return XR_SUCCESS; }
static XrResult XRAPI_PTR FLocate(XrSpace s, XrSpace, XrTime, XrSpaceLocation* l)
{
    const bool right = actions[spaces[Id(s)]].paths[0].find("/right/") != std::string::npos;
    l->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    const float a = handPitch[right ? 1 : 0] * 0.5f;
    l->pose = {{std::sin(a), 0, 0, std::cos(a)}, {right ? 1.f : -1.f, 0, 0}};   // x tells the hand
    return XR_SUCCESS;
}
static XrResult XRAPI_PTR FHaptic(XrSession, const XrHapticActionInfo*, const XrHapticBaseHeader*) { return XR_SUCCESS; }
static XrResult XRAPI_PTR FGet(XrInstance, const char* name, PFN_xrVoidFunction* f)
{
#define FN(n, impl) if (!std::strcmp(name, n)) { *f = reinterpret_cast<PFN_xrVoidFunction>(&impl); return XR_SUCCESS; }
    FN("xrStringToPath", FStringToPath) FN("xrPathToString", FPathToString) FN("xrCreateActionSet", FCreateActionSet) FN("xrCreateAction", FCreateAction)
    FN("xrSuggestInteractionProfileBindings", FSuggest) FN("xrAttachSessionActionSets", FAttach) FN("xrSyncActions", FSync) FN("xrGetActionStateBoolean", FBool)
    FN("xrGetActionStateFloat", FFloat) FN("xrGetActionStateVector2f", FVec) FN("xrGetCurrentInteractionProfile", FProfile) FN("xrCreateActionSpace", FSpace)
    FN("xrLocateSpace", FLocate) FN("xrGetActionStatePose", FPose) FN("xrApplyHapticFeedback", FHaptic)
#undef FN
    *f = nullptr;
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}

// ---- controls by hand (0 left, 1 right); names of the Touch profile ----
static const char* const kStick[2] = {"/user/hand/left/input/thumbstick", "/user/hand/right/input/thumbstick"};
static const char* const kClick[2] = {"/user/hand/left/input/thumbstick/click", "/user/hand/right/input/thumbstick/click"};
static const char* const kTrigger[2] = {"/user/hand/left/input/trigger/value", "/user/hand/right/input/trigger/value"};
static const char* const kLower[2] = {"/user/hand/left/input/x/click", "/user/hand/right/input/a/click"};
static const char* const kUpper[2] = {"/user/hand/left/input/y/click", "/user/hand/right/input/b/click"};
static const char* const kMenuButton = "/user/hand/left/input/menu/click";
struct Controls { XrVector2f stick[2]{}; float trigger[2]{}; bool click[2]{}, lower[2]{}, upper[2]{}, menu{}; };
static void Set(const Controls& c)
{
    for (int h = 0; h < 2; ++h) {
        stick[kStick[h]] = c.stick[h];
        value[kTrigger[h]] = c.trigger[h];
        value[kClick[h]] = c.click[h]; value[kLower[h]] = c.lower[h]; value[kUpper[h]] = c.upper[h];
    }
    value[kMenuButton] = c.menu;
}
static void Frame(const Controls& c) { Set(c); xrinput::Sync(); }

// Fuzz(6000) built with src/xr_input.* of commit 1c3b206 (-DRAPTURE_BEFORE_D034): what "right-handed" must keep giving.
[[maybe_unused]] static constexpr uint64_t kBeforeD034 = 0x0AC26F329CE3D03Full;
static uint32_t seed;
static uint32_t Rnd() { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static uint64_t digest;
static void Mix(int64_t v) { for (int i = 0; i < 8; ++i) { digest ^= static_cast<uint8_t>(v >> (8 * i)); digest *= 1099511628211ull; } }

// Random but repeatable input, layout as the player's hands see it; right-handed output goes into `digest`.
static void Fuzz(int frames)
{
    seed = 20261225; digest = 14695981039346656037ull;
    Controls c;
    for (int f = 0; f < frames; ++f) {
        const uint32_t what = Rnd() % 12;
        const int h = Rnd() & 1;
        if (what < 4) c.stick[h] = {static_cast<int>(Rnd() % 2001 - 1000) / 1000.f, static_cast<int>(Rnd() % 2001 - 1000) / 1000.f};
        else if (what == 4) c.stick[h] = {};
        else if (what == 5) c.trigger[h] = static_cast<int>(Rnd() % 1001) / 1000.f;
        else if (what == 6) c.trigger[h] = 0;
        else if (what == 7) c.click[h] = !c.click[h];
        else if (what == 8) c.lower[h] = !c.lower[h];
        else if (what == 9) c.upper[h] = !c.upper[h];
        else if (what == 10) c.menu = !c.menu;
        else c = {};
        if (f % 16 == 0) c.stick[0].y = 0.9f;   // keeps the 1 s sprint timer (wall clock) out of the result
        if (Rnd() % 16 == 0) xrinput::SetPointerMode((Rnd() & 1) != 0);
        if (Rnd() % 32 == 0) vrsettings::SetTiltMode(Rnd() & 1);
        prompt = (Rnd() % 8) != 0;
        handPitch[0] = static_cast<int>(Rnd() % 200 - 100) / 200.f;
        handPitch[1] = static_cast<int>(Rnd() % 200 - 100) / 200.f;
        Frame(c);
        for (int v : {int(padOut.lx), int(padOut.ly), int(padOut.rx), int(padOut.ry), int(padOut.lt), int(padOut.rt), int(padOut.buttons), int(padActive),
                      int(xrinput::PointerTrigger()), int(xrinput::TakeRecentre()), wantMode[0], wantMode[1]}) Mix(v);
    }
    xrinput::SetPointerMode(false);
    vrsettings::SetTiltMode(0);
    Frame({});
}

int main(int argc, char** argv)
{
    const std::string mode = argc > 2 ? argv[2] : "touch";
    const std::filesystem::path dir = argc > 1 ? argv[1] : ".";
    std::filesystem::create_directories(dir);
    const auto log = dir / ("xr_input-" + mode + ".log");
    std::filesystem::remove(log);
    refuseLeft = mode == "refused";
    CHECK(xrinput::Create(&FGet, reinterpret_cast<XrInstance>(uintptr_t{1}), reinterpret_cast<XrSession>(uintptr_t{1}), log));
    xrinput::OnSessionState(XR_SESSION_STATE_FOCUSED);

    constexpr int frames = 6000;
    Fuzz(frames);
    const uint64_t before = digest;
    std::printf("right-handed digest over %d frames: 0x%016llX\n", frames, static_cast<unsigned long long>(before));
#ifndef RAPTURE_BEFORE_D034
    CHECK(before == kBeforeD034);
    CHECK(activeSets.size() == 1 && setNames[activeSets[0]] == "rapture_pad");   // nothing new is synced while the mode is off

    constexpr int A = 0x1000, B = 0x2000, X = 0x4000, Start = 0x0010;
    XrPosef aim{};
    const XrSpace base = reinterpret_cast<XrSpace>(uintptr_t{0x7777});
    if (refuseLeft) {   // the runtime does not take the left-handed set: right-handed as before, no error
        vrsettings::SetLeftHanded(1);
        CHECK(!xrinput::CurrentRoles().leftHanded());
        Fuzz(frames);
        CHECK(digest == before);
        std::printf(failures ? "%d failure(s)\n" : "OK (%d failures)\n", failures);
        return failures ? 1 : 0;
    }
    prompt = true;
    for (int left = 0; left < 2; ++left)
        for (int swap = 0; swap < 2; ++swap) {
            vrsettings::SetLeftHanded(left);
            vrsettings::SetSwapSticks(swap);
            Frame({});
            const int main = left ? 0 : 1, off = 1 - main, walk = swap ? 1 : 0, turn = 1 - walk;
            CHECK(xrinput::CurrentRoles().main == main && xrinput::CurrentRoles().walkStick == walk);
            Controls c; c.trigger[main] = 1; Frame(c);
            CHECK(padOut.buttons == A && padOut.lt == 0);
            CHECK(wantMode[main] == 1 && wantMode[off] == 0);
            c = {}; c.trigger[off] = 1; Frame(c);
            CHECK(padOut.buttons == 0 && padOut.lt == 255);
            c = {}; c.lower[main] = true; Frame(c); CHECK(padOut.buttons == A);
            c = {}; c.upper[main] = true; Frame(c); CHECK(padOut.buttons == B);
            c = {}; c.lower[off] = true; Frame(c); CHECK(padOut.buttons == X);
            c = {}; c.upper[off] = true; Frame(c); CHECK(padOut.buttons == Start);
            Frame({}); c = {}; c.menu = true; Frame(c); CHECK(padOut.buttons == Start);
            Frame({});
            c = {}; c.stick[walk] = {0.5f, 1.f}; Frame(c);
            CHECK(padOut.lx == 16384 && padOut.ly == 32767 && padOut.rx == 0 && padOut.ry == 0);
            c = {}; c.stick[turn] = {-1.f, 0.f}; Frame(c);
            CHECK(padOut.lx == 0 && padOut.ly == 0 && padOut.rx == -32767);
            // Sprint = the walk stick's click; both clicks = recentre, no sprint.
            c = {}; c.stick[walk] = {0, 1}; c.click[turn] = true; Frame(c); c.click[turn] = false; Frame(c); CHECK(padOut.rt == 0);
            c.click[walk] = true; Frame(c); c.click[walk] = false; Frame(c); CHECK(padOut.rt == 255);
            c.click[walk] = true; Frame(c); c.click[walk] = false; Frame(c); CHECK(padOut.rt == 0);
            CHECK(!xrinput::TakeRecentre());
            c.click[0] = c.click[1] = true; Frame(c); CHECK(xrinput::TakeRecentre());
            Frame({}); CHECK(padOut.rt == 0);
            // Laser and its click on the main hand; that click does not reach the game. The other trigger does not click.
            CHECK(xrinput::LocateMainAim(base, 1, aim) && aim.position.x == (main ? 1.f : -1.f));
            CHECK(xrinput::LocateOffAim(base, 1, aim) && aim.position.x == (off ? 1.f : -1.f));
            xrinput::SetPointerMode(true);
            c = {}; c.trigger[off] = 1; Frame(c); CHECK(!xrinput::PointerTrigger());
            c = {}; c.trigger[main] = 1; Frame(c); CHECK(xrinput::PointerTrigger() && padOut.buttons == 0);
            xrinput::SetPointerMode(false);
            Frame(c); CHECK(padOut.buttons == 0);           // held over from the menu
            Frame({}); Frame(c); CHECK(padOut.buttons == A);
            Frame({});
            // Tilt by hand: the off hand's pitch since its trigger went down.
            vrsettings::SetTiltMode(1);
            handPitch[0] = handPitch[1] = 0;
            c = {}; c.trigger[off] = 1; Frame(c);
            CHECK(padOut.ry == 0);
            handPitch[off] = 15.f / 57.29578f; handPitch[main] = -0.4f; Frame(c);
            CHECK(std::abs(padOut.ry - 16384) < 40);
            vrsettings::SetTiltMode(0);
            handPitch[0] = handPitch[1] = 0;
            Frame({});
        }
    // Live change with the clicking trigger still held (right trigger = tilt afterwards): nothing until it is released.
    vrsettings::SetLeftHanded(0); vrsettings::SetSwapSticks(0);
    Frame({});
    xrinput::SetPointerMode(true);
    Controls c; c.trigger[1] = 1; c.stick[0] = {0, 1}; Frame(c);
    CHECK(xrinput::PointerTrigger());
    vrsettings::SetLeftHanded(1); vrsettings::SetSwapSticks(1);
    for (int i = 0; i < 3; ++i) { Frame(c); CHECK(!xrinput::PointerTrigger() && padOut.lt == 0 && !padOut.buttons && !padOut.ly && !padOut.ry); }
    c.stick[0] = {}; Frame(c);
    CHECK(padOut.lt == 0);
    Frame({});
    c = {}; c.trigger[0] = 1; Frame(c);
    CHECK(xrinput::PointerTrigger());
    xrinput::SetPointerMode(false);
    Frame({});
    // Focus loss stays neutral in both modes.
    xrinput::OnSessionState(XR_SESSION_STATE_VISIBLE);
    Frame(c); CHECK(!padActive && !padOut.buttons && !xrinput::LocateMainAim(base, 1, aim));
    xrinput::OnSessionState(XR_SESSION_STATE_FOCUSED);
    // Back to right-handed: the same digest as at the start.
    Frame({});
    vrsettings::SetLeftHanded(0); vrsettings::SetSwapSticks(0);
    Frame({}); Frame({});
    Fuzz(frames);
    CHECK(digest == before);
#endif
    std::printf(failures ? "%d failure(s)\n" : "OK (%d failures)\n", failures);
    return failures ? 1 : 0;
}
