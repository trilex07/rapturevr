// D034 left-handed mode: the one place that says which physical hand has which role. Pure (no Windows, no OpenXR), so
// tests/hand_roles_smoke.cpp covers both hands at L1.
//
//   main hand : interacts and clicks (trigger), points the menu laser, gets the interact trigger's resistance;
//               VrAimMode=2 walks where it points.
//   off hand  : tilt / resonance trigger and "tilt by hand".
//   sticks    : a separate choice (VrSwapSticks): the walk stick (its click = sprint) and the turn stick.
//
// Buttons are not remapped after reading. The bindings of the right-handed set (kTouch, kIndex, kSimple) are the ones
// from before D034; the left-handed set (k*Left) binds the same roles to the mirrored inputs, and xr_input.cpp reads
// one set or the other. That way the runtime turns either trigger into "use" with its own threshold.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hands {
enum Hand : int { Left = 0, Right = 1 };

struct Roles {
    Hand main{Right}, off{Left};
    Hand walkStick{Left}, turnStick{Right};
    bool leftHanded() const { return main == Left; }
    bool swapSticks() const { return walkStick == Right; }
    bool operator==(const Roles& o) const { return main == o.main && off == o.off && walkStick == o.walkStick && turnStick == o.turnStick; }
};
constexpr Roles RolesFor(bool leftHanded, bool swapSticks)
{
    return {leftHanded ? Left : Right, leftHanded ? Right : Left, swapSticks ? Right : Left, swapSticks ? Left : Right};
}

struct Stick { short x{}, y{}; bool click{}; };
// One frame of controller input: the sticks by hand, the buttons by role (from the binding set in use).
struct Input {
    Stick stick[2];                      // [Left], [Right]
    float tilt{};                        // off-hand trigger, 0..1 after the dead zone
    bool use{}, back{}, x{}, menu{};
};
struct Pad {
    Stick walk, turn;
    float tilt{};
    bool use{}, back{}, x{}, menu{};
};
inline Pad Map(const Roles& r, const Input& in)
{
    return {in.stick[r.walkStick], in.stick[r.turnStick], in.tilt, in.use, in.back, in.x, in.menu};
}

inline bool AtRest(const Pad& p)
{
    const auto rest = [](const Stick& s) { return s.x > -6000 && s.x < 6000 && s.y > -6000 && s.y < 6000 && !s.click; };
    return rest(p.walk) && rest(p.turn) && p.tilt <= 0.f && !p.use && !p.back && !p.x && !p.menu;
}

// A change of the roles while playing: everything held at that moment (first of all the trigger that clicked the panel
// button, which has another role afterwards) stays away from the game and the menus until all inputs are at rest once.
class SwitchGuard {
public:
    // True on the frame the roles change; the caller clears its own gesture state (sprint, chord, latches) then.
    bool Changed(const Roles& r)
    {
        const bool changed = known_ && !(r == last_);
        known_ = true;
        last_ = r;
        if (changed) holding_ = true;
        return changed;
    }
    void Filter(Pad& p)
    {
        if (!holding_) return;
        if (AtRest(p)) holding_ = false;
        else p = {};
    }
    bool holding() const { return holding_; }
private:
    bool known_{}, holding_{};
    Roles last_{};
};

// An RGBA8 picture mirrored left to right (the interaction icon is a drawn right hand).
inline std::vector<std::uint8_t> MirrorPicture(const std::uint8_t* rgba, int width, int height)
{
    std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * height * 4);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            for (int c = 0; c < 4; ++c)
                out[(static_cast<std::size_t>(y) * width + x) * 4 + c] = rgba[(static_cast<std::size_t>(y) * width + (width - 1 - x)) * 4 + c];
    return out;
}

// ---- OpenXR bindings ----
enum Act : int { MoveStick, TurnStick, Use, Back, Tilt, Menu, ButtonX, Aim, AimLeft, StickL, StickR, Haptic,   // right-handed set
                 LeftUse, LeftBack, LeftTilt, LeftMenu, LeftX, LeftAim, ActCount };                            // left-handed set
struct Bind { Act act; const char* path; };

constexpr const char* kTouchProfile = "/interaction_profiles/oculus/touch_controller";
constexpr const char* kIndexProfile = "/interaction_profiles/valve/index_controller";
constexpr const char* kSimpleProfile = "/interaction_profiles/khr/simple_controller";

// The two haptic bindings are the last entries of each right-handed list (left out when there is no vibration action).
inline constexpr Bind kTouch[] = {
    {MoveStick, "/user/hand/left/input/thumbstick"}, {TurnStick, "/user/hand/right/input/thumbstick"},
    {Use, "/user/hand/right/input/trigger/value"}, {Use, "/user/hand/right/input/a/click"},   // E049: Cross = interact
    {Back, "/user/hand/right/input/b/click"}, {Tilt, "/user/hand/left/input/trigger/value"},
    {Menu, "/user/hand/left/input/y/click"}, {Menu, "/user/hand/left/input/menu/click"},
    // E047 (user, play2): the left trigger is L2 only (tilt / resonance with the right stick); interacting through
    // it as well (e31-hmd1) sent A together with L2. Interact = right trigger.
    {ButtonX, "/user/hand/left/input/x/click"}, {Aim, "/user/hand/right/input/aim/pose"}, {AimLeft, "/user/hand/left/input/aim/pose"},
    {StickL, "/user/hand/left/input/thumbstick/click"}, {StickR, "/user/hand/right/input/thumbstick/click"},
    {Haptic, "/user/hand/left/output/haptic"}, {Haptic, "/user/hand/right/output/haptic"}};
inline constexpr Bind kIndex[] = {
    {MoveStick, "/user/hand/left/input/thumbstick"}, {TurnStick, "/user/hand/right/input/thumbstick"},
    {Use, "/user/hand/right/input/trigger/value"}, {Use, "/user/hand/right/input/a/click"},
    {Back, "/user/hand/right/input/b/click"}, {Tilt, "/user/hand/left/input/trigger/value"},
    {Menu, "/user/hand/left/input/b/click"},
    {ButtonX, "/user/hand/left/input/a/click"}, {Aim, "/user/hand/right/input/aim/pose"}, {AimLeft, "/user/hand/left/input/aim/pose"},
    {StickL, "/user/hand/left/input/thumbstick/click"}, {StickR, "/user/hand/right/input/thumbstick/click"},
    {Haptic, "/user/hand/left/output/haptic"}, {Haptic, "/user/hand/right/output/haptic"}};
inline constexpr Bind kSimple[] = {
    {Use, "/user/hand/right/input/select/click"}, {Menu, "/user/hand/left/input/menu/click"}, {Aim, "/user/hand/right/input/aim/pose"},
    {Haptic, "/user/hand/left/output/haptic"}, {Haptic, "/user/hand/right/output/haptic"}};

// Left-handed: A <-> X, B <-> Y, triggers and aim mirrored. The dedicated menu button exists on the left Touch controller
// only (the right one belongs to the system), so it stays "pause" for both hands.
inline constexpr Bind kTouchLeft[] = {
    {LeftUse, "/user/hand/left/input/trigger/value"}, {LeftUse, "/user/hand/left/input/x/click"},
    {LeftBack, "/user/hand/left/input/y/click"}, {LeftTilt, "/user/hand/right/input/trigger/value"},
    {LeftMenu, "/user/hand/right/input/b/click"}, {LeftMenu, "/user/hand/left/input/menu/click"},
    {LeftX, "/user/hand/right/input/a/click"}, {LeftAim, "/user/hand/left/input/aim/pose"}};
inline constexpr Bind kIndexLeft[] = {
    {LeftUse, "/user/hand/left/input/trigger/value"}, {LeftUse, "/user/hand/left/input/a/click"},
    {LeftBack, "/user/hand/left/input/b/click"}, {LeftTilt, "/user/hand/right/input/trigger/value"},
    {LeftMenu, "/user/hand/right/input/b/click"},
    {LeftX, "/user/hand/right/input/a/click"}, {LeftAim, "/user/hand/left/input/aim/pose"}};
inline constexpr Bind kSimpleLeft[] = {
    {LeftUse, "/user/hand/left/input/select/click"}, {LeftMenu, "/user/hand/right/input/menu/click"}, {LeftAim, "/user/hand/left/input/aim/pose"}};
}
