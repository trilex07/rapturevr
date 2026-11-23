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
    // Too short a session: nothing yet; 1 late window of 3: not enough; E070: 2 of 6 already a step (was >= 6 / >= 3).
    CHECK(Decide({100, 0, 0, 0}, {10, 0, 9000, 0}, perf).kind == Kind::None);
    CHECK(Decide({100, 0, 0, 0}, {3, 1, 2700, 30}, perf).kind == Kind::None);
    CHECK(Decide({100, 0, 0, 0}, {2, 2, 1800, 100}, perf).kind == Kind::None);
    d = Decide({100, 0, 0, 0}, {6, 2, 5400, 100}, perf);
    CHECK(d.kind == Kind::Down && d.next.scale == 90);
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
    // E070 GPU budget. play8: Quality 130 % (overscan inside the size), windows 21.8 .. 25.5 ms busy incl. txfg,
    // target 18.4 ms (83 % of 22.2), fixed 3 ms -> the first scale whose prediction fits.
    Limits qg = quality; qg.gpuTargetMs = 18.4; qg.gpuFixedMs = 3.0;
    Session g{3, 0, 1300, 20};   // 1.5 % late
    g.AddGpu(23.0); g.AddGpu(25.5); g.AddGpu(21.8);
    CHECK(GpuP75(g) == 25.5);
    {   // busy over the target at an even cadence (0.2 % late): no GPU step (L2 e70-ext1)
        Session even{3, 0, 1350, 3}; even.AddGpu(22.1); even.AddGpu(22.8); even.AddGpu(22.1);
        CHECK(Decide({130, 0, 0, 0}, even, Limits{100, 150, 10, 10, 2, 5, 18.4, 3.0}).kind == Kind::None);
    }
    CHECK(PredictGpu(25.5, 130, 130, 3.0) == 25.5 && PredictGpu(25.5, 130, 105, 3.0) < 18.4 && PredictGpu(25.5, 130, 110, 3.0) > 18.4);
    d = Decide({130, 0, 0, 0}, g, qg);
    CHECK(d.kind == Kind::GpuDown && d.next.scale == 105 && d.next.failCeiling == 130);
    // Two windows of data: not yet; at the floor: AtFloor; within the target: no GPU verdict either way.
    Session g2{2, 0, 900, 0}; g2.AddGpu(30); g2.AddGpu(30);
    CHECK(Decide({130, 0, 0, 0}, g2, qg).kind == Kind::None);
    CHECK(Decide({100, 0, 0, 0}, g, qg).kind == Kind::AtFloor);
    Session ok{3, 0, 1350, 0}; ok.AddGpu(15); ok.AddGpu(16); ok.AddGpu(14);
    CHECK(Decide({110, 0, 0, 0}, ok, qg).kind == Kind::None);
    // Good session with GPU data; the probe 110 -> 120 predicts 3 + 13 x (120/110)^2 = 18.5 > 18.4 -> held.
    Session good{20, 0, 9000, 0}; for (int i = 0; i < 20; ++i) good.AddGpu(16.0);
    d = Decide({110, 1, 0, 0}, good, qg);
    CHECK(d.kind == Kind::GpuHold && d.next.scale == 110 && d.next.good == 2);
    Session good2{20, 0, 9000, 0}; for (int i = 0; i < 20; ++i) good2.AddGpu(14.0);
    d = Decide({110, 1, 0, 0}, good2, qg);
    CHECK(d.kind == Kind::Up && d.next.scale == 120);
    // Without GPU data while the target is on: no good-session verdict.
    CHECK(Decide({110, 1, 0, 0}, {20, 0, 9000, 0}, qg).kind == Kind::None);
    // Text round trip; garbage -> zeros; start scale clamps.
    State s; s.perf = {90, 1, 100, 0}; s.quality = {130, 0, 140, 3}; s.profile = 2;
    const State r = Parse(Format(s));
    CHECK(r.perf.scale == 90 && r.perf.good == 1 && r.perf.failCeiling == 100 && r.quality.scale == 130 && r.quality.sinceFail == 3 && r.profile == 2);
    CHECK(Parse("junk").perf.scale == 0 && StartScale({}, 120, quality) == 120 && StartScale({160}, 120, quality) == 120);
    CHECK(StartScale({90}, 100, perf) == 90 && StartScale({}, 130, perf) == 100);
    std::printf(failures ? "res_adapt: %d failure(s)\n" : "res_adapt: ok\n", failures);
    return failures ? 1 : 0;
}
