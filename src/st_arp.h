// st_arp.h - Stationz: the preset arpeggiator, in the hardware's terms.
// SPDX-License-Identifier: MIT
//
// Modes: Up, Down, Up/Down, Forward Assign (played order), Backward Assign, Forward/Backward, Random, Pattern.
// Note value (1/32 .. 4/1 incl. triplets and dotted), Speed (4X .. 1/4X), Velocity (0 = as played), Gate %,
// Extension count + interval (each pass moves the notes up by the interval, count times, then starts over),
// Sync (Key Sync starts on the key, Quantized waits for the next note-value step of the tempo),
// Pre-Delay / Duration / Post-Delay in note-value steps (0..19 -> 0, 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64,
// 96, 128, 192, 256, 384, 512, 768: our reading of the manual's range), Recycle (repeat pre/duration/post),
// Keyboard Thru (held keys also sound), Latch, a key range (keys outside it play normally).
// Pattern mode plays one of 32 original patterns (no hardware maker's factory patterns are used): each step is a
// semitone offset from the current arp note, a velocity (0 = rest) and a length in steps.
//
// Realtime: fixed arrays only; output events go into a caller-owned list.
#pragma once

#include "st_common.h"

#include <cmath>
#include <cstdint>

namespace st {

struct ArpStep { int8_t semis; uint8_t vel; uint8_t len; };
struct ArpPattern { const char* name; uint8_t n; ArpStep s[16]; };

// 32 original patterns. vel 0 = rest, 127 = accent, 255 = as played.
inline const ArpPattern kArpPatterns[32] = {
    {"Straight 8", 8, {{0, 255, 1}, {0, 255, 1}, {0, 255, 1}, {0, 255, 1}, {0, 255, 1}, {0, 255, 1}, {0, 255, 1}, {0, 255, 1}}},
    {"Octave Jump", 8, {{0, 255, 1}, {12, 255, 1}, {0, 255, 1}, {12, 255, 1}, {0, 255, 1}, {12, 255, 1}, {0, 255, 1}, {12, 127, 1}}},
    {"Pump", 8, {{0, 127, 1}, {0, 60, 1}, {0, 90, 1}, {0, 60, 1}, {0, 127, 1}, {0, 60, 1}, {0, 90, 1}, {0, 60, 1}}},
    {"Gallop", 6, {{0, 255, 2}, {0, 255, 1}, {0, 255, 1}, {0, 255, 2}, {0, 255, 1}, {0, 255, 1}}},
    {"Fifths", 8, {{0, 255, 1}, {7, 255, 1}, {12, 255, 1}, {7, 255, 1}, {0, 255, 1}, {7, 255, 1}, {12, 255, 1}, {19, 127, 1}}},
    {"Syncopa", 8, {{0, 127, 1}, {0, 0, 1}, {0, 255, 1}, {0, 127, 1}, {0, 0, 1}, {0, 255, 1}, {0, 127, 1}, {0, 0, 1}}},
    {"Acid Line", 16, {{0, 127, 1}, {0, 80, 1}, {12, 100, 1}, {0, 80, 1}, {0, 0, 1}, {0, 100, 1}, {10, 127, 1}, {0, 80, 1},
                       {0, 127, 1}, {12, 80, 1}, {0, 0, 1}, {7, 100, 1}, {0, 80, 1}, {12, 127, 1}, {0, 80, 1}, {3, 100, 1}}},
    {"Trance Gate", 16, {{0, 127, 1}, {0, 0, 1}, {0, 100, 1}, {0, 100, 1}, {0, 0, 1}, {0, 100, 1}, {0, 0, 1}, {0, 100, 1},
                         {0, 127, 1}, {0, 0, 1}, {0, 100, 1}, {0, 100, 1}, {0, 0, 1}, {0, 100, 1}, {0, 100, 1}, {0, 0, 1}}},
    {"Bounce", 8, {{0, 255, 1}, {12, 255, 1}, {24, 255, 1}, {12, 255, 1}, {0, 255, 1}, {-12, 255, 1}, {0, 255, 1}, {12, 255, 1}}},
    {"Minor Run", 8, {{0, 255, 1}, {3, 255, 1}, {7, 255, 1}, {10, 255, 1}, {12, 255, 1}, {10, 255, 1}, {7, 255, 1}, {3, 255, 1}}},
    {"Major Run", 8, {{0, 255, 1}, {4, 255, 1}, {7, 255, 1}, {11, 255, 1}, {12, 255, 1}, {11, 255, 1}, {7, 255, 1}, {4, 255, 1}}},
    {"Sus Climb", 6, {{0, 255, 1}, {5, 255, 1}, {7, 255, 1}, {12, 255, 1}, {17, 255, 1}, {19, 255, 1}}},
    {"Dotted", 4, {{0, 127, 3}, {0, 255, 3}, {0, 255, 2}, {12, 255, 1}}},
    {"Hip Bounce", 16, {{0, 127, 2}, {0, 0, 1}, {0, 90, 1}, {0, 0, 2}, {12, 100, 1}, {0, 0, 1}, {0, 127, 2}, {0, 90, 1},
                        {0, 0, 1}, {7, 100, 2}, {0, 0, 2}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}}},
    {"Stutter", 8, {{0, 127, 1}, {0, 127, 1}, {0, 0, 1}, {0, 127, 1}, {0, 0, 1}, {0, 127, 1}, {0, 127, 1}, {0, 0, 1}}},
    {"Pedal Low", 8, {{-12, 255, 1}, {0, 255, 1}, {-12, 255, 1}, {7, 255, 1}, {-12, 255, 1}, {12, 255, 1}, {-12, 255, 1}, {7, 255, 1}}},
    {"Wide Arp", 8, {{0, 255, 1}, {19, 255, 1}, {12, 255, 1}, {24, 255, 1}, {7, 255, 1}, {31, 255, 1}, {12, 255, 1}, {24, 255, 1}}},
    {"Descend", 8, {{24, 255, 1}, {19, 255, 1}, {12, 255, 1}, {7, 255, 1}, {0, 255, 1}, {-5, 255, 1}, {-12, 255, 1}, {0, 127, 1}}},
    {"Offbeat", 8, {{0, 0, 1}, {0, 127, 1}, {0, 0, 1}, {0, 127, 1}, {0, 0, 1}, {0, 127, 1}, {0, 0, 1}, {0, 127, 1}}},
    {"Three Four", 6, {{0, 127, 2}, {7, 255, 2}, {12, 255, 2}, {0, 127, 2}, {7, 255, 2}, {15, 255, 2}}},
    {"Clave", 16, {{0, 127, 1}, {0, 0, 2}, {0, 127, 1}, {0, 0, 2}, {0, 127, 1}, {0, 0, 1}, {0, 0, 2}, {0, 127, 1},
                   {0, 0, 1}, {0, 127, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}}},
    {"Rave Stab", 8, {{0, 127, 1}, {0, 0, 1}, {0, 0, 1}, {12, 127, 1}, {0, 0, 1}, {0, 0, 1}, {0, 127, 1}, {0, 0, 1}}},
    {"Bass Walk", 8, {{0, 127, 2}, {7, 100, 2}, {10, 100, 2}, {12, 100, 2}, {10, 100, 2}, {7, 100, 2}, {5, 100, 2}, {3, 100, 2}}},
    {"Echoes", 8, {{0, 127, 1}, {0, 70, 1}, {0, 40, 1}, {0, 20, 1}, {12, 127, 1}, {12, 70, 1}, {12, 40, 1}, {12, 20, 1}}},
    {"Twinkle", 8, {{24, 90, 1}, {31, 90, 1}, {36, 90, 1}, {31, 90, 1}, {28, 90, 1}, {31, 90, 1}, {24, 90, 1}, {19, 90, 1}}},
    {"Swing 16", 8, {{0, 127, 3}, {0, 80, 1}, {0, 110, 3}, {0, 80, 1}, {12, 127, 3}, {0, 80, 1}, {7, 110, 3}, {0, 80, 1}}},
    {"Glitch", 16, {{0, 127, 1}, {12, 127, 1}, {0, 0, 1}, {-12, 127, 1}, {24, 80, 1}, {0, 0, 1}, {0, 127, 1}, {7, 127, 1},
                    {0, 0, 1}, {0, 0, 1}, {19, 100, 1}, {0, 127, 1}, {12, 60, 1}, {0, 0, 1}, {0, 127, 1}, {-5, 100, 1}}},
    {"Organ Roll", 6, {{0, 255, 1}, {7, 255, 1}, {12, 255, 1}, {16, 255, 1}, {19, 255, 1}, {24, 255, 1}}},
    {"Pulse Pad", 4, {{0, 127, 1}, {0, 90, 1}, {0, 70, 1}, {0, 90, 1}}},
    {"Long Short", 4, {{0, 127, 3}, {0, 255, 1}, {12, 127, 3}, {7, 255, 1}}},
    {"Call Answer", 16, {{0, 127, 1}, {3, 255, 1}, {7, 255, 1}, {0, 0, 1}, {0, 0, 2}, {0, 0, 2}, {12, 127, 1}, {10, 255, 1},
                         {7, 255, 1}, {0, 0, 1}, {0, 0, 2}, {0, 0, 2}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}}},
    {"Random Oct", 8, {{0, 255, 1}, {12, 255, 1}, {-12, 255, 1}, {24, 255, 1}, {0, 255, 1}, {-12, 255, 1}, {12, 255, 1}, {0, 255, 1}}},
};

struct ArpEvent { int offset; uint8_t note; uint8_t vel; bool on; };

class Arp
{
public:
    static constexpr int kMaxHeld = 32;
    static constexpr int kMaxEvents = 64;

    void reset() { nHeld_ = 0; nLatched_ = 0; playing_ = false; sounding_ = -1; phase_ = 0.0; stepIdx_ = 0; }

    // Keys in the arp's range go here; returns false when the key should sound normally instead.
    bool noteOn(const ArpDef& a, int note, int vel)
    {
        if (note < a.keyLo || note > a.keyHi) return false;
        if (a.latch && physicalHeld() == 0) nHeld_ = 0;   // a fresh chord replaces the latched one
        if (nHeld_ < kMaxHeld) { held_[nHeld_] = (uint8_t)note; heldVel_[nHeld_] = (uint8_t)vel; down_[nHeld_] = true; ++nHeld_; }
        if (!playing_) startRun(a);
        return true;
    }
    bool noteOff(const ArpDef& a, int note)
    {
        if (note < a.keyLo || note > a.keyHi) return false;
        for (int i = 0; i < nHeld_; ++i)
            if (held_[i] == note && down_[i])
            {
                down_[i] = false;
                if (!a.latch) { removeAt(i); }
                break;
            }
        return true;
    }
    void releaseLatch() { int w = 0; for (int i = 0; i < nHeld_; ++i) if (down_[i]) { held_[w] = held_[i]; heldVel_[w] = heldVel_[i]; down_[w] = true; ++w; } nHeld_ = w; }

    // Advances n samples. `stepsPerBeat`-free: the note value gives beats per step.
    // `beatPos` = host beat position at the block start, or < 0 when unknown (internal clock).
    int process(const ArpDef& a, float tempo, float fs, int n, double beatPos, float gateMod, float velMod, float rateMod,
                int extMod, int intervalMod, ArpEvent* out)
    {
        int ne = 0;
        if (nHeld_ == 0)
        {
            if (sounding_ >= 0 && ne < kMaxEvents) out[ne++] = {0, (uint8_t)sounding_, 0, false};
            sounding_ = -1;
            playing_ = false;
            return ne;
        }
        static const float kNoteBeats[20] = {0.125f, 1.0f / 6, 0.1875f, 0.25f, 1.0f / 3, 0.375f, 0.5f, 2.0f / 3, 0.75f,
                                             1.0f, 4.0f / 3, 1.5f, 2.0f, 8.0f / 3, 3.0f, 4.0f, 16.0f / 3, 6.0f, 8.0f, 16.0f};
        static const float kSpeed[5] = {4.0f, 2.0f, 1.0f, 0.5f, 0.25f};   // speed -2..+2
        float beats = kNoteBeats[a.note < 20 ? a.note : 3] / kSpeed[clampi(a.speed + 2, 0, 4)];
        beats /= (rateMod > 0.05f ? rateMod : 0.05f);
        const double samplesPerStep = (double)fs * 60.0 / (double)(tempo > 1.0f ? tempo : 120.0f) * (double)beats;
        if (!started_)
        {
            started_ = true;
            if (a.sync == 1 && beatPos >= 0.0)
            {
                const double into = std::fmod(beatPos, (double)beats) / (double)beats;   // fraction of a step
                phase_ = into > 0.0 ? (1.0 - into) * samplesPerStep : 0.0;                // wait for the grid
            }
            else phase_ = 0.0;
        }
        for (int i = 0; i < n; ++i)
        {
            if (sounding_ >= 0 && gateLeft_ <= 0.0 && ne < kMaxEvents)
            {
                out[ne++] = {i, (uint8_t)sounding_, 0, false};
                sounding_ = -1;
            }
            gateLeft_ -= 1.0;
            if (phase_ <= 0.0)
            {
                phase_ += samplesPerStep * stepLen(a);
                fireStep(a, i, samplesPerStep, gateMod, velMod, extMod, intervalMod, out, ne);
            }
            phase_ -= 1.0;
        }
        return ne;
    }

private:
    int physicalHeld() const { int c = 0; for (int i = 0; i < nHeld_; ++i) c += down_[i] ? 1 : 0; return c; }
    void removeAt(int i) { for (int j = i; j + 1 < nHeld_; ++j) { held_[j] = held_[j + 1]; heldVel_[j] = heldVel_[j + 1]; down_[j] = down_[j + 1]; } --nHeld_; }
    void startRun(const ArpDef& a)
    {
        playing_ = true; started_ = false; idx_ = 0; dir_ = 1; ext_ = 0; stepIdx_ = 0; patStep_ = 0;
        cycleCount_ = 0; segment_ = a.preDelay ? 0 : 1;
        segLeft_ = a.preDelay ? segSteps(a.preDelay) : (a.duration ? segSteps(a.duration) : -1);   // duration 0 = forever
        rng_ = rng_ * 1664525u + 1013904223u;
    }
    static int segSteps(int v)
    {
        static const int t[20] = {0, 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256, 384, 512, 768};
        return t[clampi(v, 0, 19)];
    }
    double stepLen(const ArpDef& a) const
    {
        if (a.mode == 7) return (double)kArpPatterns[clampi(a.pattern, 0, 31)].s[patStep_ % kArpPatterns[clampi(a.pattern, 0, 31)].n].len;
        return 1.0;
    }
    // Sorted copy of the held keys.
    int sorted(uint8_t* o) const
    {
        for (int i = 0; i < nHeld_; ++i) o[i] = held_[i];
        for (int i = 1; i < nHeld_; ++i) { uint8_t k = o[i]; int j = i - 1; while (j >= 0 && o[j] > k) { o[j + 1] = o[j]; --j; } o[j + 1] = k; }
        return nHeld_;
    }
    void fireStep(const ArpDef& a, int offset, double samplesPerStep, float gateMod, float velMod, int extMod,
                  int intervalMod, ArpEvent* out, int& ne)
    {
        // Pre-delay / duration / post-delay segments.
        if (segment_ == 0) { if (--segLeft_ > 0) return; segment_ = 1; segLeft_ = a.duration ? segSteps(a.duration) : -1; }
        if (segment_ == 2)
        {
            if (--segLeft_ > 0) return;
            if (a.recycle) { segment_ = a.preDelay ? 0 : 1; segLeft_ = a.preDelay ? segSteps(a.preDelay) : (a.duration ? segSteps(a.duration) : -1); if (segment_ == 0) return; }
            else return;
        }
        if (segment_ == 1 && segLeft_ == 0) { segment_ = 2; segLeft_ = segSteps(a.postDelay); if (segLeft_ <= 0 && !a.recycle) segment_ = 3; return; }
        if (segment_ == 3) return;
        if (segment_ == 1 && segLeft_ > 0) --segLeft_;

        uint8_t s[kMaxHeld];
        const int n = sorted(s);
        if (n == 0) return;
        const int extCount = clampi(a.extCount + extMod, 0, 15);
        const int extInt = clampi(a.extInt + intervalMod, 1, 16);
        int note = s[0], vel = heldVel_[0];
        int patVel = 255;
        switch (a.mode)
        {
            case 0: note = s[idx_ % n]; break;                                   // up
            case 1: note = s[n - 1 - idx_ % n]; break;                           // down
            case 2: { const int p = n > 1 ? 2 * n - 2 : 1; const int k = idx_ % p; note = s[k < n ? k : p - k]; break; }   // up/down
            case 3: note = held_[idx_ % n]; vel = heldVel_[idx_ % n]; break;     // forward assign
            case 4: note = held_[n - 1 - idx_ % n]; vel = heldVel_[n - 1 - idx_ % n]; break;
            case 5: { const int p = n > 1 ? 2 * n - 2 : 1; const int k = idx_ % p; const int j = k < n ? k : p - k; note = held_[j]; vel = heldVel_[j]; break; }
            case 6: { rng_ = rng_ * 1664525u + 1013904223u; const int j = (int)((rng_ >> 16) % (uint32_t)n); note = held_[j]; vel = heldVel_[j]; break; }
            default:
            {
                const ArpPattern& P = kArpPatterns[clampi(a.pattern, 0, 31)];
                const ArpStep& st = P.s[patStep_ % P.n];
                note = s[(patStep_ / P.n) % n] + st.semis;
                patVel = st.vel;
                ++patStep_;
                break;
            }
        }
        // Extension: each full pass over the keys moves up by the interval.
        if (a.mode != 7)
        {
            const int pass = n > 0 ? idx_ / (a.mode == 2 || a.mode == 5 ? (n > 1 ? 2 * n - 2 : 1) : n) : 0;
            ext_ = extCount > 0 ? pass % (extCount + 1) : 0;
            ++idx_;
        }
        note += ext_ * extInt;
        if (sounding_ >= 0 && ne < kMaxEvents) { out[ne++] = {offset, (uint8_t)sounding_, 0, false}; sounding_ = -1; }
        if (patVel == 0) return;   // rest
        if (a.vel) vel = a.vel;
        if (patVel != 255) vel = patVel;
        vel = clampi((int)((float)vel * velMod + 0.5f), 1, 127);
        if (note < 0 || note > 127) return;
        if (ne < kMaxEvents) out[ne++] = {offset, (uint8_t)note, (uint8_t)vel, true};
        sounding_ = note;
        gateLeft_ = samplesPerStep * (double)clampf((float)a.gate * 0.01f * gateMod, 0.01f, 1.0f) * stepLenPrev(a);
        (void)stepIdx_;
    }
    double stepLenPrev(const ArpDef& a) const
    {
        if (a.mode != 7) return 1.0;
        const ArpPattern& P = kArpPatterns[clampi(a.pattern, 0, 31)];
        return (double)P.s[(patStep_ + P.n - 1) % P.n].len;
    }

    uint8_t held_[kMaxHeld] = {}, heldVel_[kMaxHeld] = {};
    bool down_[kMaxHeld] = {};
    int nHeld_ = 0, nLatched_ = 0;
    bool playing_ = false, started_ = false;
    int sounding_ = -1;
    double phase_ = 0.0, gateLeft_ = 0.0;
    int idx_ = 0, dir_ = 1, ext_ = 0, stepIdx_ = 0, patStep_ = 0, cycleCount_ = 0, segment_ = 1, segLeft_ = -1;
    uint32_t rng_ = 12345u;
};

} // namespace st
