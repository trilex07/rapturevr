// E064 controller feedback policy (pure, no Windows/XR; tests/haptics_smoke.cpp covers it at L1).
//
// (1) PSVR2 Sense adaptive triggers through the user's PSVR2 Toolkit (src/psvr2_triggers.cpp): a light resistance on
//     the interact trigger (right trigger, E047/E049 mapping: R2 = interact = A) only while the game shows its
//     interaction prompt in head-tracked gameplay; off in menus, the VR panel, loading, videos and cutscenes.
// (2) A short, soft vibration of both controllers (OpenXR xrApplyHapticFeedback) when a memory scene (the glowing
//     "light people" Track View sequences, VO_SEQ_*) starts; optionally a short vibration effect in both triggers.
//
// TriggerCommand is the toolkit's 56-byte command layout (mode, 4 bytes padding, 48 bytes of parameters; modes 0 off,
// 1 feedback, 2 weapon, 3 vibration). Our own definition of the values (PSVR2 Toolkit C API, Bnuuy Solutions, MIT);
// method reference: Tiny Tina VR / BL3VR psvr2_triggers.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>

namespace haptics {
struct TriggerCommand {
    int32_t mode{0};
    uint8_t padding[4]{};
    uint8_t data[48]{};
    bool operator==(const TriggerCommand& o) const { return mode == o.mode && std::memcmp(data, o.data, sizeof data) == 0; }
    bool operator!=(const TriggerCommand& o) const { return !(*this == o); }
};
static_assert(sizeof(TriggerCommand) == 56, "PSVR2 Toolkit trigger command is 56 bytes");

inline int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
inline TriggerCommand TriggerOff() { return {}; }
// Continuous resistance from `position` (0..9 of the travel) with `strength` (0..8).
inline TriggerCommand TriggerFeedback(int position, int strength)
{
    TriggerCommand c;
    c.mode = 1;
    c.data[0] = static_cast<uint8_t>(Clamp(position, 0, 9));
    c.data[1] = static_cast<uint8_t>(Clamp(strength, 0, 8));
    return c;
}
// Vibration from `position` (0..9), amplitude 0..8, frequency in Hz (1..255).
inline TriggerCommand TriggerVibration(int position, int amplitude, int frequency)
{
    TriggerCommand c;
    c.mode = 3;
    c.data[0] = static_cast<uint8_t>(Clamp(position, 0, 9));
    c.data[1] = static_cast<uint8_t>(Clamp(amplitude, 0, 8));
    c.data[2] = static_cast<uint8_t>(Clamp(frequency, 1, 255));
    return c;
}

// Haptics strength (panel "Haptics", INI/file VrHaptics): 0 off, 1 light (default), 2 medium, 3 strong.
constexpr int HapticsOff = 0, HapticsLight = 1, HapticsMedium = 2, HapticsStrong = 3;

// What the render thread knows this frame.
struct State {
    bool triggersOn{true};   // panel "Adaptive triggers" (VrAdaptiveTriggers)
    int strength{HapticsLight};
    bool focused{};          // XR session focused (input reaches us)
    bool gameplay{};         // this frame is head-tracked gameplay (projection layer, E041 frame class 0)
    bool cutscene{};         // E041 cutscene rule active
    bool pointer{};          // the laser is on the menu / VR panel (right trigger clicks there)
    bool prompt{};           // the game shows its interaction prompt (E048 four-dot / E049 kind 1)
};

// Interact-trigger resistance strength per haptics strength (light = 2, medium = 3, strong = 4; 0 = off).
inline int TriggerStrength(int strength) { return strength <= 0 ? 0 : Clamp(strength + 1, 2, 4); }
constexpr int kInteractPosition = 3;   // resistance starts at 3/9 of the travel: light, the click stays easy

// Right trigger (interact): light feedback only while the prompt is up in gameplay.
inline TriggerCommand InteractTrigger(const State& s)
{
    if (!s.triggersOn || s.strength <= 0 || !s.focused || !s.gameplay || s.cutscene || s.pointer || !s.prompt) return TriggerOff();
    return TriggerFeedback(kInteractPosition, TriggerStrength(s.strength));
}
// Why the trigger is off (log text); "" when on.
inline const char* OffReason(const State& s)
{
    if (!s.triggersOn) return "option off";
    if (s.strength <= 0) return "haptics off";
    if (!s.focused) return "not focused";
    if (s.cutscene) return "cutscene";
    if (!s.gameplay) return "menu/loading/screen";
    if (s.pointer) return "laser on menu";
    if (!s.prompt) return "no prompt";
    return "";
}

// One controller pulse (OpenXR XrHapticVibration): amplitude 0..1, duration in ms; frequency unspecified.
struct Pulse {
    float amplitude{};
    int durationMs{};
    bool active() const { return amplitude > 0 && durationMs > 0; }
};
// Memory scene start: one soft pulse per hand, no continuous buzz.
inline Pulse MemoryPulse(int strength)
{
    switch (strength) {
    case HapticsLight: return {0.25f, 180};
    case HapticsMedium: return {0.4f, 220};
    case HapticsStrong: return {0.6f, 260};
    default: return {};
    }
}
// Optional trigger vibration at a memory start (MemoryTriggerVibration=1): both triggers, for kMemoryTriggerMs.
constexpr int kMemoryTriggerMs = 600;
inline TriggerCommand MemoryTrigger(int strength)
{
    if (strength <= 0) return TriggerOff();
    return TriggerVibration(2, Clamp(strength + 1, 2, 4), 40);
}

// Is this Track View sequence a memory scene? Prefix match (INI MemorySequencePrefix, default "VO_SEQ_").
inline bool IsMemorySequence(const char* name, const char* prefix)
{
    if (!name || !prefix || !*prefix) return false;
    return std::strncmp(name, prefix, std::strlen(prefix)) == 0;
}

// Edge filter for memory pulses: one pulse per started memory sequence, at most one per `minGapMs` (several
// sequences can start together), nothing while the start is outside gameplay (loading a save mid-scene).
class MemoryEdge {
public:
    explicit MemoryEdge(unsigned minGapMs = 8000) : gap_(minGapMs) {}
    // `startSerial` grows by one per detected memory-sequence start (movie watcher); `nowMs` monotonic.
    bool Take(unsigned long long startSerial, unsigned long long nowMs, bool allowed)
    {
        if (startSerial == seen_) return false;
        seen_ = startSerial;
        if (!allowed) return false;
        if (last_ && nowMs - last_ < gap_) return false;
        last_ = nowMs ? nowMs : 1;
        return true;
    }
private:
    unsigned gap_;
    unsigned long long seen_{}, last_{};
};
}
