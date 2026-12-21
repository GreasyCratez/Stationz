// Stationz FX test: every FX A / FX B algorithm. Prints a table, PASS/FAIL, non-zero exit on FAIL.
#include "st_fx.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace st;

static uint32_t rng = 12345;
static float noise() { rng = rng * 1664525u + 1013904223u; return (float)(rng >> 8) * (2.0f / 16777216.0f) - 1.0f; }

static int fails = 0;
static void fail(const char* what, const char* name) { std::printf("  FAIL %s: %s\n", name, what); ++fails; }

struct Res { float tail = 0, peak = 0, dc = 0, ratio = 0, stress = 0, stressRatio = 0, ns = 0; bool resetOk = true; };

static const float FS = 48000.0f;

static void cfg(Fx& fx, bool isA, int alg, bool maxed)
{
    fx.setA(0, 0, 0);
    fx.setB(0, 0, 0, 0);
    if (isA) fx.setA(alg, maxed ? 90.f : 45.f, maxed ? 0.f : 64.f);
    else fx.setB(alg, maxed ? 127.f : 40.f, maxed ? 127.f : 40.f, maxed ? 127.f : 40.f);
}

static Res runOne(bool isA, int alg)
{
    Res r;
    Fx fx;
    fx.prepare(FS);
    const int blk = 128;
    std::vector<float> iL(blk), iR(blk), zL(blk, 0.f), zR(blk, 0.f), oL(blk), oR(blk);
    auto run = [&](const float* a, const float* b, int n) {
        std::fill(oL.begin(), oL.end(), 0.f);
        std::fill(oR.begin(), oR.end(), 0.f);
        if (isA) fx.process(a, a + 0, zL.data(), zR.data(), oL.data(), oR.data(), n);
        else fx.process(zL.data(), zR.data(), a, b, oL.data(), oR.data(), n);
    };
    // impulse tail (decay 90 / max settings so that the longest tail is shown)
    cfg(fx, isA, alg, true);
    const int total = (int)(FS * 40);
    long lastAbove = 0; float pk = 0;
    std::vector<float> all; all.reserve(total);
    for (int p = 0; p < total; p += blk)
    {
        for (int i = 0; i < blk; ++i) { iL[i] = (p == 0 && i == 0) ? 1.0f : 0.0f; iR[i] = iL[i]; }
        run(iL.data(), iR.data(), blk);
        for (int i = 0; i < blk; ++i) { float a = std::max(std::fabs(oL[i]), std::fabs(oR[i])); all.push_back(a); if (!std::isfinite(a)) a = 1e9f; pk = std::max(pk, a); }
    }
    for (long i = 0; i < (long)all.size(); ++i) if (all[i] > pk * 1e-3f) lastAbove = i;
    r.tail = (float)lastAbove / FS;
    r.peak = pk;
    // reset clears
    fx.reset();
    // noise: default settings level + DC
    cfg(fx, isA, alg, false);
    double ei = 0, eo = 0, mean = 0; long cnt = 0;
    for (int p = 0; p < (int)(FS * 6); p += blk)
    {
        for (int i = 0; i < blk; ++i) { iL[i] = noise(); iR[i] = noise(); }
        run(iL.data(), iR.data(), blk);
        if (p > FS) for (int i = 0; i < blk; ++i) { ei += iL[i]*iL[i] + iR[i]*iR[i]; eo += oL[i]*oL[i] + oR[i]*oR[i]; mean += oL[i] + oR[i]; cnt += 2; }
    }
    r.ratio = (float)std::sqrt(eo / std::max(ei, 1e-9));
    r.dc = (float)std::fabs(mean / cnt) / (float)std::sqrt(std::max(eo / cnt, 1e-12));
    // reset then silence
    fx.reset();
    float mx = 0;
    for (int p = 0; p < 24000; p += blk) { run(zL.data(), zR.data(), blk); for (int i = 0; i < blk; ++i) mx = std::max(mx, std::max(std::fabs(oL[i]), std::fabs(oR[i]))); }
    r.resetOk = mx < 1e-6f;
    // stress: full-scale noise 20 s, maxed settings (B: also delay 0 and rate 0 variants)
    float sp = 0; double se = 0, si = 0;
    for (int variant = 0; variant < (isA ? 1 : 3); ++variant)
    {
        fx.reset();
        cfg(fx, isA, alg, true);
        if (!isA && variant == 1) fx.setB(alg, 127, 0, 0);
        if (!isA && variant == 2) fx.setB(alg, 127, 127, 127);
        for (int p = 0; p < (int)(FS * 20); p += blk)
        {
            for (int i = 0; i < blk; ++i) { iL[i] = noise(); iR[i] = noise(); }
            run(iL.data(), iR.data(), blk);
            for (int i = 0; i < blk; ++i) { float a = std::max(std::fabs(oL[i]), std::fabs(oR[i])); if (!std::isfinite(a)) a = 1e9f; sp = std::max(sp, a); }
            if (p > FS * 10) for (int i = 0; i < blk; ++i) { si += iL[i]*iL[i]+iR[i]*iR[i]; se += oL[i]*oL[i]+oR[i]*oR[i]; }
        }
    }
    r.stress = sp;
    r.stressRatio = (float)std::sqrt(se / std::max(si, 1e-9));
    // CPU
    fx.reset();
    cfg(fx, isA, alg, false);
    for (int i = 0; i < blk; ++i) { iL[i] = noise(); iR[i] = noise(); }
    for (int w = 0; w < 200; ++w) run(iL.data(), iR.data(), blk);
    const int reps = 800;
    r.ns = 1e9f;
    for (int rep = 0; rep < 6; ++rep)
    {
        auto t0 = std::chrono::steady_clock::now();
        for (int w = 0; w < reps; ++w) run(iL.data(), iR.data(), blk);
        auto t1 = std::chrono::steady_clock::now();
        r.ns = std::min(r.ns, (float)(std::chrono::duration<double, std::nano>(t1 - t0).count() / ((double)reps * blk)));
    }
    return r;
}

int main()
{
    float worstA = 0, worstB = 0, maxTail = 0;
    std::printf("%-3s %-15s %7s %7s %7s %7s %7s %7s\n", "alg", "name", "tail_s", "peak", "dcRel", "ratio", "stkPk", "ns/smp");
    for (int pass = 0; pass < 2; ++pass)
    {
        const bool isA = pass == 0;
        const int cnt = isA ? kNumFxA : kNumFxB;
        for (int a = 1; a < cnt; ++a)
        {
            const char* nm = isA ? kFxANames[a] : kFxBNames[a];
            Res r = runOne(isA, a);
            std::printf("%c%02d %-15s %7.2f %7.3f %7.4f %7.3f %7.3f %7.1f\n", isA ? 'A' : 'B', a, nm, r.tail, r.peak, r.dc, r.ratio, r.stress, r.ns);
            if (isA) worstA = std::max(worstA, r.ns); else worstB = std::max(worstB, r.ns);
            maxTail = std::max(maxTail, r.tail);
            if (!(r.peak < 8.f)) fail("impulse peak too large / not finite", nm);
            if (r.tail > 39.0f) fail("tail does not decay within 39 s", nm);
            if (r.dc > 0.02f) fail("DC buildup", nm);
            if (!(r.ratio < 2.0f)) fail("wet level more than +6 dB over input", nm);
            if (!(r.stress < 12.f)) fail("stress peak too large / not finite", nm);
            if (!(r.stressRatio < 4.0f)) fail("stress RMS too large", nm);
            if (!r.resetOk) fail("reset() did not clear", nm);
        }
    }
    std::printf("worst A %.1f ns, worst B %.1f ns, sum %.1f ns, max tail %.1f s\n", worstA, worstB, worstA + worstB, maxTail);
    // A regression gate, not a budget: desktop timings swing 15-20% with machine load (61-74 ns seen for the same build).
#ifndef __SANITIZE_ADDRESS__   // the timing means nothing under tools/check_linux.sh's sanitizers
    if (worstA + worstB > 90.0f) fail("CPU: worst A + worst B above 90 ns/stereo sample", "cpu");
#endif
    { Fx f; f.prepare(96000.0f); std::printf("memory at 96 kHz: %.2f MB\n", f.memoryBytes() / 1048576.0); if (f.memoryBytes() > 8u * 1048576u) fail("memory > 8 MB", "mem"); }
    std::printf(fails ? "FAIL (%d)\n" : "PASS\n", fails);
    return fails ? 1 : 0;
}
