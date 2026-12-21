// st_cords.h - Stationz: the patch cord sources and destinations, with the hardware's own numbers.
// SPDX-License-Identifier: MIT
//
// Numbers and names follow the hardware maker's published MIDI SysEx specification (the layer and preset
// cord lists), so a preset written for that hardware maps one to one.
// Parameters store a list position (the choice index); kLayerSrc[i].hw is the hardware number.
// MidiM..MidiP (ids 44..47) are ours: the hardware's knobs M-P, which that cord list does not name.
//
// Scaling of a cord (amount -100..+100 %) at full amount, our reading where the manual gives no number:
//   Pitch 12 semitones, FinePtch 1 semitone, Glide x4 rate, FilFreq the whole 0..255 range, FilRes the whole Q range,
//   AmpVol 48 dB, AmpPan full left/right, AmpXfd the whole real-time crossfade range, envelope rates x16 / /16,
//   LFO rates x8 / /8, SStart the whole sample start range, ChrsAmt 100 %, cord amounts +-100 %.
#pragma once

#include <cstdint>

namespace st {

struct CordId { int16_t hw; const char* name; };

// Sources, in the hardware's order of numbers. Value ranges: "+" 0..1, "~" -1..+1, "<" -1..0.
enum : int16_t
{
    kSrcOff = 0, kSrcXfdRnd = 4, kSrcKeyP = 8, kSrcKeyC = 9, kSrcVelP = 10, kSrcVelC = 11, kSrcVelN = 12,
    kSrcRlsVel = 13, kSrcGate = 14, kSrcPitWl = 16, kSrcModWl = 17, kSrcPress = 18, kSrcPedal = 19,
    kSrcMidiA = 20, kSrcMidiB = 21, kSrcFtSw1 = 22, kSrcFtSw2 = 23, kSrcFt1FF = 24, kSrcFt2FF = 25,
    kSrcMidiVl = 26, kSrcMidiPn = 27, kSrcMidiC = 32, kSrcMidiD, kSrcMidiE, kSrcMidiF, kSrcMidiG, kSrcMidiH,
    kSrcThumb = 38, kSrcThmFF = 39, kSrcMidiI = 40, kSrcMidiJ, kSrcMidiK, kSrcMidiL, kSrcMidiM, kSrcMidiN,
    kSrcMidiO, kSrcMidiP, kSrcKeyGld = 48,
    kSrcVEnvP = 72, kSrcVEnvC = 73, kSrcVEnvN = 74, kSrcFEnvP = 80, kSrcFEnvC = 81, kSrcFEnvN = 82,
    kSrcAEnvP = 88, kSrcAEnvC = 89, kSrcAEnvN = 90, kSrcLfo1C = 96, kSrcLfo1P = 97, kSrcWhite = 98, kSrcPink = 99,
    kSrcKRand1 = 100, kSrcKRand2 = 101, kSrcLfo2C = 104, kSrcLfo2P = 105, kSrcLag0In = 106, kSrcLag0 = 107,
    kSrcLag1In = 108, kSrcLag1 = 109, kSrcPLagOut = 128, kSrcPRampOut = 129,
    kSrcClkDWhole = 144, kSrcClkWhole, kSrcClkHalf, kSrcClkQtr, kSrcClk8th, kSrcClk16th, kSrcClkOctal, kSrcClkQuad,
    kSrcDC = 160, kSrcSum = 161, kSrcSwitch = 162, kSrcAbs = 163, kSrcDiode = 164, kSrcFlipFlop = 165,
    kSrcQuantize = 166, kSrcGain4X = 167
};

enum : int16_t
{
    kDstOff = 0, kDstKeySust = 8, kDstFinePitch = 47, kDstPitch = 48, kDstGlide = 49, kDstChorusAmt = 50,
    kDstChorusItd = 51, kDstSStart = 52, kDstSLoop = 53, kDstSRetrig = 54, kDstFilFreq = 56, kDstFilRes = 57,
    kDstAmpVol = 64, kDstAmpPan = 65, kDstAmpXfd = 66,
    kDstVEnvRts = 72, kDstVEnvAtk, kDstVEnvDcy, kDstVEnvRls, kDstFEnvRts = 80, kDstFEnvAtk, kDstFEnvDcy, kDstFEnvRls,
    kDstFEnvTrig = 86, kDstAEnvRts = 88, kDstAEnvAtk, kDstAEnvDcy, kDstAEnvRls, kDstAEnvTrig = 94,
    kDstLfo1Rt = 96, kDstLfo1Trig = 97, kDstLfo2Rt = 104, kDstLfo2Trig = 105, kDstLag0In = 106, kDstLag1In = 108,
    kDstSum = 161, kDstSwitch, kDstAbs, kDstDiode, kDstFlipFlop, kDstQuantize, kDstGain4X,
    kDstCordAmt0 = 168   // ..191 = cord 0..23 amount
};

// Preset cord destinations.
enum : int16_t
{
    kPDstOff = 0, kPDstFxA1 = 1, kPDstFxA2, kPDstFxA3, kPDstFxA4, kPDstFxB1, kPDstFxB2, kPDstFxB3, kPDstFxB4,
    kPDstArpRate = 96, kPDstArpExt, kPDstArpVel, kPDstArpGate, kPDstArpIntvl,
    kPDstBeatsVel1 = 112, kPDstBeatsXps1 = 116, kPDstBeatsBusy = 120, kPDstBeatsVari = 121,
    kPDstPLagIn = 128, kPDstPLagAmt = 129, kPDstPRampRt = 131
};

inline const CordId kLayerSrc[] = {
    {0, "Off"}, {4, "XfdRnd"}, {8, "Key+"}, {9, "Key~"}, {10, "Vel+"}, {11, "Vel~"}, {12, "Vel<"}, {13, "RlsVel"},
    {14, "Gate"}, {16, "PitWl"}, {17, "ModWl"}, {18, "Press"}, {19, "Pedal"}, {20, "MidiA"}, {21, "MidiB"},
    {32, "MidiC"}, {33, "MidiD"}, {34, "MidiE"}, {35, "MidiF"}, {36, "MidiG"}, {37, "MidiH"}, {40, "MidiI"},
    {41, "MidiJ"}, {42, "MidiK"}, {43, "MidiL"}, {44, "MidiM"}, {45, "MidiN"}, {46, "MidiO"}, {47, "MidiP"},
    {22, "FtSw1"}, {23, "FtSw2"}, {24, "Ft1FF"}, {25, "Ft2FF"}, {26, "MidiVl"}, {27, "MidiPn"}, {38, "Thumb"},
    {39, "ThmFF"}, {48, "KeyGld"}, {72, "VEnv+"}, {73, "VEnv~"}, {74, "VEnv<"}, {80, "FEnv+"}, {81, "FEnv~"},
    {82, "FEnv<"}, {88, "AEnv+"}, {89, "AEnv~"}, {90, "AEnv<"}, {96, "Lfo1~"}, {97, "Lfo1+"}, {104, "Lfo2~"},
    {105, "Lfo2+"}, {98, "White"}, {99, "Pink"}, {100, "kRand1"}, {101, "kRand2"}, {106, "Lag0in"}, {107, "Lag0"},
    {108, "Lag1in"}, {109, "Lag1"}, {128, "PLagOut"}, {129, "PRampOut"}, {144, "Clk2Wh"}, {145, "ClkWhl"},
    {146, "ClkHlf"}, {147, "ClkQtr"}, {148, "Clk8th"}, {149, "Clk16th"}, {150, "ClkOct"}, {151, "ClkQuad"},
    {160, "DC"}, {161, "Sum"}, {162, "Switch"}, {163, "Abs"}, {164, "Diode"}, {165, "FlipFlop"}, {166, "Quantiz"},
    {167, "Gain4X"}};
constexpr int kNumLayerSrc = (int)(sizeof(kLayerSrc) / sizeof(kLayerSrc[0]));

inline const CordId kLayerDst[] = {
    {0, "Off"}, {8, "KeySust"}, {47, "FinePtch"}, {48, "Pitch"}, {49, "Glide"}, {50, "ChrsAmt"}, {51, "ChrsITD"},
    {52, "SStart"}, {53, "SLoop"}, {54, "SRetrig"}, {56, "FilFreq"}, {57, "FilRes"}, {64, "AmpVol"}, {65, "AmpPan"},
    {66, "AmpXfd"}, {72, "VEnvRts"}, {73, "VEnvAtk"}, {74, "VEnvDcy"}, {75, "VEnvRls"}, {80, "FEnvRts"},
    {81, "FEnvAtk"}, {82, "FEnvDcy"}, {83, "FEnvRls"}, {86, "FEnvTrig"}, {88, "AEnvRts"}, {89, "AEnvAtk"},
    {90, "AEnvDcy"}, {91, "AEnvRls"}, {94, "AEnvTrig"}, {96, "Lfo1Rt"}, {97, "Lfo1Trig"}, {104, "Lfo2Rt"},
    {105, "Lfo2Trig"}, {106, "Lag0in"}, {108, "Lag1in"}, {161, "Sum"}, {162, "Switch"}, {163, "Abs"},
    {164, "Diode"}, {165, "FlipFlop"}, {166, "Quantize"}, {167, "Gain4X"},
    {168, "C01Amt"}, {169, "C02Amt"}, {170, "C03Amt"}, {171, "C04Amt"}, {172, "C05Amt"}, {173, "C06Amt"},
    {174, "C07Amt"}, {175, "C08Amt"}, {176, "C09Amt"}, {177, "C10Amt"}, {178, "C11Amt"}, {179, "C12Amt"},
    {180, "C13Amt"}, {181, "C14Amt"}, {182, "C15Amt"}, {183, "C16Amt"}, {184, "C17Amt"}, {185, "C18Amt"},
    {186, "C19Amt"}, {187, "C20Amt"}, {188, "C21Amt"}, {189, "C22Amt"}, {190, "C23Amt"}, {191, "C24Amt"}};
constexpr int kNumLayerDst = (int)(sizeof(kLayerDst) / sizeof(kLayerDst[0]));

inline const CordId kPresetSrc[] = {
    {0, "Off"}, {16, "PitWl"}, {17, "ModWl"}, {18, "Press"}, {19, "Pedal"}, {20, "MidiA"}, {21, "MidiB"},
    {32, "MidiC"}, {33, "MidiD"}, {34, "MidiE"}, {35, "MidiF"}, {36, "MidiG"}, {37, "MidiH"}, {40, "MidiI"},
    {41, "MidiJ"}, {42, "MidiK"}, {43, "MidiL"}, {44, "MidiM"}, {45, "MidiN"}, {46, "MidiO"}, {47, "MidiP"},
    {22, "FtSw1"}, {23, "FtSw2"}, {24, "Ft1FF"}, {25, "Ft2FF"}, {26, "MidiVl"}, {27, "MidiPn"}, {160, "DC"}};
constexpr int kNumPresetSrc = (int)(sizeof(kPresetSrc) / sizeof(kPresetSrc[0]));

inline const CordId kPresetDst[] = {
    {0, "Off"}, {1, "FxA Send1"}, {2, "FxA Send2"}, {3, "FxA Send3"}, {4, "FxA Send4"}, {5, "FxB Send1"},
    {6, "FxB Send2"}, {7, "FxB Send3"}, {8, "FxB Send4"}, {96, "ArpRate"}, {97, "ArpExten"}, {98, "ArpVel"},
    {99, "ArpGate"}, {100, "ArpIntvl"}, {112, "BtsVelG1"}, {113, "BtsVelG2"}, {114, "BtsVelG3"}, {115, "BtsVelG4"},
    {116, "BtsXpsG1"}, {117, "BtsXpsG2"}, {118, "BtsXpsG3"}, {119, "BtsXpsG4"}, {120, "BtsBusy"}, {121, "BtsVari"},
    {128, "PLagIn"}, {129, "PLagAmt"}, {131, "PRampRt"}};
constexpr int kNumPresetDst = (int)(sizeof(kPresetDst) / sizeof(kPresetDst[0]));

template <int N>
inline int cordIndexOf(const CordId (&t)[N], int hw)
{
    for (int i = 0; i < N; ++i) if (t[i].hw == hw) return i;
    return 0;
}

} // namespace st
