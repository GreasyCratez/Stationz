// st_engine.h - Stationz: voices, MIDI, the arpeggiator, buses and effects for one plugin instance.
// SPDX-License-Identifier: MIT
//
// Per block:  global sources (wheels, pedals, the 16 knobs, MIDI CCs, clocks) -> preset cords (FX sends, arp
// rate/gate/velocity/extension/interval, preset lag and ramp) -> MIDI events in time order (notes go to the arp when
// it is on and the key is in its range, otherwise to the layers) -> voices rendered in 16-sample steps into three
// stereo submix buses (Main, Sub 1, Sub 2) -> FX A / FX B sends from each bus (send 1 = Main, 2 = Sub 1, 3 = Sub 2,
// 4 = all buses) -> dry buses + FX returns -> master volume.
//
// A note starts one voice per layer whose key, velocity and real-time windows contain it. Fades: a layer's low fade
// extends below its low key (velocity, RT) and ramps in, its high fade extends above the high key and ramps out.
// Solo modes keep one voice per layer with last / low / high note priority; Multi Trig retriggers every note,
// Melody and Synth modes play legato while keys overlap (Synth also glides back to held notes on release),
// Fingered Glide glides only when legato. Glide in poly mode glides from the layer's last note.
// Voice stealing: a voice in the same assign group (group > 0) and the same key, then the oldest releasing voice,
// then the quietest, then the oldest; a stolen voice fades out in one 16-sample step.
//
// Banks: the engine reads ROM slots through RomSet. A voice whose bank left its slot is cut at the next block
// (the loader frees a bank only after the audio thread has moved on, see blockEpoch()).
#pragma once

#include "st_arp.h"
#include "st_common.h"
#include "st_cords.h"
#include "st_filter.h"
#include "st_fx.h"
#include "st_voice.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

namespace st {

class Engine
{
public:
    static constexpr int kMaxBlock = 4096;

    explicit Engine(RomSet& roms) : roms_(roms)
    {
        for (int b = 0; b < 3; ++b) { busL_[b].assign(kMaxBlock, 0.0f); busR_[b].assign(kMaxBlock, 0.0f); }
        sendAL_.assign(kMaxBlock, 0.0f); sendAR_.assign(kMaxBlock, 0.0f);
        sendBL_.assign(kMaxBlock, 0.0f); sendBR_.assign(kMaxBlock, 0.0f);
        fx_.prepare(96000.0f);
        std::memset(g_.src, 0, sizeof g_.src);
        g_.src[kSrcDC] = 1.0f;
        g_.src[kSrcMidiVl] = 1.0f;
    }

    // Audio thread (the plugin calls these only from process()).
    void setSampleRate(float fs)
    {
        if (fs < 8000.0f) fs = 44100.0f;
        if (fs != fs_)
        {
            fs_ = fs;
            fx_.prepare(fs);   // memory was sized for 96 kHz in the constructor; prepare() at <= 96 k does not grow it
        }
    }
    void allNotesOff() { for (Voice& v : voices_) v.kill(); arp_.reset(); nHeld_ = 0; sustain_ = false; std::memset(sustained_, 0, sizeof sustained_); fx_.reset(); }
    uint32_t blockEpoch() const { return epoch_.load(std::memory_order_acquire); }
    int activeVoices() const { int c = 0; for (const Voice& v : voices_) c += v.active() ? 1 : 0; return c; }

    struct BlockParams
    {
        float volumeDb = 0.0f;
        float knobs[kNumKnobs];
        int voiceLimit = 32;
        int transpose = 0, bendRange = 2;
        float tempo = 120.0f;
    };

    void process(const PresetDef& p, const BlockParams& bp, const mpc::MidiEvent* midi, int nMidi,
                 const mpc::Transport& tr, float* outL, float* outR, int n)
    {
        epoch_.fetch_add(1, std::memory_order_acq_rel);
        cur_ = &p;
        voiceLimit_ = clampi(bp.voiceLimit, 1, kMaxVoices);
        // Voices whose bank is no longer in any slot stop now.
        for (Voice& v : voices_)
            if (v.active())
            {
                bool ok = false;
                for (int s = 0; s < kNumSlots; ++s) ok = ok || roms_.get(s) == v.bank();
                if (!ok) v.kill();
            }

        // Global sources.
        g_.fs = fs_;
        g_.ctrlRate = fs_ / (float)kCtrlBlock;
        g_.tempo = (tr.valid && tr.tempoValid && tr.bpm > 1.0) ? (float)tr.bpm : bp.tempo;
        g_.tuning = p.tuning;
        g_.masterBend = bp.bendRange;
        g_.masterTranspose = (float)bp.transpose;
        static const int16_t knobSrc[kNumKnobs] = {kSrcMidiA, kSrcMidiB, kSrcMidiC, kSrcMidiD, kSrcMidiE, kSrcMidiF,
                                                   kSrcMidiG, kSrcMidiH, kSrcMidiI, kSrcMidiJ, kSrcMidiK, kSrcMidiL,
                                                   kSrcMidiM, kSrcMidiN, kSrcMidiO, kSrcMidiP};
        for (int k = 0; k < kNumKnobs; ++k) g_.src[knobSrc[k]] = bp.knobs[k] * (1.0f / 127.0f);
        // Clocks: square waves at note divisions from the host position (or our own running beat count).
        const double beat = (tr.valid && tr.ppqValid) ? tr.ppqPos : ownBeat_;
        static const float clkBeats[8] = {8.0f, 4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 32.0f, 16.0f};
        for (int c = 0; c < 8; ++c) g_.src[kSrcClkDWhole + c] = std::fmod(beat, (double)clkBeats[c]) < clkBeats[c] * 0.5 ? 1.0f : -1.0f;
        ownBeat_ += (double)n * (double)g_.tempo / (60.0 * (double)fs_);

        // Preset cords.
        float pc[192];
        std::memset(pc, 0, sizeof pc);
        for (int c = 0; c < kPresetCords; ++c)
        {
            const Cord& cd = p.cords[c];
            if (cd.src == kSrcOff || cd.dst == kPDstOff) continue;
            if (cd.dst >= 0 && cd.dst < 192) pc[cd.dst] += g_.src[cd.src] * (float)cd.amt * 0.01f;
        }
        // Preset lag and ramp.
        const float blockSecs = (float)n / fs_;
        plag_ += (pc[kPDstPLagIn] - plag_) * clampf(blockSecs / (0.05f + 2.0f * (0.5f + 0.5f * pc[kPDstPLagAmt])), 0.0f, 1.0f);
        g_.src[kSrcPLagOut] = plag_;
        if (nHeld_ > 0) pramp_ = clampf(pramp_ + blockSecs / (0.05f + 4.0f * (0.5f - 0.5f * pc[kPDstPRampRt])), 0.0f, 1.0f);
        else pramp_ = 0.0f;
        g_.src[kSrcPRampOut] = pramp_;
        g_.bendSemis = g_.src[kSrcPitWl] * (float)bp.bendRange;

        // FX settings.
        const FxDef& f = p.fx;
        fx_.setA(f.aAlg, (float)f.aDecay, (float)f.aDamp);
        fx_.setB(f.bAlg, (float)f.bFeedback, (float)f.bLfoRate, (float)f.bDelay);
        fx_.setBtoA((float)f.aToB);
        float sendA[4], sendB[4];
        for (int s = 0; s < 4; ++s)
        {
            sendA[s] = clampf((float)f.aSend[s] * 0.01f + pc[kPDstFxA1 + s], 0.0f, 1.0f);
            sendB[s] = clampf((float)f.bSend[s] * 0.01f + pc[kPDstFxB1 + s], 0.0f, 1.0f);
        }

        // Render in steps, MIDI at its sample offset (rounded to the 16-sample grid inside each step).
        for (int b = 0; b < 3; ++b) { std::memset(busL_[b].data(), 0, sizeof(float) * (size_t)n); std::memset(busR_[b].data(), 0, sizeof(float) * (size_t)n); }
        int mi = 0;
        // The arpeggiator runs once per block with its events merged below.
        ArpEvent arpEv[Arp::kMaxEvents];
        int nArp = 0;
        int ai = 0;
        const bool arpOn = p.arp.on != 0;
        if (arpOn != arpWasOn_) { if (!arpOn) { arp_.reset(); arpRelease(); } arpWasOn_ = arpOn; }
        // Notes into the arp first need the block's MIDI, so arp processing interleaves per step below.
        for (int pos = 0; pos < n; pos += kCtrlBlock)
        {
            const int len = (n - pos) < kCtrlBlock ? (n - pos) : kCtrlBlock;
            while (mi < nMidi && midi[mi].sampleOffset < pos + len) handleMidi(midi[mi++]);
            if (arpOn)
            {
                const double bp0 = (tr.valid && tr.ppqValid) ? tr.ppqPos + (double)pos * g_.tempo / (60.0 * fs_) : -1.0;
                nArp = arp_.process(p.arp, g_.tempo, fs_, len, bp0, 1.0f + pc[kPDstArpGate], 1.0f + pc[kPDstArpVel],
                                    std::exp2(2.0f * pc[kPDstArpRate]), (int)std::lround(pc[kPDstArpExt] * 15.0f),
                                    (int)std::lround(pc[kPDstArpIntvl] * 12.0f), arpEv);
                for (ai = 0; ai < nArp; ++ai)
                {
                    if (arpEv[ai].on) startNote(arpEv[ai].note, arpEv[ai].vel, true);
                    else releaseNote(arpEv[ai].note, 0.0f, true);
                }
            }
            for (Voice& v : voices_)
            {
                if (!v.active()) continue;
                const LayerDef& L = p.layer[v.layer()];
                const int bus = clampi(L.submix, 0, 2);
                v.render(L, g_, busL_[bus].data() + pos, busR_[bus].data() + pos, len);
            }
        }
        while (mi < nMidi) handleMidi(midi[mi++]);

        // Sends and effects.
        for (int i = 0; i < n; ++i)
        {
            const float mL = busL_[0][i], mR = busR_[0][i], s1L = busL_[1][i], s1R = busR_[1][i], s2L = busL_[2][i], s2R = busR_[2][i];
            const float allL = mL + s1L + s2L, allR = mR + s1R + s2R;
            sendAL_[i] = mL * sendA[0] + s1L * sendA[1] + s2L * sendA[2] + allL * sendA[3];
            sendAR_[i] = mR * sendA[0] + s1R * sendA[1] + s2R * sendA[2] + allR * sendA[3];
            sendBL_[i] = mL * sendB[0] + s1L * sendB[1] + s2L * sendB[2] + allL * sendB[3];
            sendBR_[i] = mR * sendB[0] + s1R * sendB[1] + s2R * sendB[2] + allR * sendB[3];
            outL[i] = allL;
            outR[i] = allR;
        }
        fx_.process(sendAL_.data(), sendAR_.data(), sendBL_.data(), sendBR_.data(), outL, outR, n);
        const float vol = dbToGain(bp.volumeDb) * g_.src[kSrcMidiVl];
        for (int i = 0; i < n; ++i)
        {
            float l = outL[i] * vol, r = outR[i] * vol;
            if (!(l == l)) l = 0.0f;
            if (!(r == r)) r = 0.0f;
            outL[i] = clampf(l, -4.0f, 4.0f);
            outR[i] = clampf(r, -4.0f, 4.0f);
        }
    }

    // A note from outside the MIDI stream (the touch trigger pads).
    void padNote(int note, int vel, bool on) { mpc::MidiEvent e = on ? mpc::MidiEvent::noteOn(0, note, vel) : mpc::MidiEvent::noteOff(0, note); handleMidi(e); }

private:
    void handleMidi(const mpc::MidiEvent& e)
    {
        const int st = e.data[0] & 0xF0;
        const int d1 = e.data[1] & 0x7F, d2 = e.data[2] & 0x7F;
        if (st == 0x90 && d2 > 0) noteOn(d1, d2);
        else if (st == 0x80 || (st == 0x90 && d2 == 0)) noteOff(d1, st == 0x80 ? d2 : 64);
        else if (st == 0xE0) g_.src[kSrcPitWl] = ((float)((d2 << 7) | d1) - 8192.0f) / 8192.0f;
        else if (st == 0xD0) g_.src[kSrcPress] = (float)d1 / 127.0f;
        else if (st == 0xB0) cc(d1, d2);
    }

    void cc(int num, int val)
    {
        const float v = (float)val / 127.0f;
        switch (num)
        {
            case 1: g_.src[kSrcModWl] = v; break;
            case 4: g_.src[kSrcPedal] = v; break;
            case 7: g_.src[kSrcMidiVl] = v; break;
            case 10: g_.src[kSrcMidiPn] = v * 2.0f - 1.0f; break;
            case 64:
                g_.src[kSrcFtSw1] = val >= 64 ? 1.0f : 0.0f;
                if (val >= 64 && !ft1_) g_.src[kSrcFt1FF] = 1.0f - g_.src[kSrcFt1FF];
                ft1_ = val >= 64;
                setSustain(val >= 64);
                break;
            case 65:
                g_.src[kSrcFtSw2] = val >= 64 ? 1.0f : 0.0f;
                if (val >= 64 && !ft2_) g_.src[kSrcFt2FF] = 1.0f - g_.src[kSrcFt2FF];
                ft2_ = val >= 64;
                break;
            case 120: for (Voice& vv : voices_) vv.kill(); break;
            case 123: allNotesOffSoft(); break;
            default: break;
        }
    }

    void setSustain(bool on)
    {
        sustain_ = on;
        if (!on)
            for (int k = 0; k < 128; ++k)
                if (sustained_[k]) { sustained_[k] = false; if (!isHeld(k)) releaseVoices(k, 0.0f); }
    }
    void allNotesOffSoft() { for (Voice& v : voices_) v.release(0.0f); nHeld_ = 0; arp_.reset(); }

    bool isHeld(int note) const { for (int i = 0; i < nHeld_; ++i) if (held_[i] == note) return true; return false; }

    void noteOn(int note, int vel)
    {
        if (nHeld_ < 128) { held_[nHeld_] = (uint8_t)note; heldVel_[nHeld_] = (uint8_t)vel; ++nHeld_; }
        if (cur_->arp.on && arp_.noteOn(cur_->arp, note, vel)) { if (cur_->arp.kbdThru) startNote(note, vel, false); return; }
        startNote(note, vel, false);
    }
    void noteOff(int note, int relVel)
    {
        for (int i = 0; i < nHeld_; ++i)
            if (held_[i] == note) { for (int j = i; j + 1 < nHeld_; ++j) { held_[j] = held_[j + 1]; heldVel_[j] = heldVel_[j + 1]; } --nHeld_; break; }
        if (cur_->arp.on && arp_.noteOff(cur_->arp, note)) { if (cur_->arp.kbdThru) releaseNote(note, (float)relVel / 127.0f, false); return; }
        releaseNote(note, (float)relVel / 127.0f, false);
    }
    void arpRelease() { for (Voice& v : voices_) if (v.active() && v.note() >= 1000) v.release(0.0f); }

    // Fade gain of a window with fades outside it; returns 0 when outside.
    static float windowGain(int v, int lo, int loFade, int hi, int hiFade)
    {
        if (v < lo - loFade || v > hi + hiFade) return 0.0f;
        float g = 1.0f;
        if (v < lo) g *= (float)(v - (lo - loFade) + 1) / (float)(loFade + 1);
        if (v > hi) g *= (float)((hi + hiFade) - v + 1) / (float)(hiFade + 1);
        return g;
    }

    // Starts a note on every layer it falls in. Arp notes are tagged note + 1000 so key releases do not end them.
    void startNote(int note, int vel, bool fromArp)
    {
        const PresetDef& p = *cur_;
        const int tag = fromArp ? note + 1000 : note;
        for (int Li = 0; Li < kNumLayers; ++Li)
        {
            const LayerDef& L = p.layer[Li];
            if (L.instrument < 0) continue;
            const Bank* b = roms_.get(instrumentSlot(L.instrument));
            if (!b) continue;
            const int ii = instrumentIndex(L.instrument);
            if (ii < 0 || ii >= (int)b->instruments.size()) continue;
            float gain = windowGain(note, L.keyLo, L.keyLoFade, L.keyHi, L.keyHiFade);
            gain *= windowGain(vel, L.velLo, L.velLoFade, L.velHi, L.velHiFade);
            const int rt = clampi((int)(rtValue(L) * 127.0f), 0, 127);
            gain *= windowGain(rt, L.rtLo, L.rtLoFade, L.rtHi, L.rtHiFade);
            if (gain <= 0.0f) continue;
            const int key = note;
            float glideFrom = -1.0f;
            if (L.glideRate > 0 && lastKey_[Li] >= 0) glideFrom = (float)lastKey_[Li];

            if (L.soloMode > 0)
            {
                Voice* mono = nullptr;
                for (Voice& v : voices_) if (v.active() && v.layer() == Li && !v.releasing()) { mono = &v; break; }
                const int target = soloTarget(L.soloMode, note);
                if (mono && L.soloMode != 1)
                {
                    if (target == note) mono->setTargetKey(key, tag);
                    lastKey_[Li] = target;
                    continue;
                }
                if (mono && L.soloMode == 1) mono->steal();
                if (L.soloMode == 8 && !mono) glideFrom = -1.0f;   // fingered glide: only when legato
            }
            Voice* v = allocate(L.group, key);
            if (!v) continue;
            const float freePhase[2] = {(float)std::fmod(ownBeat_ * 0.5, 1.0), (float)std::fmod(ownBeat_ * 0.25, 1.0)};
            v->start(b, b->instruments[(size_t)ii], L, Li, tag, key, vel, gain, (float)rt, g_, ++age_, rng_,
                     glideFrom, false, freePhase);
            lastKey_[Li] = key;
        }
    }

    // Real-time crossfade value of a layer: the sum of its cords into AmpXfd, from the global sources.
    float rtValue(const LayerDef& L) const
    {
        float v = 0.0f;
        for (const Cord& c : L.cords) if (c.dst == kDstAmpXfd && c.src >= 0 && c.src < 256) v += g_.src[c.src] * (float)c.amt * 0.01f;
        return clampf(v, 0.0f, 1.0f);
    }

    int soloTarget(int mode, int fallback) const
    {
        if (nHeld_ == 0) return fallback;
        const bool low = mode == 3 || mode == 6, high = mode == 4 || mode == 7;
        int t = held_[nHeld_ - 1];
        for (int i = 0; i < nHeld_; ++i) { if (low && held_[i] < t) t = held_[i]; if (high && held_[i] > t) t = held_[i]; }
        return t;
    }

    void releaseNote(int note, float relVel, bool fromArp)
    {
        const int tag = fromArp ? note + 1000 : note;
        if (!fromArp && sustain_) { sustained_[note & 127] = true; return; }
        // Solo layers move back to a still-held key instead of releasing.
        for (Voice& v : voices_)
        {
            if (!v.active() || v.note() != tag || v.releasing()) continue;
            const LayerDef& L = cur_->layer[v.layer()];
            if (!fromArp && L.soloMode >= 2 && nHeld_ > 0)
            {
                const int t = soloTarget(L.soloMode, held_[nHeld_ - 1]);
                v.setTargetKey(t, t);
                continue;
            }
            v.release(relVel);
        }
    }
    void releaseVoices(int note, float relVel) { for (Voice& v : voices_) if (v.active() && v.note() == note) v.release(relVel); }

    Voice* allocate(int group, int key)
    {
        int active = 0;
        Voice* freeV = nullptr;
        for (Voice& v : voices_) { if (v.active()) ++active; else if (!freeV) freeV = &v; }
        if (group > 0)
            for (Voice& v : voices_)
                if (v.active() && v.group() == group) v.steal();   // one voice per assign group
        (void)key;
        if (freeV && active < voiceLimit_) return freeV;
        // Steal: oldest releasing, then quietest, then oldest.
        Voice* best = nullptr;
        for (Voice& v : voices_) if (v.active() && v.releasing() && (!best || v.age() < best->age())) best = &v;
        if (!best) for (Voice& v : voices_) if (v.active() && (!best || v.level() < best->level())) best = &v;
        if (!best) return freeV;
        best->kill();
        return best;
    }

    RomSet& roms_;
    const PresetDef* cur_ = nullptr;
    GlobalMod g_;
    float fs_ = 48000.0f;
    Voice voices_[kMaxVoices];
    int voiceLimit_ = 32;
    uint32_t age_ = 0, rng_ = 0x1234567u;
    int lastKey_[kNumLayers] = {-1, -1, -1, -1};
    uint8_t held_[128] = {}, heldVel_[128] = {};
    int nHeld_ = 0;
    bool sustain_ = false, sustained_[128] = {};
    bool ft1_ = false, ft2_ = false;
    Arp arp_;
    bool arpWasOn_ = false;
    double ownBeat_ = 0.0;
    float plag_ = 0.0f, pramp_ = 0.0f;
    Fx fx_;
    std::vector<float> busL_[3], busR_[3], sendAL_, sendAR_, sendBL_, sendBR_;
    std::atomic<uint32_t> epoch_{0};
};

} // namespace st
