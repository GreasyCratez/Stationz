// st_params.h - Stationz: every parameter, in permanent order, and the conversion between them and a PresetDef.
// SPDX-License-Identifier: MIT
//
// Order (permanent once released; append only):
//   0          Volume (master, dB; the host nudges parameter 0 on load, so it does nothing else)
//   1..        PERFORM: ROM slot + preset number (pick a preset), the 16 real-time knobs A..P, arp on/latch,
//              master transpose / bend / tempo / voices, the edit-layer select (the touch pages' layer tabs)
//   then       PRESET: name-less common part: tuning, 12 preset cords, arp (18), FX (16)
//   then       LAYER 1..4: 155 each (general 31, filter 3, 3 envelopes x 13, 2 LFOs x 5, 24 cords x 3)
//   then       EDIT: 155 more, the same fields again: the touch pages and Q-Links show these, and the plugin keeps them
//              equal to the layer chosen with Edit Layer (like the original's one edit view for all four layers)
// Parameter ids: "l<n>_<field>" for layers, "pc<n>_s/d/a" for preset cords, others plain.
//
// The engine reads the whole set into a PresetDef once per block (paramsToPreset), so every value is live.
// Picking a preset writes a PresetDef into the parameters (presetToParams) and reports them to the host.
#pragma once

#include "mpc_plugin.h"
#include "st_common.h"
#include "st_cords.h"
#include "st_filter.h"
#include "st_fx.h"
#include "st_mod.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace st {

inline const char* const kTunings[] = {"Equal", "Just C", "Vallotti", "19-Tone", "Gamelan", "Just C2", "Just C-min",
                                       "Just C3", "Werckmeister3", "Kirnberger", "Scarlatti", "Repeat Octave"};
constexpr int kNumTunings = 12;
inline const char* const kArpModes[] = {"Up", "Down", "Up/Down", "Fwd Assign", "Bkwd Assign", "Fwd/Bkwd", "Random",
                                        "Pattern"};
inline const char* const kArpNotes[] = {"1/32", "1/16t", "1/32d", "1/16", "1/8t", "1/16d", "1/8", "1/4t", "1/8d",
                                        "1/4", "1/2t", "1/4d", "1/2", "1/1t", "1/2d", "1/1", "2/1t", "1/1d", "2/1",
                                        "4/1"};
constexpr int kNumArpNotes = 20;
inline const char* const kSolo[] = {"Off", "Multi Trig", "Melody Last", "Melody Low", "Melody High", "Synth Last",
                                    "Synth Low", "Synth High", "Fingered Glide"};
inline const char* const kSubmix[] = {"Main", "Sub 1", "Sub 2"};
inline const char* const kEnvModes[] = {"Factory", "Time", "Tempo"};
inline const char* const kLfoSync[] = {"Key Sync", "Free Run"};
inline const char* const kEnvNames[3] = {"V", "F", "A"};
inline const char* const kStageNames[6] = {"A1", "A2", "D1", "D2", "R1", "R2"};

struct LayerIdx
{
    int instSlot, inst, volume, pan, submix, keyLo, keyLoFade, keyHi, keyHiFade, velLo, velLoFade, velHi, velHiFade;
    int rtLo, rtLoFade, rtHi, rtHiFade, coarse, fine, chorus, chorusWidth, transpose, nonTranspose, bend, glideRate;
    int glideCurve, loop, startDelay, startOffset, solo, group;
    int filterType, filterFreq, filterQ;
    int envMode[3], envRate[3][6], envLevel[3][6];
    int lfoRate[2], lfoShape[2], lfoDelay[2], lfoVar[2], lfoSync[2];
    int cordSrc[kLayerCords], cordDst[kLayerCords], cordAmt[kLayerCords];
};

struct ParamIdx
{
    int volume, romSlot, presetNum, knob[kNumKnobs], arpOn, arpLatch, transpose, bendRange, tempo, voices, editLayer;
    int browse, loadSlot, loadGo, rescan, status, status2;
    int tuning, pcSrc[kPresetCords], pcDst[kPresetCords], pcAmt[kPresetCords];
    int arpMode, arpPattern, arpNote, arpVel, arpGate, arpExtCount, arpExtInt, arpSync, arpPreDelay, arpDuration;
    int arpPostDelay, arpRecycle, arpKbdThru, arpKeyLo, arpKeyHi, arpSpeed;
    int fxAAlg, fxADecay, fxADamp, fxBtoA, fxASend[4], fxBAlg, fxBFeedback, fxBLfoRate, fxBDelay, fxBSend[4];
    LayerIdx layer[kNumLayers];
    LayerIdx edit;          // the touch pages' layer controls: a copy of layer[Edit Layer], kept in step by the plugin
    int count;
};

constexpr int kLayerParams = 155;   // parameters per layer, contiguous from LayerIdx::instSlot
constexpr int kNumArpPatterns = 32;    // original patterns (st_arp.h)

// Builds the parameter list; `add` is the plugin's addParam. Returns the index map.
template <class AddFn>
inline ParamIdx buildParams(AddFn add)
{
    using namespace mpc;
    ParamIdx P{};
    auto choices = [](const char* const* names, int n) { std::vector<std::string> v; for (int i = 0; i < n; ++i) v.emplace_back(names[i]); return v; };
    auto cordChoices = [](const CordId* t, int n) { std::vector<std::string> v; for (int i = 0; i < n; ++i) v.emplace_back(t[i].name); return v; };
    char id[24], nm[40];

    P.volume = add(floatParam("volume", "Volume", -48.0f, 6.0f, 0.0f, "dB", 1));
    P.romSlot = add(intParam("rom", "ROM Slot", 1, kNumSlots, 1));
    P.presetNum = add(intParam("preset", "Preset", 0, 1023, 0));
    for (int k = 0; k < kNumKnobs; ++k)
    {
        std::snprintf(id, sizeof id, "knob_%c", 'a' + k);
        std::snprintf(nm, sizeof nm, "Knob %c", 'A' + k);
        P.knob[k] = add(intParam(id, nm, 0, 127, 64));
    }
    P.arpOn = add(boolParam("arp", "Arp", false));
    P.arpLatch = add(boolParam("arp_latch", "Arp Latch", false));
    P.transpose = add(intParam("transpose", "Transpose", -36, 36, 0, "st"));
    P.bendRange = add(intParam("bend", "Bend Range", 0, 12, 2, "st"));
    P.tempo = add(floatParam("tempo", "Tempo", 40.0f, 240.0f, 120.0f, "BPM", 1));
    P.voices = add(intParam("voices", "Voices", 8, kMaxVoices, 32));
    P.editLayer = add(choiceParam("edit_layer", "Edit Layer", {"Layer 1", "Layer 2", "Layer 3", "Layer 4"}, 0));
    P.browse = add(intParam("browse", "Bank File", 0, 511, 0));
    P.loadSlot = add(intParam("load_slot", "Load To Slot", 2, kNumSlots, 2));
    P.loadGo = add(boolParam("load", "Load Bank", false));
    P.rescan = add(boolParam("rescan", "Rescan Drives", false));
    P.status = add(intParam("status", "Status", 0, 1000, 0));

    P.tuning = add(choiceParam("tuning", "Tuning", choices(kTunings, kNumTunings), 0));
    for (int c = 0; c < kPresetCords; ++c)
    {
        std::snprintf(id, sizeof id, "pc%d_s", c + 1); std::snprintf(nm, sizeof nm, "PCord %d Src", c + 1);
        P.pcSrc[c] = add(choiceParam(id, nm, cordChoices(kPresetSrc, kNumPresetSrc), 0));
        std::snprintf(id, sizeof id, "pc%d_d", c + 1); std::snprintf(nm, sizeof nm, "PCord %d Dst", c + 1);
        P.pcDst[c] = add(choiceParam(id, nm, cordChoices(kPresetDst, kNumPresetDst), 0));
        std::snprintf(id, sizeof id, "pc%d_a", c + 1); std::snprintf(nm, sizeof nm, "PCord %d Amt", c + 1);
        P.pcAmt[c] = add(intParam(id, nm, -100, 100, 0, "%"));
    }
    P.arpMode = add(choiceParam("arp_mode", "Arp Mode", choices(kArpModes, 8), 0));
    P.arpPattern = add(intParam("arp_pattern", "Arp Pattern", 1, kNumArpPatterns, 1));
    P.arpNote = add(choiceParam("arp_note", "Arp Note", choices(kArpNotes, kNumArpNotes), 3));
    P.arpVel = add(intParam("arp_vel", "Arp Velocity", 0, 127, 0));
    P.arpGate = add(intParam("arp_gate", "Arp Gate", 1, 100, 50, "%"));
    P.arpExtCount = add(intParam("arp_ext", "Arp Ext Count", 0, 15, 0));
    P.arpExtInt = add(intParam("arp_int", "Arp Ext Intvl", 1, 16, 12, "st"));
    P.arpSync = add(choiceParam("arp_sync", "Arp Sync", {"Key Sync", "Quantized"}, 1));
    P.arpPreDelay = add(intParam("arp_pre", "Arp Pre-Delay", 0, 19, 0));
    P.arpDuration = add(intParam("arp_dur", "Arp Duration", 0, 19, 0));
    P.arpPostDelay = add(intParam("arp_post", "Arp Post-Delay", 0, 19, 0));
    P.arpRecycle = add(boolParam("arp_recycle", "Arp Recycle", false));
    P.arpKbdThru = add(boolParam("arp_thru", "Arp Kbd Thru", false));
    P.arpKeyLo = add(intParam("arp_lo", "Arp Key Low", 0, 127, 0));
    P.arpKeyHi = add(intParam("arp_hi", "Arp Key High", 0, 127, 127));
    P.arpSpeed = add(choiceParam("arp_speed", "Arp Speed", {"4X", "2X", "1X", "1/2X", "1/4X"}, 2));

    std::vector<std::string> fxa, fxb;
    for (int i = 0; i < kNumFxA; ++i) fxa.emplace_back(kFxANames[i]);
    for (int i = 0; i < kNumFxB; ++i) fxb.emplace_back(kFxBNames[i]);
    P.fxAAlg = add(choiceParam("fxa", "FX A", fxa, 1));
    P.fxADecay = add(intParam("fxa_decay", "FX A Decay", 0, 90, 50));
    P.fxADamp = add(intParam("fxa_damp", "FX A HF Damp", 0, 127, 64));
    P.fxBtoA = add(intParam("fxb_to_a", "FX B > A", 0, 100, 0, "%"));
    for (int s = 0; s < 4; ++s)
    {
        std::snprintf(id, sizeof id, "fxa_send%d", s + 1); std::snprintf(nm, sizeof nm, "FX A Send %d", s + 1);
        P.fxASend[s] = add(intParam(id, nm, 0, 100, s == 0 ? 20 : 0, "%"));
    }
    P.fxBAlg = add(choiceParam("fxb", "FX B", fxb, 1));
    P.fxBFeedback = add(intParam("fxb_fb", "FX B Feedback", 0, 127, 0));
    P.fxBLfoRate = add(intParam("fxb_rate", "FX B LFO Rate", 0, 127, 20));
    P.fxBDelay = add(intParam("fxb_delay", "FX B Delay", 0, 127, 0));
    for (int s = 0; s < 4; ++s)
    {
        std::snprintf(id, sizeof id, "fxb_send%d", s + 1); std::snprintf(nm, sizeof nm, "FX B Send %d", s + 1);
        P.fxBSend[s] = add(intParam(id, nm, 0, 100, s == 0 ? 10 : 0, "%"));
    }

    std::vector<std::string> ftypes, lfoShapes;
    for (int i = 0; i < kNumFilterTypes; ++i) ftypes.emplace_back(kFilterTypes[i].name);
    for (int i = 0; i < kNumLfoShapes; ++i) lfoShapes.emplace_back(kLfoShapes[i]);
    // One layer's 155 parameters. L = 0..3: "l<n>_<field>" / "L<n> <label>". L = 4: the edit set, "e_<field>" / "Layer <label>".
    auto buildLayer = [&](LayerIdx& X, int L)
    {
        const int n = L + 1;
        const bool ed = L == kNumLayers;
        auto I = [&](const char* f, const char* label, int lo, int hi, int def, const char* unit = "")
        {
            if (ed) { std::snprintf(id, sizeof id, "e_%s", f); std::snprintf(nm, sizeof nm, "Layer %s", label); }
            else { std::snprintf(id, sizeof id, "l%d_%s", n, f); std::snprintf(nm, sizeof nm, "L%d %s", n, label); }
            return add(intParam(id, nm, lo, hi, def, unit));
        };
        auto C = [&](const char* f, const char* label, std::vector<std::string> ch, int def)
        {
            if (ed) { std::snprintf(id, sizeof id, "e_%s", f); std::snprintf(nm, sizeof nm, "Layer %s", label); }
            else { std::snprintf(id, sizeof id, "l%d_%s", n, f); std::snprintf(nm, sizeof nm, "L%d %s", n, label); }
            return add(choiceParam(id, nm, std::move(ch), def));
        };
        X.instSlot = I("rom", "Inst ROM", 1, kNumSlots, 1);
        X.inst = I("inst", "Instrument", -1, 4095, (L == 0 || ed) ? 0 : -1);
        X.volume = I("vol", "Volume", -96, 10, 0, "dB");
        X.pan = I("pan", "Pan", -64, 63, 0);
        X.submix = C("submix", "Submix", choices(kSubmix, 3), 0);
        X.keyLo = I("key_lo", "Key Low", 0, 127, 0);
        X.keyLoFade = I("key_lof", "Key Low Fade", 0, 127, 0);
        X.keyHi = I("key_hi", "Key High", 0, 127, 127);
        X.keyHiFade = I("key_hif", "Key High Fade", 0, 127, 0);
        X.velLo = I("vel_lo", "Vel Low", 0, 127, 0);
        X.velLoFade = I("vel_lof", "Vel Low Fade", 0, 127, 0);
        X.velHi = I("vel_hi", "Vel High", 0, 127, 127);
        X.velHiFade = I("vel_hif", "Vel High Fade", 0, 127, 0);
        X.rtLo = I("rt_lo", "RT Low", 0, 127, 0);
        X.rtLoFade = I("rt_lof", "RT Low Fade", 0, 127, 0);
        X.rtHi = I("rt_hi", "RT High", 0, 127, 127);
        X.rtHiFade = I("rt_hif", "RT High Fade", 0, 127, 0);
        X.coarse = I("coarse", "Coarse Tune", -36, 36, 0, "st");
        X.fine = I("fine", "Fine Tune", -64, 64, 0, "ct");
        X.chorus = I("chorus", "Chorus", 0, 100, 0, "%");
        X.chorusWidth = I("chorus_w", "Chorus Width", 0, 100, 100, "%");
        X.transpose = I("xpose", "Transpose", -36, 36, 0, "st");
        X.nonTranspose = I("nontr", "Non-Transpose", 0, 1, 0);
        X.bend = I("bend", "Bend Range", -1, 12, -1, "st");
        X.glideRate = I("glide", "Glide Rate", 0, 127, 0);
        X.glideCurve = I("glide_c", "Glide Curve", 0, 8, 0);
        X.loop = I("loop", "Sample Loop", 0, 1, 1);
        X.startDelay = I("sdelay", "Start Delay", 0, 127, 0);
        X.startOffset = I("soffset", "Start Offset", 0, 127, 0);
        X.solo = C("solo", "Solo Mode", choices(kSolo, 9), 0);
        X.group = I("group", "Assign Group", 0, 23, 0);
        X.filterType = C("ftype", "Filter", ftypes, 0);
        X.filterFreq = I("ffreq", "Filter Freq", 0, 255, 255);
        X.filterQ = I("fq", "Filter Q", 0, 127, 0);
        for (int e = 0; e < 3; ++e)
        {
            char f[16], lab[24];
            std::snprintf(f, sizeof f, "%senv_mode", kEnvNames[e]); std::snprintf(lab, sizeof lab, "%sEnv Mode", kEnvNames[e]);
            X.envMode[e] = C(f, lab, choices(kEnvModes, 3), 0);
            for (int s = 0; s < 6; ++s)
            {
                static const int8_t defLevel[6] = {100, 100, 100, 100, 0, 0};
                static const int8_t defRate[3][6] = {{0, 0, 0, 0, 40, 0}, {0, 0, 60, 60, 50, 0}, {0, 0, 60, 60, 50, 0}};
                std::snprintf(f, sizeof f, "%se_%sr", kEnvNames[e], kStageNames[s]);
                std::snprintf(lab, sizeof lab, "%sEnv %s Rate", kEnvNames[e], kStageNames[s]);
                X.envRate[e][s] = I(f, lab, 0, 127, defRate[e][s]);
                std::snprintf(f, sizeof f, "%se_%sl", kEnvNames[e], kStageNames[s]);
                std::snprintf(lab, sizeof lab, "%sEnv %s Level", kEnvNames[e], kStageNames[s]);
                X.envLevel[e][s] = I(f, lab, e == 0 ? 0 : -100, 100, defLevel[s], "%");
            }
        }
        for (int o = 0; o < 2; ++o)
        {
            char f[16], lab[24];
            std::snprintf(f, sizeof f, "lfo%d_rate", o + 1); std::snprintf(lab, sizeof lab, "LFO%d Rate", o + 1);
            X.lfoRate[o] = I(f, lab, 0, 127, 64);
            std::snprintf(f, sizeof f, "lfo%d_shape", o + 1); std::snprintf(lab, sizeof lab, "LFO%d Shape", o + 1);
            X.lfoShape[o] = C(f, lab, lfoShapes, kLfoTriangle);
            std::snprintf(f, sizeof f, "lfo%d_delay", o + 1); std::snprintf(lab, sizeof lab, "LFO%d Delay", o + 1);
            X.lfoDelay[o] = I(f, lab, 0, 127, 0);
            std::snprintf(f, sizeof f, "lfo%d_var", o + 1); std::snprintf(lab, sizeof lab, "LFO%d Variation", o + 1);
            X.lfoVar[o] = I(f, lab, 0, 100, 0, "%");
            std::snprintf(f, sizeof f, "lfo%d_sync", o + 1); std::snprintf(lab, sizeof lab, "LFO%d Sync", o + 1);
            X.lfoSync[o] = C(f, lab, choices(kLfoSync, 2), 0);
        }
        for (int c = 0; c < kLayerCords; ++c)
        {
            char f[16], lab[24];
            std::snprintf(f, sizeof f, "c%d_s", c + 1); std::snprintf(lab, sizeof lab, "Cord %d Src", c + 1);
            X.cordSrc[c] = C(f, lab, cordChoices(kLayerSrc, kNumLayerSrc), 0);
            std::snprintf(f, sizeof f, "c%d_d", c + 1); std::snprintf(lab, sizeof lab, "Cord %d Dst", c + 1);
            X.cordDst[c] = C(f, lab, cordChoices(kLayerDst, kNumLayerDst), 0);
            std::snprintf(f, sizeof f, "c%d_a", c + 1); std::snprintf(lab, sizeof lab, "Cord %d Amt", c + 1);
            X.cordAmt[c] = I(f, lab, -100, 100, 0, "%");
        }
    };
    for (int L = 0; L < kNumLayers; ++L) buildLayer(P.layer[L], L);
    buildLayer(P.edit, kNumLayers);   // appended after everything (parameter order is permanent)
    P.status2 = add(intParam("status2", "Status Detail", 0, 1000, 0));   // the status's second line (31 characters a line)
    return P;
}

// ---- PresetDef <-> parameter values ---------------------------------------------------------------------------
// `get(i)` / `set(i, v)` read and write plain parameter values.

template <class Get>
inline void paramsToPreset(const ParamIdx& P, Get get, PresetDef& d)
{
    auto gi = [&](int i) { return (int)std::lround(get(i)); };
    d.tuning = (uint8_t)gi(P.tuning);
    for (int c = 0; c < kPresetCords; ++c)
    {
        d.cords[c].src = kPresetSrc[clampi(gi(P.pcSrc[c]), 0, kNumPresetSrc - 1)].hw;
        d.cords[c].dst = kPresetDst[clampi(gi(P.pcDst[c]), 0, kNumPresetDst - 1)].hw;
        d.cords[c].amt = (int16_t)gi(P.pcAmt[c]);
    }
    ArpDef& a = d.arp;
    a.on = (uint8_t)gi(P.arpOn); a.latch = (uint8_t)gi(P.arpLatch);
    a.mode = (uint8_t)gi(P.arpMode); a.pattern = (int16_t)(gi(P.arpPattern) - 1); a.note = (uint8_t)gi(P.arpNote);
    a.vel = (uint8_t)gi(P.arpVel); a.gate = (uint8_t)gi(P.arpGate); a.extCount = (uint8_t)gi(P.arpExtCount);
    a.extInt = (uint8_t)gi(P.arpExtInt); a.sync = (uint8_t)gi(P.arpSync); a.preDelay = (uint8_t)gi(P.arpPreDelay);
    a.duration = (uint8_t)gi(P.arpDuration); a.postDelay = (uint8_t)gi(P.arpPostDelay);
    a.recycle = (uint8_t)gi(P.arpRecycle); a.kbdThru = (uint8_t)gi(P.arpKbdThru);
    a.keyLo = (uint8_t)gi(P.arpKeyLo); a.keyHi = (uint8_t)gi(P.arpKeyHi); a.speed = (int8_t)(2 - gi(P.arpSpeed));
    FxDef& f = d.fx;
    f.aAlg = (uint8_t)gi(P.fxAAlg); f.aDecay = (uint8_t)gi(P.fxADecay); f.aDamp = (uint8_t)gi(P.fxADamp);
    f.aToB = (uint8_t)gi(P.fxBtoA);
    f.bAlg = (uint8_t)gi(P.fxBAlg); f.bFeedback = (uint8_t)gi(P.fxBFeedback); f.bLfoRate = (uint8_t)gi(P.fxBLfoRate);
    f.bDelay = (uint8_t)gi(P.fxBDelay);
    for (int s = 0; s < 4; ++s) { f.aSend[s] = (uint8_t)gi(P.fxASend[s]); f.bSend[s] = (uint8_t)gi(P.fxBSend[s]); }
    for (int L = 0; L < kNumLayers; ++L)
    {
        const LayerIdx& X = P.layer[L];
        LayerDef& l = d.layer[L];
        const int inst = gi(X.inst);
        l.instrument = inst < 0 ? -1 : makeInstrument(clampi(gi(X.instSlot) - 1, 0, kNumSlots - 1), inst);
        l.volume = (int8_t)gi(X.volume); l.pan = (int8_t)gi(X.pan); l.submix = (uint8_t)gi(X.submix);
        l.keyLo = (uint8_t)gi(X.keyLo); l.keyLoFade = (uint8_t)gi(X.keyLoFade);
        l.keyHi = (uint8_t)gi(X.keyHi); l.keyHiFade = (uint8_t)gi(X.keyHiFade);
        l.velLo = (uint8_t)gi(X.velLo); l.velLoFade = (uint8_t)gi(X.velLoFade);
        l.velHi = (uint8_t)gi(X.velHi); l.velHiFade = (uint8_t)gi(X.velHiFade);
        l.rtLo = (uint8_t)gi(X.rtLo); l.rtLoFade = (uint8_t)gi(X.rtLoFade);
        l.rtHi = (uint8_t)gi(X.rtHi); l.rtHiFade = (uint8_t)gi(X.rtHiFade);
        l.coarse = (int8_t)gi(X.coarse); l.fine = (int8_t)gi(X.fine);
        l.chorus = (uint8_t)gi(X.chorus); l.chorusWidth = (uint8_t)gi(X.chorusWidth);
        l.transpose = (int8_t)gi(X.transpose); l.nonTranspose = (uint8_t)gi(X.nonTranspose);
        l.bendRange = (int8_t)gi(X.bend); l.glideRate = (uint8_t)gi(X.glideRate); l.glideCurve = (uint8_t)gi(X.glideCurve);
        l.loop = (uint8_t)gi(X.loop); l.delay = (uint8_t)gi(X.startDelay); l.startOffset = (uint8_t)gi(X.startOffset);
        l.soloMode = (uint8_t)gi(X.solo); l.group = (uint8_t)gi(X.group);
        l.filterType = (uint8_t)gi(X.filterType); l.filterFreq = (uint8_t)gi(X.filterFreq); l.filterQ = (uint8_t)gi(X.filterQ);
        for (int e = 0; e < 3; ++e)
        {
            l.env[e].mode = (uint8_t)gi(X.envMode[e]);
            for (int s = 0; s < 6; ++s)
            {
                l.env[e].rate[s] = (uint8_t)gi(X.envRate[e][s]);
                l.env[e].level[s] = (int8_t)gi(X.envLevel[e][s]);
            }
        }
        for (int o = 0; o < 2; ++o)
        {
            l.lfo[o].rate = (uint8_t)gi(X.lfoRate[o]); l.lfo[o].shape = (uint8_t)gi(X.lfoShape[o]);
            l.lfo[o].delay = (uint8_t)gi(X.lfoDelay[o]); l.lfo[o].variation = (uint8_t)gi(X.lfoVar[o]);
            l.lfo[o].sync = (uint8_t)gi(X.lfoSync[o]);
        }
        for (int c = 0; c < kLayerCords; ++c)
        {
            l.cords[c].src = kLayerSrc[clampi(gi(X.cordSrc[c]), 0, kNumLayerSrc - 1)].hw;
            l.cords[c].dst = kLayerDst[clampi(gi(X.cordDst[c]), 0, kNumLayerDst - 1)].hw;
            l.cords[c].amt = (int16_t)gi(X.cordAmt[c]);
        }
    }
}

// Writes a preset's values (not Volume, ROM slot, preset number, knobs that the preset leaves alone, arp on/latch).
template <class Set>
inline void presetToParams(const ParamIdx& P, const PresetDef& d, Set set)
{
    for (int k = 0; k < kNumKnobs; ++k) if (d.knobInit[k] >= 0) set(P.knob[k], (float)d.knobInit[k]);
    set(P.arpOn, (float)d.arp.on); set(P.arpLatch, (float)d.arp.latch);
    set(P.tuning, (float)d.tuning);
    for (int c = 0; c < kPresetCords; ++c)
    {
        set(P.pcSrc[c], (float)cordIndexOf(kPresetSrc, d.cords[c].src));
        set(P.pcDst[c], (float)cordIndexOf(kPresetDst, d.cords[c].dst));
        set(P.pcAmt[c], (float)d.cords[c].amt);
    }
    const ArpDef& a = d.arp;
    set(P.arpMode, a.mode); set(P.arpPattern, (float)(a.pattern + 1)); set(P.arpNote, a.note); set(P.arpVel, a.vel);
    set(P.arpGate, a.gate); set(P.arpExtCount, a.extCount); set(P.arpExtInt, a.extInt); set(P.arpSync, a.sync);
    set(P.arpPreDelay, a.preDelay); set(P.arpDuration, a.duration); set(P.arpPostDelay, a.postDelay);
    set(P.arpRecycle, a.recycle); set(P.arpKbdThru, a.kbdThru); set(P.arpKeyLo, a.keyLo); set(P.arpKeyHi, a.keyHi);
    set(P.arpSpeed, (float)(2 - a.speed));
    const FxDef& f = d.fx;
    set(P.fxAAlg, f.aAlg); set(P.fxADecay, f.aDecay); set(P.fxADamp, f.aDamp); set(P.fxBtoA, f.aToB);
    set(P.fxBAlg, f.bAlg); set(P.fxBFeedback, f.bFeedback); set(P.fxBLfoRate, f.bLfoRate); set(P.fxBDelay, f.bDelay);
    for (int s = 0; s < 4; ++s) { set(P.fxASend[s], f.aSend[s]); set(P.fxBSend[s], f.bSend[s]); }
    for (int L = 0; L < kNumLayers; ++L)
    {
        const LayerIdx& X = P.layer[L];
        const LayerDef& l = d.layer[L];
        set(X.instSlot, (float)(l.instrument < 0 ? 1 : instrumentSlot(l.instrument) + 1));
        set(X.inst, (float)(l.instrument < 0 ? -1 : instrumentIndex(l.instrument)));
        set(X.volume, l.volume); set(X.pan, l.pan); set(X.submix, l.submix);
        set(X.keyLo, l.keyLo); set(X.keyLoFade, l.keyLoFade); set(X.keyHi, l.keyHi); set(X.keyHiFade, l.keyHiFade);
        set(X.velLo, l.velLo); set(X.velLoFade, l.velLoFade); set(X.velHi, l.velHi); set(X.velHiFade, l.velHiFade);
        set(X.rtLo, l.rtLo); set(X.rtLoFade, l.rtLoFade); set(X.rtHi, l.rtHi); set(X.rtHiFade, l.rtHiFade);
        set(X.coarse, l.coarse); set(X.fine, l.fine); set(X.chorus, l.chorus); set(X.chorusWidth, l.chorusWidth);
        set(X.transpose, l.transpose); set(X.nonTranspose, l.nonTranspose); set(X.bend, l.bendRange);
        set(X.glideRate, l.glideRate); set(X.glideCurve, l.glideCurve); set(X.loop, l.loop);
        set(X.startDelay, l.delay); set(X.startOffset, l.startOffset); set(X.solo, l.soloMode); set(X.group, l.group);
        set(X.filterType, l.filterType); set(X.filterFreq, l.filterFreq); set(X.filterQ, l.filterQ);
        for (int e = 0; e < 3; ++e)
        {
            set(X.envMode[e], l.env[e].mode);
            for (int s = 0; s < 6; ++s) { set(X.envRate[e][s], l.env[e].rate[s]); set(X.envLevel[e][s], l.env[e].level[s]); }
        }
        for (int o = 0; o < 2; ++o)
        {
            set(X.lfoRate[o], l.lfo[o].rate); set(X.lfoShape[o], l.lfo[o].shape); set(X.lfoDelay[o], l.lfo[o].delay);
            set(X.lfoVar[o], l.lfo[o].variation); set(X.lfoSync[o], l.lfo[o].sync);
        }
        for (int c = 0; c < kLayerCords; ++c)
        {
            set(X.cordSrc[c], (float)cordIndexOf(kLayerSrc, l.cords[c].src));
            set(X.cordDst[c], (float)cordIndexOf(kLayerDst, l.cords[c].dst));
            set(X.cordAmt[c], (float)l.cords[c].amt);
        }
    }
}

} // namespace st
