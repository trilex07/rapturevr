// E064 L1: PSVR2 trigger command bytes, interact-trigger policy per state, memory-scene pulse edge filter.
#include <cstdio>
#include <cstring>
#include "haptics_policy.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

int main()
{
    using namespace haptics;
    // Command layout: 56 bytes, mode at 0, parameters from byte 8.
    {
        const TriggerCommand f = TriggerFeedback(3, 2);
        unsigned char b[56];
        std::memcpy(b, &f, sizeof b);
        CHECK(sizeof(TriggerCommand) == 56);
        CHECK(b[0] == 1 && b[1] == 0 && b[2] == 0 && b[3] == 0);           // mode 1 feedback, little endian
        CHECK(b[4] == 0 && b[5] == 0 && b[6] == 0 && b[7] == 0);           // padding
        CHECK(b[8] == 3 && b[9] == 2);                                      // position 3, strength 2
        bool restZero = true;
        for (int i = 10; i < 56; ++i) restZero = restZero && b[i] == 0;
        CHECK(restZero);
        const TriggerCommand v = TriggerVibration(2, 3, 40);
        std::memcpy(b, &v, sizeof b);
        CHECK(b[0] == 3 && b[8] == 2 && b[9] == 3 && b[10] == 40 && b[11] == 0);
        const TriggerCommand o = TriggerOff();
        std::memcpy(b, &o, sizeof b);
        bool allZero = true;
        for (int i = 0; i < 56; ++i) allZero = allZero && b[i] == 0;
        CHECK(allZero);
        // Clamping: position 0..9, strength 0..8, frequency 1..255.
        const TriggerCommand c = TriggerFeedback(12, 20);
        CHECK(c.data[0] == 9 && c.data[1] == 8);
        const TriggerCommand c2 = TriggerFeedback(-3, -1);
        CHECK(c2.data[0] == 0 && c2.data[1] == 0);
        const TriggerCommand c3 = TriggerVibration(5, 9, 0);
        CHECK(c3.data[1] == 8 && c3.data[2] == 1);
        CHECK(TriggerFeedback(3, 2) == TriggerFeedback(3, 2) && TriggerFeedback(3, 2) != TriggerFeedback(3, 3) && TriggerOff() != TriggerFeedback(0, 0));
    }
    // Interact trigger: light feedback only with the prompt in focused gameplay.
    {
        State s;
        s.focused = true; s.gameplay = true; s.prompt = true;
        TriggerCommand t = InteractTrigger(s);
        CHECK(t.mode == 1 && t.data[0] == 3 && t.data[1] == 2 && OffReason(s)[0] == 0);   // light (default)
        s.strength = HapticsMedium; CHECK(InteractTrigger(s).data[1] == 3);
        s.strength = HapticsStrong; CHECK(InteractTrigger(s).data[1] == 4);
        s.strength = HapticsLight;
        State m = s; m.prompt = false;    CHECK(InteractTrigger(m).mode == 0 && !std::strcmp(OffReason(m), "no prompt"));
        m = s; m.gameplay = false;        CHECK(InteractTrigger(m).mode == 0 && !std::strcmp(OffReason(m), "menu/loading/screen"));   // menu, loading, video
        m = s; m.cutscene = true;         CHECK(InteractTrigger(m).mode == 0 && !std::strcmp(OffReason(m), "cutscene"));
        m = s; m.pointer = true;          CHECK(InteractTrigger(m).mode == 0 && !std::strcmp(OffReason(m), "laser on menu"));          // VR panel / menu laser
        m = s; m.focused = false;         CHECK(InteractTrigger(m).mode == 0 && !std::strcmp(OffReason(m), "not focused"));
        m = s; m.triggersOn = false;      CHECK(InteractTrigger(m).mode == 0 && !std::strcmp(OffReason(m), "option off"));
        m = s; m.strength = HapticsOff;   CHECK(InteractTrigger(m).mode == 0 && !std::strcmp(OffReason(m), "haptics off"));
        // never stronger than 4 (light, the click stays easy), never weapon mode
        for (int st = 0; st <= 5; ++st) { m = s; m.strength = st; const TriggerCommand x = InteractTrigger(m); CHECK(x.mode == 0 || (x.mode == 1 && x.data[1] <= 4 && x.data[0] == 3)); }
    }
    // Memory pulse amplitudes / durations and trigger vibration.
    {
        CHECK(!MemoryPulse(HapticsOff).active());
        const Pulse l = MemoryPulse(HapticsLight), md = MemoryPulse(HapticsMedium), st = MemoryPulse(HapticsStrong);
        CHECK(l.active() && l.amplitude <= 0.3f && l.durationMs <= 300);
        CHECK(md.amplitude > l.amplitude && st.amplitude > md.amplitude && st.amplitude <= 0.7f && st.durationMs <= 300);
        CHECK(MemoryTrigger(HapticsOff).mode == 0 && MemoryTrigger(HapticsLight).mode == 3 && MemoryTrigger(HapticsLight).data[1] == 2);
        CHECK(IsMemorySequence("VO_SEQ_village_pub", "VO_SEQ_") && !IsMemorySequence("intro_video_game_fade", "VO_SEQ_") &&
              !IsMemorySequence("SEQ_Observatory_Trails01", "VO_SEQ_") && !IsMemorySequence(nullptr, "VO_SEQ_") && !IsMemorySequence("VO_SEQ_x", ""));
    }
    // Edge filter: one pulse per start, gap between pulses, nothing outside gameplay, no pulse for an old serial.
    {
        MemoryEdge e(8000);
        CHECK(!e.Take(0, 1000, true));          // no start yet
        CHECK(e.Take(1, 2000, true));           // first start -> pulse
        CHECK(!e.Take(1, 2100, true));          // same start, next frames -> nothing (no continuous buzz)
        CHECK(!e.Take(2, 5000, true));          // second sequence 3 s later -> within the gap
        CHECK(e.Take(3, 12000, true));          // 10 s after the last pulse -> pulse
        CHECK(!e.Take(4, 30000, false));        // start while loading / in a menu -> swallowed
        CHECK(!e.Take(4, 31000, true));         // ... and not replayed when gameplay resumes
        CHECK(e.Take(5, 45000, true));
    }
    std::printf("haptics_smoke: %s (%d failures)\n", failures ? "FAIL" : "ok", failures);
    return failures ? 1 : 0;
}
