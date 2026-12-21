// filter_test.cpp - exercises st_filter.h: stability, level, class behaviour, CPU.  Usage: filter_test [--trim] [--table]
// SPDX-License-Identifier: MIT
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "st_filter.h"

using namespace st;

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++g_fail; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)

static uint32_t g_rng = 12345u;
static float noise() { g_rng = g_rng * 1664525u + 1013904223u; return (float)(g_rng >> 8) * (2.0f / 16777216.0f) - 1.0f; }

struct Run { float peak; double rms; bool finite; };

static Run runSignal(Filter& f, const std::vector<float>& in)
{
    Run r{0, 0, true};
    std::vector<float> l(16), rr(16);
    double acc = 0; size_t cnt = 0;
    for (size_t i = 0; i + 16 <= in.size(); i += 16)
    {
        for (int k = 0; k < 16; ++k) { l[k] = in[i + k]; rr[k] = in[i + k]; }
        f.process(l.data(), rr.data(), 16);
        for (int k = 0; k < 16; ++k)
        {
            if (!std::isfinite(l[k]) || !std::isfinite(rr[k])) r.finite = false;
            const float a = std::fabs(l[k]);
            if (a > r.peak) r.peak = a;
            if (i > in.size() / 4) { acc += (double)l[k] * l[k]; ++cnt; }
        }
    }
    r.rms = cnt ? std::sqrt(acc / (double)cnt) : 0;
    return r;
}

// worst peak gain (dB) over a dense Freq x Q grid and 240 log frequencies
static float worstPeakDb(int type, float fs)
{
    Filter f; f.setType(type);
    float worst = -200.0f;
    for (int fr = 0; fr <= 255; fr += 15)
        for (int q = 0; q <= 127; q += 9)
        {
            f.setParams((float)fr, (float)q, fs);
            for (int i = 0; i < 240; ++i)
            {
                const float hz = 20.0f * std::pow(0.45f * fs / 20.0f, (float)i / 239.0f);
                const float db = f.responseDb(hz);
                if (db > worst) worst = db;
            }
        }
    return worst;
}

int main(int argc, char** argv)
{
    bool showTrim = false, showTable = false;
    for (int i = 1; i < argc; ++i) { if (!std::strcmp(argv[i], "--trim")) showTrim = true; if (!std::strcmp(argv[i], "--table")) showTable = true; }

    CHECK(filterIndexForHwId(0) == 1, "Classic must be index 1");
    CHECK(filterIndexForHwId(127) == 0, "Off must be index 0");
    CHECK(filterIndexForHwId(9999) == 0, "unknown hwId -> 0");
    for (int i = 0; i < kNumFilterTypes; ++i)
        for (int j = i + 1; j < kNumFilterTypes; ++j)
            CHECK(kFilterTypes[i].hwId != kFilterTypes[j].hwId, "duplicate hwId %d", kFilterTypes[i].hwId);

    const float rates[3] = {44100.0f, 48000.0f, 96000.0f};
    const int freqs[5] = {0, 64, 128, 192, 255};
    const int qs[3] = {0, 64, 127};

    // signals at 48k
    const int N = 48000 * 2;
    std::vector<float> wn(N), sw(N);
    for (int i = 0; i < N; ++i) wn[i] = noise();
    {
        double ph = 0;
        for (int i = 0; i < N; ++i)
        {
            const double fr = 20.0 * std::pow(20000.0 / 20.0, (double)i / N);
            ph += 6.283185307 * fr / 48000.0;
            sw[i] = (float)std::sin(ph);
        }
    }

    float maxPeakAll = -200.0f;
    std::printf("%-3s %-12s %-4s %3s | %6s %6s  worst peak dB (grid)\n", "idx", "type", "cls", "ord", "", "");
    for (int ty = 1; ty < kNumFilterTypes; ++ty)
    {
        Filter f; f.setType(ty);
        float maxOut = 0;
        for (int fi = 0; fi < 5; ++fi)
            for (int qi = 0; qi < 3; ++qi)
            {
                f.reset();
                f.setParams((float)freqs[fi], (float)qs[qi], 48000.0f);
                Run a = runSignal(f, wn);
                f.reset();
                f.setParams((float)freqs[fi], (float)qs[qi], 48000.0f);
                Run b = runSignal(f, sw);
                CHECK(a.finite && b.finite, "%s F%d Q%d not finite", kFilterTypes[ty].name, freqs[fi], qs[qi]);
                CHECK(a.peak < 4.0f && b.peak < 4.0f, "%s F%d Q%d peak %.2f/%.2f", kFilterTypes[ty].name, freqs[fi], qs[qi], a.peak, b.peak);
                CHECK(a.rms > 1e-4, "%s F%d Q%d silent on noise (rms %g)", kFilterTypes[ty].name, freqs[fi], qs[qi], a.rms);
                if (a.peak > maxOut) maxOut = a.peak;
                if (b.peak > maxOut) maxOut = b.peak;
            }
        // other sample rates: smooth modulation (LFO sweeps, ~0.3 Hz..3 Hz) must stay bounded; random jumps every block must stay finite
        for (int ri = 0; ri < 3; ++ri)
        {
            for (int mode = 0; mode < 2; ++mode)
            {
                Filter g; g.setType(ty);
                std::vector<float> l(16), rr(16);
                bool ok = true; float pk = 0;
                for (int blk = 0; blk < 6000; ++blk)
                {
                    if (mode == 0)
                        g.setParams(128.0f + 140.0f * std::sin((float)blk * 0.012f), 64.0f + 70.0f * std::sin((float)blk * 0.005f), rates[ri]);
                    else
                        g.setParams((float)((blk * 37) % 280) - 10.0f, (float)((blk * 53) % 127), rates[ri]);
                    for (int k = 0; k < 16; ++k) l[k] = rr[k] = noise();
                    g.process(l.data(), rr.data(), 16);
                    for (int k = 0; k < 16; ++k) { if (!std::isfinite(l[k]) || !std::isfinite(rr[k])) ok = false; pk = std::fmax(pk, std::fabs(l[k])); }
                }
                CHECK(ok && pk < (mode == 0 ? 5.0f : 100.0f), "%s fs %.0f %s modulation (peak %.2f)", kFilterTypes[ty].name, rates[ri], mode ? "random-jump" : "smooth", pk);
                if (mode == 1 && ri == 1) std::printf("   %s random-jump peak %.1f\n", kFilterTypes[ty].name, pk);
            }
        }
        float wp = -200.0f;
        for (int ri = 0; ri < 3; ++ri) { const float w = worstPeakDb(ty, rates[ri]); if (w > wp) wp = w; }
        if (wp > maxPeakAll) maxPeakAll = wp;
        CHECK(wp < 12.0f, "%s worst peak %.1f dB > +12", kFilterTypes[ty].name, wp);
        if (showTrim)
            std::printf("TRIM %2d %-12s need %.3f (worst %.1f dB)\n", ty, kFilterTypes[ty].name, wp > 10.8f ? std::pow(10.0f, (10.8f - wp) / 20.0f) : 1.0f, wp);
        std::printf("%3d %-12s %-4s %3d | max|out| %.2f  worst grid peak %+.1f dB\n", ty, kFilterTypes[ty].name,
                    kFilterTypes[ty].cls, kFilterTypes[ty].order, maxOut, wp);
    }

    // magnitude table at a few frequencies (Freq 128, Q 0 and 64), dB
    if (showTable)
    {
        const float probes[6] = {100, 300, 1000, 3000, 8000, 16000};
        std::printf("\nresponse dB at 100 300 1k 3k 8k 16k (Freq 128)\n");
        for (int ty = 1; ty < kNumFilterTypes; ++ty)
            for (int q : {0, 64})
            {
                Filter f; f.setType(ty); f.setParams(128, (float)q, 48000.0f);
                std::printf("%-12s Q%-3d", kFilterTypes[ty].name, q);
                for (float p : probes) std::printf(" %6.1f", f.responseDb(p));
                std::printf("\n");
            }
    }

    // class behaviour
    for (int ty = 1; ty < kNumFilterTypes; ++ty)
    {
        const char* cls = kFilterTypes[ty].cls;
        Filter f; f.setType(ty);
        if (!std::strcmp(cls, "LPF"))
        {
            for (int q : {0, 64})
            {
                f.setParams(64, (float)q, 48000.0f);
                const float lo = f.responseDb(200), hi = f.responseDb(10000);
                CHECK(lo > hi + 6.0f, "%s Q%d not low-pass (200Hz %.1f, 10k %.1f)", kFilterTypes[ty].name, q, lo, hi);
            }
        }
        else if (!std::strcmp(cls, "HPF"))
        {
            for (int q : {0, 64})
            {
                f.setParams(64, (float)q, 48000.0f);
                const float lo = f.responseDb(80), hi = f.responseDb(10000);
                CHECK(hi > lo + 6.0f, "%s Q%d not high-pass (80Hz %.1f, 10k %.1f)", kFilterTypes[ty].name, q, lo, hi);
            }
        }
        else if (!std::strcmp(cls, "BPF"))
        {
            f.setParams(128, 64, 48000.0f);
            float best = -200, bestHz = 0;
            for (int i = 0; i < 200; ++i) { const float hz = 40.0f * std::pow(400.0f, i / 199.0f); const float db = f.responseDb(hz); if (db > best) { best = db; bestHz = hz; } }
            CHECK(bestHz > 100.0f && bestHz < 10000.0f, "%s band-pass peak at %.0f Hz", kFilterTypes[ty].name, bestHz);
        }
        else if (!std::strcmp(cls, "VOW"))
        {
            Filter a, b; a.setType(ty); b.setType(ty);
            a.setParams(0, 64, 48000.0f); b.setParams(255, 64, 48000.0f);
            float maxDiff = 0, pa = 0, pb = 0, ba = -200, bb = -200;
            for (int i = 0; i < 200; ++i)
            {
                const float hz = 150.0f * std::pow(27.0f, i / 199.0f);
                const float da = a.responseDb(hz), db = b.responseDb(hz);
                maxDiff = std::fmax(maxDiff, std::fabs(da - db));
                if (da > ba) { ba = da; pa = hz; }
                if (db > bb) { bb = db; pb = hz; }
            }
            CHECK(maxDiff > 3.0f, "%s formants do not move with Freq (max diff %.1f dB)", kFilterTypes[ty].name, maxDiff);
            std::printf("VOW %-12s peak Freq0 %.0f Hz -> Freq255 %.0f Hz (max diff %.1f dB)\n", kFilterTypes[ty].name, pa, pb, maxDiff);
        }
    }

    // soft type change mid-note
    {
        Filter f; f.setType(4);
        std::vector<float> l(16), r(16);
        bool ok = true;
        for (int blk = 0; blk < 2000; ++blk)
        {
            if (blk % 7 == 0) f.setType((blk / 7) % kNumFilterTypes);
            f.setParams(100.0f + (float)(blk % 150), 127.0f, 48000.0f);
            for (int k = 0; k < 16; ++k) l[k] = r[k] = noise();
            f.process(l.data(), r.data(), 16);
            for (int k = 0; k < 16; ++k) if (!std::isfinite(l[k]) || std::fabs(l[k]) > 8.001f) ok = false;
        }
        CHECK(ok, "type switching mid-note blew up");
    }

    // CPU: stereo ns/sample, params changing every block (worst case)
    {
        double worstNs = 0; int worstTy = 0; double sum12 = 0; int n12 = 0; double worst12 = 0;
        for (int ty = 1; ty < kNumFilterTypes; ++ty)
        {
            Filter f; f.setType(ty);
            std::vector<float> l(16), r(16);
            const int blocks = 60000;
            auto t0 = std::chrono::steady_clock::now();
            float sink = 0;
            for (int blk = 0; blk < blocks; ++blk)
            {
                f.setParams((float)((blk * 3) % 256), (float)((blk * 5) % 128), 48000.0f);
                for (int k = 0; k < 16; ++k) l[k] = r[k] = (float)((k * 7 + blk) & 15) * 0.1f - 0.8f;
                f.process(l.data(), r.data(), 16);
                sink += l[3] + r[5];
            }
            auto t1 = std::chrono::steady_clock::now();
            const double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / ((double)blocks * 16.0);
            if (ns > worstNs) { worstNs = ns; worstTy = ty; }
            if (kFilterTypes[ty].order == 12) { sum12 += ns; ++n12; if (ns > worst12) worst12 = ns; }
            if (sink == 12345.678f) std::printf(" ");
            if (showTable) std::printf("cpu %-12s %.1f ns/stereo-sample\n", kFilterTypes[ty].name, ns);
        }
        std::printf("CPU: worst %.1f ns (%s); 12th-order types mean %.1f ns, worst %.1f ns (target < 60)\n",
                    worstNs, kFilterTypes[worstTy].name, sum12 / n12, worst12);
#ifndef __SANITIZE_ADDRESS__   // the timing means nothing under tools/check_linux.sh's sanitizers
        CHECK(worstNs < 150.0, "CPU too high: %.1f ns per stereo sample", worstNs);
#endif
    }

    std::printf("\nmax worst-case peak over all types: %+.1f dB\n", maxPeakAll);
    std::printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
