// E062: res-adapt decisions and state text (L1, no game).
#include "../src/res_adapt.h"
#include <cstdio>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

int main()
{
    using namespace resadapt;
    const Limits perf{70, 100, 10, 10, 2, 5};
    const Limits quality{100, 150, 10, 10, 2, 5};
    // Weak GPU: 4 of 8 windows late -> two steps down (>= 50 %), probe ceiling remembered.
    Decision d = Decide({100, 1, 0, 0}, {8, 4, 3600, 400}, perf);
    CHECK(d.kind == Kind::Down && d.next.scale == 80 && d.next.good == 0 && d.next.failCeiling == 100);
    // 3 of 12 late windows (25 %) -> one step.
    d = Decide({100, 0, 0, 0}, {12, 3, 10000, 100}, perf);
    CHECK(d.kind == Kind::Down && d.next.scale == 90);
    // At the floor nothing lower.
    d = Decide({70, 0, 0, 0}, {12, 6, 10000, 900}, perf);
    CHECK(d.kind == Kind::AtFloor && d.next.scale == 70);
    // Too short a session: nothing yet; 2 late windows of 6: not enough.
    CHECK(Decide({100, 0, 0, 0}, {10, 0, 9000, 0}, perf).kind == Kind::None);
    CHECK(Decide({100, 0, 0, 0}, {6, 2, 5400, 100}, perf).kind == Kind::None);
    // Good session at the Performance maximum: counted, never above 100.
    d = Decide({100, 5, 0, 0}, {18, 0, 16200, 10}, perf);
    CHECK(d.kind == Kind::Good && d.next.scale == 100 && d.next.good == 6);
    // Quality: second good session -> probe +10.
    d = Decide({120, 1, 0, 0}, {20, 0, 9000, 20}, quality);
    CHECK(d.kind == Kind::Up && d.next.scale == 130 && d.next.good == 0);
    // > 0.5 % late is not a good session.
    CHECK(Decide({120, 1, 0, 0}, {20, 1, 9000, 60}, quality).kind == Kind::None);
    // Probe to a size that failed before: blocked until 5 good sessions since.
    d = Decide({130, 1, 140, 2}, {20, 0, 9000, 0}, quality);
    CHECK(d.kind == Kind::Blocked && d.next.scale == 130 && d.next.sinceFail == 3);
    d = Decide({130, 1, 140, 4}, {20, 0, 9000, 0}, quality);
    CHECK(d.kind == Kind::Up && d.next.scale == 140);
    // Text round trip; garbage -> zeros; start scale clamps.
    State s; s.perf = {90, 1, 100, 0}; s.quality = {130, 0, 140, 3}; s.profile = 2;
    const State r = Parse(Format(s));
    CHECK(r.perf.scale == 90 && r.perf.good == 1 && r.perf.failCeiling == 100 && r.quality.scale == 130 && r.quality.sinceFail == 3 && r.profile == 2);
    CHECK(Parse("junk").perf.scale == 0 && StartScale({}, 120, quality) == 120 && StartScale({160}, 120, quality) == 120);
    CHECK(StartScale({90}, 100, perf) == 90 && StartScale({}, 130, perf) == 100);
    std::printf(failures ? "res_adapt: %d failure(s)\n" : "res_adapt: ok\n", failures);
    return failures ? 1 : 0;
}
