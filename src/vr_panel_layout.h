// E045: layout of the VR panel (shared by the plain renderer in vr_panel.cpp and the skinned one in vr_panel_skin.cpp).
#pragma once
#include <Windows.h>
#include "vr_panel.h"
namespace vrpanel {
struct Box { int element; RECT r; };
// Two columns: left x 16..568 (locomotion), right x 584..1136 (view and settings file).
// Walking direction: only "Game" and "Head" (user after e31-hmd2; VrAimMode=2 stays reachable through the INI).
inline const Box kOptions[2] = {{OptGame, {16, 150, 284, 232}}, {OptHead, {300, 150, 568, 232}}};
inline const RECT kHeader{0, 0, Width, HeaderHeight};
inline const RECT kBody{0, HeaderHeight + 6, Width, ExpandedHeight};
inline const RECT kAimLabel{28, 96, 556, 144};
inline const RECT kFooter{28, 238, 556, 282};
inline const RECT kSpeedLabel{28, 292, 556, 340};
inline const RECT kSpeedBar{16, 346, 568, 416};
inline const RECT kSnapLabel{28, 426, 556, 474};
inline const Box kSnap[4] = {{SnapOff, {16, 480, 145, 554}}, {Snap30, {157, 480, 286, 554}}, {Snap45, {298, 480, 427, 554}}, {Snap60, {439, 480, 568, 554}}};
inline const RECT kTurnLabel{28, 564, 556, 612};
inline const RECT kTurnBar{16, 618, 568, 688};
inline const RECT kFoveaLabel{596, 96, 1124, 144};
inline const Box kFovea[3] = {{FovOff, {584, 150, 760, 232}}, {FovFixed, {772, 150, 948, 232}}, {FovEye, {960, 150, 1136, 232}}};
inline const RECT kFoveaStatus{596, 238, 1124, 282};
inline const RECT kScreenLabel{596, 292, 1124, 340};
inline const Box kScreen[4] = {{ScreenFirst, {584, 346, 713, 416}}, {ScreenFirst + 1, {725, 346, 854, 416}},
                        {ScreenFirst + 2, {866, 346, 995, 416}}, {ScreenLast, {1007, 346, 1136, 416}}};
inline const RECT kViewLabel{596, 426, 1124, 474};
inline const RECT kRecentreBox{584, 480, 1136, 554};
inline const RECT kSaveStatus{596, 564, 1124, 612};
inline const RECT kResetBox{584, 618, 1136, 688};
inline const RECT kSharpLabel{28, 698, 556, 746};
inline const Box kSharp[5] = {{SharpFirst, {16, 752, 120, 826}}, {SharpFirst + 1, {128, 752, 232, 826}}, {SharpFirst + 2, {240, 752, 344, 826}},
                       {SharpFirst + 3, {352, 752, 456, 826}}, {SharpLast, {464, 752, 568, 826}}};
inline const RECT kVigLabel{596, 698, 1124, 746};
inline const Box kVig[3] = {{VigOff, {584, 752, 762, 826}}, {VigLow, {774, 752, 952, 826}}, {VigHigh, {964, 752, 1136, 826}}};
inline const RECT kResLabel{28, 838, 296, 912};
inline const Box kRes[6] = {{ResFirst, {300, 842, 434, 908}}, {ResFirst + 1, {442, 842, 576, 908}}, {ResFirst + 2, {584, 842, 718, 908}},
                           {ResFirst + 3, {726, 842, 860, 908}}, {ResFirst + 4, {868, 842, 1002, 908}}, {ResLast, {1010, 842, 1136, 908}}};
inline const RECT kAaLabel{28, 924, 296, 998};
inline const Box kAa[4] = {{AaOff, {300, 928, 400, 994}}, {AaFxaa, {406, 928, 506, 994}}, {AaTaa, {512, 928, 612, 994}}, {AaDlaa, {618, 928, 718, 994}}};   // E086: + DLAA
// E066 Quality mode second display period: Repeat (engine frame again) / Synth (txfg frame), right of the AA row.
// E068: third button Extrap (extrapolated txfg frame); label and buttons narrower.
inline const RECT kFgLabel{726, 924, 846, 998};
inline const Box kFg[4] = {{FgRepeat, {848, 928, 917, 994}}, {FgSynth, {921, 928, 990, 994}},
                           {FgExtrap, {994, 928, 1063, 994}}, {FgAuto, {1067, 928, 1136, 994}}};
// E078 colour boost row (under the anti-aliasing row).
inline const RECT kColLabel{28, 1008, 296, 1082};
inline const Box kCol[3] = {{ColOff, {300, 1012, 434, 1078}}, {ColSoft, {442, 1012, 576, 1078}}, {ColVivid, {584, 1012, 718, 1078}}};
// E079 posture Standing / Seated, right of the colour row.
inline const Box kPos[2] = {{PosStand, {734, 1012, 930, 1078}}, {PosSeat, {940, 1012, 1136, 1078}}};
// E086 DLAA preset (Low = F, High = K) and Halton Jitter (Off / On), under the colour row.
inline const RECT kDlssLabel{28, 1090, 296, 1164};
inline const Box kDlss[2] = {{DlssLow, {300, 1094, 434, 1160}}, {DlssHigh, {442, 1094, 576, 1160}}};
inline const RECT kJitLabel{596, 1090, 726, 1164};
inline const Box kJit[2] = {{JitterOff, {734, 1094, 930, 1160}}, {JitterOn, {940, 1094, 1136, 1160}}};
inline const RECT kAreaLabel{28,1172,540,1246};
inline const Box kArea[3] = {{DlaaToggle,{544,1176,720,1242}}, {DlaaLess,{740,1176,846,1242}}, {DlaaMore,{1028,1176,1136,1242}}};
inline const RECT kPercent{846,1176,1028,1242};
inline const RECT kControlsBox{16, 1258, 1136, 1332};
// E049 Controls page: tilt input row. E073: rows moved up 30 px (binding list packed tighter) for the upscaler row.
inline const RECT kTiltLabel{40, 712, 560, 760};
inline const Box kTilt[2] = {{TiltStick, {584, 704, 852, 770}}, {TiltHand, {868, 704, 1136, 770}}};
// E064 Controls page: adaptive triggers and haptics strength rows (under the tilt row).
inline const RECT kTrigLabel{40, 786, 560, 834};
inline const Box kTrig[2] = {{TrigOff, {584, 778, 852, 844}}, {TrigOn, {868, 778, 1136, 844}}};
inline const RECT kHapLabel{40, 860, 560, 908};
inline const Box kHap[4] = {{HapFirst, {584, 852, 713, 918}}, {HapFirst + 1, {725, 852, 854, 918}}, {HapFirst + 2, {866, 852, 995, 918}}, {HapLast, {1007, 852, 1136, 918}}};
// E073 Controls page: txfg upscaler Off / 0.67 / 0.5 (applies at the next start).
inline const RECT kUpsLabel{40, 934, 560, 982};
inline const Box kUps[3] = {{UpsOff, {584, 926, 760, 992}}, {UpsQuality, {772, 926, 948, 992}}, {UpsPerf, {960, 926, 1136, 992}}};
// E085 Controls page: canted eye cameras Off / On, under the upscaler row; two-line label with the comfort hint.
inline const RECT kCantLabel{40, 998, 572, 1088};
inline const Box kCant[2] = {{CantOff, {584, 1006, 852, 1072}}, {CantOn, {868, 1006, 1136, 1072}}};
// D034 Controls page: left-handed mode and swap sticks Off / On, under the canted row.
inline const RECT kHandLabel{40, 1090, 572, 1144};
inline const Box kHand[2] = {{HandOff, {584, 1084, 852, 1150}}, {HandOn, {868, 1084, 1136, 1150}}};
inline const RECT kSwapLabel{40, 1168, 572, 1222};
inline const Box kSwap[2] = {{SwapOff, {584, 1162, 852, 1228}}, {SwapOn, {868, 1162, 1136, 1228}}};
inline constexpr int kSliderCells = SpeedLast - SpeedFirst + 1;   // 50..200 % in 10 % cells (walk and turn)
static_assert(TurnLast - TurnFirst + 1 == kSliderCells, "turn slider cells");
inline RECT Cell(const RECT& bar, int i)
{
    const int w = bar.right - bar.left;
    return {bar.left + w * i / kSliderCells, bar.top, bar.left + w * (i + 1) / kSliderCells, bar.bottom};
}
}
