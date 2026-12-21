// st_presets.h - Stationz: the factory presets of the built-in Station ROM (slot 1). All original.
// SPDX-License-Identifier: MIT
//
// The instruments are the folders of Content/ROM in sorted order (tools/make_content.py); kInst* below names them.
// Every preset sets up the 16 real-time knobs the same way, so the Q-Links mean the same thing on every preset:
//   A Filter Freq   B Filter Q     C Filter Env amount   D Attack
//   E Decay         F Release      G LFO 1 Rate          H Vibrato (LFO 1 -> Pitch)
//   I FX A send     J FX B send    K Pan spread           L Sample Start
//   M Chorus        N Glide         O Arp Gate            P Arp Rate
// Knobs are 0..127 sources (as on the hardware); a preset's own sound is with the knobs at their initial values.
#pragma once

#include "st_common.h"
#include "st_cords.h"
#include "st_filter.h"
#include "st_mod.h"

#include <cstring>
#include <vector>

namespace st {

enum : int
{
    kInstSaw = 0, kInstSquare, kInstPulse25, kInstPulse10, kInstSine, kInstTriangle, kInstSupersaw, kInstSyncLead,
    kInstPwmString, kInstBrass, kInstBell, kInstEPiano, kInstFmBass, kInstRubberBass, kInstSubBass, kInstAcidBass,
    kInstOrgan, kInstOrganPerc, kInstChoir, kInstGlassPad, kInstStringPad, kInstPluck, kInstMallet, kInstClav,
    kInstVoxHit, kInstOrchHit, kInstNoise, kInstPinkNoise, kInstWind, kInstZap, kInstKickBoom, kInstKickPunch,
    kInstSnareTight, kInstSnareFat, kInstClap, kInstRim, kInstHatClosed, kInstHatOpen, kInstHatPedal, kInstCrash,
    kInstRide, kInstTomLow, kInstTomMid, kInstTomHi, kInstCowbell, kInstShaker, kInstConga, kInstClave,
    kInstTambourine, kInstScratch, kInstRiser, kInstStationKit, kNumBuiltinInst
};

inline int filterByName(const char* name)
{
    for (int i = 0; i < kNumFilterTypes; ++i) if (std::strcmp(kFilterTypes[i].name, name) == 0) return i;
    return kFilterOff;
}

namespace presets_detail {

struct Builder
{
    PresetDef d;
    int nLayers = 0;
    int cordN[kNumLayers] = {0, 0, 0, 0};
    int pcordN = 0;

    explicit Builder(const char* name)
    {
        std::strncpy(d.name, name, 16);
        d.name[16] = 0;
        for (LayerDef& l : d.layer) l.instrument = -1;
        d.fx = FxDef();
    }
    LayerDef& L(int i) { return d.layer[i]; }
    int layer(int inst, int keyLo = 0, int keyHi = 127, int velLo = 0, int velHi = 127)
    {
        const int i = nLayers++;
        LayerDef& l = d.layer[i];
        l = LayerDef();
        l.instrument = makeInstrument(0, inst);
        l.keyLo = (uint8_t)keyLo; l.keyHi = (uint8_t)keyHi; l.velLo = (uint8_t)velLo; l.velHi = (uint8_t)velHi;
        env(i, 0, 0, 0, 100, 30);
        env(i, 1, 0, 0, 100, 30);
        env(i, 2, 0, 0, 100, 30);
        l.filterType = (uint8_t)kFilterOff;
        l.filterFreq = 255;
        l.lfo[0] = LfoDef{(uint8_t)kLfoTriangle, 0, 72, 30, 0};
        l.lfo[1] = LfoDef{(uint8_t)kLfoSine, 1, 40, 0, 0};
        cord(i, kSrcVelN, kDstAmpVol, 25);          // softer keys play softer
        cord(i, kSrcLfo1C, kDstPitch, 0);            // cord 1: vibrato, its amount set by the mod wheel (cord 2)
        cord(i, kSrcModWl, kDstCordAmt0 + 1, 8);
        return i;
    }
    // Rate/level envelope from attack / decay / sustain % / release rates.
    void env(int i, int e, int atk, int dcy, int sus, int rel) { env6(i, e, atk, 100, 0, 100, dcy, sus, 0, sus, rel, 0, 0, 0); }
    void env6(int i, int e, int a1r, int a1l, int a2r, int a2l, int d1r, int d1l, int d2r, int d2l, int r1r, int r1l, int r2r, int r2l)
    {
        EnvDef& v = d.layer[i].env[e];
        const int r[6] = {a1r, a2r, d1r, d2r, r1r, r2r}, lv[6] = {a1l, a2l, d1l, d2l, r1l, r2l};
        for (int s = 0; s < 6; ++s) { v.rate[s] = (uint8_t)r[s]; v.level[s] = (int8_t)lv[s]; }
    }
    void filter(int i, const char* name, int freq, int q) { LayerDef& l = d.layer[i]; l.filterType = (uint8_t)filterByName(name); l.filterFreq = (uint8_t)freq; l.filterQ = (uint8_t)q; }
    void cord(int i, int src, int dst, int amt)
    {
        if (cordN[i] >= kLayerCords) return;
        d.layer[i].cords[cordN[i]++] = Cord{(int16_t)src, (int16_t)dst, (int16_t)amt};
    }
    void pcord(int src, int dst, int amt) { if (pcordN < kPresetCords) d.cords[pcordN++] = Cord{(int16_t)src, (int16_t)dst, (int16_t)amt}; }
    void fx(int aAlg, int aDecay, int aSend, int bAlg, int bFb, int bSend)
    {
        d.fx.aAlg = (uint8_t)aAlg; d.fx.aDecay = (uint8_t)aDecay; d.fx.aSend[0] = (uint8_t)aSend;
        d.fx.bAlg = (uint8_t)bAlg; d.fx.bFeedback = (uint8_t)bFb; d.fx.bSend[0] = (uint8_t)bSend;
    }
    // The house knob layout on every layer (see the file comment). Filter knobs start at 64 and are compensated so
    // the preset's own filter setting is what you hear with the knob there.
    PresetDef finish()
    {
        static const int16_t K[kNumKnobs] = {kSrcMidiA, kSrcMidiB, kSrcMidiC, kSrcMidiD, kSrcMidiE, kSrcMidiF, kSrcMidiG, kSrcMidiH,
                                             kSrcMidiI, kSrcMidiJ, kSrcMidiK, kSrcMidiL, kSrcMidiM, kSrcMidiN, kSrcMidiO, kSrcMidiP};
        for (int i = 0; i < nLayers; ++i)
        {
            LayerDef& l = d.layer[i];
            if (l.filterType != kFilterOff)
            {
                cord(i, K[0], kDstFilFreq, 50);   // +-25 % of the range around the preset's own value
                l.filterFreq = (uint8_t)clampi((int)l.filterFreq - 32, 0, 255);
                cord(i, K[1], kDstFilRes, 40);
                l.filterQ = (uint8_t)clampi((int)l.filterQ - 20, 0, 127);
                cord(i, K[2], kDstCordAmt0 + 3, 60);     // cord 4 (FEnv -> FilFreq, added by the preset) amount
            }
            cord(i, K[3], kDstVEnvAtk, -60);
            cord(i, K[4], kDstVEnvDcy, -60);
            cord(i, K[5], kDstVEnvRls, -60);
            cord(i, K[6], kDstLfo1Rt, 60);
            cord(i, K[7], kDstCordAmt0 + 1, 15);
            cord(i, K[10], kDstAmpPan, i % 2 ? 60 : -60);
            cord(i, K[11], kDstSStart, 100);
            cord(i, K[12], kDstChorusAmt, 80);
            cord(i, K[13], kDstGlide, -100);
        }
        pcord(K[8], kPDstFxA1, 100);
        pcord(K[9], kPDstFxB1, 100);
        pcord(K[14], kPDstArpGate, 100);
        pcord(K[15], kPDstArpRate, 100);
        // Knob start positions: filter knobs centred (compensated above), the rest at 0 (= no change).
        for (int k = 0; k < kNumKnobs; ++k) d.knobInit[k] = 0;
        d.knobInit[0] = 64; d.knobInit[1] = 64; d.knobInit[2] = 0;
        // The envelope knobs push times shorter with -60: start them in the middle so both ways work.
        d.knobInit[3] = 0; d.knobInit[4] = 0; d.knobInit[5] = 0;
        d.knobInit[14] = 0; d.knobInit[15] = 0;
        return d;
    }
};

} // namespace presets_detail

// FX algorithm numbers used below (index into st_fx.h's lists; 0 = none).
inline std::vector<PresetDef> makeFactoryPresets()
{
    using presets_detail::Builder;
    std::vector<PresetDef> v;

    { Builder b("Station Saw Lead");
      int l = b.layer(kInstSaw); int m = b.layer(kInstSquare);
      b.filter(l, "Classic", 150, 50); b.filter(m, "Classic", 150, 50);
      b.env(l, 1, 0, 70, 20, 40); b.env(m, 1, 0, 70, 20, 40);
      b.cord(l, kSrcFEnvP, kDstFilFreq, 40); b.cord(m, kSrcFEnvP, kDstFilFreq, 40);
      b.L(m).coarse = -12; b.L(m).volume = -8; b.L(l).chorus = 20;
      b.env(l, 0, 0, 0, 100, 40); b.env(m, 0, 0, 0, 100, 40);
      b.fx(2, 40, 18, 21, 50, 20); v.push_back(b.finish()); }

    { Builder b("Hoover Sweep");
      int l = b.layer(kInstSupersaw); int m = b.layer(kInstPwmString);
      b.filter(l, "MegaSweepz", 160, 60); b.filter(m, "Swept2>1oct", 140, 70);
      b.cord(l, kSrcFEnvP, kDstFilFreq, 30); b.cord(m, kSrcFEnvP, kDstFilFreq, 30);
      b.env(l, 1, 20, 90, 30, 50); b.env(m, 1, 20, 90, 30, 50);
      b.L(l).glideRate = 30; b.L(m).glideRate = 30; b.L(m).coarse = -12;
      b.L(l).chorus = 40; b.fx(3, 55, 20, 2, 30, 25); v.push_back(b.finish()); }

    { Builder b("Acid Line");
      int l = b.layer(kInstAcidBass);
      b.filter(l, "BassBox", 95, 100); b.L(l).volume = 4;
      b.env(l, 1, 0, 50, 0, 30); b.cord(l, kSrcFEnvP, kDstFilFreq, 55); b.cord(l, kSrcVelP, kDstFilFreq, 20);
      b.L(l).soloMode = 2; b.L(l).glideRate = 40; b.L(l).transpose = -12;
      b.env(l, 0, 0, 0, 100, 20);
      b.d.arp.on = 0; b.d.arp.mode = 7; b.d.arp.pattern = 6; b.d.arp.note = 3;
      b.fx(7, 30, 10, 21, 70, 25); v.push_back(b.finish()); }

    { Builder b("Phatt Sub Bass");
      int l = b.layer(kInstSubBass); int m = b.layer(kInstRubberBass);
      b.filter(m, "Smooth", 120, 20); b.env(m, 1, 0, 60, 30, 30); b.cord(m, kSrcFEnvP, kDstFilFreq, 40);
      b.L(l).transpose = -12; b.L(m).transpose = -12; b.L(m).volume = -6;
      b.env(l, 0, 0, 0, 100, 25); b.env(m, 0, 0, 80, 60, 25);
      b.fx(1, 20, 0, 0, 0, 0); v.push_back(b.finish()); }

    { Builder b("FM Keys Bright");
      int l = b.layer(kInstEPiano); int m = b.layer(kInstBell, 0, 127, 90, 127);
      b.L(m).velLoFade = 30; b.L(m).volume = -10;
      b.env(l, 0, 0, 85, 0, 55); b.env(m, 0, 0, 75, 0, 50);
      b.cord(l, kSrcLfo2C, kDstAmpPan, 30);
      b.fx(5, 50, 20, 1, 20, 25); v.push_back(b.finish()); }

    { Builder b("Glass Atmos");
      int l = b.layer(kInstGlassPad); int m = b.layer(kInstChoir);
      b.filter(l, "Smooth", 200, 10); b.filter(m, "Aah-Ay-Eeh", 100, 60);
      b.cord(m, kSrcLfo2P, kDstFilFreq, 50); b.L(m).lfo[1] = LfoDef{(uint8_t)kLfoTriangle, 1, 18, 0, 0};
      b.env(l, 0, 60, 0, 100, 75); b.env(m, 0, 70, 0, 100, 75);
      b.L(l).chorus = 50; b.L(m).volume = -6;
      b.fx(8, 75, 40, 16, 20, 30); v.push_back(b.finish()); }

    { Builder b("Vowel Morph Pad");
      int l = b.layer(kInstPwmString);
      b.filter(l, "Ooh-To-Aah", 60, 80);
      b.L(l).lfo[0] = LfoDef{(uint8_t)kLfoSine, 1, 25, 0, 0};
      b.cord(l, kSrcLfo1P, kDstFilFreq, 60);
      b.env(l, 0, 55, 0, 100, 70); b.L(l).chorus = 35;
      b.fx(7, 70, 35, 16, 20, 25); v.push_back(b.finish()); }

    { Builder b("Rave Organ");
      int l = b.layer(kInstOrgan); int m = b.layer(kInstOrganPerc);
      b.env(l, 0, 0, 0, 100, 10); b.env(m, 0, 0, 55, 0, 10); b.L(m).volume = -4;
      b.filter(l, "KlubKlassi", 200, 30);
      b.fx(2, 30, 12, 25, 40, 30); v.push_back(b.finish()); }

    { Builder b("Super Stab");
      int l = b.layer(kInstSupersaw); int m = b.layer(kInstOrchHit, 0, 127, 100, 127);
      b.filter(l, "Millennium", 180, 40); b.env(l, 1, 0, 50, 0, 20); b.cord(l, kSrcFEnvP, kDstFilFreq, 35);
      b.env(l, 0, 0, 60, 0, 30); b.L(m).volume = -6; b.L(m).velLoFade = 20;
      b.fx(4, 45, 22, 0, 0, 0); v.push_back(b.finish()); }

    { Builder b("Sync Screamer");
      int l = b.layer(kInstSyncLead);
      b.filter(l, "FuzziBox", 160, 50);
      b.cord(l, kSrcModWl, kDstFilFreq, 40); b.L(l).soloMode = 5; b.L(l).glideRate = 25;
      b.env(l, 0, 0, 0, 100, 35);
      b.fx(37, 45, 20, 3, 40, 20); v.push_back(b.finish()); }

    { Builder b("Pluck Delay");
      int l = b.layer(kInstPluck); int m = b.layer(kInstMallet);
      b.filter(l, "Classic", 190, 30); b.L(m).volume = -8; b.L(m).coarse = 12;
      b.fx(8, 45, 30, 0, 0, 0); v.push_back(b.finish()); }

    { Builder b("Station Kit");
      int l = b.layer(kInstStationKit);
      b.env(l, 0, 0, 0, 100, 40); b.L(l).loop = 0;
      b.fx(1, 25, 8, 0, 0, 0); v.push_back(b.finish()); }

    { Builder b("Brass Section");
      int l = b.layer(kInstBrass); int m = b.layer(kInstSaw);
      b.filter(l, "Classic", 130, 20); b.filter(m, "Classic", 120, 20);
      b.env(l, 1, 30, 70, 50, 40); b.env(m, 1, 30, 70, 50, 40);
      b.cord(l, kSrcFEnvP, kDstFilFreq, 45); b.cord(m, kSrcFEnvP, kDstFilFreq, 45);
      b.env(l, 0, 25, 0, 100, 40); b.env(m, 0, 25, 0, 100, 40); b.L(m).fine = 8; b.L(m).volume = -6;
      b.fx(6, 50, 22, 16, 0, 15); v.push_back(b.finish()); }

    { Builder b("String Machine");
      int l = b.layer(kInstStringPad); int m = b.layer(kInstPwmString);
      b.filter(l, "Smooth", 170, 0); b.filter(m, "PhazeShift1", 120, 60);
      b.cord(m, kSrcLfo2P, kDstFilFreq, 40); b.L(m).lfo[1] = LfoDef{(uint8_t)kLfoTriangle, 1, 10, 0, 0};
      b.env(l, 0, 50, 0, 100, 65); b.env(m, 0, 50, 0, 100, 65); b.L(l).chorus = 60;
      b.fx(9, 60, 30, 17, 0, 30); v.push_back(b.finish()); }

    { Builder b("Wah Clav");
      int l = b.layer(kInstClav);
      b.filter(l, "EarBender", 140, 70); b.L(l).volume = 10; b.cord(l, kSrcVelP, kDstFilFreq, 40); b.env(l, 1, 0, 40, 0, 20);
      b.cord(l, kSrcFEnvP, kDstFilFreq, 40); b.env(l, 0, 0, 70, 40, 20);
      b.fx(1, 25, 12, 25, 30, 20); v.push_back(b.finish()); }

    { Builder b("Mallet Arp");
      b.layer(kInstMallet); int m = b.layer(kInstBell);
      b.L(m).volume = -10; b.L(m).coarse = 12;
      b.d.arp.on = 1; b.d.arp.mode = 2; b.d.arp.note = 3; b.d.arp.extCount = 1; b.d.arp.extInt = 12; b.d.arp.gate = 60;
      b.fx(37, 50, 30, 1, 20, 20); v.push_back(b.finish()); }

    { Builder b("Trance Gate Pad");
      int l = b.layer(kInstSupersaw);
      b.filter(l, "Classic", 190, 30); b.env(l, 0, 0, 0, 100, 30); b.L(l).chorus = 30;
      b.d.arp.on = 1; b.d.arp.mode = 7; b.d.arp.pattern = 7; b.d.arp.note = 3; b.d.arp.gate = 80;
      b.fx(3, 60, 25, 21, 60, 25); v.push_back(b.finish()); }

    { Builder b("Talk Box Bass");
      int l = b.layer(kInstFmBass);
      b.filter(l, "TalkingHedz", 40, 80); b.env(l, 1, 10, 60, 20, 30); b.cord(l, kSrcFEnvP, kDstFilFreq, 70);
      b.L(l).soloMode = 2; b.L(l).glideRate = 20; b.L(l).transpose = -12; b.L(l).volume = 6; b.env(l, 0, 0, 0, 100, 25);
      b.fx(1, 20, 8, 0, 0, 0); v.push_back(b.finish()); }

    { Builder b("Space Choir");
      int l = b.layer(kInstChoir); int m = b.layer(kInstWind);
      b.filter(l, "UbuOrator", 120, 60); b.cord(l, kSrcLfo1P, kDstFilFreq, 30);
      b.L(l).lfo[0] = LfoDef{(uint8_t)kLfoSine, 1, 20, 0, 0};
      b.env(l, 0, 60, 0, 100, 80); b.env(m, 0, 80, 0, 100, 80); b.L(m).volume = -14;
      b.fx(10, 85, 45, 18, 0, 25); v.push_back(b.finish()); }

    { Builder b("Ring Mod Bell");
      int l = b.layer(kInstBell); int m = b.layer(kInstSine);
      b.filter(l, "DeadRinger", 150, 90); b.L(m).coarse = 19; b.L(m).volume = -12;
      b.env(l, 0, 0, 90, 0, 60); b.env(m, 0, 0, 70, 0, 50);
      b.fx(8, 70, 30, 0, 0, 0); v.push_back(b.finish()); }

    { Builder b("Square Chip Lead");
      int l = b.layer(kInstPulse25);
      b.L(l).soloMode = 2; b.L(l).lfo[0] = LfoDef{(uint8_t)kLfoPatOctaves, 1, 90, 0, 0};
      b.cord(l, kSrcModWl, kDstPitch, 0); b.env(l, 0, 0, 0, 100, 25);
      b.fx(7, 35, 20, 0, 0, 0); v.push_back(b.finish()); }

    { Builder b("Flanged Noise FX");
      int l = b.layer(kInstPinkNoise);
      b.filter(l, "AngelzHairz", 40, 80); b.L(l).lfo[0] = LfoDef{(uint8_t)kLfoTriangle, 1, 30, 0, 0};
      b.cord(l, kSrcLfo1P, kDstFilFreq, 90); b.env(l, 0, 40, 0, 100, 60); b.L(l).volume = -6;
      b.fx(10, 80, 35, 9, 80, 30); v.push_back(b.finish()); }

    { Builder b("Zap Kit Riser");
      int l = b.layer(kInstZap, 0, 63); int m = b.layer(kInstRiser, 64, 127);
      b.L(l).loop = 0; b.L(m).loop = 0; b.env(l, 0, 0, 0, 100, 50); b.env(m, 0, 0, 0, 100, 50);
      b.filter(m, "ZoomPeaks", 100, 70); b.cord(m, kSrcKeyP, kDstFilFreq, 60);
      b.fx(4, 60, 30, 9, 50, 25); v.push_back(b.finish()); }

    { Builder b("Init Preset");
      b.layer(kInstSaw);
      b.fx(0, 50, 0, 0, 0, 0); v.push_back(b.finish()); }

    return v;
}

} // namespace st
