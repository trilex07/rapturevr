// D034 L1: controller roles for both hands, the binding tables (right-handed ones unchanged, left-handed ones mirrored)
// and the hand-over between two role choices.
#include "hand_roles.h"
#include "icon_data.h"
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)
using namespace hands;

template <size_t N> bool Has(const Bind (&list)[N], Act act, const std::string& path)
{
    for (const Bind& b : list) if (b.act == act && path == b.path) return true;
    return false;
}
// The same input on the other hand (Touch names its face buttons a/b right and x/y left; Index a/b on both).
std::string Mirror(std::string p, bool touch)
{
    const bool left = p.find("/hand/left/") != std::string::npos;
    const std::string from = left ? "/hand/left/" : "/hand/right/";
    p.replace(p.find(from), from.size(), left ? "/hand/right/" : "/hand/left/");
    if (touch) {
        const char* pairs[2][2] = {{"/a/click", "/x/click"}, {"/b/click", "/y/click"}};
        for (const auto& pair : pairs) {
            const std::string a = pair[left ? 1 : 0], b = pair[left ? 0 : 1];
            const size_t at = p.find(a);
            if (at != std::string::npos) p.replace(at, a.size(), b);
        }
    }
    return p;
}
Act LeftOf(Act a)
{
    switch (a) {
    case Use: return LeftUse;
    case Back: return LeftBack;
    case Tilt: return LeftTilt;
    case Menu: return LeftMenu;
    case ButtonX: return LeftX;
    case Aim: return LeftAim;
    default: return ActCount;   // sticks, their clicks, vibration, AimLeft: the same actions in both modes
    }
}
template <size_t N, size_t M> void CheckMirror(const char* name, const Bind (&right)[N], const Bind (&left)[M], bool touch, int menuKept)
{
    int mirrored = 0;
    for (const Bind& b : right) {
        const Act l = LeftOf(b.act);
        if (l == ActCount) continue;
        const std::string path = b.path;
        // The left menu button exists on one Touch controller only and stays "pause" in both modes.
        const bool menuButton = touch && path == "/user/hand/left/input/menu/click";
        const bool ok = Has(left, l, menuButton ? path : Mirror(path, touch));
        if (!ok) { std::printf("FAIL %s: no left-handed binding for %s\n", name, b.path); ++failures; }
        mirrored += menuButton ? 0 : 1;
    }
    CHECK(mirrored + menuKept == static_cast<int>(M));   // nothing else in the left-handed table
    for (size_t i = 0; i < M; ++i) {
        CHECK(left[i].act >= LeftUse && left[i].act < ActCount);
        for (size_t k = i + 1; k < M; ++k) CHECK(std::strcmp(left[i].path, left[k].path) != 0);   // one role per input
    }
}

int main()
{
    // Roles: the default is today's layout; each option changes only its own part.
    const Roles r = RolesFor(false, false), l = RolesFor(true, false), s = RolesFor(false, true), both = RolesFor(true, true);
    CHECK(r == Roles{} && r.main == Right && r.off == Left && r.walkStick == Left && r.turnStick == Right && !r.leftHanded() && !r.swapSticks());
    CHECK(l.main == Left && l.off == Right && l.walkStick == Left && l.turnStick == Right && l.leftHanded() && !l.swapSticks());
    CHECK(s.main == Right && s.off == Left && s.walkStick == Right && s.turnStick == Left && !s.leftHanded() && s.swapSticks());
    CHECK(both.main == Left && both.walkStick == Right && both.turnStick == Left);

    // Mapping: off = every input passes unchanged, left stick walks and right stick turns.
    int cases = 0;
    for (int bits = 0; bits < 64; ++bits)
        for (int v = -32767; v <= 32767; v += 8191) {
            Input in;
            in.stick[Left] = {static_cast<short>(v), static_cast<short>(-v / 2), (bits & 1) != 0};
            in.stick[Right] = {static_cast<short>(v / 3), static_cast<short>(v / 5), (bits & 2) != 0};
            in.tilt = static_cast<float>(v < 0 ? 0 : v) / 32767.f;
            in.use = (bits & 4) != 0; in.back = (bits & 8) != 0; in.x = (bits & 16) != 0; in.menu = (bits & 32) != 0;
            for (const Roles& roles : {r, l, s, both}) {
                Pad p = Map(roles, in);
                const Stick& walk = in.stick[roles.swapSticks() ? Right : Left];
                const Stick& turn = in.stick[roles.swapSticks() ? Left : Right];
                CHECK(p.walk.x == walk.x && p.walk.y == walk.y && p.walk.click == walk.click);
                CHECK(p.turn.x == turn.x && p.turn.y == turn.y && p.turn.click == turn.click);
                CHECK(p.tilt == in.tilt && p.use == in.use && p.back == in.back && p.x == in.x && p.menu == in.menu);
                // Without a change of roles the guard never touches the input, not even on the first frame.
                SwitchGuard g;
                CHECK(!g.Changed(roles) && !g.holding());
                Pad q = p;
                g.Filter(q);
                CHECK(!std::memcmp(&q.walk, &p.walk, sizeof(short) * 2) && q.tilt == p.tilt && q.use == p.use && q.back == p.back && q.x == p.x && q.menu == p.menu);
                ++cases;
            }
        }
    CHECK(cases == 64 * 9 * 4);

    // Hand-over: the trigger that clicked "On" is the tilt trigger afterwards; nothing passes until all is at rest.
    {
        SwitchGuard g;
        CHECK(!g.Changed(r));
        CHECK(g.Changed(l) && g.holding());
        Pad p; p.tilt = 1.f;                         // right trigger still held
        g.Filter(p);
        CHECK(p.tilt == 0.f && g.holding() && !g.Changed(l));
        p = {}; p.use = true;                        // the new hand presses before the old one let go completely
        g.Filter(p);
        CHECK(!p.use && g.holding());
        p = {}; p.walk.x = 9000; g.Filter(p);
        CHECK(p.walk.x == 0 && g.holding());
        p = {}; p.turn.click = true; g.Filter(p);
        CHECK(!p.turn.click && g.holding());
        p = {}; p.walk.x = 500; g.Filter(p);         // at rest (below the menu latch's 6000)
        CHECK(!g.holding() && p.walk.x == 500);
        p = {}; p.use = true; g.Filter(p);
        CHECK(p.use);
        CHECK(g.Changed(both) && g.holding());       // the sticks alone hand over the same way
        CHECK(g.Changed(r) && g.holding());
    }

    // Right-handed bindings: exactly the list from before D034 (a change here changes the game for everybody).
    {
        const char* touch[] = {"/user/hand/left/input/thumbstick", "/user/hand/right/input/thumbstick", "/user/hand/right/input/trigger/value",
            "/user/hand/right/input/a/click", "/user/hand/right/input/b/click", "/user/hand/left/input/trigger/value", "/user/hand/left/input/y/click",
            "/user/hand/left/input/menu/click", "/user/hand/left/input/x/click", "/user/hand/right/input/aim/pose", "/user/hand/left/input/aim/pose",
            "/user/hand/left/input/thumbstick/click", "/user/hand/right/input/thumbstick/click", "/user/hand/left/output/haptic", "/user/hand/right/output/haptic"};
        const Act touchActs[] = {MoveStick, TurnStick, Use, Use, Back, Tilt, Menu, Menu, ButtonX, Aim, AimLeft, StickL, StickR, Haptic, Haptic};
        const char* index[] = {"/user/hand/left/input/thumbstick", "/user/hand/right/input/thumbstick", "/user/hand/right/input/trigger/value",
            "/user/hand/right/input/a/click", "/user/hand/right/input/b/click", "/user/hand/left/input/trigger/value", "/user/hand/left/input/b/click",
            "/user/hand/left/input/a/click", "/user/hand/right/input/aim/pose", "/user/hand/left/input/aim/pose",
            "/user/hand/left/input/thumbstick/click", "/user/hand/right/input/thumbstick/click", "/user/hand/left/output/haptic", "/user/hand/right/output/haptic"};
        const Act indexActs[] = {MoveStick, TurnStick, Use, Use, Back, Tilt, Menu, ButtonX, Aim, AimLeft, StickL, StickR, Haptic, Haptic};
        const char* simple[] = {"/user/hand/right/input/select/click", "/user/hand/left/input/menu/click", "/user/hand/right/input/aim/pose",
            "/user/hand/left/output/haptic", "/user/hand/right/output/haptic"};
        const Act simpleActs[] = {Use, Menu, Aim, Haptic, Haptic};
        CHECK(std::size(touch) == std::size(kTouch) && std::size(index) == std::size(kIndex) && std::size(simple) == std::size(kSimple));
        for (size_t i = 0; i < std::size(kTouch); ++i) CHECK(kTouch[i].act == touchActs[i] && !std::strcmp(kTouch[i].path, touch[i]));
        for (size_t i = 0; i < std::size(kIndex); ++i) CHECK(kIndex[i].act == indexActs[i] && !std::strcmp(kIndex[i].path, index[i]));
        for (size_t i = 0; i < std::size(kSimple); ++i) CHECK(kSimple[i].act == simpleActs[i] && !std::strcmp(kSimple[i].path, simple[i]));
    }
    CheckMirror("touch", kTouch, kTouchLeft, true, 1);
    CheckMirror("index", kIndex, kIndexLeft, false, 0);
    CheckMirror("simple", kSimple, kSimpleLeft, false, 0);

    // The interaction icon for the left hand: mirrored, twice = the original.
    {
        const auto once = MirrorPicture(icondata::Idle, icondata::Size, icondata::Size);
        const auto twice = MirrorPicture(once.data(), icondata::Size, icondata::Size);
        CHECK(once.size() == sizeof icondata::Idle && std::memcmp(once.data(), icondata::Idle, once.size()) != 0);
        CHECK(!std::memcmp(twice.data(), icondata::Idle, twice.size()));
    }
    std::printf(failures ? "%d failure(s)\n" : "OK (%d failures)\n", failures);
    return failures ? 1 : 0;
}
