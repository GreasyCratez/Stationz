// st_filter.h - Stationz: the 51 filter types of a hardware-style ROM player, built from scratch.
// SPDX-License-Identifier: MIT
//
// The hardware maker's coefficient data is not public, so none of it is used here. Every type is OUR OWN design, named
// after the hardware's list and shaped by the hardware's one-line descriptions and
// the Freq/Q ranges of the published specification. Plain biquad formulas are the textbook ones (RBJ audio-EQ cookbook shapes);
// nothing is copied from any code base (no GPL).
//
// Engine: a cascade of up to 6 biquad sections (transposed direct form II, float, stereo). setParams() stores the
// hardware controls; the next process() recomputes the section coefficients once (trig/pow at control rate only)
// and then moves linearly from the old to the new coefficients across the block, which cannot go unstable (the
// stability region of a biquad is a convex triangle in (a1, a2)). A type change zeroes the state. A non-finite or
// runaway state resets the filter and mutes that block. A fixed per-type trim keeps the worst-case peak gain of
// every type at about +11 dB or less (measured by tests/filter_test.cpp over a dense Freq x Q grid).
//
// Controls: Freq 0..255, Q 0..127 (r = Q/127, t = Freq/255).
//   How each class is built, and what is OUR GUESS:
//   LPF  Classic/Smooth/Steeper are 4/2/6-pole Butterworth cascades; Q raises the Q of the last sections so the
//        gain at the cutoff rises to about +10 dB (self-limiting: never more). Cutoff in Hz follows the spec's
//        "Filter Table 1" shape (57 Hz..20 kHz over Freq 0..255; the table is exponential, we use a continuous
//        exponential through the printed end points). The 12th-order LPF types (MegaSweepz, EarlyRizer, Millennium,
//        KlubKlassi, BassBox) are 5-6 section low-pass stacks whose section frequencies/Qs are our guess at the
//        voice each description suggests: MegaSweepz a steep 12-pole with a hard resonance; EarlyRizer a soft stack
//        with a bass shelf that rises with Q; Millennium an 8-pole with spiky in-band peaks; KlubKlassi a stack that
//        spreads open as Freq rises; BassBox a ~3-pole resonator that loses bass as Q rises. Fully a guess.
//   HPF  Shallow/Deeper: 2/4-pole high-pass cascades, Q resonance as above (Table 2: 69 Hz..18 kHz).
//   BPF  Band-pass1/2: one/two constant-0 dB band-pass sections, Q narrows the band (with some make-up gain);
//        ContraBand is our guess: a band-pass pair plus a dip and a bump that swell mid-way through the Freq range.
//   EQ+  Swept1oct / 2>1oct / 3>1oct: one peaking section, gain from Q exactly as the spec's cnv_morph_gain
//        (-24 dB .. +23.6 dB); we halve the boost side (max +11.8 dB) to respect the +12 dB headroom rule. Bandwidth
//        1 octave, or 2/3 octaves at the bottom narrowing to 1 at the top (spec text). The twelve-pole EQ+ types
//        (DJAlkaline, AceOfBass, ToBe-OrNot, BolandBass, BassTracer, RogueHertz) combine shelves, peaks and a
//        resonant low-pass per their descriptions: our interpretation, not the hardware maker's.
//   EQ-  RazorBlades is a bank of 4 notches whose spacing Q selects; RadioCraze is a band-limited "cheap radio"
//        (high-pass + low-pass + mid bump) that moves with Freq. Guess.
//   VOW  Formant filters: series peaking sections at F1..F3 (6th order) or F1..F4 (+extras, 12th order), with the
//        frequencies interpolated (in log Hz) between vowel key-frames as Freq goes 0..255, from published
//        average vowel formant tables (approximate values, ours). Aah-Ay-Eeh and Ooh-To-Aah: Q scales all
//        formants ("body size", as the spec says). Others: Q = formant sharpness/gain plus a type-specific extra
//        (MultiQVox shifts the ring frequency, TalkingHedz adds peaks, UbuOrator adds a throat peak, DeepBouche a
//        nasal pair). Series peaks are a simplification of the hardware's morph filters; the key-frames are our choice.
//   PHA  Phasers: a series of notch sections (negative-gain peaking cuts) at fixed ratios above a base frequency
//        that Freq moves; Q = depth (to -30 dB). True phasers mix an allpass chain with the dry signal; a cascade
//        cannot, so these are notch banks. BlissBatz: depth runs from cut to boost as Q rises ("inverts at mid-Q").
//   FLG  Flangers: notches at harmonic multiples (1,3,5.. or 1,2,3..) of a base frequency moved by Freq, depth by
//        Q. A real flanger is a delay comb; ours is its series-notch approximation (no gain above 0 dB).
//   REZ  MeatyGizmo / ToothComb: peaks at harmonics of the base frequency (Q = gain); DeadRinger: low-pass stack
//        with a Q floor (always rings); ZoomPeaks: narrow nasal peak pair; AcidRavage: an analog-style resonant
//        5-pole low-pass; BassOMatic: low shelf + low-pass, soft-clip distortion fades in above Q ~ 100; LucifersQ:
//        a violent mid peak strongest at Q 40..90 (the spec's warning) plus a low-pass. Guesses.
//   WAH  EarBender: a resonant band-pass pair sweeping ~300 Hz..3 kHz with a mid nasal bump.
//   DST  FuzziBox: pre-filter, drive ~x8, soft clip (rational tanh approximation, no per-sample transcendental),
//        low-pass (Freq) and a mid "tone" peak whose centre follows Q (the spec's "Q = mid-frequency tone").
//   SFX  KlangKling: inharmonic bell-like peaks whose frequencies slide with Q ("poles shift down at low Q and up
//        at high Q"). Guess.
//
// Interface (see st_common.h): setType(0..kNumFilterTypes-1), setParams(freq, q, fs), process(l, r, n <= 16),
// reset(). Audio thread safe: no allocation, locks or I/O.
#pragma once

#include <cmath>
#include <cstdint>

#include "st_common.h"

namespace st {

constexpr int kNumFilterTypes = 51;

struct FilterTypeInfo
{
    const char* name;
    const char* cls;   // LPF HPF BPF EQ+ EQ- PHA FLG VOW REZ WAH DST SFX, "---" for Off
    int order;         // pole count printed in the hardware's name (0 for Off)
    int hwId;          // the hardware's filter-type id (LAYER_FILT_TYPE value)
};

// UI order of the hardware (index 0 = Off, 1 = Classic).
inline const FilterTypeInfo kFilterTypes[kNumFilterTypes] = {
    {"Off",         "---", 0,   127},  //  0
    {"Classic",     "LPF", 4,   0},    //  1
    {"Smooth",      "LPF", 2,   1},    //  2
    {"Steeper",     "LPF", 6,   2},    //  3
    {"MegaSweepz",  "LPF", 12,  132},  //  4
    {"EarlyRizer",  "LPF", 12,  133},  //  5
    {"Millennium",  "LPF", 12,  134},  //  6
    {"KlubKlassi",  "LPF", 12,  136},  //  7
    {"BassBox",     "LPF", 12,  137},  //  8
    {"Shallow",     "HPF", 2,   8},    //  9
    {"Deeper",      "HPF", 4,   9},    // 10
    {"Band-pass1",  "BPF", 2,   16},   // 11
    {"Band-pass2",  "BPF", 4,   17},   // 12
    {"ContraBand",  "BPF", 6,   18},   // 13
    {"Swept1oct",   "EQ+", 6,   32},   // 14
    {"Swept2>1oct", "EQ+", 6,   33},   // 15
    {"Swept3>1oct", "EQ+", 6,   34},   // 16
    {"DJAlkaline",  "EQ+", 12,  146},  // 17
    {"AceOfBass",   "EQ+", 12,  131},  // 18
    {"ToBe-OrNot",  "EQ+", 12,  140},  // 19
    {"BolandBass",  "EQ+", 12,  142},  // 20
    {"BassTracer",  "EQ+", 12,  147},  // 21
    {"RogueHertz",  "EQ+", 12,  148},  // 22
    {"RazorBlades", "EQ-", 12,  149},  // 23
    {"RadioCraze",  "EQ-", 12,  150},  // 24
    {"Aah-Ay-Eeh",  "VOW", 6,   80},   // 25
    {"Ooh-To-Aah",  "VOW", 6,   81},   // 26
    {"MultiQVox",   "VOW", 12,  143},  // 27
    {"Ooh-To-Eee",  "VOW", 12,  141},  // 28
    {"TalkingHedz", "VOW", 12,  144},  // 29
    {"Eeh-To-Aah",  "VOW", 12,  151},  // 30
    {"UbuOrator",   "VOW", 12,  152},  // 31
    {"DeepBouche",  "VOW", 12,  153},  // 32
    {"PhazeShift1", "PHA", 6,   64},   // 33
    {"PhazeShift2", "PHA", 6,   65},   // 34
    {"FreakShifta", "PHA", 12,  154},  // 35
    {"CruzPusher",  "PHA", 12,  155},  // 36
    {"FlangerLite", "FLG", 6,   72},   // 37
    {"AngelzHairz", "FLG", 12,  156},  // 38
    {"DreamWeava",  "FLG", 12,  157},  // 39
    {"MeatyGizmo",  "REZ", 12,  135},  // 40
    {"DeadRinger",  "REZ", 12,  139},  // 41
    {"ZoomPeaks",   "REZ", 12,  145},  // 42
    {"AcidRavage",  "REZ", 12,  158},  // 43
    {"BassOMatic",  "REZ", 12,  159},  // 44
    {"LucifersQ",   "REZ", 12,  160},  // 45
    {"ToothComb",   "REZ", 12,  161},  // 46
    {"EarBender",   "WAH", 12,  162},  // 47
    {"FuzziBox",    "DST", 12,  138},  // 48
    {"BlissBatz",   "PHA", 6,   66},   // 49
    {"KlangKling",  "SFX", 12,  163},  // 50
};

inline int filterIndexForHwId(int hwId)
{
    for (int i = 0; i < kNumFilterTypes; ++i)
        if (kFilterTypes[i].hwId == hwId) return i;
    return 0;
}

namespace filt_detail {

enum Kind : uint8_t { kPass, kLP, kHP, kBP, kPeak, kLShelf, kHShelf };

struct Sec
{
    Kind kind = kPass;
    float f = 1000.0f;
    float q = 0.7071f;
    float g = 0.0f;   // dB, peaking and shelving
};

struct Coef
{
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
};

struct Design
{
    Sec s[6];
    int n = 0;            // active sections (constant per type)
    float gain = 1.0f;    // output gain after the cascade
    float drive = 0.0f;   // > 1: soft clip of (x * drive) after section `clipAfter`
    int clipAfter = 0;    // number of sections before the clip
};

inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

// Textbook biquad shapes (RBJ cookbook), normalised so a0 = 1.
inline Coef makeCoef(const Sec& sc, float fs)
{
    Coef c;
    if (sc.kind == kPass) return c;
    const float f = clampf(sc.f, 20.0f, 0.45f * fs);
    const float q = clampf(sc.q, 0.25f, 30.0f);
    const float w0 = 6.2831853f * f / fs;
    const float sw = std::sin(w0), cw = std::cos(w0);
    float b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    const float al = sw / (2.0f * q);
    switch (sc.kind)
    {
    case kLP: b0 = (1 - cw) * 0.5f; b1 = 1 - cw; b2 = b0; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
    case kHP: b0 = (1 + cw) * 0.5f; b1 = -(1 + cw); b2 = b0; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
    case kBP: b0 = al; b1 = 0; b2 = -al; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
    case kPeak:
    {
        if (std::fabs(sc.g) < 0.01f) return c;
        const float a = std::exp(sc.g * 0.0575646f);   // 10^(g/40)
        b0 = 1 + al * a; b1 = -2 * cw; b2 = 1 - al * a;
        a0 = 1 + al / a; a1 = -2 * cw; a2 = 1 - al / a;
        break;
    }
    case kLShelf:
    case kHShelf:
    {
        if (std::fabs(sc.g) < 0.01f) return c;
        const float a = std::exp(sc.g * 0.0575646f);
        const float sq = 2.0f * std::sqrt(a) * (sw * 0.70710678f);   // 2*sqrt(A)*alpha, slope 1
        if (sc.kind == kLShelf)
        {
            b0 = a * ((a + 1) - (a - 1) * cw + sq);
            b1 = 2 * a * ((a - 1) - (a + 1) * cw);
            b2 = a * ((a + 1) - (a - 1) * cw - sq);
            a0 = (a + 1) + (a - 1) * cw + sq;
            a1 = -2 * ((a - 1) + (a + 1) * cw);
            a2 = (a + 1) + (a - 1) * cw - sq;
        }
        else
        {
            b0 = a * ((a + 1) + (a - 1) * cw + sq);
            b1 = -2 * a * ((a - 1) + (a + 1) * cw);
            b2 = a * ((a + 1) + (a - 1) * cw - sq);
            a0 = (a + 1) - (a - 1) * cw + sq;
            a1 = 2 * ((a - 1) - (a + 1) * cw);
            a2 = (a + 1) - (a - 1) * cw - sq;
        }
        break;
    }
    default: return c;
    }
    const float inv = 1.0f / a0;
    c.b0 = b0 * inv; c.b1 = b1 * inv; c.b2 = b2 * inv; c.a1 = a1 * inv; c.a2 = a2 * inv;
    return c;
}

// ---- design helpers ----------------------------------------------------------------------------------------------
inline void put(Design& d, Kind k, float f, float q, float g = 0.0f)
{
    if (d.n >= 6) return;
    Sec& s = d.s[d.n++];
    s.kind = k; s.f = f; s.q = q; s.g = g;
}

// Freq 0..255 -> Hz, exponential through the spec's printed end points (hardware: fil_freq tables).
inline float tabHz(float f255, float lowHz, float highHz)
{
    return lowHz * std::exp(std::log(highHz / lowHz) * (f255 * (1.0f / 255.0f)));
}
inline float fcTable1(float f) { return tabHz(f, 57.0f, 20000.0f); }   // LPF: Classic, Smooth, Steeper (+ 12th order)
inline float fcTable2(float f) { return tabHz(f, 69.0f, 18000.0f); }   // HPF
inline float fcTable3(float f) { return tabHz(f, 57.0f, 10000.0f); }   // BPF, phasers, flangers, mid EQs, ...
inline float fcSwept(float f)  { return tabHz(f, 83.0f, 10000.0f); }   // Swept EQs

// Magnitude of one 2nd-order LP/HP section at the nominal cutoff, for the resonance bookkeeping.
inline float secMagAtFc(Kind k, float ratio, float q)
{
    const float x = 1.0f / ratio;   // fc / section frequency
    const float x2 = x * x;
    const float den = std::sqrt((1 - x2) * (1 - x2) + (x / q) * (x / q));
    return (k == kHP ? x2 : 1.0f) / (den > 1e-6f ? den : 1e-6f);
}

// A stack of 2nd-order low-pass/high-pass sections at fc * ratio[i] with base Q qs[i]. Q (r 0..1) raises the Q of the
// last nRes sections so the gain at fc goes from the stack's natural value up to gmax.
inline void stack(Design& d, Kind k, const float* ratio, const float* qs, int ns, float fc, float r, float gmax, int nRes)
{
    float g0 = 1.0f;
    for (int i = 0; i < ns; ++i) g0 *= secMagAtFc(k, ratio[i], qs[i]);
    float m = gmax / (g0 > 1e-3f ? g0 : 1e-3f);
    if (m < 1.0f) m = 1.0f;
    const float per = std::pow(m, r / (float)nRes);
    for (int i = 0; i < ns; ++i)
    {
        float q = qs[i];
        if (i >= ns - nRes) q *= per;
        put(d, k, fc * ratio[i], q > 28.0f ? 28.0f : q);
    }
}

inline const float kOnes[6] = {1, 1, 1, 1, 1, 1};
inline const float kBw2[1] = {0.7071f};
inline const float kBw4[2] = {0.5412f, 1.3066f};
inline const float kBw6[3] = {0.5176f, 0.7071f, 1.9319f};
inline const float kBw8[4] = {0.5098f, 0.6013f, 0.9000f, 2.5629f};
inline const float kBw12[6] = {0.5043f, 0.5412f, 0.6302f, 0.8213f, 1.3066f, 3.8306f};

inline void butter(Design& d, Kind k, int order, float fc, float r, float gmax, int nRes)
{
    const float* q = order == 2 ? kBw2 : order == 4 ? kBw4 : order == 6 ? kBw6 : order == 8 ? kBw8 : kBw12;
    stack(d, k, kOnes, q, order / 2, fc, r, gmax, nRes);
}

// A notch (deep negative peaking) or any peak that is skipped (flat) when above the usable band.
inline void bump(Design& d, float f, float q, float gdb, float nyq)
{
    put(d, kPeak, f, q, f > nyq ? 0.0f : gdb);
}

// Hardware gain map of the Swept EQs: -24 .. +23.6 dB from Q 0..127; the boost side is limited to capBoost.
inline float eqGainDb(float r, float capBoost)
{
    float g = -24.0f + r * 47.6f;
    if (g > 0.0f) g *= capBoost / 23.6f;
    return g;
}

inline float octQ(float bwOct)   // peaking-filter Q for a bandwidth in octaves
{
    const float p = std::exp(0.6931472f * bwOct);   // 2^bw
    return std::sqrt(p) / (p - 1.0f);
}

// ---- vowel key frames (F1..F4 in Hz): approximate average adult formants -------------------------------------------
enum Vw { AH, AY, EE, OO, OH, UH, EH };
inline const float kVow[7][4] = {
    {730, 1090, 2440, 3400},   // ah
    {400, 2100, 2600, 3500},   // ay
    {270, 2290, 3010, 3700},   // ee
    {300, 870, 2240, 3300},    // oo
    {570, 840, 2410, 3400},    // oh
    {640, 1190, 2390, 3300},   // uh
    {530, 1840, 2480, 3500},   // eh
};

// n formants (3 or 4) from the key frames (log-Hz interpolation across Freq), scaled by `scale`.
inline void vowelFormants(Design& d, const int* fr, int nFr, int nForm, float t, float scale, float q0, float g0, float nyq)
{
    float pos = t * (float)(nFr - 1);
    int i = (int)pos;
    if (i > nFr - 2) i = nFr - 2;
    const float w = pos - (float)i;
    for (int k = 0; k < nForm; ++k)
    {
        const float fa = kVow[fr[i]][k], fb = kVow[fr[i + 1]][k];
        const float f = fa * std::pow(fb / fa, w) * scale;
        bump(d, f, q0 * (1.0f + 0.12f * (float)k), g0 - 1.2f * (float)k, nyq);
    }
}

// ---- the designs, one switch case per type -------------------------------------------------------------------------
enum T
{
    T_OFF, T_CLASSIC, T_SMOOTH, T_STEEPER, T_MEGA, T_EARLY, T_MILL, T_KLUB, T_BBOX, T_SHALLOW, T_DEEPER, T_BP1, T_BP2,
    T_CONTRA, T_SW1, T_SW2, T_SW3, T_DJALK, T_ACE, T_TBOR, T_BOLAND, T_TRACER, T_ROGUE, T_RAZOR, T_RADIO, T_AAH,
    T_OOHAAH, T_MULTIQ, T_OOHEEE, T_TALKING, T_EEHAAH, T_UBU, T_DEEPB, T_PHZ1, T_PHZ2, T_FREAK, T_CRUZ, T_FLGLITE,
    T_ANGEL, T_DREAM, T_MEATY, T_DEADR, T_ZOOM, T_ACID, T_BASSOM, T_LUCI, T_TOOTH, T_EARB, T_FUZZI, T_BLISS, T_KLANG
};

inline Design makeDesign(int type, float fq, float qv, float fs)
{
    Design d;
    const float f = clampf(fq, 0.0f, 255.0f);
    const float r = clampf(qv, 0.0f, 127.0f) * (1.0f / 127.0f);
    const float t = f * (1.0f / 255.0f);
    const float nyq = 0.45f * fs;
    const float fc1 = fcTable1(f), fc3 = fcTable3(f);

    switch (type)
    {
    // ---- low-pass
    case T_CLASSIC: butter(d, kLP, 4, fc1, r, 3.2f, 2); break;
    case T_SMOOTH:  butter(d, kLP, 2, fc1, r, 2.4f, 1); break;
    case T_STEEPER: butter(d, kLP, 6, fc1, r, 3.0f, 2); break;
    case T_MEGA:    // steep 12-pole, hard resonance (Q bites early)
        stack(d, kLP, kOnes, kBw12, 6, fc1, std::pow(r, 0.7f), 3.4f, 2);
        break;
    case T_EARLY:   // soft stack, bass shelf rises with Q ("hot Q and lo-end")
    {
        const float ratio[5] = {0.5f + 0.5f * t, 0.6f + 0.4f * t, 0.75f + 0.25f * t, 0.9f, 1.0f};
        const float qs[5] = {0.58f, 0.68f, 0.85f, 1.25f, 2.0f};
        stack(d, kLP, ratio, qs, 5, fc1, r, 3.2f, 2);
        put(d, kLShelf, 130.0f, 0.7f, 7.0f * r);
        break;
    }
    case T_MILL:    // 8-pole low-pass with spiky in-band peaks that appear with Q
    {
        stack(d, kLP, kOnes, kBw8, 4, fc1, r, 2.6f, 1);
        put(d, kPeak, fc1 * (0.52f - 0.12f * t), 7.0f, 9.0f * r);
        put(d, kPeak, fc1 * (0.76f - 0.14f * t), 7.0f, 9.0f * r);
        break;
    }
    case T_KLUB:    // spreads open as Freq rises; resonance stays at the cutoff
    {
        const float s = 1.0f - 0.38f * t;   // t = 0 -> stacked, t = 1 -> staggered down to 0.62
        const float ratio[6] = {s, 1.0f - 0.7f * (1.0f - s), 1.0f - 0.45f * (1.0f - s), 1.0f - 0.3f * (1.0f - s), 1.0f - 0.15f * (1.0f - s), 1.0f};
        stack(d, kLP, ratio, kBw12, 6, fc1, r, 3.3f, 1);
        break;
    }
    case T_BBOX:    // ~3-pole resonator; bass drains as Q rises
    {
        const float ratio[5] = {0.8f, 0.8f, 1.3f, 1.3f, 1.0f};
        const float qs[5] = {0.5f, 0.5f, 0.55f, 0.55f, 0.9f};
        stack(d, kLP, ratio, qs, 5, fc1, r, 3.2f, 1);
        put(d, kLShelf, 170.0f, 0.7f, -9.0f * r);
        break;
    }
    // ---- high-pass
    case T_SHALLOW: butter(d, kHP, 2, fcTable2(f), r, 2.4f, 1); break;
    case T_DEEPER:  butter(d, kHP, 4, fcTable2(f), r, 3.0f, 2); break;
    // ---- band-pass
    case T_BP1:
    {
        const float qb = 0.7071f * std::pow(28.0f, r);
        put(d, kBP, fc3, qb);
        d.gain = 1.0f + 2.5f * r;
        break;
    }
    case T_BP2:
    {
        const float qb = 0.8f * std::pow(20.0f, r);
        put(d, kBP, fc3, qb);
        put(d, kBP, fc3, qb);
        d.gain = 1.0f + 2.5f * r;
        break;
    }
    case T_CONTRA:  // band-pass pair with a dip and a bump that swell mid-way through the Freq range
    {
        const float qb = 0.8f * std::pow(14.0f, r);
        const float mid = std::sin(3.14159265f * t);
        put(d, kBP, fc3, qb);
        put(d, kBP, fc3, qb);
        put(d, kPeak, fc3, 1.0f, -14.0f * mid);
        bump(d, fc3 * 3.0f, 1.2f, 8.0f * mid, nyq);
        d.gain = 1.0f + 2.0f * r;
        break;
    }
    // ---- swept equalisers
    case T_SW1: put(d, kPeak, fcSwept(f), octQ(1.0f), eqGainDb(r, 11.8f)); break;
    case T_SW2: put(d, kPeak, fcSwept(f), octQ(2.0f - t), eqGainDb(r, 11.8f)); break;
    case T_SW3: put(d, kPeak, fcSwept(f), octQ(3.0f - 2.0f * t), eqGainDb(r, 11.8f)); break;
    case T_DJALK:   // constant bass boost + a parametric mid band under Q
        put(d, kLShelf, 100.0f, 0.7f, 4.0f);
        put(d, kPeak, fc3, octQ(2.0f - t), eqGainDb(r, 7.0f));
        break;
    case T_ACE:     // low Q boosts bass, high Q turns into a parametric boost
        put(d, kLShelf, 150.0f, 0.7f, 9.0f * (1.0f - r));
        put(d, kPeak, fc3, octQ(2.0f - t), 10.0f * r);
        break;
    case T_TBOR:    // bass + mid boost with a smooth resonant low-pass
        put(d, kLShelf, 120.0f, 0.7f, 4.0f);
        put(d, kPeak, 1200.0f, 0.9f, 3.0f);
        butter(d, kLP, 4, fc1, r, 2.8f, 1);
        break;
    case T_BOLAND:
        put(d, kLShelf, 90.0f, 0.7f, 6.0f);
        put(d, kHP, 28.0f, 0.7071f);
        put(d, kPeak, fc3, octQ(1.5f), eqGainDb(r, 6.0f));
        break;
    case T_TRACER:  // the bass shelf follows Freq
        put(d, kHP, 28.0f, 0.7071f);
        put(d, kLShelf, fc3, 0.7f, eqGainDb(r, 10.0f) * 0.5f + 1.0f * (r > 0.5f ? 1.0f : 0.0f));
        break;
    case T_ROGUE:
        bump(d, fc3 * 0.5f, octQ(1.0f), eqGainDb(r, 7.0f) * 0.7f, nyq);
        bump(d, fc3, octQ(1.0f), eqGainDb(r, 7.0f), nyq);
        bump(d, fc3 * 2.0f, octQ(1.0f), eqGainDb(r, 7.0f) * 0.7f, nyq);
        break;
    case T_RAZOR:   // 4 notches, Q selects their spacing
    {
        const float sp = 0.35f + 0.65f * r;
        for (int k = 0; k < 4; ++k) bump(d, fc3 * std::exp(0.6931472f * sp * (float)k), 3.0f, -18.0f, nyq);
        break;
    }
    case T_RADIO:
    {
        const float hp = 250.0f * std::exp(1.3863f * t), lp = 2600.0f * std::exp(0.84f * t);
        butter(d, kHP, 2, hp, 0.3f, 1.6f, 1);
        butter(d, kLP, 4, lp, r, 2.4f, 1);
        put(d, kPeak, hp * 3.5f, 1.4f, 5.0f);
        break;
    }
    // ---- vowels
    case T_AAH:
    {
        const int fr[3] = {AH, AY, EE};
        vowelFormants(d, fr, 3, 3, t, std::pow(2.0f, -(r - 0.5f) * 0.7f), 4.5f, 8.0f, nyq);
        d.gain = 0.8f;
        break;
    }
    case T_OOHAAH:
    {
        const int fr[3] = {OO, OH, AH};
        vowelFormants(d, fr, 3, 3, t, std::pow(2.0f, -(r - 0.5f) * 0.7f), 4.5f, 8.0f, nyq);
        d.gain = 0.8f;
        break;
    }
    case T_MULTIQ:  // 4 formants + 2 extra bands; Q shifts the ring frequency
    {
        const int fr[4] = {OO, AH, AY, EE};
        const float sc = std::exp(0.6931472f * (r - 0.5f) * 0.5f);
        vowelFormants(d, fr, 4, 4, t, sc, 4.0f + 6.0f * r, 5.0f + 4.0f * r, nyq);
        bump(d, 520.0f * sc * (1.0f + 3.0f * t), 6.0f, 4.0f + 3.0f * r, nyq);
        bump(d, 4400.0f * sc, 5.0f, 3.0f + 3.0f * r, nyq);
        d.gain = 0.8f;
        break;
    }
    case T_OOHEEE:
    {
        const int fr[2] = {OO, EE};
        vowelFormants(d, fr, 2, 4, t, 1.0f, 3.0f + 8.0f * r, 4.0f + 6.0f * r, nyq);
        d.gain = 0.9f;
        break;
    }
    case T_TALKING: // "Oui": Q adds peaks
    {
        const int fr[3] = {OO, AY, EE};
        vowelFormants(d, fr, 3, 4, t, 1.0f, 3.5f + 5.0f * r, 4.0f + 3.0f * r, nyq);
        bump(d, 1500.0f * (1.0f + 1.3f * t), 8.0f, 5.0f * r, nyq);
        bump(d, 2900.0f, 8.0f, 4.0f * r, nyq);
        d.gain = 0.7f;
        break;
    }
    case T_EEHAAH:
    {
        const int fr[3] = {EE, AY, AH};
        vowelFormants(d, fr, 3, 4, t, 1.0f, 3.0f + 9.0f * r, 3.5f + 6.5f * r, nyq);
        d.gain = 0.9f;
        break;
    }
    case T_UBU:     // "Aah-Uuh", throatier with Q
    {
        const int fr[3] = {AH, UH, OH};
        vowelFormants(d, fr, 3, 4, t, 1.0f, 3.0f + 4.0f * r, 5.0f, nyq);
        put(d, kPeak, 180.0f, 1.6f, 8.0f * r);
        bump(d, 2100.0f, 5.0f, 5.0f * r, nyq);
        d.gain = 0.8f;
        break;
    }
    case T_DEEPB:   // "Ou-Est" with a nasal pair
    {
        const int fr[3] = {OO, EH, AY};
        vowelFormants(d, fr, 3, 4, t, 1.0f, 3.5f + 7.0f * r, 4.0f + 5.0f * r, nyq);
        put(d, kPeak, 260.0f, 3.0f, 5.0f);
        bump(d, 1000.0f, 3.0f, -8.0f * r, nyq);
        d.gain = 0.85f;
        break;
    }
    // ---- phasers (notch banks)
    case T_PHZ1:
    {
        const float ratio[3] = {1.0f, 2.2f, 4.8f};
        for (int k = 0; k < 3; ++k) bump(d, fc3 * ratio[k], 1.8f, -(2.0f + 28.0f * r), nyq);
        break;
    }
    case T_PHZ2:
    {
        const float ratio[3] = {1.0f, 1.7f, 3.6f};
        for (int k = 0; k < 3; ++k) bump(d, fc3 * ratio[k], 2.4f, -(2.0f + 28.0f * r), nyq);
        break;
    }
    case T_FREAK:
    {
        const float ratio[6] = {1.0f, 1.6f, 2.6f, 4.2f, 6.8f, 11.0f};
        for (int k = 0; k < 6; ++k) bump(d, fc3 * ratio[k], 2.0f, -(2.0f + 28.0f * r), nyq);
        break;
    }
    case T_CRUZ:
    {
        const float ratio[6] = {1.0f, 2.0f, 3.0f, 5.0f, 8.0f, 13.0f};
        for (int k = 0; k < 6; ++k) bump(d, fc3 * ratio[k], 2.6f, -(2.0f + 28.0f * r), nyq);
        break;
    }
    case T_BLISS:   // notches at low Q, inverting into peaks as Q rises
    {
        const float ratio[3] = {1.0f, 2.5f, 6.3f};
        const float g = -18.0f + 27.0f * r;
        for (int k = 0; k < 3; ++k) bump(d, fc3 * ratio[k], 1.6f, g, nyq);
        break;
    }
    // ---- flangers (harmonic notches)
    case T_FLGLITE:
        for (int k = 0; k < 3; ++k) bump(d, fc3 * (float)(2 * k + 1), 2.2f, -(3.0f + 27.0f * r), nyq);
        break;
    case T_ANGEL:
        for (int k = 0; k < 6; ++k) bump(d, fc3 * (float)(2 * k + 1), 3.0f, -(3.0f + 27.0f * r), nyq);
        break;
    case T_DREAM:
        for (int k = 0; k < 6; ++k) bump(d, fc3 * (float)(k + 1), 2.6f, -(3.0f + 25.0f * r) * (k & 1 ? 0.7f : 1.0f), nyq);
        break;
    // ---- resonant
    case T_MEATY:
    {
        const float ratio[6] = {1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 6.0f};
        for (int k = 0; k < 6; ++k) bump(d, fc3 * ratio[k], 6.0f, 9.0f * r, nyq);
        break;
    }
    case T_DEADR:   // always rings: a Q floor
        stack(d, kLP, kOnes, kBw12, 6, fc1, 0.45f + 0.55f * r, 3.4f, 3);
        break;
    case T_ZOOM:
    {
        const float qn = 5.0f + 20.0f * r;
        put(d, kPeak, fc3 * 0.6f + 300.0f, qn, 5.0f + 6.0f * r);
        bump(d, (fc3 * 0.6f + 300.0f) * 2.3f, qn, 4.0f + 5.0f * r, nyq);
        butter(d, kLP, 4, fc3 * 4.0f, 0.2f, 1.2f, 1);
        break;
    }
    case T_ACID:
    {
        const float ratio[5] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
        const float qs[5] = {0.55f, 0.6f, 0.8f, 1.1f, 1.7f};
        stack(d, kLP, ratio, qs, 5, fc1, std::pow(r, 0.85f), 3.5f, 2);
        break;
    }
    case T_BASSOM:
    {
        put(d, kLShelf, 100.0f, 0.7f, 6.0f);
        butter(d, kLP, 4, fc1, r, 2.4f, 2);
        const float x = clampf((r - 0.78f) * (1.0f / 0.22f), 0.0f, 1.0f);
        d.clipAfter = d.n;
        d.drive = x > 0.0f ? 1.0f + 5.0f * x : 0.0f;
        break;
    }
    case T_LUCI:    // violent mid band, worst between Q 40 and 90
    {
        const float x = (qv - 65.0f) * (1.0f / 28.0f);
        const float bumpq = std::exp(-x * x);
        butter(d, kLP, 4, fc1, r, 2.2f, 2);
        put(d, kPeak, fc3 * 0.9f + 200.0f, 9.0f, 10.0f * bumpq);
        put(d, kPeak, (fc3 * 0.9f + 200.0f) * 0.5f, 5.0f, 5.0f * bumpq);
        break;
    }
    case T_TOOTH:
        for (int k = 0; k < 6; ++k) bump(d, fc3 * (float)(k + 1), 10.0f + 6.0f * r, 11.0f * r, nyq);
        break;
    // ---- wah, distortion, effects
    case T_EARB:
    {
        const float fw = 300.0f * std::exp(2.3026f * t);
        const float qb = 1.5f + 10.0f * r;
        put(d, kBP, fw, qb);
        put(d, kBP, fw * 1.1f, qb);
        put(d, kPeak, fw * 2.2f, 3.0f, 6.0f * r + 2.0f);
        d.gain = 1.0f + 1.4f * r;
        break;
    }
    case T_FUZZI:
    {
        const float tone = 300.0f * std::exp(2.3026f * r);
        put(d, kHP, 90.0f, 0.7071f);
        put(d, kPeak, tone, 1.4f, 7.0f);
        d.clipAfter = d.n;
        d.drive = 9.0f;
        butter(d, kLP, 4, fc1 * 0.5f + 800.0f, 0.0f, 1.0f, 1);
        d.gain = 0.7f;
        break;
    }
    case T_KLANG:   // bell-like inharmonic peaks that slide with Q
    {
        const float ratio[5] = {1.0f, 2.76f, 5.4f, 8.93f, 13.3f};
        const float sl = std::exp(0.6931472f * (r - 0.5f));
        for (int k = 0; k < 5; ++k) bump(d, fc3 * 0.7f * ratio[k] * sl, 14.0f, 9.0f - 1.0f * (float)k, nyq);
        break;
    }
    default: break;
    }
    return d;
}

// Output trim (linear) per type: keeps the worst-case peak gain of the whole Freq x Q range near +11 dB or less.
// Measured by tests/filter_test.cpp (--trim).
inline const float kTrim[kNumFilterTypes] = {
    1.0f, 1.0f, 1.0f, 1.0f, 0.95f, 0.61f, 0.97f, 1.0f, 1.0f, 1.0f,
    1.0f, 0.99f, 0.99f, 1.0f, 0.9f, 0.9f, 0.9f, 1.0f, 1.0f, 0.77f,
    0.99f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
    1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
    1.0f, 0.92f, 0.96f, 0.89f, 0.7f, 0.74f, 0.9f, 1.0f, 1.0f, 1.0f,
    1.0f,
};

} // namespace filt_detail

class Filter
{
public:
    Filter() { reset(); }

    void setType(int type)
    {
        if (type < 0) type = 0;
        if (type >= kNumFilterTypes) type = kNumFilterTypes - 1;
        if (type != type_) { type_ = type; reset(); dirty_ = true; }
    }

    // freq: the hardware's 0..255 (may arrive modulated outside it: clamped), q: 0..127, fs: sample rate.
    void setParams(float freq, float q, float fs)
    {
        if (!(freq == freq)) freq = 0.0f;   // NaN guard
        if (!(q == q)) q = 0.0f;
        freq = filt_detail::clampf(freq, 0.0f, 255.0f);
        q = filt_detail::clampf(q, 0.0f, 127.0f);
        if (fs < 8000.0f) fs = 8000.0f;
        if (std::fabs(freq - freq_) > 1e-3f || std::fabs(q - q_) > 1e-3f || fs != fs_)
        {
            freq_ = freq; q_ = q; fs_ = fs; dirty_ = true;
        }
    }

    void reset()
    {
        for (int k = 0; k < 6; ++k) st_[k][0] = st_[k][1] = st_[k][2] = st_[k][3] = 0.0f;
        snap_ = true;
    }

    void process(float* l, float* r, int n)
    {
        if (type_ == 0 || n <= 0) return;
        if (dirty_) redesign();
        const float inv = 1.0f / (float)n;
        // interpolation increments
        float dc[6][5];
        for (int k = 0; k < nSec_; ++k)
        {
            if (snap_) cur_[k] = tgt_[k];
            dc[k][0] = (tgt_[k].b0 - cur_[k].b0) * inv; dc[k][1] = (tgt_[k].b1 - cur_[k].b1) * inv;
            dc[k][2] = (tgt_[k].b2 - cur_[k].b2) * inv; dc[k][3] = (tgt_[k].a1 - cur_[k].a1) * inv;
            dc[k][4] = (tgt_[k].a2 - cur_[k].a2) * inv;
        }
        if (snap_) { curGain_ = tgtGain_; curDrive_ = tgtDrive_; snap_ = false; }
        const float dg = (tgtGain_ - curGain_) * inv, dd = (tgtDrive_ - curDrive_) * inv;

        // anti-denormal: an inaudible (-300 dB) Nyquist-rate offset
        const float dn = 1e-15f;
        // r == nullptr: mono (one channel, half the work); used by st_voice.h for mono voices.
        l[0] += dn; if (r) r[0] += dn;
        for (int i = 1; i < n; i += 2) { l[i] -= dn; if (r) r[i] -= dn; if (i + 1 < n) { l[i + 1] += dn; if (r) r[i + 1] += dn; } }

        const bool clip = tgtDrive_ > 1.0f || curDrive_ > 1.0f;
        const int split = clip ? clipAfter_ : nSec_;
        runSections(0, split, dc, l, r, n);
        float drv = curDrive_;
        if (clip)
        {
            for (int i = 0; i < n; ++i)
            {
                drv += dd;
                const float dv = drv < 1.0f ? 1.0f : drv;
                l[i] = softClip(l[i] * dv);
                if (r) r[i] = softClip(r[i] * dv);
            }
            runSections(split, nSec_, dc, l, r, n);
        }
        float g = curGain_;
        for (int i = 0; i < n; ++i)
        {
            g += dg;   // final safety clamp (+-8): only a violent parameter jump can ever reach it
            const float yl = l[i] * g;
            l[i] = yl > 8.0f ? 8.0f : (yl < -8.0f ? -8.0f : yl);
            if (r) { const float yr = r[i] * g; r[i] = yr > 8.0f ? 8.0f : (yr < -8.0f ? -8.0f : yr); }
        }

        for (int k = 0; k < nSec_; ++k)
        {
            cur_[k] = tgt_[k];
        }
        curGain_ = tgtGain_; curDrive_ = tgtDrive_;

        // runaway / NaN guard: reset and mute this block
        const float a = std::fabs(l[n - 1]), b = r ? std::fabs(r[n - 1]) : 0.0f;
        if (!(a < 64.0f) || !(b < 64.0f))
        {
            reset();
            for (int i = 0; i < n; ++i) { l[i] = 0.0f; if (r) r[i] = 0.0f; }
        }
    }

    // ---- test/inspection support (not for the audio thread): the linear part's magnitude in dB at `hz`.
    float responseDb(float hz)
    {
        if (type_ == 0) return 0.0f;
        if (dirty_) redesign();
        const float w = 6.2831853f * hz / fs_;
        const float c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
        double mag2 = 1.0;
        for (int k = 0; k < nSec_; ++k)
        {
            const filt_detail::Coef& c = tgt_[k];
            const double nr = c.b0 + c.b1 * c1 + c.b2 * c2, ni = -(c.b1 * s1 + c.b2 * s2);
            const double dr = 1.0 + c.a1 * c1 + c.a2 * c2, di = -(c.a1 * s1 + c.a2 * s2);
            mag2 *= (nr * nr + ni * ni) / (dr * dr + di * di + 1e-30);
        }
        mag2 *= (double)tgtGain_ * (double)tgtGain_;
        return (float)(10.0 * std::log10(mag2 + 1e-30));
    }
    int sectionCount() const { return nSec_; }

private:
    static inline float softClip(float x)
    {
        // Pade-style tanh approximation, exact at 0, saturating to +-1 at |x| >= 3
        x = x > 3.0f ? 3.0f : (x < -3.0f ? -3.0f : x);
        return x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
    }

    void redesign()
    {
        using namespace filt_detail;
        const Design d = makeDesign(type_, freq_, q_, fs_);
        nSec_ = d.n;
        for (int k = 0; k < nSec_; ++k) tgt_[k] = makeCoef(d.s[k], fs_);
        tgtGain_ = d.gain * kTrim[type_];
        tgtDrive_ = d.drive;
        clipAfter_ = d.clipAfter;
        dirty_ = false;
    }

    void runSections(int from, int to, float dc[6][5], float* l, float* r, int n)
    {
        for (int k = from; k < to; ++k)
        {
            float b0 = cur_[k].b0, b1 = cur_[k].b1, b2 = cur_[k].b2, a1 = cur_[k].a1, a2 = cur_[k].a2;
            const float d0 = dc[k][0], d1 = dc[k][1], d2 = dc[k][2], d3 = dc[k][3], d4 = dc[k][4];
            float l1 = st_[k][0], l2 = st_[k][1], r1 = st_[k][2], r2 = st_[k][3];
            if (!r)
            {
                for (int i = 0; i < n; ++i)
                {
                    b0 += d0; b1 += d1; b2 += d2; a1 += d3; a2 += d4;
                    const float xl = l[i];
                    const float yl = b0 * xl + l1;
                    l1 = b1 * xl - a1 * yl + l2; l2 = b2 * xl - a2 * yl;
                    l[i] = yl;
                }
                st_[k][0] = l1; st_[k][1] = l2;
                continue;
            }
            for (int i = 0; i < n; ++i)
            {
                b0 += d0; b1 += d1; b2 += d2; a1 += d3; a2 += d4;
                const float xl = l[i], xr = r[i];
                const float yl = b0 * xl + l1;
                const float yr = b0 * xr + r1;
                l1 = b1 * xl - a1 * yl + l2; l2 = b2 * xl - a2 * yl;
                r1 = b1 * xr - a1 * yr + r2; r2 = b2 * xr - a2 * yr;
                l[i] = yl; r[i] = yr;
            }
            st_[k][0] = l1; st_[k][1] = l2; st_[k][2] = r1; st_[k][3] = r2;
        }
    }

    int type_ = 0;
    float freq_ = 255.0f, q_ = 0.0f, fs_ = 48000.0f;
    bool dirty_ = true, snap_ = true;
    int nSec_ = 0, clipAfter_ = 0;
    filt_detail::Coef cur_[6], tgt_[6];
    float st_[6][4];
    float curGain_ = 1.0f, tgtGain_ = 1.0f, curDrive_ = 0.0f, tgtDrive_ = 0.0f;
};

} // namespace st
