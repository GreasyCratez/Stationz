// st_fx.h - Stationz effects: FX A (44 reverbs / delays) and FX B (32 chorus / flange / delay / distortion).
// Written for Stationz, MIT licensed. Everything here is our own DSP; no code was taken from any other project, and
// nothing is a copy of the original hardware's algorithms (whose internals we do not know). The names and the parameter
// meanings follow the hardware's manuals; how each algorithm sounds is OUR GUESS from its name and the
// manual's description.
//
// SIGNAL FLOW (process() adds WET signal only into outL/outR; the caller has already applied the 4 sends per bus):
//
//      aIn (sum of FX A sends) ----------------------+--> FX A --> outL/outR (+)
//                                                    |
//      bIn (sum of FX B sends) --> FX B --+--> outL/outR (+)
//                                         '--(B>A amount)--> added to aIn  ("FxB -> FxA": B routed through A)
//
//  The caller's "aToB" byte of FxDef (0..127) is, in the manual, the FxB>FxA amount; the 5-argument process()
//  overload maps it to setBtoA(). (The spec prints it as "A>B"; the manual text says B is routed into A, we follow
//  the manual.)
//
// FX A families (one Reverb engine, one Delay engine, one Gate, picked per algorithm by a table):
//   Reverb  = pre-delay line -> early reflections (6 taps per side, from the pre-delay line)
//                            -> 2 Schroeder all-pass diffusers per side -> 8-line feedback delay network
//             (Hadamard 8x8 mixing matrix, per-line gain from RT60, per-line one-pole high-frequency damping,
//              four lines slightly modulated by a slow sine to avoid metallic ringing).
//             Decay 0..90 -> RT60 (exponential between the algorithm's rtMin and rtMax); HF Damp 0..127 -> damping
//             cut-off (exponential, 700 Hz .. the algorithm's brightness). Rooms/halls/plates/concerts/caverns differ
//             in line length (size), pre-delay, early reflections, diffusion, modulation, RT range, brightness.
//             "Pan" variants add a slow auto-pan of the reverb return.
//   Gated   = a dense short reverb followed by an envelope gate. The gate opens when the input crosses a threshold:
//             Gate 2 / Gate Pan hold then close fast (Gate Pan flips the return hard left/right on each hit);
//             Reverse Gate swells up (quadratic ramp) then cuts. Decay sets the gate length.
//   Delays  = Delay (stereo, one tap), Panning Delay (ping-pong), Multitap / 3 Tap (tapped line, panned taps).
//             Decay = feedback amount (0..~0.85), HF Damp darkens the repeats. Delay times are fixed per algorithm
//             (the manual gives no time for FX A); ours are sensible musical values.
//   DelayVerb = a delay engine whose output is fed into the reverb (echoes get reverberated).
//
// FX B families (one stereo engine with a table of per-algorithm settings):
//   Modulated delay voices: per channel 1..4 voices read from a delay line at base + LFO. Chorus 1-5 (1..3 voices,
//   different depth/rate/phase), Doubling (2 voices, long, two LFOs), Slapback (single un-modulated tap + repeats),
//   Flange 1-7 (0.25..12 ms, depth relative to the delay, positive feedback in 1-4, negative in 5-7, different
//   channel phases), Big Chorus (4 voices), Symphonic (3 voices, slow + fast LFO), Ensemble (3 voices, 2 LFOs),
//   Vibrato (one voice, wet only).
//   Delays: Delay (mono in, both sides), Delay Stereo, Delay Stereo 2 (cross feedback, right = 3/4 of the time),
//   Panning Delay (ping-pong), Delay Chorus (stereo delay with modulated time), Pan Dly Chrs 1/2 (ping-pong with
//   modulated time), DualTap 1/3 and 1/4 (two taps, the second at 1/3 or 1/4 of the first).
//   Distortion 1/2: high-pass -> drive -> rational tanh-like clip -> tone low-pass -> DC blocker; Feedback = drive,
//   LFO Rate = tone. Distorted Flange / Chorus / Double = distortion in front of those modulation effects.
//   Feedback 0..127 -> up to 0.3..0.85 (never >= 1), LFO Rate 0..127 -> 0.05..10 Hz (x per-algorithm factor),
//   Delay 0..127 -> the algorithm's own range (delay algorithms 5..635 ms as in the manual; flangers/choruses
//   shorter). All of this scaling is OUR GUESS.
//
// SAFETY: feedback < 1 everywhere, damping inside every loop, tiny constant (1e-18) added in the loop filters so
// that no state decays into denormals, return levels normalised (reverb input gain follows the decay, feedback
// effects are scaled by sqrt(1-|fb|)). process() does no allocation, no locks, no I/O, no transcendental per sample.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace st
{

constexpr int kNumFxA = 44 + 1;
constexpr int kNumFxB = 32 + 1;

inline const char* const kFxANames[kNumFxA] = {
    "None", "Room 1", "Room 2", "Room 3", "Hall 1", "Hall 2", "Plate", "Delay", "Panning Delay", "Multitap 1",
    "Multitap Pan", "3 Tap", "3 Tap Pan", "Soft Room", "Warm Room", "Perfect Room", "Tiled Room", "Hard Plate",
    "Warm Hall", "Spacious Hall", "Bright Hall", "Brt Hall Pan", "Bright Plate", "BBall Court", "Gymnasium",
    "Cavern", "Concert 9", "Concert 10 Pan", "Reverse Gate", "Gate 2", "Gate Pan", "Concert 11", "MediumConcert",
    "Large Concert", "Lg Concert Pan", "Canyon", "DelayVerb 1", "DelayVerb 2", "DelayVerb 3", "DelayVerb4Pan",
    "DelayVerb5Pan", "DelayVerb 6", "DelayVerb 7", "DelayVerb 8", "DelayVerb 9"};

inline const char* const kFxBNames[kNumFxB] = {
    "None", "Chorus 1", "Chorus 2", "Chorus 3", "Chorus 4", "Chorus 5", "Doubling", "Slapback", "Flange 1",
    "Flange 2", "Flange 3", "Flange 4", "Flange 5", "Flange 6", "Flange 7", "Big Chorus", "Symphonic", "Ensemble",
    "Delay", "Delay Stereo", "Delay Stereo 2", "Panning Delay", "Delay Chorus", "Pan Dly Chrs 1", "Pan Dly Chrs 2",
    "DualTap 1/3", "DualTap 1/4", "Vibrato", "Distortion 1", "Distortion 2", "DistortedFlange", "DistortedChorus",
    "DistortedDouble"};

namespace fxd
{

constexpr float kAD = 1e-18f;      // anti-denormal offset for loop filters
constexpr float kPi = 3.14159265358979f;
constexpr int kChunk = 512;

inline int pow2ge(int n)
{
    int p = 4;
    while (p < n) p <<= 1;
    return p;
}

// Power-of-two circular delay line. read(d) = the sample pushed d pushes ago (d >= 1).
struct Line
{
    std::vector<float> b;
    int mask = 3, w = 0;
    void alloc(int n)
    {
        const int s = pow2ge(n);
        b.assign((size_t)s, 0.0f);
        mask = s - 1;
        w = 0;
    }
    void clear()
    {
        std::fill(b.begin(), b.end(), 0.0f);
        w = 0;
    }
    int size() const { return mask + 1; }
    inline void push(float x)
    {
        b[(size_t)w] = x;
        w = (w + 1) & mask;
    }
    inline float read(int d) const { return b[(size_t)((w - d) & mask)]; }
    inline float readf(float d) const
    {
        const int i = (int)d;
        const float f = d - (float)i;
        const int p = (w - i) & mask;
        const float a = b[(size_t)p], c = b[(size_t)((p - 1) & mask)];
        return a + (c - a) * f;
    }
};

// Quadrature sine oscillator (rotation recurrence, renormalised once per block).
struct Osc
{
    float s = 0.0f, c = 1.0f, cw = 1.0f, sw = 0.0f;
    void setW(float w)
    {
        cw = std::cos(w);
        sw = std::sin(w);
    }
    void reset()
    {
        s = 0.0f;
        c = 1.0f;
    }
    inline void tick()
    {
        const float ns = s * cw + c * sw;
        c = c * cw - s * sw;
        s = ns;
    }
    void renorm()
    {
        const float g = 1.5f - 0.5f * (s * s + c * c);
        s *= g;
        c *= g;
    }
};

inline float lpCoef(float fc, float fs) // one-pole: y += k (x - y)
{
    fc = std::min(fc, fs * 0.45f);
    return 1.0f - std::exp(-2.0f * kPi * fc / fs);
}

inline float clip(float x) // tanh-like rational, |out| <= 1
{
    x = std::max(-3.0f, std::min(3.0f, x));
    return x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
}

// ---------------------------------------------------------------------------------------------- FX A tables
enum AKind : uint8_t { K_REV, K_GATE, K_RGATE, K_DELAY, K_DV };

struct ARev // size (x line lengths), pre-delay ms, ER level, ER time scale, diffusion g, mod ms, RT min/max s, fc max Hz, level
{
    float size, pre, er, erScale, diff, mod, rtMin, rtMax, fc, T;
};
struct ADly // mode 0 none, 1 stereo, 2 ping-pong, 3 multitap; taps in ms
{
    uint8_t mode, n;
    float t[6], g[6], pan[6];
    float fbMax, gain;
};
struct ACfg
{
    AKind kind;
    bool pan;
    ARev rev;
    ADly dly;
};

#define ST_ND                                                                                                      \
    {                                                                                                              \
        0, 0, {0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0}, 0, 0                                     \
    }
#define ST_NR                                                                                                      \
    {                                                                                                              \
        1, 0, 0, 1, 0.6f, 0, 1, 2, 10000, 0.5f                                                                     \
    }

inline const ACfg kACfg[44] = {
    // 1 Room 1, 2 Room 2, 3 Room 3
    {K_REV, false, {0.55f, 0, 0.5f, 0.6f, 0.55f, 0, 0.2f, 2.5f, 12000, 0.55f}, ST_ND},
    {K_REV, false, {0.70f, 3, 0.4f, 0.8f, 0.60f, 0, 0.25f, 3.5f, 10000, 0.55f}, ST_ND},
    {K_REV, false, {0.85f, 6, 0.35f, 1.0f, 0.65f, 0.1f, 0.3f, 4.5f, 9000, 0.55f}, ST_ND},
    // 4 Hall 1, 5 Hall 2, 6 Plate
    {K_REV, false, {1.10f, 12, 0.3f, 1.2f, 0.70f, 0.3f, 0.6f, 8.0f, 11000, 0.55f}, ST_ND},
    {K_REV, false, {1.40f, 20, 0.25f, 1.5f, 0.72f, 0.4f, 0.8f, 10.0f, 10000, 0.55f}, ST_ND},
    {K_REV, false, {0.90f, 0, 0.0f, 1.0f, 0.78f, 0.6f, 0.4f, 6.0f, 16000, 0.55f}, ST_ND},
    // 7 Delay, 8 Panning Delay
    {K_DELAY, false, ST_NR, {1, 1, {380, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0}, 0.85f, 0.75f}},
    {K_DELAY, false, ST_NR, {2, 1, {300, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0}, 0.85f, 0.75f}},
    // 9 Multitap 1, 10 Multitap Pan, 11 3 Tap, 12 3 Tap Pan
    {K_DELAY, false, ST_NR,
     {3, 5, {90, 170, 260, 390, 520, 0}, {0.8f, 0.7f, 0.6f, 0.5f, 0.45f, 0}, {-0.5f, 0.5f, -0.3f, 0.3f, 0, 0}, 0.7f,
      0.8f}},
    {K_DELAY, false, ST_NR,
     {3, 6, {80, 160, 240, 320, 400, 480}, {0.8f, 0.7f, 0.65f, 0.55f, 0.5f, 0.45f}, {-1, 1, -0.7f, 0.7f, -0.4f, 0.4f},
      0.7f, 0.8f}},
    {K_DELAY, false, ST_NR,
     {3, 3, {150, 300, 450, 0, 0, 0}, {0.85f, 0.7f, 0.55f, 0, 0, 0}, {0, 0, 0, 0, 0, 0}, 0.75f, 0.8f}},
    {K_DELAY, false, ST_NR,
     {3, 3, {150, 300, 450, 0, 0, 0}, {0.85f, 0.7f, 0.55f, 0, 0, 0}, {-1, 0, 1, 0, 0, 0}, 0.75f, 0.8f}},
    // 13 Soft Room, 14 Warm Room, 15 Perfect Room, 16 Tiled Room, 17 Hard Plate
    {K_REV, false, {0.70f, 4, 0.3f, 0.8f, 0.60f, 0.1f, 0.2f, 3.0f, 5500, 0.55f}, ST_ND},
    {K_REV, false, {0.80f, 5, 0.35f, 0.9f, 0.60f, 0.1f, 0.25f, 3.5f, 4000, 0.55f}, ST_ND},
    {K_REV, false, {0.75f, 2, 0.45f, 0.8f, 0.70f, 0.15f, 0.3f, 4.0f, 14000, 0.55f}, ST_ND},
    {K_REV, false, {0.60f, 0, 0.7f, 0.5f, 0.40f, 0, 0.3f, 4.0f, 15000, 0.5f}, ST_ND},
    {K_REV, false, {0.80f, 0, 0.0f, 1.0f, 0.70f, 0.3f, 0.4f, 5.0f, 18000, 0.5f}, ST_ND},
    // 18 Warm Hall, 19 Spacious Hall, 20 Bright Hall, 21 Brt Hall Pan, 22 Bright Plate
    {K_REV, false, {1.20f, 15, 0.25f, 1.3f, 0.72f, 0.35f, 0.8f, 10.0f, 5000, 0.55f}, ST_ND},
    {K_REV, false, {1.60f, 25, 0.25f, 1.6f, 0.75f, 0.4f, 1.0f, 12.0f, 9000, 0.55f}, ST_ND},
    {K_REV, false, {1.20f, 12, 0.3f, 1.2f, 0.72f, 0.3f, 0.7f, 9.0f, 16000, 0.5f}, ST_ND},
    {K_REV, true, {1.20f, 12, 0.3f, 1.2f, 0.72f, 0.3f, 0.7f, 9.0f, 16000, 0.5f}, ST_ND},
    {K_REV, false, {0.85f, 0, 0.0f, 0.8f, 0.55f, 0.5f, 0.4f, 5.5f, 18000, 0.5f}, ST_ND},
    // 23 BBall Court, 24 Gymnasium, 25 Cavern
    {K_REV, false, {1.70f, 30, 0.35f, 2.0f, 0.45f, 0, 0.8f, 8.0f, 13000, 0.5f}, ST_ND},
    {K_REV, false, {1.90f, 35, 0.3f, 2.2f, 0.50f, 0, 1.0f, 10.0f, 10000, 0.5f}, ST_ND},
    {K_REV, false, {2.10f, 45, 0.15f, 2.5f, 0.75f, 0.5f, 1.5f, 20.0f, 6000, 0.55f}, ST_ND},
    // 26 Concert 9, 27 Concert 10 Pan
    {K_REV, false, {1.40f, 18, 0.3f, 1.4f, 0.74f, 0.4f, 0.8f, 11.0f, 10000, 0.55f}, ST_ND},
    {K_REV, true, {1.50f, 22, 0.3f, 1.5f, 0.74f, 0.4f, 0.9f, 12.0f, 10000, 0.55f}, ST_ND},
    // 28 Reverse Gate, 29 Gate 2, 30 Gate Pan
    {K_RGATE, false, {0.90f, 0, 0.2f, 0.7f, 0.70f, 0.1f, 1.0f, 1.8f, 12000, 0.6f}, ST_ND},
    {K_GATE, false, {0.90f, 0, 0.2f, 0.7f, 0.70f, 0.1f, 1.0f, 1.8f, 12000, 0.6f}, ST_ND},
    {K_GATE, true, {0.90f, 0, 0.2f, 0.7f, 0.70f, 0.1f, 1.0f, 1.8f, 12000, 0.6f}, ST_ND},
    // 31 Concert 11, 32 MediumConcert, 33 Large Concert, 34 Lg Concert Pan, 35 Canyon
    {K_REV, false, {1.50f, 20, 0.3f, 1.5f, 0.75f, 0.45f, 0.9f, 13.0f, 9000, 0.55f}, ST_ND},
    {K_REV, false, {1.30f, 16, 0.3f, 1.3f, 0.74f, 0.4f, 0.8f, 10.0f, 10000, 0.55f}, ST_ND},
    {K_REV, false, {1.80f, 28, 0.25f, 1.8f, 0.76f, 0.5f, 1.2f, 16.0f, 10000, 0.55f}, ST_ND},
    {K_REV, true, {1.80f, 28, 0.25f, 1.8f, 0.76f, 0.5f, 1.2f, 16.0f, 10000, 0.55f}, ST_ND},
    {K_REV, false, {2.10f, 90, 0.5f, 5.0f, 0.60f, 0.3f, 1.5f, 20.0f, 7000, 0.55f}, ST_ND},
    // 36..44 DelayVerb 1..9: the delay engine into a reverb
    {K_DV, false, {1.20f, 14, 0.2f, 1.2f, 0.72f, 0.3f, 0.8f, 8.0f, 9000, 0.55f},
     {1, 1, {250, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0}, 0.6f, 0.6f}},
    {K_DV, false, {0.85f, 6, 0.3f, 1.0f, 0.65f, 0.1f, 0.4f, 5.0f, 9000, 0.55f},
     {3, 4, {100, 200, 300, 400, 0, 0}, {0.8f, 0.7f, 0.6f, 0.5f, 0, 0}, {-0.4f, 0.4f, -0.2f, 0.2f, 0, 0}, 0.6f, 0.6f}},
    {K_DV, false, {0.90f, 0, 0.0f, 1.0f, 0.78f, 0.6f, 0.4f, 6.0f, 15000, 0.5f},
     {3, 3, {130, 260, 390, 0, 0, 0}, {0.85f, 0.7f, 0.55f, 0, 0, 0}, {0, 0, 0, 0, 0, 0}, 0.6f, 0.6f}},
    {K_DV, true, {1.20f, 14, 0.2f, 1.2f, 0.72f, 0.3f, 0.8f, 9.0f, 10000, 0.55f},
     {2, 1, {220, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0}, 0.6f, 0.6f}},
    {K_DV, true, {1.60f, 25, 0.2f, 1.6f, 0.75f, 0.4f, 1.0f, 12.0f, 10000, 0.55f},
     {3, 5, {70, 140, 210, 280, 350, 0}, {0.8f, 0.7f, 0.6f, 0.5f, 0.45f, 0}, {-1, 1, -0.6f, 0.6f, 0, 0}, 0.6f, 0.6f}},
    {K_DV, false, {0.85f, 0, 0.0f, 0.8f, 0.55f, 0.5f, 0.4f, 5.5f, 18000, 0.5f},
     {1, 1, {120, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0}, 0.5f, 0.6f}},
    {K_DV, false, {2.10f, 45, 0.15f, 2.5f, 0.75f, 0.5f, 1.5f, 20.0f, 6000, 0.55f},
     {1, 1, {500, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0}, 0.6f, 0.6f}},
    {K_DV, false, {1.20f, 12, 0.3f, 1.2f, 0.72f, 0.3f, 0.7f, 9.0f, 16000, 0.5f},
     {3, 3, {180, 360, 540, 0, 0, 0}, {0.85f, 0.7f, 0.55f, 0, 0, 0}, {-0.6f, 0, 0.6f, 0, 0, 0}, 0.6f, 0.6f}},
    {K_DV, false, {0.80f, 3, 0.4f, 0.8f, 0.60f, 0.1f, 0.3f, 3.5f, 10000, 0.55f},
     {2, 1, {160, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0}, 0.6f, 0.6f}},
};

// ---------------------------------------------------------------------------------------------- reverb engine
class Reverb
{
public:
    static constexpr int N = 8;

    void prepare(float fs)
    {
        fs_ = fs;
        const float ms = fs * 0.001f;
        ls_ = pow2ge((int)(kBase[N - 1] * 2.15f * ms) + 64 + (int)(2.0f * ms));
        lmask_ = ls_ - 1;
        buf_.assign((size_t)ls_ * N, 0.0f);
        ps_ = pow2ge((int)(310.0f * ms));
        pmask_ = ps_ - 1;
        pre_.assign((size_t)ps_ * 2, 0.0f);
        for (int i = 0; i < 4; ++i) ap_[i].alloc((int)(kApMs[i] * ms) + 8);
        key_ = -1.0f;
        osc_.setW(2.0f * kPi * 0.6f / fs);
        panOsc_.setW(2.0f * kPi * 0.33f / fs);
        clear();
    }
    void clear()
    {
        std::fill(buf_.begin(), buf_.end(), 0.0f);
        std::fill(pre_.begin(), pre_.end(), 0.0f);
        for (int i = 0; i < N; ++i) lp_[i] = 0.0f;
        for (int i = 0; i < 4; ++i) ap_[i].clear();
        w_ = pw_ = 0;
        osc_.reset();
        panOsc_.reset();
    }
    size_t bytes() const
    {
        size_t s = (buf_.size() + pre_.size()) * 4;
        for (int i = 0; i < 4; ++i) s += ap_[i].b.size() * 4;
        return s;
    }

    void setup(int alg, float decay, float damp)
    {
        const float key = (float)alg * 1e6f + decay * 1e3f + damp;
        if (key == key_) return;
        key_ = key;
        const ARev& c = kACfg[alg].rev;
        const float rt = c.rtMin * std::pow(c.rtMax / c.rtMin, std::max(0.0f, std::min(90.0f, decay)) / 90.0f);
        const float ms = fs_ * 0.001f;
        modS_ = c.mod * ms;
        float gsum = 0.0f;
        for (int i = 0; i < N; ++i)
        {
            float len = kBase[i] * c.size * ms;
            len = std::max(6.0f, std::min(len, (float)ls_ - modS_ - 8.0f));
            len_[i] = len;
            ilen_[i] = (int)(len + 0.5f);
            g_[i] = std::pow(10.0f, -3.0f * len / (rt * fs_));
            gsum += g_[i];
        }
        const float gm = gsum / (float)N;
        inG_ = 1.4f * c.T * std::pow(std::max(1e-4f, 1.0f - gm * gm), 0.35f);
        const float fc = std::max(500.0f, c.fc * std::pow(700.0f / c.fc, std::max(0.0f, std::min(127.0f, damp)) / 127.0f));
        kd_ = lpCoef(fc, fs_);
        apG_ = c.diff;
        preS_ = std::max(1, (int)(c.pre * ms));
        erLevel_ = c.er * 0.5f;
        for (int k = 0; k < 4; ++k)
        {
            erT_[0][k] = std::max(1, std::min(ps_ - 2, (int)(kErL[k] * c.erScale * ms)));
            erT_[1][k] = std::max(1, std::min(ps_ - 2, (int)(kErR[k] * c.erScale * ms)));
        }
        for (int i = 0; i < 4; ++i)
            apS_[i] = std::max(2, (int)(kApMs[i] * ms * (0.6f + 0.4f * c.diff / 0.7f)));
        pan_ = kACfg[alg].pan;
    }

    // overwrites oL/oR with the wet return
    void process(const float* inL, const float* inR, float* oL, float* oR, int n)
    {
        float* const b = buf_.data();
        float* const pl = pre_.data();
        float* const pr = pre_.data() + ps_;
        for (int i = 0; i < n; ++i)
        {
            osc_.tick();
            panOsc_.tick();
            pl[pw_] = inL[i];
            pr[pw_] = inR[i];
            const int pw = pw_;
            pw_ = (pw_ + 1) & pmask_;
            float dl = pl[(pw_ - preS_) & pmask_], dr = pr[(pw_ - preS_) & pmask_];
            float erL = 0.0f, erR = 0.0f;
            if (erLevel_ > 0.0f)
            {
                for (int k = 0; k < 4; ++k)
                {
                    erL += kErG[k] * pl[(pw_ - erT_[0][k]) & pmask_];
                    erR += kErG[k] * pr[(pw_ - erT_[1][k]) & pmask_];
                }
                erL *= erLevel_;
                erR *= erLevel_;
            }
            (void)pw;
            dl = allpass(0, dl);
            dl = allpass(1, dl);
            dr = allpass(2, dr);
            dr = allpass(3, dr);

            const int w = w_;
            float x[N];
            const float m0 = modS_ * osc_.s, m1 = modS_ * osc_.c;
            x[0] = b[(w - ilen_[0]) & lmask_];
            x[1] = frd(b + ls_, w, len_[1] + m0);
            x[2] = b[2 * ls_ + ((w - ilen_[2]) & lmask_)];
            x[3] = frd(b + 3 * ls_, w, len_[3] + m1);
            x[4] = b[4 * ls_ + ((w - ilen_[4]) & lmask_)];
            x[5] = b[5 * ls_ + ((w - ilen_[5]) & lmask_)];
            x[6] = frd(b + 6 * ls_, w, len_[6] + 0.7f * m0 + 0.7f * m1);
            x[7] = b[7 * ls_ + ((w - ilen_[7]) & lmask_)];

            float v[N];
            for (int k = 0; k < N; ++k)
            {
                lp_[k] += kd_ * (x[k] - lp_[k]) + kAD;
                v[k] = g_[k] * lp_[k];
            }
            const float a0 = v[0] + v[1], a1 = v[0] - v[1], a2 = v[2] + v[3], a3 = v[2] - v[3];
            const float a4 = v[4] + v[5], a5 = v[4] - v[5], a6 = v[6] + v[7], a7 = v[6] - v[7];
            const float b0 = a0 + a2, b1 = a1 + a3, b2 = a0 - a2, b3 = a1 - a3;
            const float b4 = a4 + a6, b5 = a5 + a7, b6 = a4 - a6, b7 = a5 - a7;
            const float s = 0.35355339f;
            const float l = inG_;
            b[w] = (b0 + b4) * s + l * dl;
            b[ls_ + w] = (b1 + b5) * s - l * dr;
            b[2 * ls_ + w] = (b2 + b6) * s - l * dl;
            b[3 * ls_ + w] = (b3 + b7) * s + l * dr;
            b[4 * ls_ + w] = (b0 - b4) * s + l * dl;
            b[5 * ls_ + w] = (b1 - b5) * s + l * dr;
            b[6 * ls_ + w] = (b2 - b6) * s + l * dl;
            b[7 * ls_ + w] = (b3 - b7) * s - l * dr;
            w_ = (w + 1) & lmask_;

            float wl = 0.5f * (x[0] - x[2] + x[4] - x[6]) + erL;
            float wr = 0.5f * (x[1] + x[3] - x[5] - x[7]) + erR;
            if (pan_)
            {
                const float p = panOsc_.s;
                wl *= 1.0f - 0.85f * std::max(0.0f, p);
                wr *= 1.0f + 0.85f * std::min(0.0f, p);
            }
            oL[i] = wl;
            oR[i] = wr;
        }
        osc_.renorm();
        panOsc_.renorm();
    }

private:
    // fractional read; w is the index of the slot about to be written (so read(1) = b[w-1])
    inline float frd(const float* lb, int w, float d) const
    {
        const int i = (int)d;
        const float f = d - (float)i;
        const int p = (w - i) & lmask_;
        const float a = lb[p], c = lb[(p - 1) & lmask_];
        return a + (c - a) * f;
    }
    inline float allpass(int k, float x)
    {
        Line& a = ap_[k];
        const float d = a.read(apS_[k]);
        const float v = x + apG_ * d;
        a.push(v);
        return d - apG_ * v;
    }

    static constexpr float kBase[N] = {17.3f, 23.1f, 29.7f, 37.9f, 43.3f, 51.1f, 59.9f, 67.7f};
    static constexpr float kApMs[4] = {4.7f, 7.3f, 5.3f, 8.1f};
    static constexpr float kErL[4] = {3.1f, 9.7f, 19.3f, 31.7f};
    static constexpr float kErR[4] = {4.3f, 12.7f, 22.9f, 41.3f};
    static constexpr float kErG[4] = {0.9f, 0.7f, 0.5f, 0.35f};

    float fs_ = 48000.0f, key_ = -1.0f;
    std::vector<float> buf_, pre_;
    Line ap_[4];
    int ls_ = 4, lmask_ = 3, ps_ = 4, pmask_ = 3, w_ = 0, pw_ = 0;
    float lp_[N] = {}, g_[N] = {}, len_[N] = {};
    int ilen_[N] = {}, apS_[4] = {2, 2, 2, 2}, preS_ = 1, erT_[2][4] = {};
    float kd_ = 0.5f, inG_ = 0.1f, apG_ = 0.5f, modS_ = 0.0f, erLevel_ = 0.0f;
    bool pan_ = false;
    Osc osc_, panOsc_;
};

// ---------------------------------------------------------------------------------------------- A delay engine
class DelayA
{
public:
    void prepare(float fs)
    {
        fs_ = fs;
        l0_.alloc((int)(0.66f * fs + 64));
        l1_.alloc((int)(0.66f * fs + 64));
        key_ = -1.0f;
        clear();
    }
    void clear()
    {
        l0_.clear();
        l1_.clear();
        lp0_ = lp1_ = 0.0f;
    }
    size_t bytes() const { return (l0_.b.size() + l1_.b.size()) * 4; }

    void setup(int alg, float decay, float damp)
    {
        const float key = (float)alg * 1e6f + decay * 1e3f + damp;
        if (key == key_) return;
        key_ = key;
        const ADly& d = kACfg[alg].dly;
        mode_ = d.mode;
        n_ = d.n;
        const float ms = fs_ * 0.001f;
        for (int k = 0; k < n_; ++k)
        {
            t_[k] = std::max(1, std::min(l0_.size() - 2, (int)(d.t[k] * ms)));
            g_[k] = d.g[k] * d.gain;
            const float a = (d.pan[k] + 1.0f) * kPi * 0.25f;
            pl_[k] = std::cos(a);
            pr_[k] = std::sin(a);
            if (d.pan[k] == 0.0f) pl_[k] = pr_[k] = 0.70710678f;
        }
        gain_ = d.gain;
        fb_ = std::min(0.85f, d.fbMax * std::max(0.0f, std::min(90.0f, decay)) / 90.0f);
        const float fc = std::max(800.0f, 12000.0f * std::pow(1500.0f / 12000.0f, std::max(0.0f, std::min(127.0f, damp)) / 127.0f));
        kd_ = lpCoef(fc, fs_);
    }

    void process(const float* inL, const float* inR, float* oL, float* oR, int n)
    {
        if (mode_ == 1)
        {
            const int t = t_[0];
            for (int i = 0; i < n; ++i)
            {
                const float x0 = l0_.read(t), x1 = l1_.read(t);
                lp0_ += kd_ * (x0 - lp0_) + kAD;
                lp1_ += kd_ * (x1 - lp1_) + kAD;
                l0_.push(inL[i] + fb_ * lp0_);
                l1_.push(inR[i] + fb_ * lp1_);
                oL[i] = x0 * gain_;
                oR[i] = x1 * gain_;
            }
        }
        else if (mode_ == 2)
        {
            const int t = t_[0];
            for (int i = 0; i < n; ++i)
            {
                const float m = 0.5f * (inL[i] + inR[i]);
                const float x0 = l0_.read(t), x1 = l1_.read(t);
                lp1_ += kd_ * (x1 - lp1_) + kAD;
                l0_.push(m + fb_ * lp1_);
                l1_.push(x0);
                oL[i] = x0 * gain_;
                oR[i] = x1 * gain_;
            }
        }
        else
        {
            const int last = t_[n_ - 1];
            for (int i = 0; i < n; ++i)
            {
                const float m = 0.5f * (inL[i] + inR[i]);
                float yl = 0.0f, yr = 0.0f;
                for (int k = 0; k < n_; ++k)
                {
                    const float x = g_[k] * l0_.read(t_[k]);
                    yl += x * pl_[k];
                    yr += x * pr_[k];
                }
                lp0_ += kd_ * (l0_.read(last) - lp0_) + kAD;
                l0_.push(m + fb_ * lp0_);
                oL[i] = yl;
                oR[i] = yr;
            }
        }
    }

private:
    float fs_ = 48000.0f, key_ = -1.0f;
    Line l0_, l1_;
    int mode_ = 0, n_ = 0, t_[6] = {};
    float g_[6] = {}, pl_[6] = {}, pr_[6] = {};
    float fb_ = 0.0f, kd_ = 0.5f, gain_ = 1.0f, lp0_ = 0.0f, lp1_ = 0.0f;
};

// ---------------------------------------------------------------------------------------------- gate
class Gate
{
public:
    void prepare(float fs)
    {
        fs_ = fs;
        rel_ = std::exp(-1.0f / (0.005f * fs));
        sm_ = 1.0f - std::exp(-1.0f / (0.0008f * fs));
        reset();
    }
    void reset()
    {
        env_ = gain_ = 0.0f;
        t_ = -1;
        armed_ = true;
        flip_ = false;
        pl_ = pr_ = 1.0f;
        spl_ = spr_ = 1.0f;
    }
    // type 0 gate, 1 reverse; hold in seconds
    void apply(const float* aL, const float* aR, float* wL, float* wR, int n, bool reverse, bool pan, float holdS)
    {
        const int hold = std::max(1, (int)(holdS * fs_));
        const int relS = std::max(1, (int)(0.025f * fs_));
        for (int i = 0; i < n; ++i)
        {
            const float a = std::fabs(aL[i]) + std::fabs(aR[i]);
            env_ = std::max(a, env_ * rel_);
            if (armed_ && env_ > 0.02f)
            {
                armed_ = false;
                t_ = 0;
                flip_ = !flip_;
                pl_ = pan ? (flip_ ? 1.2f : 0.25f) : 1.0f;
                pr_ = pan ? (flip_ ? 0.25f : 1.2f) : 1.0f;
            }
            else if (env_ < 0.008f)
                armed_ = true;
            float tg = 0.0f;
            if (t_ >= 0)
            {
                if (reverse)
                {
                    const float r = (float)t_ / (float)hold;
                    tg = r * r;
                    if (++t_ >= hold) t_ = -1;
                }
                else
                {
                    tg = t_ < hold ? 1.0f : std::max(0.0f, 1.0f - (float)(t_ - hold) / (float)relS);
                    if (++t_ >= hold + relS) t_ = -1;
                }
            }
            gain_ += (tg - gain_) * sm_;
            spl_ += (pl_ - spl_) * 0.002f;
            spr_ += (pr_ - spr_) * 0.002f;
            wL[i] *= gain_ * spl_;
            wR[i] *= gain_ * spr_;
        }
    }

private:
    float fs_ = 48000.0f, rel_ = 0.99f, sm_ = 0.03f, env_ = 0.0f, gain_ = 0.0f, pl_ = 1, pr_ = 1, spl_ = 1, spr_ = 1;
    int t_ = -1;
    bool armed_ = true, flip_ = false;
};

// ---------------------------------------------------------------------------------------------- FX B tables
enum BMode : uint8_t { B_MOD, B_DLY_MONO, B_DLY_ST, B_DLY_X, B_PING, B_DUAL, B_DIST };

struct BCfg
{
    BMode mode;
    uint8_t nv;
    float minMs, maxMs;
    float depthMs; // >0 ms; <0 relative to the base delay (flangers)
    float fbMax;   // negative = inverted feedback
    float rateMul;
    float spread;  // voice phase spacing
    float chPhase; // right channel LFO phase offset
    float lfo2Mul, lfo2Mix;
    float extra;   // slapback: right offset ms; dual: tap ratio; stereo delay: right/left time ratio; dist: bias
    float drive;   // distortion in front of the modulation (0 none)
};

constexpr float P = kPi;
inline const BCfg kBCfg[32] = {
    // 1-5 Chorus
    {B_MOD, 1, 6, 24, 1.8f, 0.30f, 1.0f, 0, P, 1, 0, 0, 0},
    {B_MOD, 2, 8, 28, 2.2f, 0.35f, 1.0f, P, 0.5f * P, 1, 0, 0, 0},
    {B_MOD, 3, 8, 30, 2.5f, 0.40f, 1.0f, 0.667f * P, 0.33f * P, 1, 0, 0, 0},
    {B_MOD, 3, 12, 40, 4.0f, 0.45f, 0.6f, 0.667f * P, P, 1, 0, 0, 0},
    {B_MOD, 2, 4, 14, 1.0f, 0.50f, 1.6f, P, P, 0.37f, 0.4f, 0, 0},
    // 6 Doubling, 7 Slapback
    {B_MOD, 2, 18, 45, 0.8f, 0.0f, 0.5f, P, 0.7f * P, 1.63f, 0.5f, 0, 0},
    {B_MOD, 1, 30, 150, 0.25f, 0.35f, 1.0f, 0, 0, 1, 0, 6.0f, 0},
    // 8-14 Flange 1-7
    {B_MOD, 1, 0.25f, 8, -0.8f, 0.75f, 1.0f, 0, P, 1, 0, 0, 0},
    {B_MOD, 1, 0.25f, 8, -0.9f, 0.80f, 0.7f, 0, 0.5f * P, 1, 0, 0, 0},
    {B_MOD, 1, 0.5f, 12, -0.7f, 0.60f, 1.3f, 0, P, 1, 0, 0, 0},
    {B_MOD, 1, 0.25f, 6, -0.85f, 0.85f, 0.5f, 0, 0, 2.9f, 0.25f, 0, 0},
    {B_MOD, 1, 0.25f, 8, -0.8f, -0.75f, 1.0f, 0, P, 1, 0, 0, 0},
    {B_MOD, 1, 0.25f, 8, -0.9f, -0.80f, 0.7f, 0, 0.5f * P, 1, 0, 0, 0},
    {B_MOD, 1, 0.15f, 5, -0.95f, -0.80f, 0.35f, 0, P, 1, 0, 0, 0},
    // 15 Big Chorus, 16 Symphonic, 17 Ensemble
    {B_MOD, 4, 10, 36, 3.5f, 0.25f, 1.0f, 0.5f * P, P, 0.23f, 0.35f, 0, 0},
    {B_MOD, 3, 8, 32, 3.0f, 0.15f, 1.0f, 0.667f * P, 0.667f * P, 4.7f, 0.15f, 0, 0},
    {B_MOD, 3, 6, 22, 2.2f, 0.0f, 0.5f, 0.667f * P, P, 10.0f, 0.25f, 0, 0},
    // 18 Delay, 19 Delay Stereo, 20 Delay Stereo 2, 21 Panning Delay, 22 Delay Chorus, 23/24 Pan Dly Chrs
    {B_DLY_MONO, 1, 5, 635, 0, 0.85f, 1.0f, 0, 0, 1, 0, 1.0f, 0},
    {B_DLY_ST, 1, 5, 635, 0, 0.85f, 1.0f, 0, 0, 1, 0, 1.0f, 0},
    {B_DLY_X, 1, 5, 635, 0, 0.85f, 1.0f, 0, 0, 1, 0, 0.75f, 0},
    {B_PING, 1, 5, 635, 0, 0.85f, 1.0f, 0, 0, 1, 0, 1.0f, 0},
    {B_DLY_ST, 1, 5, 635, 2.8f, 0.80f, 1.0f, 0, P, 1, 0, 1.0f, 0},
    {B_PING, 1, 5, 635, 2.0f, 0.80f, 1.0f, 0, P, 1, 0, 1.0f, 0},
    {B_PING, 1, 5, 635, 4.0f, 0.80f, 0.7f, 0, P, 1, 0, 1.0f, 0},
    // 25/26 DualTap
    {B_DUAL, 1, 5, 635, 0, 0.85f, 1.0f, 0, 0, 1, 0, 1.0f / 3.0f, 0},
    {B_DUAL, 1, 5, 635, 0, 0.85f, 1.0f, 0, 0, 1, 0, 0.25f, 0},
    // 27 Vibrato
    {B_MOD, 1, 3, 12, 2.5f, 0.0f, 1.0f, 0, 0.15f * P, 1, 0, 0, 0},
    // 28/29 Distortion
    {B_DIST, 1, 0, 0, 0, 0.0f, 1.0f, 0, 0, 1, 0, 0.25f, 0},
    {B_DIST, 1, 0, 0, 0, 0.0f, 1.0f, 0, 0, 1, 0, 0.0f, 0},
    // 30-32 Distorted Flange / Chorus / Double
    {B_MOD, 1, 0.25f, 8, -0.8f, 0.70f, 1.0f, 0, P, 1, 0, 0, 5.0f},
    {B_MOD, 2, 8, 28, 2.2f, 0.35f, 1.0f, P, 0.5f * P, 1, 0, 0, 5.0f},
    {B_MOD, 2, 18, 45, 0.8f, 0.0f, 0.5f, P, 0.7f * P, 1.63f, 0.5f, 0, 5.0f},
};

// ---------------------------------------------------------------------------------------------- FX B engine
class FxBEngine
{
public:
    void prepare(float fs)
    {
        fs_ = fs;
        ln_[0].alloc((int)(0.66f * fs + 64));
        ln_[1].alloc((int)(0.66f * fs + 64));
        key_ = -1.0f;
        reset();
    }
    void reset()
    {
        ln_[0].clear();
        ln_[1].clear();
        fbs_[0] = fbs_[1] = 0.0f;
        o1_.reset();
        o2_.reset();
        for (int c = 0; c < 2; ++c) hp_[c] = tone_[c] = dcx_[c] = dcy_[c] = dlp_[c] = 0.0f;
        baseSm_ = -1.0f;
        primed_ = false;
    }
    size_t bytes() const { return (ln_[0].b.size() + ln_[1].b.size()) * 4; }

    void setup(int alg, float feedback, float rate, float delay)
    {
        const float key = (float)alg * 1e7f + feedback * 1e4f + rate * 1e2f + delay;
        if (key == key_) return;
        key_ = key;
        cfg_ = &kBCfg[alg];
        const BCfg& c = *cfg_;
        const float f01 = std::max(0.0f, std::min(127.0f, feedback)) / 127.0f;
        const float d01 = std::max(0.0f, std::min(127.0f, delay)) / 127.0f;
        const float r01 = std::max(0.0f, std::min(127.0f, rate)) / 127.0f;
        fb_ = std::max(-0.85f, std::min(0.85f, c.fbMax * (c.mode == B_DIST ? 0.0f : f01)));
        hz_ = 0.05f * std::pow(200.0f, r01) * c.rateMul;
        const float stp = c.mode == B_MOD ? 8.0f : 1.0f; // B_MOD ticks its LFOs once per 8 samples
        o1_.setW(2.0f * kPi * hz_ * stp / fs_);
        o2_.setW(2.0f * kPi * hz_ * c.lfo2Mul * stp / fs_);
        const float ms = fs_ * 0.001f;
        baseT_ = (c.minMs + d01 * (c.maxMs - c.minMs)) * ms;
        if (baseSm_ < 0.0f) baseSm_ = baseT_;
        const float maxD = (float)ln_[0].size() - 6.0f;
        depth_ = c.depthMs >= 0.0f ? c.depthMs * ms / (1.0f + 0.25f * hz_) : c.depthMs; // negative = relative
        const float ab = std::fabs(fb_);
        comp_ = (c.mode == B_MOD) ? std::sqrt(std::max(0.05f, 1.0f - ab)) : 0.7f;
        if (c.mode == B_MOD && c.nv == 1 && c.depthMs < 0.0f) comp_ *= 0.9f;
        kfb_ = lpCoef(c.mode == B_MOD ? 9000.0f : 6500.0f, fs_);
        maxD_ = maxD;
        nv_ = c.nv;
        for (int ch = 0; ch < 2; ++ch)
            for (int v = 0; v < 4; ++v)
            {
                const float ph = (float)ch * c.chPhase + (float)v * c.spread;
                const float cp = std::cos(ph), sp = std::sin(ph), mn = 1.0f / (1.0f + c.lfo2Mix);
                k1c_[ch][v] = cp * mn;
                k1s_[ch][v] = sp * mn;
                k2c_[ch][v] = cp * mn * c.lfo2Mix;
                k2s_[ch][v] = sp * mn * c.lfo2Mix;
            }
        extraS_ = c.extra * ms;
        // distortion
        drive_ = 1.0f + f01 * 39.0f;
        toneK_ = lpCoef(400.0f * std::pow(30.0f, r01), fs_);
        hpK_ = lpCoef(110.0f, fs_);
        preDrive_ = c.drive;
        preK_ = lpCoef(5000.0f, fs_);
        dcR_ = 1.0f - 2.0f * kPi * 20.0f / fs_;
        if (alg == 29 - 1) // Distortion 2 (index 28): harder, darker pre-filter
            drive_ *= 1.6f;
    }

    // overwrites oL/oR with the wet return
    void process(const float* inL, const float* inR, float* oL, float* oR, int n)
    {
        const BCfg& c = *cfg_;
        switch (c.mode)
        {
        case B_MOD: runMod(c, inL, inR, oL, oR, n); break;
        case B_DIST: runDist(c, inL, inR, oL, oR, n); break;
        default: runDelay(c, inL, inR, oL, oR, n); break;
        }
        o1_.renorm();
        o2_.renorm();
    }

private:
    inline float preDist(int ch, float x)
    {
        tone_[ch] += preK_ * (x - tone_[ch]) + kAD;
        return clip(tone_[ch] * preDrive_) * 0.55f;
    }
    inline float lfoAt(const BCfg& c, int ch, int v) const
    {
        (void)c;
        return o1_.s * k1c_[ch][v] + o1_.c * k1s_[ch][v] + o2_.s * k2c_[ch][v] + o2_.c * k2s_[ch][v];
    }

    // The LFO is slow, so the delay times are evaluated once per 8 samples and interpolated linearly in between.
    void runMod(const BCfg& c, const float* inL, const float* inR, float* oL, float* oR, int n)
    {
        constexpr int S = 8;
        const bool rel = c.depthMs < 0.0f;
        const float invNv = 1.0f / (float)nv_;
        const float voff = nv_ > 1 ? 1.7f * fs_ * 0.001f : 0.0f;
        auto target = [&](int ch, int v) {
            const float l = lfoAt(c, ch, v);
            float d = baseSm_ + (float)v * voff + (rel ? depth_ * baseSm_ * l : depth_ * l);
            if (ch && extraS_ > 0.0f) d += extraS_;
            return std::max(2.0f, std::min(maxD_, d));
        };
        if (!primed_)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int v = 0; v < nv_; ++v) dcur_[ch][v] = target(ch, v);
            primed_ = true;
        }
        for (int i0 = 0; i0 < n; i0 += S)
        {
            const int m = std::min(S, n - i0);
            o1_.tick();
            o2_.tick();
            baseSm_ += (baseT_ - baseSm_) * 0.0064f;
            float slope[2][4], dt[2][4];
            for (int ch = 0; ch < 2; ++ch)
                for (int v = 0; v < nv_; ++v)
                {
                    dt[ch][v] = target(ch, v);
                    slope[ch][v] = (dt[ch][v] - dcur_[ch][v]) * (1.0f / (float)S);
                }
            for (int j = 0; j < m; ++j)
            {
                const int i = i0 + j;
                for (int ch = 0; ch < 2; ++ch)
                {
                    float x = ch ? inR[i] : inL[i];
                    if (preDrive_ > 0.0f) x = preDist(ch, x);
                    float y = 0.0f;
                    for (int v = 0; v < nv_; ++v)
                    {
                        y += ln_[ch].readf(dcur_[ch][v]);
                        dcur_[ch][v] += slope[ch][v];
                    }
                    y *= invNv;
                    fbs_[ch] += kfb_ * (y - fbs_[ch]) + kAD;
                    ln_[ch].push(x + fb_ * fbs_[ch]);
                    (ch ? oR : oL)[i] = y * comp_;
                }
            }
            if (m < S)
                for (int ch = 0; ch < 2; ++ch)
                    for (int v = 0; v < nv_; ++v) dcur_[ch][v] = dt[ch][v];
        }
    }

    void runDelay(const BCfg& c, const float* inL, const float* inR, float* oL, float* oR, int n)
    {
        const bool modd = c.depthMs > 0.0f;
        for (int i = 0; i < n; ++i)
        {
            o1_.tick();
            baseSm_ += (baseT_ - baseSm_) * 0.0005f;
            const float m = 0.5f * (inL[i] + inR[i]);
            const float d0 = baseSm_;
            float dl = d0, dr = d0 * c.extra;
            if (c.mode == B_DLY_MONO || c.mode == B_PING) dr = d0;
            if (modd)
            {
                dl += depth_ * lfoAt(c, 0, 0);
                dr += depth_ * lfoAt(c, 1, 0);
            }
            dl = std::max(2.0f, std::min(maxD_, dl));
            dr = std::max(2.0f, std::min(maxD_, dr));
            switch (c.mode)
            {
            case B_DLY_MONO:
            {
                const float x = ln_[0].readf(dl);
                fbs_[0] += kfb_ * (x - fbs_[0]) + kAD;
                ln_[0].push(m + fb_ * fbs_[0]);
                oL[i] = oR[i] = x * comp_;
                break;
            }
            case B_DLY_ST:
            case B_DLY_X:
            {
                const float xl = ln_[0].readf(dl), xr = ln_[1].readf(dr);
                fbs_[0] += kfb_ * (xl - fbs_[0]) + kAD;
                fbs_[1] += kfb_ * (xr - fbs_[1]) + kAD;
                const bool cross = c.mode == B_DLY_X;
                ln_[0].push(inL[i] + fb_ * (cross ? fbs_[1] : fbs_[0]));
                ln_[1].push(inR[i] + fb_ * (cross ? fbs_[0] : fbs_[1]));
                oL[i] = xl * comp_;
                oR[i] = xr * comp_;
                break;
            }
            case B_PING:
            {
                const float x0 = ln_[0].readf(dl), x1 = ln_[1].readf(dr);
                fbs_[1] += kfb_ * (x1 - fbs_[1]) + kAD;
                ln_[0].push(m + fb_ * fbs_[1]);
                ln_[1].push(x0);
                oL[i] = x0 * comp_;
                oR[i] = x1 * comp_;
                break;
            }
            default: // B_DUAL
            {
                const float ta = ln_[0].readf(dl);
                const float tb = ln_[0].readf(std::max(2.0f, dl * c.extra));
                fbs_[0] += kfb_ * (ta - fbs_[0]) + kAD;
                ln_[0].push(m + fb_ * fbs_[0]);
                oL[i] = (0.8f * ta + 0.35f * tb) * comp_;
                oR[i] = (0.35f * ta + 0.8f * tb) * comp_;
                break;
            }
            }
        }
    }

    void runDist(const BCfg& c, const float* inL, const float* inR, float* oL, float* oR, int n)
    {
        const float bias = c.extra;
        for (int i = 0; i < n; ++i)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = ch ? inR[i] : inL[i];
                hp_[ch] += hpK_ * (x - hp_[ch]) + kAD;
                float y = clip((x - hp_[ch]) * drive_ + bias * 2.0f) - clip(bias * 2.0f);
                tone_[ch] += toneK_ * (y - tone_[ch]) + kAD;
                y = tone_[ch];
                const float o = y - dcx_[ch] + dcR_ * dcy_[ch];
                dcx_[ch] = y;
                dcy_[ch] = o + kAD;
                (ch ? oR : oL)[i] = o * 0.5f;
            }
        }
    }

    float fs_ = 48000.0f, key_ = -1.0f;
    const BCfg* cfg_ = &kBCfg[0];
    Line ln_[2];
    Osc o1_, o2_;
    float fb_ = 0, hz_ = 1, baseT_ = 100, baseSm_ = -1, depth_ = 0, comp_ = 1, kfb_ = 0.5f, maxD_ = 1000, extraS_ = 0;
    float drive_ = 1, toneK_ = 0.5f, hpK_ = 0.01f, preDrive_ = 0, preK_ = 0.5f, dcR_ = 0.999f;
    float k1c_[2][4] = {}, k1s_[2][4] = {}, k2c_[2][4] = {}, k2s_[2][4] = {}, fbs_[2] = {}, hp_[2] = {}, tone_[2] = {}, dcx_[2] = {}, dcy_[2] = {}, dlp_[2] = {};
    int nv_ = 1;
    bool primed_ = false;
    float dcur_[2][4] = {};
};

} // namespace fxd

// ---------------------------------------------------------------------------------------------- the effects unit
class Fx
{
public:
    // Allocates every delay line (call from the constructor or prepare only). fs up to 96000.
    void prepare(float fs)
    {
        fs_ = fs;
        rev_.prepare(fs);
        dly_.prepare(fs);
        gate_.prepare(fs);
        fb_.prepare(fs);
        algA_ = algB_ = 0;
        decay_ = 0;
        damp_ = 0;
        bToA_ = 0.0f;
        reset();
    }

    // alg 0 = none, 1..44; decay 0..90, damp 0..127 (hardware ranges)
    void setA(int alg, float decay, float damp)
    {
        alg = std::max(0, std::min(kNumFxA - 1, alg));
        if (alg != algA_)
        {
            algA_ = alg;
            rev_.clear();
            dly_.clear();
            gate_.reset();
            rev_.setup(std::max(0, alg - 1), 0, 0); // force a refresh below
            dly_.setup(std::max(0, alg - 1), 0, 0);
        }
        decay_ = decay;
        damp_ = damp;
        if (algA_ > 0)
        {
            const fxd::ACfg& c = fxd::kACfg[algA_ - 1];
            if (c.kind == fxd::K_REV || c.kind == fxd::K_GATE || c.kind == fxd::K_RGATE || c.kind == fxd::K_DV)
                rev_.setup(algA_ - 1, (c.kind == fxd::K_GATE || c.kind == fxd::K_RGATE) ? 45.0f : decay, damp);
            if (c.kind == fxd::K_DELAY || c.kind == fxd::K_DV) dly_.setup(algA_ - 1, decay, damp);
        }
    }

    // alg 0 = none, 1..32; feedback, lfoRate, delay 0..127
    void setB(int alg, float feedback, float lfoRate, float delay)
    {
        alg = std::max(0, std::min(kNumFxB - 1, alg));
        if (alg != algB_)
        {
            algB_ = alg;
            fb_.reset();
        }
        if (algB_ > 0) fb_.setup(algB_ - 1, feedback, lfoRate, delay);
    }

    // amount 0..100 %: how much of the FX B return is also sent into FX A
    void setBtoA(float amt) { bToA_ = std::max(0.0f, std::min(100.0f, amt)) * 0.01f; }

    void reset()
    {
        rev_.clear();
        dly_.clear();
        gate_.reset();
        fb_.reset();
        for (int i = 0; i < fxd::kChunk; ++i) bwL_[i] = bwR_[i] = 0.0f;
    }

    size_t memoryBytes() const { return rev_.bytes() + dly_.bytes() + fb_.bytes(); }

    // Adds the wet returns of FX A and FX B to outL/outR. aIn / bIn are the summed send buses.
    void process(const float* aInL, const float* aInR, const float* bInL, const float* bInR, float* outL, float* outR,
                 int n)
    {
        for (int pos = 0; pos < n; pos += fxd::kChunk)
        {
            const int m = std::min(fxd::kChunk, n - pos);
            const float* aL = aInL + pos;
            const float* aR = aInR + pos;
            float* oL = outL + pos;
            float* oR = outR + pos;
            const bool hasB = algB_ > 0;
            if (hasB)
            {
                fb_.process(bInL + pos, bInR + pos, bwL_, bwR_, m);
                for (int i = 0; i < m; ++i)
                {
                    oL[i] += bwL_[i];
                    oR[i] += bwR_[i];
                }
            }
            if (algA_ <= 0) continue;
            if (hasB && bToA_ > 0.0f)
            {
                for (int i = 0; i < m; ++i)
                {
                    aiL_[i] = aL[i] + bToA_ * bwL_[i];
                    aiR_[i] = aR[i] + bToA_ * bwR_[i];
                }
                aL = aiL_;
                aR = aiR_;
            }
            const fxd::ACfg& c = fxd::kACfg[algA_ - 1];
            switch (c.kind)
            {
            case fxd::K_REV:
                rev_.process(aL, aR, awL_, awR_, m);
                break;
            case fxd::K_GATE:
            case fxd::K_RGATE:
            {
                rev_.process(aL, aR, awL_, awR_, m);
                const bool rv = c.kind == fxd::K_RGATE;
                const float hold = rv ? 0.2f + 0.7f * decay_ / 90.0f : 0.12f + 0.6f * decay_ / 90.0f;
                gate_.apply(aL, aR, awL_, awR_, m, rv, c.pan, hold);
                break;
            }
            case fxd::K_DELAY:
                dly_.process(aL, aR, awL_, awR_, m);
                break;
            default: // K_DV
                dly_.process(aL, aR, dtL_, dtR_, m);
                for (int i = 0; i < m; ++i)
                {
                    riL_[i] = dtL_[i] + 0.4f * aL[i];
                    riR_[i] = dtR_[i] + 0.4f * aR[i];
                }
                rev_.process(riL_, riR_, awL_, awR_, m);
                for (int i = 0; i < m; ++i)
                {
                    awL_[i] += 0.6f * dtL_[i];
                    awR_[i] += 0.6f * dtR_[i];
                }
                break;
            }
            for (int i = 0; i < m; ++i)
            {
                oL[i] += awL_[i];
                oR[i] += awR_[i];
            }
        }
    }

    // Form used by st_common.h: send buses as pointer pairs; aToB is FxDef::aToB (0..127) = the "FxB -> FxA" amount.
    void process(const float* const sendA[2], const float* const sendB[2], float aToB, float* outL, float* outR, int n)
    {
        setBtoA(aToB * (100.0f / 127.0f));
        process(sendA[0], sendA[1], sendB[0], sendB[1], outL, outR, n);
    }

private:
    float fs_ = 48000.0f, decay_ = 0, damp_ = 0, bToA_ = 0;
    int algA_ = 0, algB_ = 0;
    fxd::Reverb rev_;
    fxd::DelayA dly_;
    fxd::Gate gate_;
    fxd::FxBEngine fb_;
    float bwL_[fxd::kChunk] = {}, bwR_[fxd::kChunk] = {}, aiL_[fxd::kChunk] = {}, aiR_[fxd::kChunk] = {};
    float awL_[fxd::kChunk] = {}, awR_[fxd::kChunk] = {}, dtL_[fxd::kChunk] = {}, dtR_[fxd::kChunk] = {};
    float riL_[fxd::kChunk] = {}, riR_[fxd::kChunk] = {};
};

} // namespace st
