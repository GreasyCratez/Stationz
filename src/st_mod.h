// st_mod.h - Stationz: the six-stage rate/level envelopes and the LFOs of a layer, run at control rate.
// SPDX-License-Identifier: MIT
//
// Envelope (the hardware's rate/level shape): Attack 1 moves to level 1 at rate 1, Attack 2 to level 2, Decay 1 to
// level 3, Decay 2 to level 4, which holds while the key is down. On release, Release 1 moves to level 5 and
// Release 2 to level 6. Each rate is the time a full-scale (0 -> 100 %) move would take, so short moves are quick.
// Repeat: when on, after Decay 2 the envelope jumps back to Attack 1 while the key is held.
// Levels are -100..+100 (%); the volume envelope is clamped to 0..100 by the voice.
//
// Rate 0..127 -> time: 1 ms at 0 to about 160 s at 127, exponential. The hardware's own table is not published in
// a form we could check; the end points agree with the hardware manual's description (fast to "very slow"), the curve is
// our reading. Tempo-based envelopes scale every time by 120 / tempo.
//
// LFO: 17 shapes in the hardware's order (see kLfoShapes), rate 0..127 -> 0.08 .. 18 Hz (the manual's range),
// key sync (restart on every note) or free running, delay (fade-in time, envelope rate scale), variation (each
// note's rate is moved by up to +-variation % at random).
#pragma once

#include <cmath>
#include <cstdint>

#include "st_common.h"

namespace st {

inline float envRateSeconds(int rate)
{
    if (rate <= 0) return 0.001f;
    if (rate > 127) rate = 127;
    return 0.001f * std::pow(2.0f, (float)rate * (17.3f / 127.0f));   // 0.001 s .. ~160 s
}

class Envelope
{
public:
    enum Stage { kIdle = -1, kA1 = 0, kA2, kD1, kD2, kR1, kR2, kDone };

    // Copies what it needs, so the preset may change under a sounding note without tearing the stage in progress.
    void start(const EnvDef& d, float ctrlRate, float tempoScale, bool legato)
    {
        def_ = d;
        ctrlRate_ = ctrlRate;
        tempoScale_ = d.mode == 2 ? tempoScale : 1.0f;
        if (!legato) value_ = 0.0f;
        enter(kA1);
    }
    void release() { if (stage_ != kIdle && stage_ < kR1) enter(kR1); }
    void kill() { stage_ = kIdle; value_ = 0.0f; }
    bool idle() const { return stage_ == kIdle || stage_ == kDone; }
    bool releasing() const { return stage_ >= kR1; }
    int stage() const { return stage_; }
    float value() const { return value_; }       // -1..+1

    // One control step. Returns the value.
    float step()
    {
        if (stage_ == kIdle || stage_ == kDone) return value_;
        if (stage_ == kD2 && !def_.repeat) { moveTo(target_); return value_; }   // sustain: settle on the level
        if (moveTo(target_))
        {
            if (stage_ == kD2 && def_.repeat) enter(kA1);
            else if (stage_ == kR2) stage_ = kDone;
            else if (stage_ < kD2 || stage_ == kR1) enter(stage_ + 1);
        }
        return value_;
    }

private:
    void enter(int s)
    {
        stage_ = s;
        target_ = (float)def_.level[s] * 0.01f;
        const float secs = envRateSeconds(def_.rate[s]) * tempoScale_;
        inc_ = 1.0f / (secs * ctrlRate_);        // full scale per step
    }
    // Linear move in the level domain; returns true when the target is reached.
    bool moveTo(float t)
    {
        if (value_ < t) { value_ += inc_; if (value_ >= t) { value_ = t; return true; } return false; }
        if (value_ > t) { value_ -= inc_; if (value_ <= t) { value_ = t; return true; } return false; }
        return true;
    }

    EnvDef def_;
    float ctrlRate_ = 3000.0f, tempoScale_ = 1.0f;
    int stage_ = kIdle;
    float value_ = 0.0f, target_ = 0.0f, inc_ = 0.0f;
};

// The 17 LFO shapes, in the hardware's order.
enum LfoShape
{
    kLfoRandom = 0, kLfoTriangle, kLfoSine, kLfoSaw, kLfoSquare, kLfoPulse33, kLfoPulse25, kLfoPulse16, kLfoPulse12,
    kLfoPatOctaves, kLfoPatFifthOct, kLfoPatSus4, kLfoPatNeener, kLfoSine12, kLfoSine135, kLfoSineNoise, kLfoHemiQuaver,
    kNumLfoShapes
};
static const char* const kLfoShapes[kNumLfoShapes] = {
    "Random", "Triangle", "Sine", "Sawtooth", "Square", "33% Pulse", "25% Pulse", "16% Pulse", "12% Pulse",
    "Pat: Octaves", "Pat: Fifth+Oct", "Pat: Sus4 trip", "Pat: Neener", "Sine 1,2", "Sine 1,3,5", "Sine+Noise",
    "Hemi-quaver"};

inline float lfoRateHz(int rate)
{
    if (rate < 0) rate = 0;
    if (rate > 127) rate = 127;
    return 0.08f * std::pow(18.0f / 0.08f, (float)rate / 127.0f);
}

class Lfo
{
public:
    void start(const LfoDef& d, float ctrlRate, uint32_t& rng, bool keySync, float freePhase)
    {
        def_ = d;
        const float var = (float)d.variation * 0.01f * (rand01(rng) * 2.0f - 1.0f);
        inc_ = lfoRateHz(d.rate) * (1.0f + 0.5f * var) / ctrlRate;
        phase_ = keySync ? 0.0f : freePhase;
        fade_ = d.delay ? 0.0f : 1.0f;
        fadeInc_ = d.delay ? 1.0f / (envRateSeconds(d.delay) * ctrlRate) : 1.0f;
        held_ = rand01(rng) * 2.0f - 1.0f;
        rng_ = rng ^ 0x9E3779B9u;
    }
    void setRate(int rate, float ctrlRate) { inc_ = lfoRateHz(rate) / ctrlRate; def_.rate = (uint8_t)rate; }

    // One control step; `rateMod` multiplies the rate (cords), returns -1..+1.
    float step(float rateMod)
    {
        float p = phase_;
        float v = shape(p);
        phase_ += inc_ * rateMod;
        if (phase_ >= 1.0f)
        {
            phase_ -= std::floor(phase_);
            held_ = rand01(rng_) * 2.0f - 1.0f;     // the random shape's next step
            ++cycle_;
        }
        if (fade_ < 1.0f) { fade_ += fadeInc_; if (fade_ > 1.0f) fade_ = 1.0f; }
        return v * fade_;
    }

private:
    static float rand01(uint32_t& s) { s = s * 1664525u + 1013904223u; return (float)(s >> 8) * (1.0f / 16777216.0f); }
    static float sine(float p) { return std::sin(6.28318531f * p); }   // control rate only (a few thousand a second)
    // The "Pat:" shapes are stepped patterns: values in semitone-like steps scaled to +-1 (12 = full scale).
    static float pat(const int8_t* steps, int n, float p) { return (float)steps[(int)(p * n) % n] / 12.0f; }

    float shape(float p)
    {
        static const int8_t octaves[4] = {-12, 0, 12, 0};
        static const int8_t fifthOct[4] = {0, 7, 12, 7};
        static const int8_t sus4[3] = {0, 5, 7};
        static const int8_t neener[8] = {0, 12, 0, 7, 0, 12, 5, 7};
        static const int8_t hemi[8] = {0, 12, 7, 12, 3, 12, 7, 10};
        switch (def_.shape)
        {
            case kLfoRandom: return held_;
            case kLfoTriangle: return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
            case kLfoSine: return sine(p);
            case kLfoSaw: return 1.0f - 2.0f * p;
            case kLfoSquare: return p < 0.5f ? 1.0f : -1.0f;
            case kLfoPulse33: return p < 0.333f ? 1.0f : -1.0f;
            case kLfoPulse25: return p < 0.25f ? 1.0f : -1.0f;
            case kLfoPulse16: return p < 0.1667f ? 1.0f : -1.0f;
            case kLfoPulse12: return p < 0.125f ? 1.0f : -1.0f;
            case kLfoPatOctaves: return pat(octaves, 4, p);
            case kLfoPatFifthOct: return pat(fifthOct, 4, p);
            case kLfoPatSus4: return pat(sus4, 3, p);
            case kLfoPatNeener: return pat(neener, 8, p);
            case kLfoSine12: return 0.6f * (sine(p) + sine(2.0f * p));
            case kLfoSine135: return 0.5f * (sine(p) + sine(3.0f * p) + sine(5.0f * p));
            case kLfoSineNoise: return 0.75f * sine(p) + 0.25f * (rand01(rng_) * 2.0f - 1.0f);
            case kLfoHemiQuaver: return pat(hemi, 8, p);
            default: return 0.0f;
        }
    }

    LfoDef def_;
    float phase_ = 0.0f, inc_ = 0.0f, fade_ = 1.0f, fadeInc_ = 1.0f, held_ = 0.0f;
    uint32_t rng_ = 1, cycle_ = 0;
};

} // namespace st
