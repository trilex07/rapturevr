// D028 snap turn: pure logic, no engine or XR (tests/loco_smoke.cpp covers it at L1).
//
// With a snap step set (30/45/60 degrees), a right-stick flick past `kFire` turns the body by the step once;
// the next turn needs the stick back inside `kRearm` first. While the left trigger is held the right stick is
// the game's tilt / resonance input (raptureProfile.xml rapture_tilt_enable) and passes through untouched.
// Otherwise the right stick's X never reaches the game while snap is on (no smooth turn on top of the snap).
#pragma once

namespace snap {
constexpr int kFire = 20000, kRearm = 8000, kTiltTrigger = 64;   // stick units of 32767; trigger of 255

struct State { bool armed{true}; };

struct Result {
    int turnDeg{};        // signed: + = turn right (stick right), 0 = none this poll
    bool zeroStickX{};    // remove the right stick's X before the game sees it
};

inline Result Filter(State& s, int stepDeg, short rx, unsigned char leftTrigger)
{
    Result r;
    if (stepDeg <= 0) { s.armed = true; return r; }                 // snap off: smooth turning, untouched
    if (leftTrigger >= kTiltTrigger) { s.armed = false; return r; }  // tilt: stick is the game's; re-arm after centre
    r.zeroStickX = true;
    const int x = rx;
    const int mag = x < 0 ? -x : x;
    if (mag < kRearm) s.armed = true;
    else if (mag > kFire && s.armed) { s.armed = false; r.turnDeg = x > 0 ? stepDeg : -stepDeg; }
    return r;
}
}
