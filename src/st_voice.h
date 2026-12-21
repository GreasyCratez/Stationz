// st_voice.h - Stationz: one layer of one note (the hardware's unit of polyphony).
// SPDX-License-Identifier: MIT
//
// Signal flow of a voice:
//   sample zone(s) (up to two: a stereo pair, or one mono zone) read with 4-point Hermite interpolation
//   + chorus doubling (a second, detuned read of the same zones, spread by the chorus width)
//   -> filter (st_filter.h, 50 types) -> amp (volume envelope x layer volume x AmpVol cords) -> pan -> submix bus.
// Every kCtrlBlock (16) samples the modulation step runs: 3 envelopes, 2 LFOs, the lag processors and modifiers,
// the 24 layer cords (sources -> destinations, hardware numbers from st_cords.h), then the pitch increment, the
// filter coefficients and the amp/pan targets (ramped per sample, so steps do not click).
//
// Realtime: no allocation; the bank a voice plays is pinned by the engine for as long as any voice uses it.
#pragma once

#include "st_common.h"
#include "st_cords.h"
#include "st_filter.h"
#include "st_mod.h"

#include <cmath>
#include <cstdint>
#include <cstring>

namespace st {

// ---- Alternate tunings: cents offset per pitch class from equal temperament (C = 0) --------------------------
// Historical temperaments from their published definitions; Gamelan is a pelog-like 7-in-12 mapping (our reading).
inline float tuningCents(int tuning, int key)
{
    static const float t[12][12] = {
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},                                       // Equal
        {0, 11.7f, 3.9f, 15.6f, -13.7f, -2.0f, -9.8f, 2.0f, 13.7f, -15.6f, 17.6f, -11.7f},   // Just C
        {0, -9.8f, -3.9f, -5.9f, -7.8f, 2.0f, -11.7f, -2.0f, -7.8f, -5.9f, -3.9f, -9.8f},     // Vallotti
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},                                       // 19-Tone (key mapping below)
        {0, 37.0f, -40.0f, 20.0f, 55.0f, -25.0f, 10.0f, -15.0f, 45.0f, -30.0f, 25.0f, -50.0f}, // Gamelan (pelog-ish)
        {0, 11.7f, 3.9f, 15.6f, -13.7f, -2.0f, -17.5f, 2.0f, 13.7f, -15.6f, -3.9f, -11.7f},  // Just C2
        {0, 11.7f, 3.9f, 15.6f, -13.7f, -2.0f, -9.8f, 2.0f, 13.7f, -15.6f, 17.6f, -11.7f},   // Just C-minor
        {0, 11.7f, 3.9f, 15.6f, -13.7f, -2.0f, -9.8f, 2.0f, 13.7f, -15.6f, -31.2f, -11.7f},  // Just C3
        {0, -9.8f, -7.8f, -5.9f, -9.8f, -2.0f, -11.7f, -3.9f, -7.8f, -11.7f, -3.9f, -7.8f},  // Werckmeister III
        {0, -9.8f, -6.8f, -5.9f, -13.7f, -2.0f, -9.8f, -3.4f, -7.8f, -10.3f, -3.9f, -11.7f}, // Kirnberger III
        {0, -5.9f, -6.8f, -3.9f, -13.7f, 2.0f, -7.8f, -3.4f, -3.9f, -10.3f, 0.0f, -11.7f},   // Scarlatti (our reading)
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}};                                      // Repeating Octave (below)
    if (tuning <= 0 || tuning >= 12) return 0.0f;
    if (tuning == 3) return (key - 60) * (1200.0f / 19.0f - 100.0f);                // 19 steps per octave from C3
    if (tuning == 11) return -(float)((key - 60) / 12) * 1200.0f;                    // every octave plays the same octave
    return t[tuning][((key % 12) + 12) % 12];
}

// What the engine shares with every voice for one block (read-only for voices).
struct GlobalMod
{
    float src[256];          // global sources by hardware number (wheels, pedals, knobs, MIDI, clocks, DC)
    float bendSemis = 0.0f;  // pitch wheel * master bend range
    float masterTranspose = 0.0f;
    float tempo = 120.0f;
    float ctrlRate = 3000.0f;
    float fs = 48000.0f;
    int tuning = 0;
    int masterBend = 2;
};

class Voice
{
public:
    static constexpr float kHeadroom = 0.316f;   // -10 dB

    bool active() const { return active_; }
    bool releasing() const { return released_; }
    int note() const { return note_; }
    int layer() const { return layer_; }
    int group() const { return group_; }
    uint32_t age() const { return age_; }
    const Bank* bank() const { return bank_; }
    float level() const { return env_[0].value(); }

    // Starts the voice. `legatoFromKey` >= 0: glide from that key (mono legato or poly glide), envelopes not reset
    // when `legato` is true.
    void start(const Bank* bank, const Instrument& inst, const LayerDef& L, int layer, int note, int key, int vel,
               float fadeGain, float rtValue, const GlobalMod& g, uint32_t age, uint32_t& rng, float glideFromKey,
               bool legato, const float* freeLfoPhase)
    {
        (void)rtValue;
        bank_ = bank;
        layer_ = layer;
        note_ = note;
        key_ = key;
        vel_ = vel;
        group_ = L.group;
        age_ = age;
        fadeGain_ = fadeGain;
        released_ = false;
        releaseVel_ = 0.0f;
        nz_ = 0;
        for (const Zone& z : inst.zones)
        {
            if (key < z.keyLo || key > z.keyHi || vel < z.velLo || vel > z.velHi) continue;
            if (z.sample < 0 || z.sample >= (int)bank->samples.size()) continue;
            zone_[nz_++] = &z;
            if (nz_ == 2) break;
        }
        if (nz_ == 0) { active_ = false; return; }
        const float fs = g.fs;
        for (int z = 0; z < nz_; ++z)
        {
            const Sample& s = bank->samples[(size_t)zone_[z]->sample];
            looped_[z] = L.loop && (zone_[z]->loopMode == 1 || (zone_[z]->loopMode < 0 && s.loop)) && s.loopEnd > s.loopStart + 2;
            const uint32_t attackLen = looped_[z] ? s.loopStart : s.frames;
            pos_[z] = (double)L.startOffset / 127.0 * (double)(attackLen < (uint32_t)s.rate ? attackLen : (uint32_t)s.rate);
            pos2_[z] = pos_[z];
            rateRatio_[z] = s.rate / fs;
            zgain_[z] = dbToGain(zone_[z]->gainDb);
            zpan_[z] = nz_ == 2 && zone_[0]->pan == zone_[1]->pan ? (z == 0 ? -1.0f : 1.0f) : zone_[z]->pan;
        }
        // Pitch in semitones relative to each zone's root is computed per step; remember the static part here.
        const float keyPitch = L.nonTranspose ? 60.0f : (float)key;
        targetKey_ = keyPitch;
        if (glideFromKey >= 0.0f && L.glideRate > 0) curKey_ = glideFromKey; else curKey_ = keyPitch;
        glideSecs_ = 0.002f + envRateSeconds(L.glideRate) * 0.25f;
        const float tempoScale = 120.0f / (g.tempo > 1.0f ? g.tempo : 120.0f);
        for (int e = 0; e < 3; ++e) env_[e].start(L.env[e], g.ctrlRate, tempoScale, legato && active_);
        for (int o = 0; o < 2; ++o) lfo_[o].start(L.lfo[o], g.ctrlRate, rng, L.lfo[o].sync == 0, freeLfoPhase ? freeLfoPhase[o] : 0.0f);
        kRand_[0] = rnd(rng) * 2.0f - 1.0f;
        kRand_[1] = rnd(rng) * 2.0f - 1.0f;
        xfdRand_ = rnd(rng);
        rng_ = rng ^ 0xA5A5A5A5u;
        lag_[0] = lag_[1] = 0.0f;
        sum_ = sw_ = absv_ = diode_ = flip_ = quant_ = gain4_ = lagIn_[0] = lagIn_[1] = 0.0f;
        flipState_ = 0.0f;
        flipPrev_ = 0.0f;
        for (float& a : cordAmtMod_) a = 0.0f;
        if (!legato || !active_)
        {
            filter_.reset();
            ampCur_ = 0.0f;
            panL_ = panR_ = 0.0f;
        }
        filterType_ = -1;
        delaySamples_ = L.delay ? (int)(envRateSeconds(L.delay) * fs) : 0;
        pink_[0] = pink_[1] = pink_[2] = 0.0f;
        ctrlCount_ = 0;
        active_ = true;
    }

    void release(float relVel)
    {
        if (!active_ || released_) return;
        released_ = true;
        releaseVel_ = relVel;
        for (Envelope& e : env_) e.release();
    }
    void setTargetKey(int key, int note) { note_ = note; key_ = key; targetKey_ = (float)key; released_ = false; }
    void kill() { active_ = false; }
    // Fast fade for stealing: the voice ends within a millisecond or two.
    void steal() { stealing_ = true; }

    // Renders n samples (n <= kCtrlBlock) of this voice, adding into the bus it is routed to.
    // `L` is the layer's current definition (live edits apply to sounding notes).
    void render(const LayerDef& L, const GlobalMod& g, float* busL, float* busR, int n)
    {
        if (!active_) return;
        if (delaySamples_ > 0)
        {
            const int skip = delaySamples_ < n ? delaySamples_ : n;
            delaySamples_ -= skip;
            if (skip == n) return;
            busL += skip; busR += skip; n -= skip;
        }
        modulate(L, g);
        if (!active_) return;

        float tmpL[kCtrlBlock], tmpR[kCtrlBlock];
        std::memset(tmpL, 0, sizeof tmpL);
        if (nz_ == 1 && dbl_ <= 0.0f)
        {
            // Mono voice: one read, a mono filter, the zone's pan folded into the output pan.
            const Sample& s = bank_->samples[(size_t)zone_[0]->sample];
            if (!readZone(s, 0, pos_[0], inc_[0], tmpL, tmpL, zgain_[0], 0.0f, n, true)) { finish(); return; }
            filter_.process(tmpL, nullptr, n);
            const float pz = zpan_[0];
            const float zl = pz <= 0.0f ? 1.0f : 1.0f - pz, zr = pz >= 0.0f ? 1.0f : 1.0f + pz;
            const float a0 = ampCur_, da = (ampTarget_ - a0) / (float)n;
            const float pl0 = panL_ * zl, pr0 = panR_ * zr;
            const float dpl = (panTL_ * zl - pl0) / (float)n, dpr = (panTR_ * zr - pr0) / (float)n;
            float a = a0, pl = pl0, pr = pr0;
            for (int i = 0; i < n; ++i)
            {
                a += da; pl += dpl; pr += dpr;
                busL[i] += tmpL[i] * a * pl;
                busR[i] += tmpL[i] * a * pr;
            }
            ampCur_ = ampTarget_; panL_ = panTL_; panR_ = panTR_;
            if ((stealing_ || env_[0].idle()) && ampCur_ <= 1e-5f) finish();
            return;
        }
        std::memset(tmpR, 0, sizeof tmpR);
        for (int z = 0; z < nz_; ++z)
        {
            const Sample& s = bank_->samples[(size_t)zone_[z]->sample];
            const float pz = zpan_[z];
            const float gl = zgain_[z] * (pz <= 0.0f ? 1.0f : 1.0f - pz);
            const float gr = zgain_[z] * (pz >= 0.0f ? 1.0f : 1.0f + pz);
            if (!readZone(s, z, pos_[z], inc_[z], tmpL, tmpR, gl * dblMain_ * dblPanR_, gr * dblMain_ * dblPanL_, n, true)) { finish(); return; }
            if (dbl_ > 0.0f)
                readZone(s, z, pos2_[z], inc2_[z], tmpL, tmpR, gl * dblSide_ * dblPanL_, gr * dblSide_ * dblPanR_, n, false);
        }
        filter_.process(tmpL, tmpR, n);
        // Amp and pan ramp linearly across the block.
        const float a0 = ampCur_, a1 = ampTarget_;
        const float da = (a1 - a0) / (float)n;
        const float pl0 = panL_, pr0 = panR_;
        const float dpl = (panTL_ - pl0) / (float)n, dpr = (panTR_ - pr0) / (float)n;
        float a = a0, pl = pl0, pr = pr0;
        for (int i = 0; i < n; ++i)
        {
            a += da; pl += dpl; pr += dpr;
            busL[i] += tmpL[i] * a * pl;
            busR[i] += tmpR[i] * a * pr;
        }
        ampCur_ = a1; panL_ = panTL_; panR_ = panTR_;
        if (stealing_ && ampCur_ <= 1e-5f) finish();
        if (env_[0].idle() && ampCur_ <= 1e-5f) finish();
    }

private:
    static float rnd(uint32_t& s) { s = s * 1664525u + 1013904223u; return (float)(s >> 8) * (1.0f / 16777216.0f); }

    void finish() { active_ = false; stealing_ = false; }

    // Reads one zone into tmp (adds). Returns false when a one-shot sample has ended.
    bool readZone(const Sample& s, int z, double& pos, float inc, float* tl, float* tr, float gl, float gr, int n,
                  bool primary)
    {
        const int16_t* d = s.data;
        const double loopLen = (double)(s.loopEnd - s.loopStart);
        const double end = looped_[z] ? (double)s.loopEnd : (double)s.frames;
        for (int i = 0; i < n; ++i)
        {
            if (pos >= end)
            {
                if (looped_[z]) { while (pos >= end) pos -= loopLen; }
                else
                {
                    if (primary) return false;
                    return true;
                }
            }
            const uint32_t ip = (uint32_t)pos;
            const float f = (float)(pos - (double)ip);
            float xm1, x0, x1, x2;
            x0 = d[ip];
            xm1 = ip > 0 ? d[ip - 1] : x0;
            if (looped_[z] && ip + 2 >= s.loopEnd)
            {
                const uint32_t i1 = ip + 1 >= s.loopEnd ? ip + 1 - (s.loopEnd - s.loopStart) : ip + 1;
                const uint32_t i2 = ip + 2 >= s.loopEnd ? ip + 2 - (s.loopEnd - s.loopStart) : ip + 2;
                x1 = d[i1]; x2 = d[i2];
            }
            else { x1 = d[ip + 1]; x2 = d[ip + 2]; }   // guard frames make this safe at the end
            const float c1 = 0.5f * (x1 - xm1);
            const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
            const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
            const float v = (((c3 * f + c2) * f + c1) * f + x0) * (1.0f / 32768.0f);
            tl[i] += v * gl;
            tr[i] += v * gr;
            pos += (double)inc;
        }
        return true;
    }

    float srcValue(int hw, const GlobalMod& g) const
    {
        switch (hw)
        {
            case kSrcOff: return 0.0f;
            case kSrcXfdRnd: return xfdRand_;
            case kSrcKeyP: return (float)key_ * (1.0f / 127.0f);
            case kSrcKeyC: return ((float)key_ - 64.0f) * (1.0f / 64.0f);
            case kSrcVelP: return (float)vel_ * (1.0f / 127.0f);
            case kSrcVelC: return ((float)vel_ - 64.0f) * (1.0f / 64.0f);
            case kSrcVelN: return ((float)vel_ - 127.0f) * (1.0f / 127.0f);
            case kSrcRlsVel: return releaseVel_;
            case kSrcGate: return released_ ? 0.0f : 1.0f;
            case kSrcKeyGld: return curKey_ * (1.0f / 127.0f);
            case kSrcVEnvP: return env_[0].value();
            case kSrcVEnvC: return env_[0].value() * 2.0f - 1.0f;
            case kSrcVEnvN: return -env_[0].value();
            case kSrcFEnvP: return env_[1].value();
            case kSrcFEnvC: return env_[1].value() * 2.0f - 1.0f;
            case kSrcFEnvN: return -env_[1].value();
            case kSrcAEnvP: return env_[2].value();
            case kSrcAEnvC: return env_[2].value() * 2.0f - 1.0f;
            case kSrcAEnvN: return -env_[2].value();
            case kSrcLfo1C: return lfoV_[0];
            case kSrcLfo1P: return 0.5f + 0.5f * lfoV_[0];
            case kSrcLfo2C: return lfoV_[1];
            case kSrcLfo2P: return 0.5f + 0.5f * lfoV_[1];
            case kSrcWhite: return white_;
            case kSrcPink: return pinkV_;
            case kSrcKRand1: return kRand_[0];
            case kSrcKRand2: return kRand_[1];
            case kSrcLag0In: return lagIn_[0];
            case kSrcLag0: return lag_[0];
            case kSrcLag1In: return lagIn_[1];
            case kSrcLag1: return lag_[1];
            case kSrcSum: return sum_;
            case kSrcSwitch: return sw_;
            case kSrcAbs: return absv_;
            case kSrcDiode: return diode_;
            case kSrcFlipFlop: return flip_;
            case kSrcQuantize: return quant_;
            case kSrcGain4X: return gain4_;
            default: return (hw >= 0 && hw < 256) ? g.src[hw] : 0.0f;
        }
    }

    void modulate(const LayerDef& L, const GlobalMod& g)
    {
        // Noise sources, envelopes, LFOs.
        white_ = rnd(rng_) * 2.0f - 1.0f;
        pink_[0] = 0.99765f * pink_[0] + white_ * 0.0990460f;
        pink_[1] = 0.96300f * pink_[1] + white_ * 0.2965164f;
        pink_[2] = 0.57000f * pink_[2] + white_ * 1.0526913f;
        pinkV_ = clampf((pink_[0] + pink_[1] + pink_[2] + white_ * 0.1848f) * 0.25f, -1.0f, 1.0f);

        float dst[192];
        std::memset(dst, 0, sizeof dst);
        float envRateMul[3] = {1, 1, 1}, envAtk[3] = {1, 1, 1}, envDcy[3] = {1, 1, 1}, envRls[3] = {1, 1, 1};
        // Cords (using last step's modifier outputs and cord amount modulation).
        for (int c = 0; c < kLayerCords; ++c)
        {
            const Cord& cd = L.cords[c];
            if (cd.dst == kDstOff || cd.src == kSrcOff) continue;
            const float amt = clampf((float)cd.amt * 0.01f + cordAmtMod_[c], -1.0f, 1.0f);
            if (cd.dst >= 0 && cd.dst < 192) dst[cd.dst] += srcValue(cd.src, g) * amt;
        }
        for (int c = 0; c < kLayerCords; ++c) cordAmtMod_[c] = dst[kDstCordAmt0 + c];

        // Envelope rate modulation applies to the next stage moves; approximated by scaling each step.
        envRateMul[0] = std::exp2(-4.0f * dst[kDstVEnvRts]);
        envRateMul[1] = std::exp2(-4.0f * dst[kDstFEnvRts]);
        envRateMul[2] = std::exp2(-4.0f * dst[kDstAEnvRts]);
        envAtk[0] = std::exp2(-4.0f * dst[kDstVEnvAtk]); envDcy[0] = std::exp2(-4.0f * dst[kDstVEnvDcy]); envRls[0] = std::exp2(-4.0f * dst[kDstVEnvRls]);
        envAtk[1] = std::exp2(-4.0f * dst[kDstFEnvAtk]); envDcy[1] = std::exp2(-4.0f * dst[kDstFEnvDcy]); envRls[1] = std::exp2(-4.0f * dst[kDstFEnvRls]);
        envAtk[2] = std::exp2(-4.0f * dst[kDstAEnvAtk]); envDcy[2] = std::exp2(-4.0f * dst[kDstAEnvDcy]); envRls[2] = std::exp2(-4.0f * dst[kDstAEnvRls]);
        for (int e = 0; e < 3; ++e)
        {
            const int st = env_[e].stage();
            const float m = envRateMul[e] * (st <= Envelope::kA2 ? envAtk[e] : st <= Envelope::kD2 ? envDcy[e] : envRls[e]);
            // Rate multipliers > 1 speed the envelope up: run extra steps (at most 4) or skip some.
            stepEnv(e, m);
        }
        // Triggers (positive edge of the destination).
        if (dst[kDstFEnvTrig] > 0.5f && trigPrev_[0] <= 0.5f) env_[1].start(L.env[1], g.ctrlRate, 1.0f, true);
        if (dst[kDstAEnvTrig] > 0.5f && trigPrev_[1] <= 0.5f) env_[2].start(L.env[2], g.ctrlRate, 1.0f, true);
        if (dst[kDstLfo1Trig] > 0.5f && trigPrev_[2] <= 0.5f) { uint32_t r = rng_; lfo_[0].start(L.lfo[0], g.ctrlRate, r, true, 0.0f); }
        if (dst[kDstLfo2Trig] > 0.5f && trigPrev_[3] <= 0.5f) { uint32_t r = rng_; lfo_[1].start(L.lfo[1], g.ctrlRate, r, true, 0.0f); }
        if (dst[kDstSRetrig] > 0.5f && trigPrev_[4] <= 0.5f) for (int z = 0; z < nz_; ++z) pos_[z] = pos2_[z] = 0.0;
        trigPrev_[0] = dst[kDstFEnvTrig]; trigPrev_[1] = dst[kDstAEnvTrig]; trigPrev_[2] = dst[kDstLfo1Trig];
        trigPrev_[3] = dst[kDstLfo2Trig]; trigPrev_[4] = dst[kDstSRetrig];

        lfoV_[0] = lfo_[0].step(std::exp2(3.0f * dst[kDstLfo1Rt]));
        lfoV_[1] = lfo_[1].step(std::exp2(3.0f * dst[kDstLfo2Rt]));

        // Modifiers and lags (their outputs are read by the next step's cords).
        sum_ = clampf(dst[kDstSum], -1.0f, 1.0f);
        sw_ = dst[kDstSwitch] > 0.5f ? 1.0f : 0.0f;
        absv_ = std::fabs(dst[kDstAbs]);
        diode_ = dst[kDstDiode] > 0.0f ? dst[kDstDiode] : 0.0f;
        if (dst[kDstFlipFlop] > 0.5f && flipPrev_ <= 0.5f) flipState_ = 1.0f - flipState_;
        flipPrev_ = dst[kDstFlipFlop];
        flip_ = flipState_;
        quant_ = std::floor(dst[kDstQuantize] * 8.0f + 0.5f) / 8.0f;
        gain4_ = clampf(dst[kDstGain4X] * 4.0f, -4.0f, 4.0f);
        lagIn_[0] = dst[kDstLag0In];
        lagIn_[1] = dst[kDstLag1In];
        const float lagK = 1.0f / (0.25f * g.ctrlRate);   // 250 ms lag (our reading)
        lag_[0] += (lagIn_[0] - lag_[0]) * lagK;
        lag_[1] += (lagIn_[1] - lag_[1]) * lagK;

        // Glide.
        float glideMul = std::exp2(2.0f * dst[kDstGlide]);
        if (curKey_ != targetKey_)
        {
            const float stepK = 12.0f / (glideSecs_ * g.ctrlRate) * glideMul;   // an octave per glide time
            if (curKey_ < targetKey_) { curKey_ += stepK; if (curKey_ > targetKey_) curKey_ = targetKey_; }
            else { curKey_ -= stepK; if (curKey_ < targetKey_) curKey_ = targetKey_; }
        }

        // Pitch.
        const float bend = L.bendRange < 0 ? g.bendSemis : g.src[kSrcPitWl] * (float)L.bendRange;
        const float semis = curKey_ + (float)L.coarse + (float)L.fine * 0.01f + (float)L.transpose +
                            (L.nonTranspose ? 0.0f : g.masterTranspose) + bend + dst[kDstPitch] * 12.0f +
                            dst[kDstFinePitch] + tuningCents(g.tuning, key_) * 0.01f;
        const float chorus = clampf((float)L.chorus * 0.01f + dst[kDstChorusAmt], 0.0f, 1.0f);
        dbl_ = chorus;
        const float detune = chorus * 0.25f;   // up to a quarter semitone apart
        dblMain_ = chorus > 0.0f ? 0.7071f : 1.0f;
        dblSide_ = chorus > 0.0f ? 0.7071f : 0.0f;
        const float width = clampf((float)L.chorusWidth * 0.01f + dst[kDstChorusItd], 0.0f, 1.0f);
        // With chorus on, the original leans left and the doubled copy right, by the width; off, both are 1.
        dblPanL_ = chorus > 0.0f ? 1.0f - 0.5f * width : 1.0f; dblPanR_ = chorus > 0.0f ? 1.0f + 0.5f * width : 1.0f;
        for (int z = 0; z < nz_; ++z)
        {
            const float rel = semis - zone_[z]->rootKey;
            inc_[z] = rateRatio_[z] * std::exp2(rel * (1.0f / 12.0f));
            inc2_[z] = rateRatio_[z] * std::exp2((rel + detune) * (1.0f / 12.0f));
            if (inc_[z] > 64.0f) inc_[z] = 64.0f;
            if (inc2_[z] > 64.0f) inc2_[z] = 64.0f;
        }

        // Filter.
        if (filterType_ != L.filterType) { filterType_ = L.filterType; filter_.setType(filterType_); }
        filter_.setParams((float)L.filterFreq + dst[kDstFilFreq] * 255.0f, (float)L.filterQ + dst[kDstFilRes] * 127.0f, g.fs);

        // Amp: volume envelope (squared, so its linear moves sound even in dB), layer volume, AmpVol cords.
        const float ev = clampf(env_[0].value(), 0.0f, 1.0f);
        // kHeadroom: one voice at full level sits 10 dB under full scale, so chords and layers have room.
        float gain = kHeadroom * ev * ev * dbToGain((float)L.volume + dst[kDstAmpVol] * 48.0f) * fadeGain_;
        if (stealing_) gain = 0.0f;
        ampTarget_ = gain;
        const float pan = clampf((float)L.pan * (1.0f / 64.0f) + dst[kDstAmpPan], -1.0f, 1.0f);
        // Equal-power pan law (control rate only).
        panTL_ = std::sqrt(0.5f * (1.0f - pan));
        panTR_ = std::sqrt(0.5f * (1.0f + pan));
        ++ctrlCount_;
    }

    void stepEnv(int e, float mul)
    {
        // mul > 1: slower (more time), < 1: faster. Fractional steps are accumulated.
        envAcc_[e] += 1.0f / (mul > 0.0001f ? mul : 0.0001f);
        int steps = (int)envAcc_[e];
        if (steps > 8) steps = 8;
        envAcc_[e] -= (float)(int)envAcc_[e];
        for (int i = 0; i < steps; ++i) env_[e].step();
    }

    const Bank* bank_ = nullptr;
    const Zone* zone_[2] = {nullptr, nullptr};
    int nz_ = 0;
    bool looped_[2] = {false, false};
    double pos_[2] = {0, 0}, pos2_[2] = {0, 0};
    float inc_[2] = {1, 1}, inc2_[2] = {1, 1}, rateRatio_[2] = {1, 1}, zgain_[2] = {1, 1}, zpan_[2] = {0, 0};
    bool active_ = false, released_ = false, stealing_ = false;
    int layer_ = 0, note_ = -1, key_ = 60, vel_ = 100, group_ = 0, filterType_ = -1, delaySamples_ = 0;
    uint32_t age_ = 0, rng_ = 1, ctrlCount_ = 0;
    float fadeGain_ = 1.0f, releaseVel_ = 0.0f;
    float curKey_ = 60.0f, targetKey_ = 60.0f, glideSecs_ = 0.1f;
    Envelope env_[3];
    float envAcc_[3] = {0, 0, 0};
    Lfo lfo_[2];
    float lfoV_[2] = {0, 0};
    float kRand_[2] = {0, 0}, xfdRand_ = 0.0f, white_ = 0.0f, pinkV_ = 0.0f, pink_[3] = {0, 0, 0};
    float lag_[2] = {0, 0}, lagIn_[2] = {0, 0};
    float sum_ = 0, sw_ = 0, absv_ = 0, diode_ = 0, flip_ = 0, flipState_ = 0, flipPrev_ = 0, quant_ = 0, gain4_ = 0;
    float trigPrev_[5] = {0, 0, 0, 0, 0};
    float cordAmtMod_[kLayerCords] = {};
    Filter filter_;
    float ampCur_ = 0.0f, ampTarget_ = 0.0f, panL_ = 0.0f, panR_ = 0.0f, panTL_ = 0.7071f, panTR_ = 0.7071f;
    float dbl_ = 0.0f, dblMain_ = 1.0f, dblSide_ = 0.0f, dblPanL_ = 1.0f, dblPanR_ = 1.0f;
};

} // namespace st
