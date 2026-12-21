// plugin_test.cpp - Stationz: renders every factory preset, checks levels and balance, a bank preset pick, a
// SoundFont load into slot 2, a state reload that must not be overwritten by a pick, and worst-case CPU.
// SPDX-License-Identifier: MIT
#define GC_PLUGIN_ENTRY(X)
#include "../src/Stationz.cpp"

#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <thread>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf("FAIL  " __VA_ARGS__); std::printf("\n"); } } while (0)

struct Out { float peak = 0, rmsL = 0, rmsR = 0; bool finite = true; double secs = 0; };

static Out render(Stationz& p, const std::vector<int>& notes, int vel, float holdSec, float tailSec, float fs = 48000.0f)
{
    Out o;
    const int bs = 128;
    std::vector<float> L(bs), R(bs);
    float* outs[2] = {L.data(), R.data()};
    double sl = 0, sr = 0;
    long frames = 0;
    const int total = (int)((holdSec + tailSec) * fs);
    const int offAt = (int)(holdSec * fs);
    bool on = false, off = false;
    auto t0 = std::chrono::steady_clock::now();
    for (int pos = 0; pos < total; pos += bs)
    {
        std::vector<mpc::MidiEvent> ev;
        if (!on) { for (int n : notes) ev.push_back(mpc::MidiEvent::noteOn(0, n, vel)); on = true; }
        if (!off && pos >= offAt) { for (int n : notes) ev.push_back(mpc::MidiEvent::noteOff(0, n)); off = true; }
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        mpc::ProcessContext ctx;
        ctx.outputs = outs; ctx.numOutputs = 2; ctx.numFrames = bs; ctx.sampleRate = fs;
        ctx.midi = ev.data(); ctx.numMidiEvents = (int)ev.size();
        p.process(ctx);
        for (int i = 0; i < bs; ++i)
        {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i])) o.finite = false;
            o.peak = std::max(o.peak, std::max(std::fabs(L[i]), std::fabs(R[i])));
            sl += (double)L[i] * L[i]; sr += (double)R[i] * R[i];
        }
        frames += bs;
    }
    o.secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    o.rmsL = (float)std::sqrt(sl / (double)frames); o.rmsR = (float)std::sqrt(sr / (double)frames);
    return o;
}

static float db(float x) { return 20.0f * std::log10(x + 1e-9f); }

int main()
{
#ifdef _WIN32
    if (!std::getenv("MPC_PLUGIN_FOLDER")) _putenv_s("MPC_PLUGIN_FOLDER", ".");   // run from the project folder
#endif
    {
        Stationz p;
        p.prepare(48000.0, 512);
        std::printf("%-18s %8s %8s %8s %6s\n", "program", "peak dB", "rmsL dB", "rmsR dB", "L-R");
        for (int i = 0; i < p.numPrograms(); ++i)
        {
            p.setProgram(i);
            p.reset();
            render(p, {}, 0, 0.05f, 0.0f);   // the reset applies
            Out o = render(p, {48, 55, 60, 64}, 100, 1.5f, 1.5f);
            const float bal = db(o.rmsL) - db(o.rmsR);
            std::printf("%-18s %8.1f %8.1f %8.1f %6.1f\n", p.programName(i), db(o.peak), db(o.rmsL), db(o.rmsR), bal);
            CHECK(o.finite, "%s: NaN/Inf", p.programName(i));
            CHECK(o.peak < 0.98f, "%s: peak %.2f over full scale", p.programName(i), o.peak);
            CHECK(db(o.rmsL) > -50.0f, "%s: silent", p.programName(i));
            CHECK(std::fabs(bal) < 6.0f, "%s: one-sided (%.1f dB)", p.programName(i), bal);
        }
    }
    {
        // Pick preset 2 of slot 1 by parameter, as the host would.
        Stationz p;
        p.prepare(48000.0, 512);
        render(p, {}, 0, 2.2f, 0.0f);                      // past the quiet window
        int presetIdx = -1, cutoffIdx = -1;
        for (int i = 0; i < p.numParams(); ++i)
        {
            if (p.param(i).id == "preset") presetIdx = i;
            if (p.param(i).id == "l1_ffreq") cutoffIdx = i;
        }
        p.setNormalised(presetIdx, p.param(presetIdx).toNormalised(2.0f));   // "Acid Line"
        render(p, {}, 0, 0.05f, 0.0f);
        CHECK((int)std::lround(p.get(cutoffIdx)) == clampi(95 - 32, 0, 255), "preset pick did not apply (L1 freq %g)", p.get(cutoffIdx));

        // A state load must win over the pick that its own parameter writes cause.
        std::vector<uint8_t> state;
        p.setNormalised(cutoffIdx, p.param(cutoffIdx).toNormalised(200.0f));
        render(p, {}, 0, 0.05f, 0.0f);
        // Save/restore via the SDK's chunk path is in host_sim; here: parameter writes + loadExtraState + reset.
        p.setNormalised(presetIdx, p.param(presetIdx).toNormalised(5.0f));
        p.setNormalised(cutoffIdx, p.param(cutoffIdx).toNormalised(123.0f));
        const char extra[] = "STNZ1\n\n\n\n";
        p.loadExtraState((const uint8_t*)extra, sizeof extra - 1);
        p.reset();
        render(p, {}, 0, 0.05f, 0.0f);
        CHECK((int)std::lround(p.get(cutoffIdx)) == 123, "state load was overwritten by a preset pick (freq %g)", p.get(cutoffIdx));
    }
    {
        // The edit set: it shows the layer chosen with Edit Layer, and an edit goes to that layer only.
        Stationz p;
        p.prepare(48000.0, 512);
        render(p, {}, 0, 2.2f, 0.0f);
        auto idx = [&](const char* id) { for (int i = 0; i < p.numParams(); ++i) if (p.param(i).id == id) return i; return -1; };
        const int el = idx("edit_layer"), ef = idx("e_ffreq"), l1 = idx("l1_ffreq"), l2 = idx("l2_ffreq"), ec = idx("e_c24_a");
        CHECK(ef - idx("e_rom") == l1 - idx("l1_rom") && ec - idx("e_rom") == idx("l1_c24_a") - idx("l1_rom") && ec - idx("e_rom") == kLayerParams - 1,
              "edit set is not laid out like a layer (%d %d %d %d %d %d)", idx("e_rom"), ef, ec, idx("l1_rom"), l1, idx("l1_c24_a"));
        CHECK(p.get(ef) == p.get(l1), "edit set does not start on layer 1 (%g vs %g)", p.get(ef), p.get(l1));
        p.setNormalised(l2, p.param(l2).toNormalised(77.0f));
        p.setNormalised(el, p.param(el).toNormalised(1.0f));
        render(p, {}, 0, 0.02f, 0.0f);
        CHECK((int)std::lround(p.get(ef)) == 77, "Edit Layer 2 did not load layer 2 into the edit set (%g)", p.get(ef));
        const float before = p.get(l1);
        p.setNormalised(ef, p.param(ef).toNormalised(150.0f));
        render(p, {}, 0, 0.02f, 0.0f);
        CHECK((int)std::lround(p.get(l2)) == 150 && p.get(l1) == before, "edit went to the wrong layer (L1 %g, L2 %g)", p.get(l1), p.get(l2));
        p.setNormalised(l2, p.param(l2).toNormalised(30.0f));   // automation of the layer itself
        render(p, {}, 0, 0.02f, 0.0f);
        CHECK((int)std::lround(p.get(ef)) == 30, "edit set did not follow its layer (%g)", p.get(ef));
    }
    {
        // SoundFont into slot 2 through the saved-state path (the loader thread).
        Stationz p;
        p.prepare(48000.0, 512);
        const std::string sf2 = "build/load_test/test.sf2";
        std::FILE* f = std::fopen(sf2.c_str(), "rb");
        if (!f) std::printf("SKIP  SoundFont load (run load_test first: %s)\n", sf2.c_str());
        else
        {
            std::fclose(f);
            std::string extra = "STNZ1\n" + sf2 + "\n\n\n";
            p.loadExtraState((const uint8_t*)extra.data(), extra.size());
            for (int i = 0; i < 100; ++i) { render(p, {}, 0, 0.02f, 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
            int romIdx = -1;
            for (int i = 0; i < p.numParams(); ++i) if (p.param(i).id == "rom") romIdx = i;
            std::string s;
            p.formatValue(romIdx, 2.0f, s);
            std::printf("INFO  slot 2 after load: %s\n", s.c_str());
            CHECK(s.find("(empty)") == std::string::npos, "SoundFont did not load into slot 2");
            int presetIdx = -1;
            for (int i = 0; i < p.numParams(); ++i) if (p.param(i).id == "preset") presetIdx = i;
            render(p, {}, 0, 2.2f, 0.0f);
            p.setNormalised(romIdx, p.param(romIdx).toNormalised(2.0f));
            p.setNormalised(presetIdx, p.param(presetIdx).toNormalised(0.0f));
            render(p, {}, 0, 0.05f, 0.0f);
            Out o = render(p, {60, 64, 67}, 100, 0.5f, 0.5f);
            std::printf("INFO  SoundFont preset 0: peak %.1f dB\n", db(o.peak));
            CHECK(o.finite && o.peak > 0.001f, "SoundFont preset silent");
        }
    }
    {
        // Worst case CPU: 32 voices on the heaviest preset (two layers, 12-pole filter, reverb + chorus).
        Stationz p;
        p.prepare(48000.0, 512);
        p.setProgram(1);   // Hoover Sweep
        p.reset();
        render(p, {}, 0, 0.05f, 0.0f);
        std::vector<int> notes;
        for (int n = 36; n < 36 + 16; ++n) notes.push_back(n);
        Out o = render(p, notes, 110, 4.0f, 0.5f);
        const double rt = 4.5;
        std::printf("INFO  32 voice-layers, Hoover Sweep: %.2f%% of real time on this desktop CPU\n", 100.0 * o.secs / rt);
        CHECK(o.finite, "CPU test: NaN");
    }
    std::printf(fails ? "\nFAIL (%d)\n" : "\nPASS\n", fails);
    return fails ? 1 : 0;
}
