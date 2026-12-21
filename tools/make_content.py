#!/usr/bin/env python3
"""make_content.py - generates the built-in sound ROM of the Stationz plugin.

Stationz (GreasyCratez) is an MPC instrument in the style of a turn-of-the-century
hardware sound module (electronica / dance / hip-hop ROM player). Every sound it plays is
ORIGINAL and synthesised by this script: no samples, no downloads, no third-party
material. Free to use (MIT; the generated WAVs are CC0-style: do what you like).

Usage (run from anywhere; needs numpy + scipy):
    python tools/make_content.py            # writes Content/ROM/<NN Name>/<Name>_<midi>.wav
    python tools/make_content.py --check    # re-reads every WAV, checks smpl chunks + loop joins

Output (deterministic: fixed seeds, so reruns give byte-identical files):
    Content/ROM/<NN Name>/<Name>_<midi>.wav   44.1 kHz 16 bit (mono; stereo for a few pads)
    Content/ROM/README.txt
    Content/ROM/instruments.json

Each WAV carries a RIFF 'smpl' chunk: MIDI unity note = <midi> in the file name and, for
sustaining sounds, ONE forward loop (start, end INCLUSIVE, in frames).

How the loops are seamless (no crossfades, no clicks):
  * the loop length L is chosen so that the note's fundamental completes an exact integer
    number of cycles K in L samples (pitch error < ~0.4 cent);
  * the sustained part is built from spectra whose partials all sit on integer FFT bins of
    an L-point inverse FFT, so the table is exactly periodic in L (band-limited, harmonics
    up to 20 kHz only: nothing aliases);
  * evolving sounds (pads, choir, PWM, wind) move with LFOs / morphs that also complete an
    integer number of cycles per L, so the audio at the loop end flows straight into the
    loop start.
  * the attack part before the loop start is the same wave times an envelope, or a morph
    between tables, so phase is continuous into the loop.
Detuned oscillators (supersaw, pads, choir) differ by whole cycles per loop, which is why
low roots use a wider spacing than high ones.

Layout: leads and keys are sampled every 6 semitones, basses C0..C3-ish (MIDI 24..60), drums
are single files. Each file's key range is decided by the plugin's loader (midpoint to
midpoint between roots).
"""
import argparse
import json
import math
import shutil
import struct
import sys
import wave
from pathlib import Path

import numpy as np
from scipy import signal

SR = 44100
PROJECT = Path(__file__).resolve().parent.parent
OUT = PROJECT / "Content" / "ROM"
MAX_BYTES = 24 * 1024 * 1024
JOIN_FAIL_RATIO = 6.0


# ----------------------------------------------------------------------------- basics
def hz(m):
    return 440.0 * 2.0 ** ((m - 69) / 12.0)


def sstep(x):
    x = np.clip(x, 0.0, 1.0)
    return x * x * (3.0 - 2.0 * x)


def T(dur):
    return np.arange(int(round(dur * SR))) / SR


def det(K, cents):
    """Whole-cycle offset for a detune of `cents` (at least +-1)."""
    d = int(round(K * (2.0 ** (cents / 1200.0) - 1.0)))
    if d == 0 and cents != 0:
        d = 1 if cents > 0 else -1
    return d


def plan(f, min_len=2048, even=False, target=None):
    """Loop plan: K cycles in L samples; returns K, L, exact fundamental fp."""
    P = SR / f
    K0 = max(1, int(round(target * f))) if target else max(1, int(math.ceil(min_len / P)))
    step = 2 if even else 1
    if even and K0 % 2:
        K0 += 1
    best = None
    for K in range(K0, K0 + 64 * step, step):
        L = int(round(K * P))
        err = abs(L / (K * P) - 1.0)
        if best is None or err < best[0]:
            best = (err, K, L)
        if err < 0.0002:
            best = (err, K, L)
            break
    _, K, L = best
    return K, L, SR * K / L


def harm(K, L):
    """Harmonic numbers 1..n of a component with K cycles per L whose partials stay below 20 kHz."""
    n = int(20000 * L / (SR * K))
    return np.arange(1, max(n, 1) + 1)


def table(L, comps):
    """Periodic table of length L. comps: (K, amps[h-1], phase) -> sum a_h sin(h*K*2pi n/L + ph)."""
    X = np.zeros(L // 2 + 1, complex)
    fmax = int(20000 * L / SR)
    for K, amps, ph in comps:
        amps = np.atleast_1d(np.asarray(amps, float))
        h = np.arange(1, len(amps) + 1)
        idx = h * int(K)
        ph = np.broadcast_to(np.asarray(ph, float), amps.shape)
        ok = idx <= fmax
        X[idx[ok]] += -1j * amps[ok] * np.exp(1j * ph[ok]) * (L / 2)
    X[0] = 0
    return np.fft.irfft(X, n=L)


def bandlimit(big, os_, L):
    """Reduce an oversampled periodic cycle (L*os_ samples) to L samples, band-limited to 20 kHz."""
    X = np.fft.rfft(big)[: L // 2 + 1] / os_
    b = np.arange(len(X))
    fmax = 20000 * L / SR
    lo = 16000 * L / SR
    taper = np.ones(len(X))
    m = b > lo
    taper[m] = 0.5 * (1 + np.cos(np.pi * np.clip((b[m] - lo) / (fmax - lo), 0, 1)))
    taper[b > fmax] = 0
    X = X * taper
    X[0] = 0
    return np.fft.irfft(X, n=L)


def noise_table(L, magfn, seed):
    """Exactly periodic noise: random phases, magnitude from magfn(freq_hz). RMS = 1."""
    rng = np.random.default_rng(seed)
    f = np.arange(L // 2 + 1) * SR / L
    mag = np.asarray(magfn(f), float)
    mag[0] = 0
    X = mag * np.exp(1j * rng.uniform(0, 2 * np.pi, len(f)))
    x = np.fft.irfft(X, n=L)
    return x / (np.sqrt(np.mean(x ** 2)) + 1e-12)


def render(tables, pos, env):
    """Morph between periodic tables (M, L) along pos (0..M-1), indexed by n mod L."""
    Tb = np.atleast_2d(np.asarray(tables, float))
    M, L = Tb.shape
    N = len(pos)
    idx = np.arange(N) % L
    if M == 1:
        return Tb[0][idx] * env
    pos = np.clip(pos, 0, M - 1)
    i0 = np.minimum(pos.astype(int), M - 2)
    fr = pos - i0
    return (Tb[i0, idx] * (1 - fr) + Tb[i0 + 1, idx] * fr) * env


def voice(midi, tables_fn, pos_fn=None, env_fn=None, atk=0.01, min_len=2048, target=None,
          even=False, dur=None, extra=None):
    """One pitched file. Looped (loop = settle point .. end) unless `dur` is given.
    pos_fn(t, n, L) must be periodic in L for n >= S; env_fn must be constant for t >= atk."""
    f = hz(midi)
    K, L, fp = plan(f, min_len, even, target)
    looped = dur is None
    S = int(math.ceil(atk * SR)) + 2 if looped else 0
    N = S + L if looped else int(dur * SR)
    n = np.arange(N)
    t = n / SR
    tabs = tables_fn(K, L, fp)
    pos = pos_fn(t, n, L) if pos_fn else np.zeros(N)
    env = env_fn(t, n, L) if env_fn else sstep(t / atk)
    if isinstance(tabs, tuple):
        x = np.stack([render(tb, pos, env) for tb in tabs], axis=1)
    else:
        x = render(tabs, pos, env)
    if extra is not None:
        e = extra(t, n, fp)
        x = x + (e[:, None] if x.ndim == 2 else e)
    return x, ((S, N - 1) if looped else None)


def spec_voice(afn, pfn=None, atk=0.006, **kw):
    def tf(K, L, fp):
        h = harm(K, L)
        return table(L, [(K, afn(h, fp), pfn(h) if pfn else 0.0)])[None, :]
    return lambda midi: voice(midi, tf, atk=atk, **kw)


# ----------------------------------------------------------------------------- spectra
def saw_a(h, f): return 1.0 / h
def sq_a(h, f): return np.where(h % 2 == 1, 1.0 / h, 0.0)
def tri_a(h, f): return np.where(h % 2 == 1, 1.0 / h ** 2, 0.0) * np.where(h % 4 == 3, -1.0, 1.0)
def sine_a(h, f): return np.where(h == 1, 1.0, 0.0)
def pulse_a(h, d): return 2.0 / (np.pi * h) * np.sin(np.pi * h * d)
def pulse_p(h, d): return np.pi / 2 - np.pi * h * d


VOW = {
    "ah": [(800, 90, 1.0), (1150, 100, 0.5), (2900, 140, 0.25), (3900, 160, 0.12)],
    "oh": [(450, 70, 1.0), (800, 90, 0.45), (2830, 130, 0.15), (3800, 150, 0.08)],
}


def formant(f, vow):
    f = np.asarray(f, float)
    return 0.02 + sum(g / (1 + ((f - F) / B) ** 2) for F, B, g in VOW[vow])


# ----------------------------------------------------------------------------- pitched voices
def v_supersaw(midi):
    def tf(K, L, fp):
        rng = np.random.default_rng(1000 + K)
        cents = [-23, -14, -6, 0, 6, 14, 23]
        pans = [-0.8, 0.5, -0.3, 0.0, 0.3, -0.5, 0.8]
        gains = [0.85, 0.9, 1.0, 1.1, 1.0, 0.9, 0.85]
        cl, cr = [], []
        for c, p, g in zip(cents, pans, gains):
            Ko = K + det(K, c)
            h = harm(Ko, L)
            ph = h * rng.uniform(0, 2 * np.pi)
            a = g / h
            cl.append((Ko, a * math.cos((p + 1) * np.pi / 4), ph))
            cr.append((Ko, a * math.sin((p + 1) * np.pi / 4), ph))
        return table(L, cl)[None, :], table(L, cr)[None, :]
    return voice(midi, tf, atk=0.02, target=1.3)


def v_sync(midi):
    ratios = np.linspace(1.0, 5.5, 16)

    def tf(K, L, fp):
        os_ = 8
        m = np.arange(L * os_)
        mp = (K * m / (L * os_)) % 1.0
        return np.array([bandlimit(2 * ((r * mp) % 1.0) - 1.0, os_, L) for r in ratios])
    return voice(midi, tf, pos_fn=lambda t, n, L: (len(ratios) - 1) * sstep(t / 0.5),
                 env_fn=lambda t, n, L: sstep(t / 0.004), atk=0.52)


def v_pwm(midi):
    widths = np.linspace(0.08, 0.5, 9)

    def tf(K, L, fp):
        out = []
        for d in widths:
            comps = []
            for Ko in (K - det(K, 6), K + det(K, 6)):
                h = harm(Ko, L)
                comps.append((Ko, pulse_a(h, d) / np.sqrt(1 + (h * fp / 3500.0) ** 4), pulse_p(h, d)))
            out.append(table(L, comps))
        return np.array(out)
    return voice(midi, tf, pos_fn=lambda t, n, L: 4 + 3.9 * np.sin(2 * np.pi * n / L),
                 env_fn=lambda t, n, L: sstep(t / 0.3), atk=0.32, target=1.6)


def v_brass(midi):
    mult = np.array([2, 3.2, 5, 8, 12, 18, 26, 40.0])

    def tf(K, L, fp):
        h = harm(K, L)
        return np.array([table(L, [(K, (1.0 / h) / np.sqrt(1 + (h / m) ** 4), 0.0)]) for m in mult])
    return voice(midi, tf, pos_fn=lambda t, n, L: (len(mult) - 1) * sstep(t / 0.25),
                 env_fn=lambda t, n, L: sstep(t / 0.04) * (1 - 0.12 * sstep((t - 0.05) / 0.2)),
                 atk=0.27)


def fm_tab(K, L, c, m, I1, I2=0.0, m2=14, os_=8):
    th = 2 * np.pi * K * np.arange(L * os_) / (L * os_)
    return bandlimit(np.sin(c * th + I1 * np.sin(m * th) + I2 * np.sin(m2 * th)), os_, L)


def v_epiano(midi):
    Is = np.linspace(0.3, 3.4, 12)

    def tf(K, L, fp):
        return np.array([fm_tab(K, L, 1, 1, I, 0.12 * I) for I in Is])

    def extra(t, n, fp):
        return 0.12 * np.sin(2 * np.pi * 5.03 * fp * t) * np.exp(-t / 0.03) * (t < 0.5)
    return voice(midi, tf, pos_fn=lambda t, n, L: (len(Is) - 1) * (1 - sstep(t / 1.2)) ** 1.5,
                 env_fn=lambda t, n, L: sstep(t / 0.002) * (0.4 + 0.6 * (1 - sstep(t / 1.6)) ** 2),
                 atk=1.65, extra=extra)


def v_fmbass(midi):
    Is = np.linspace(0.5, 5.0, 10)

    def tf(K, L, fp):
        return np.array([fm_tab(K, L, 1, 1, I, 0.25 * I, 2) for I in Is])
    return voice(midi, tf, pos_fn=lambda t, n, L: (len(Is) - 1) * (1 - sstep(t / 0.35)),
                 env_fn=lambda t, n, L: sstep(t / 0.002) * (0.6 + 0.4 * (1 - sstep(t / 0.4))),
                 atk=0.45)


def v_rubber(midi):
    def tf(K, L, fp):
        h = K // 2
        bright = table(L, [(h, [0.8], 0.0), (K, [1.0, 0.7, 0.4, 0.25], 0.0)])
        dark = table(L, [(h, [0.8], 0.0), (K, [1.0, 0.15], 0.0)])
        return np.array([bright, dark])
    return voice(midi, tf, pos_fn=lambda t, n, L: sstep(t / 0.2),
                 env_fn=lambda t, n, L: sstep(t / 0.008), atk=0.21, even=True)


def v_sub(midi):
    return voice(midi, lambda K, L, fp: table(L, [(K, [1.0, 0.1], 0.0)])[None, :],
                 env_fn=lambda t, n, L: sstep(t / 0.01), atk=0.012)


def v_acid(midi):
    def tf(K, L, fp):
        h = harm(K, L)
        return table(L, [(K, 0.7 / h + np.where(h % 2 == 1, 0.5 / h, 0.0), 0.0)])[None, :]
    return voice(midi, tf, atk=0.003)


DRAWBARS = [(0.5, 1.0), (1.5, 1.0), (1.0, 1.0)]


def v_organ888(midi):
    def tf(K, L, fp):
        return table(L, [(int(K * r), [a], 0.0) for r, a in DRAWBARS])[None, :]

    def extra(t, n, fp):
        r = np.random.default_rng(300 + len(t))
        return 0.05 * r.standard_normal(len(t)) * np.exp(-t / 0.002) * (t < 0.02)
    return voice(midi, tf, atk=0.004, even=True, extra=extra)


def v_organperc(midi):
    def tf(K, L, fp):
        base = [(K, [1.0], 0.0), (K * 2, [0.8], 0.0), (K // 2, [0.5], 0.0)]
        perc = base + [(K * 2, [0.9], 0.0), (K * 3, [0.9], 0.0), (K * 4, [0.4], 0.0)]
        return np.array([table(L, base), table(L, perc)])
    return voice(midi, tf, pos_fn=lambda t, n, L: 1 - sstep(t / 0.4),
                 env_fn=lambda t, n, L: sstep(t / 0.003), atk=0.41, even=True)


def v_choir(midi):
    def tf(K, L, fp):
        rng = np.random.default_rng(4000 + K)
        tabs = []
        for vow in ("ah", "oh"):
            comps = []
            for c in (-7, 0, 7):
                Ko = K + det(K, c)
                h = harm(Ko, L)
                comps.append((Ko, formant(h * (SR * Ko / L), vow) / h ** 0.9, h * rng.uniform(0, 2 * np.pi)))
            x = table(L, comps)
            nz = noise_table(L, lambda f: formant(f, vow) / (1 + f / 4000.0), 77 + (vow == "oh"))
            tabs.append(x / np.sqrt(np.mean(x ** 2)) + 0.07 * nz)
        return np.array(tabs)
    return voice(midi, tf, pos_fn=lambda t, n, L: 0.5 + 0.4 * np.sin(2 * np.pi * n / L - 1.0),
                 env_fn=lambda t, n, L: sstep(t / 0.35), atk=0.37, target=1.6)


def v_glass(midi):
    f = hz(midi)
    K, L, fp = plan(f, target=1.4)
    S = int(0.7 * SR)
    N = S + L
    n = np.arange(N, dtype=np.int64)
    t = n / SR
    rng = np.random.default_rng(2000 + midi)
    out = np.zeros((N, 2))
    for si, Ko in enumerate([K, K + det(K, 7)]):
        for h in range(1, min(24, int(20000 * L / (SR * Ko))) + 1):
            ph = ((h * Ko * n) % L) / L * 2 * np.pi + rng.uniform(0, 2 * np.pi)
            c = 1 + (h * (si + 1)) % 3
            lfo = 0.55 + 0.45 * np.sin(2 * np.pi * c * n / L + rng.uniform(0, 2 * np.pi))
            a = h ** -0.75 * (1.0 if h % 2 else 0.7) * lfo
            p = 0.5 + 0.45 * math.sin(h * 2.3 + si * 1.9)
            s = a * np.sin(ph)
            out[:, 0] += s * math.cos(p * np.pi / 2)
            out[:, 1] += s * math.sin(p * np.pi / 2)
    out *= sstep(t / 0.55)[:, None]
    return out, (S, N - 1)


def v_strpad(midi):
    cut = np.geomspace(1200, 4500, 5)

    def tf(K, L, fp):
        rng = np.random.default_rng(3000 + K)
        outs = ([], [])
        phs = [[h_ for h_ in rng.uniform(0, 2 * np.pi, 3)] for _ in range(2)]
        for c in cut:
            for side in range(2):
                comps = []
                order = [-9, 0, 9] if side == 0 else [9, 0, -9]
                for j, cc in enumerate(order):
                    Ko = K + det(K, cc)
                    h = harm(Ko, L)
                    comps.append((Ko, (1.0 / h) / np.sqrt(1 + (h * (SR * Ko / L) / c) ** 4), h * phs[side][j]))
                outs[side].append(table(L, comps))
        return np.array(outs[0]), np.array(outs[1])
    return voice(midi, tf, pos_fn=lambda t, n, L: 2 + 1.9 * np.sin(2 * np.pi * n / L),
                 env_fn=lambda t, n, L: sstep(t / 0.5), atk=0.52, target=1.4)


def v_clav(midi):
    cut = np.geomspace(2500, 9000, 5)[::-1]

    def tf(K, L, fp):
        h = harm(K, L)
        base = pulse_a(h, 0.15) * np.abs(np.sin(np.pi * h * 0.18)) * 1.5
        return np.array([table(L, [(K, base / np.sqrt(1 + (h * fp / c) ** 4), pulse_p(h, 0.15))])
                         for c in cut])
    return voice(midi, tf, pos_fn=lambda t, n, L: (len(cut) - 1) * sstep(t / 0.5),
                 env_fn=lambda t, n, L: sstep(t / 0.002) * (0.22 + 0.78 * (1 - sstep(t / 0.6)) ** 2),
                 atk=0.62)


# ----------------------------------------------------------------------------- one-shot pitched
def v_voxhit(midi):
    def tf(K, L, fp):
        rng = np.random.default_rng(55)
        tabs = []
        for vow in ("ah", "oh"):
            h = harm(K, L)
            tabs.append(table(L, [(K, formant(h * fp, vow) / h ** 0.8, h * 0.7)]))
        return np.array(tabs)
    return voice(midi, tf, dur=0.8,
                 pos_fn=lambda t, n, L: sstep(t / 0.3),
                 env_fn=lambda t, n, L: sstep(t / 0.004) * np.exp(-t / 0.2) * (1 - sstep((t - 0.7) / 0.1)))


def v_orch(midi):
    mult = np.geomspace(14, 1.5, 6)

    def tf(K, L, fp):
        tabs = []
        for m in mult:
            comps = []
            for r, g in ((1, 1.0), (1.5, 0.8), (2, 0.9), (3, 0.5)):
                Ko = int(K * r)
                h = harm(Ko, L)
                comps.append((Ko, g / h / np.sqrt(1 + (h * fp * r / (fp * m)) ** 4), h * 0.3))
            tabs.append(table(L, comps))
        return np.array(tabs)
    return voice(midi, tf, dur=1.0, even=True,
                 pos_fn=lambda t, n, L: (len(mult) - 1) * sstep(t / 0.6),
                 env_fn=lambda t, n, L: sstep(t / 0.008) * np.exp(-t / 0.35) * (1 - sstep((t - 0.9) / 0.1)))


def v_bell(midi):
    f = hz(midi)
    os_ = 4
    to = np.arange(int(3.0 * SR * os_)) / (SR * os_)
    I = 0.8 + 4.0 * np.exp(-to / 0.35)
    y = np.sin(2 * np.pi * f * to + I * np.sin(2 * np.pi * 3.5 * f * to)) * np.exp(-to / 0.9)
    y += 0.3 * np.sin(2 * np.pi * 2.76 * f * to + 2.0 * np.sin(2 * np.pi * 5.4 * f * to)) * np.exp(-to / 0.25)
    y = signal.resample_poly(y, 1, os_)[: int(3.0 * SR)]
    y *= 1 - sstep((np.arange(len(y)) / SR - 2.7) / 0.3)
    return y, None


def v_mallet(midi):
    f = hz(midi)
    t = T(1.6)
    tau0 = 1.5 / (1 + f / 400.0)
    y = np.zeros_like(t)
    for r, a, tm in ((1.0, 1.0, 1.0), (3.93, 0.45, 0.25), (9.15, 0.18, 0.1), (15.5, 0.07, 0.05)):
        if r * f < 18000:
            y += a * np.sin(2 * np.pi * r * f * t) * np.exp(-t / (tau0 * tm))
    rng = np.random.default_rng(900 + midi)
    y += 0.15 * sosf(rng.standard_normal(len(t)), "lp", 1500, 2) * np.exp(-t / 0.003)
    y *= 1 - sstep((t - 1.45) / 0.15)
    return y, None


def v_pluck(midi):
    f = hz(midi)
    P = SR / f
    D = int(math.floor(P - 1.0))
    delta = P - 0.5 - D
    c = (1 - delta) / (1 + delta)
    g = min(0.9995, 1 - P / (1.2 * SR))
    den = np.zeros(D + 3)
    den[0], den[1] = 1.0, c
    den[D:D + 3] -= g * 0.5 * np.array([c, 1 + c, 1.0])
    rng = np.random.default_rng(700 + midi)
    N = int(2.0 * SR)
    x = np.zeros(N)
    burst = sosf(rng.standard_normal(D + 2), "lp", 6000, 1)
    x[: D + 2] = burst - burst.mean()
    y = signal.lfilter([1.0, c], den, x)
    y *= 1 - sstep((np.arange(N) / SR - 1.9) / 0.1)
    return y, None


# ----------------------------------------------------------------------------- noise-type loops
def noise_inst(magfn, seed, atk=0.0, L=int(3.0 * SR), gain=0.3):
    x = noise_table(L, magfn, seed) * gain
    if atk > 0:
        S = int(atk * SR)
        N = S + L
        n = np.arange(N)
        return x[n % L] * sstep(n / SR / atk), (S, N - 1)
    return x, (0, L - 1)


def v_wind(midi):
    L = int(3.0 * SR)
    cs = [350, 600, 1000, 1700]
    tabs = np.array([noise_table(L, lambda f, c=c: 1.0 / (1 + ((f - c) / (0.35 * c)) ** 2) + 0.01, 90 + i)
                     for i, c in enumerate(cs)])
    S = int(0.4 * SR)
    N = S + L
    n = np.arange(N)
    pos = 1.5 + 1.4 * np.sin(2 * np.pi * n / L)
    return render(tabs, pos, sstep(n / SR / 0.4)), (S, N - 1)


# ----------------------------------------------------------------------------- drum helpers
def sosf(x, kind, fc, order=2, fs=SR):
    return signal.sosfilt(signal.butter(order, fc, kind, fs=fs, output="sos"), x)


def fade_out(x, ms=20):
    n = int(ms * SR / 1000)
    x[-n:] *= np.linspace(1, 0, n)
    return x


def sweep(f0, f1, tau, t):
    f = f1 + (f0 - f1) * np.exp(-t / tau)
    return np.sin(2 * np.pi * np.cumsum(f) / SR)


def metal(freqs, dur, kind, fc, order=3, os_=8):
    fs = SR * os_
    t = np.arange(int(dur * fs)) / fs
    y = sum(np.sign(np.sin(2 * np.pi * f * t)) for f in freqs)
    y = sosf(y, kind, fc, order, fs)
    return signal.resample_poly(y, 1, os_)[: int(dur * SR)]


HAT_F = [263, 400, 421, 474, 587, 845]


def d_kick_boom():
    t = T(1.6)
    y = sweep(190, 47, 0.035, t) * np.exp(-t / 0.5) * sstep(t / 0.001)
    rng = np.random.default_rng(1)
    y += 0.25 * sosf(rng.standard_normal(len(t)), "hp", 1500, 2) * np.exp(-t / 0.0015)
    y = np.tanh(1.8 * y)
    return fade_out(y, 40)


def d_kick_punch():
    t = T(0.55)
    y = sweep(260, 52, 0.02, t) * np.exp(-t / 0.16)
    rng = np.random.default_rng(2)
    y += 0.45 * sosf(rng.standard_normal(len(t)), "hp", 2000, 2) * np.exp(-t / 0.002)
    y = np.tanh(2.5 * y)
    return fade_out(y, 30)


def d_snare_tight():
    t = T(0.4)
    rng = np.random.default_rng(3)
    tone = 0.6 * sweep(330, 185, 0.012, t) * np.exp(-t / 0.05) + 0.4 * np.sin(2 * np.pi * 190 * t) * np.exp(-t / 0.06)
    nz = sosf(sosf(rng.standard_normal(len(t)), "hp", 1500), "lp", 9000) * np.exp(-t / 0.07)
    return fade_out(np.tanh(1.5 * (tone + 0.9 * nz)), 30)


def d_snare_fat():
    t = T(0.8)
    rng = np.random.default_rng(4)
    tone = 0.7 * sweep(240, 165, 0.02, t) * np.exp(-t / 0.12) + 0.4 * np.sin(2 * np.pi * 260 * t) * np.exp(-t / 0.09)
    nz = sosf(rng.standard_normal(len(t)), "band", [800, 7500]) * (0.7 * np.exp(-t / 0.16) + 0.3 * np.exp(-t / 0.4))
    return fade_out(np.tanh(1.6 * (tone + 0.8 * nz)), 40)


def d_clap():
    t = T(0.45)
    rng = np.random.default_rng(5)
    env = sum(np.where(t >= k * 0.011, np.exp(-(t - k * 0.011) / 0.004), 0.0) for k in range(4))
    env += 0.8 * np.where(t >= 0.033, np.exp(-(t - 0.033) / 0.09), 0.0)
    y = sosf(rng.standard_normal(len(t)), "band", [900, 3500]) * env
    return fade_out(y, 40)


def d_rim():
    t = T(0.15)
    rng = np.random.default_rng(6)
    y = np.sin(2 * np.pi * 1700 * t) * np.exp(-t / 0.006) + 0.7 * np.sin(2 * np.pi * 480 * t) * np.exp(-t / 0.02)
    y += 0.4 * sosf(rng.standard_normal(len(t)), "hp", 3000) * np.exp(-t / 0.003)
    return fade_out(np.tanh(1.5 * y), 20)


def d_hat(dur, tau, fc, extra_nz):
    t = T(dur)
    y = metal(HAT_F, dur, "hp", fc, 4)
    rng = np.random.default_rng(7)
    y = y / (np.abs(y).max() + 1e-9) + extra_nz * sosf(rng.standard_normal(len(t)), "hp", 6000)
    return fade_out(y * np.exp(-t / tau) * sstep(t / 0.0007), 20)


def d_crash():
    t = T(2.4)
    rng = np.random.default_rng(8)
    y = metal([f * 1.37 for f in HAT_F], 2.4, "hp", 3500, 3)
    y = y / (np.abs(y).max() + 1e-9) + 0.5 * sosf(rng.standard_normal(len(t)), "hp", 3000)
    env = sstep(t / 0.002) * (0.5 * np.exp(-t / 0.15) + 0.5 * np.exp(-t / 0.8))
    return fade_out(y * env, 60)


def d_ride():
    t = T(2.0)
    rng = np.random.default_rng(9)
    y = np.zeros_like(t)
    for f, a, tau in ((1180, 0.5, 0.9), (2920, 0.4, 0.5), (4410, 0.3, 0.4), (6130, 0.25, 0.3),
                      (7770, 0.25, 0.25), (9300, 0.2, 0.2)):
        y += a * np.sin(2 * np.pi * f * t + rng.uniform(0, 6.28)) * np.exp(-t / tau)
    y += 0.5 * sosf(rng.standard_normal(len(t)), "hp", 6000) * np.exp(-t / 0.03)
    return fade_out(y * sstep(t / 0.001), 60)


def d_tom(f0, tau):
    t = T(0.7)
    rng = np.random.default_rng(10 + int(f0))
    y = sweep(f0 * 1.6, f0, 0.03, t) * np.exp(-t / tau)
    y += 0.3 * sosf(rng.standard_normal(len(t)), "band", [500, 3000]) * np.exp(-t / 0.004)
    return fade_out(np.tanh(1.3 * y), 40)


def d_cowbell():
    t = T(0.5)
    y = metal([540, 800], 0.5, "band", [700, 5000], 2)
    y = y / (np.abs(y).max() + 1e-9)
    return fade_out(y * (0.35 * np.exp(-t / 0.12) + 0.65 * np.exp(-t / 0.012)) * sstep(t / 0.0005), 30)


def d_shaker():
    t = T(0.3)
    rng = np.random.default_rng(11)
    y = sosf(rng.standard_normal(len(t)), "band", [5000, 10000])
    env = np.where(t < 0.015, t / 0.015, np.exp(-(t - 0.015) / 0.05))
    return fade_out(y * env, 30)


def d_conga():
    t = T(0.45)
    rng = np.random.default_rng(12)
    ph = np.cumsum(200 + 60 * np.exp(-t / 0.012)) / SR
    y = np.sin(2 * np.pi * ph) * np.exp(-t / 0.1) + 0.3 * np.sin(2 * np.pi * 1.58 * ph) * np.exp(-t / 0.04)
    y += 0.4 * sosf(rng.standard_normal(len(t)), "band", [1000, 4000]) * np.exp(-t / 0.004)
    return fade_out(y, 40)


def d_clave():
    t = T(0.2)
    y = np.sin(2 * np.pi * 2500 * t) * np.exp(-t / 0.02) + 0.4 * np.sin(2 * np.pi * 3750 * t) * np.exp(-t / 0.012)
    return fade_out(y, 20)


def d_tamb():
    t = T(0.5)
    rng = np.random.default_rng(13)
    nz = sosf(rng.standard_normal(len(t)), "hp", 4500)
    y = nz * sstep(t / 0.004) * np.exp(-t / 0.1) * (1 + 0.6 * np.sin(2 * np.pi * 70 * t))
    for f in (6200, 8700, 10300):
        y += 0.15 * np.sin(2 * np.pi * f * t) * np.exp(-t / 0.12)
    return fade_out(y, 40)


def d_scratch():
    t = T(0.55)
    rng = np.random.default_rng(14)
    spd = np.abs(np.sin(2 * np.pi * 2.2 * t + 0.4)) ** 0.8 * (0.5 + 0.5 * np.sin(2 * np.pi * 0.9 * t + 1.0) ** 2)
    f = 120 + 1500 * spd
    ph = 2 * np.pi * np.cumsum(f) / SR
    y = sum(np.sin(h * ph) / h * (h * f < 18000) for h in range(1, 9))
    nz = sosf(rng.standard_normal(len(t)), "band", [2000, 6000])
    y = (y * 0.7 + nz * 0.5) * spd ** 0.6 * sstep(t / 0.003)
    return fade_out(y, 40)


def d_zap():
    t = T(0.35)
    f = 80 + 6000 * np.exp(-t / 0.06)
    ph = 2 * np.pi * np.cumsum(f) / SR
    y = (np.sin(ph) + 0.4 * np.sin(2 * ph + 1.0)) * np.exp(-t / 0.18)
    return fade_out(y * sstep(t / 0.001), 40)


def d_riser():
    dur = 2.5
    n = int(dur * SR)
    rng = np.random.default_rng(15)
    x = rng.standard_normal(n)
    y = np.zeros(n)
    zi = None
    blk = 441
    for i in range(0, n, blk):
        u = (i + blk / 2) / n
        sos = signal.butter(2, 300 * 40 ** u, "lp", fs=SR, output="sos")
        if zi is None:
            zi = np.zeros((sos.shape[0], 2))
        y[i:i + blk], zi = signal.sosfilt(sos, x[i:i + blk], zi=zi)
    t = np.arange(n) / SR
    u = t / dur
    tone = np.sin(2 * np.pi * np.cumsum(200 * 8 ** u) / SR)
    y = sosf(y * (0.1 + 0.9 * u ** 2) + 0.15 * tone * u, "hp", 150)
    return fade_out(y, 15)


# ----------------------------------------------------------------------------- registry
INSTRS = []  # dict(name, files=[(root, data, loop)], looped)
CACHE = {}


def rms(x):
    return math.sqrt(float(np.mean(np.square(x)))) + 1e-12


def finalize(x, loop, mode, peak_db=-1.0, rms_db=-14.0):
    x = np.asarray(x, float)
    if loop is None:
        x = signal.sosfilt(signal.butter(1, 10, "hp", fs=SR, output="sos"), x, axis=0)
    peak = np.abs(x).max() + 1e-12
    g = 10 ** (peak_db / 20) / peak
    if mode == "loop":
        g = min(g, 10 ** (rms_db / 20) / rms(x[loop[0]:loop[1] + 1]))
    elif mode == "pitched":
        g = min(g, 10 ** (rms_db / 20) / rms(x[: int(0.6 * SR)]))
    x = x * g
    if loop is None:
        ramp = np.linspace(0, 1, 8, endpoint=False)
        x[:8] = x[:8] * (ramp[:, None] if x.ndim == 2 else ramp)
    return x


def add(name, roots, fn, mode=None):
    files = []
    for m in roots:
        x, loop = fn(m)
        md = mode or ("loop" if loop else "pitched")
        files.append((m, finalize(x, loop, md), loop))
    INSTRS.append(dict(name=name, files=files))


def add_drum(name, x, peak_db=-1.0, root=60):
    y = finalize(x, None, "drum", peak_db)
    CACHE[name] = y
    INSTRS.append(dict(name=name, files=[(root, y, None)]))


def r(lo, hi, step=6):
    return list(range(lo, hi + 1, step))


def build():
    INSTRS.clear()
    CACHE.clear()
    leads = r(36, 84)
    add("Saw", leads, spec_voice(saw_a))
    add("Square", leads, spec_voice(sq_a))
    add("Pulse 25", leads, lambda m: voice(m, lambda K, L, fp: table(L, [(K, pulse_a(harm(K, L), 0.25), pulse_p(harm(K, L), 0.25))])[None, :], atk=0.006))
    add("Pulse 10", leads, lambda m: voice(m, lambda K, L, fp: table(L, [(K, pulse_a(harm(K, L), 0.10), pulse_p(harm(K, L), 0.10))])[None, :], atk=0.006))
    add("Sine", r(24, 84), spec_voice(sine_a))
    add("Triangle", r(24, 84), spec_voice(tri_a))
    add("Supersaw", r(48, 84), v_supersaw)
    add("Sync Lead", leads, v_sync)
    add("PWM String", r(36, 84), v_pwm)
    add("Analog Brass", r(36, 84), v_brass)
    add("Digital Bell", r(48, 84), v_bell, "pitched")
    add("FM E-Piano", r(36, 84), v_epiano)
    add("FM Bass", r(24, 60), v_fmbass)
    add("Rubber Bass", r(24, 60), v_rubber)
    add("Sub Bass", r(24, 54), v_sub)
    add("Acid Bass", r(24, 60), v_acid)
    add("Organ 888", r(36, 84), v_organ888)
    add("Organ Perc", r(36, 84), v_organperc)
    add("Choir Aah", r(48, 84), v_choir)
    add("Glass Pad", r(48, 84), v_glass)
    add("String Pad", r(48, 84), v_strpad)
    add("Pluck", r(36, 84), v_pluck)
    add("Mallet", r(36, 84), v_mallet)
    add("Clav-ish", r(36, 84), v_clav)
    add("Vox Hit", [48, 60, 72], v_voxhit)
    add("Orch Hit", [48, 60, 72], v_orch)
    add("Noise", [60], lambda m: noise_inst(lambda f: np.ones_like(f), 11))
    add("Pink Noise", [60], lambda m: noise_inst(lambda f: 1 / np.sqrt(np.maximum(f, 20.0)) * (f >= 20), 12))
    add("Wind", [60], v_wind)
    add_drum("Zap", d_zap(), -1.0, 72)
    # drums (single sample, root C3 = 60 in their own folder; the kit uses key roots)
    add_drum("Kick Boom", d_kick_boom())
    add_drum("Kick Punch", d_kick_punch())
    add_drum("Snare Tight", d_snare_tight())
    add_drum("Snare Fat", d_snare_fat())
    add_drum("Clap", d_clap(), -2.0)
    add_drum("Rim", d_rim(), -2.0)
    add_drum("Hat Closed", d_hat(0.2, 0.022, 7000, 0.12), -3.0)
    add_drum("Hat Open", d_hat(1.0, 0.22, 7000, 0.12), -3.0)
    add_drum("Hat Pedal", d_hat(0.25, 0.045, 5500, 0.15), -3.0)
    add_drum("Crash", d_crash(), -2.0)
    add_drum("Ride", d_ride(), -3.0)
    add_drum("Tom Low", d_tom(90, 0.35))
    add_drum("Tom Mid", d_tom(140, 0.3))
    add_drum("Tom Hi", d_tom(210, 0.25))
    add_drum("Cowbell", d_cowbell(), -2.0)
    add_drum("Shaker", d_shaker(), -3.0)
    add_drum("Conga", d_conga(), -2.0)
    add_drum("Clave", d_clave(), -3.0)
    add_drum("Tambourine", d_tamb(), -3.0)
    add_drum("Scratch", d_scratch(), -2.0)
    add_drum("Riser", d_riser(), -2.0)


KIT = [  # (key, source name)
    (35, "Kick Boom"), (36, "Kick Punch"), (37, "Rim"), (38, "Snare Tight"), (39, "Clap"),
    (40, "Snare Fat"), (41, "Tom Low"), (42, "Hat Closed"), (44, "Hat Pedal"), (45, "Tom Mid"),
    (46, "Hat Open"), (48, "Tom Hi"), (49, "Crash"), (51, "Ride"), (54, "Tambourine"),
    (56, "Cowbell"), (63, "Conga"), (70, "Shaker"), (71, "Scratch"), (72, "Zap"),
    (73, "Riser"), (74, "Orch Hit"), (75, "Clave"),
]


# ----------------------------------------------------------------------------- output
def write_wav(path, x, root, loop):
    x = np.asarray(x)
    ch = 1 if x.ndim == 1 else x.shape[1]
    pcm = np.round(np.clip(x, -1, 1) * 32767).astype("<i2")
    data = pcm.tobytes()
    fmt = struct.pack("<HHIIHH", 1, ch, SR, SR * ch * 2, ch * 2, 16)
    smpl = struct.pack("<9I", 0, 0, int(round(1e9 / SR)), root, 0, 0, 0, 1 if loop else 0, 0)
    if loop:
        smpl += struct.pack("<6I", 0, 0, int(loop[0]), int(loop[1]), 0, 0)
    body = (b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt
            + b"data" + struct.pack("<I", len(data)) + data
            + b"smpl" + struct.pack("<I", len(smpl)) + smpl)
    with open(path, "wb") as fh:
        fh.write(b"RIFF" + struct.pack("<I", len(body)) + body)


def generate():
    build()
    if OUT.exists():
        shutil.rmtree(OUT)
    OUT.mkdir(parents=True)
    # the kit: copy of the drum files, unity note = key
    kit_files = []
    for key, src in KIT:
        if src == "Orch Hit":
            inst = next(i for i in INSTRS if i["name"] == "Orch Hit")
            data = next(d for (m, d, lp) in inst["files"] if m == 60)
        else:
            data = CACHE[src]
        kit_files.append((key, src, data))
    index = []
    total = 0
    num = 0
    for inst in INSTRS:
        num += 1
        folder = "%02d %s" % (num, inst["name"])
        d = OUT / folder
        d.mkdir()
        for root, x, loop in inst["files"]:
            p = d / ("%s_%d.wav" % (inst["name"], root))
            write_wav(p, x, root, loop)
            total += p.stat().st_size
        index.append(dict(folder=folder, name=inst["name"], files=len(inst["files"]),
                          looped=any(lp for _, _, lp in inst["files"]),
                          roots=[m for m, _, _ in inst["files"]],
                          stereo=any(np.ndim(x) == 2 for _, x, _ in inst["files"])))
    folder = "90 Station Kit"
    d = OUT / folder
    d.mkdir()
    for key, src, x in kit_files:
        p = d / ("%s_%d.wav" % (src, key))
        write_wav(p, x, key, None)
        total += p.stat().st_size
    index.append(dict(folder=folder, name="Station Kit", files=len(kit_files), looped=False,
                      roots=[k for k, _, _ in kit_files], stereo=False))
    (OUT / "instruments.json").write_text(json.dumps(index, indent=1), encoding="utf-8")
    (OUT / "README.txt").write_text(README, encoding="utf-8")
    print("instruments (incl. kit): %d" % len(index))
    print("wav files: %d" % sum(i["files"] for i in index))
    print("Content/ROM size: %.2f MB" % (total / 1048576.0))
    return total


README = """Stationz built-in sound ROM
===========================

Every sound in this folder is original. It was synthesised by tools/make_content.py
(oscillators, additive / FM / modal / Karplus-Strong synthesis, filtered noise). No
samples, recordings or third-party material were used, and nothing was downloaded.

Free to use: MIT for the script, CC0-style for the sounds - use them in your own music,
plugins and sample packs without credit or permission.

Layout: one folder per instrument, "NN Name", each holding <Name>_<midi>.wav files. The
number in a file name is the MIDI root note (also stored as the unity note in the WAV's
'smpl' chunk). Sustaining sounds carry one forward loop in the 'smpl' chunk. Format:
44.1 kHz, 16 bit, mono (a few pads are stereo). "90 Station Kit" holds the drums with each
file's root set to its General-MIDI-style key. instruments.json lists everything.

Regenerate (deterministic, identical output each time):
    python tools/make_content.py
Verify the files (smpl chunks, loop bounds, loop-join discontinuity):
    python tools/make_content.py --check
"""


# ----------------------------------------------------------------------------- check
def parse_wav(path):
    with wave.open(str(path), "rb") as w:
        ch, sw, sr, nf = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(nf)
    x = np.frombuffer(raw, "<i2").astype(float).reshape(-1, ch) / 32768.0
    b = Path(path).read_bytes()
    pos, smpl = 12, None
    while pos + 8 <= len(b):
        cid, sz = b[pos:pos + 4], struct.unpack("<I", b[pos + 4:pos + 8])[0]
        if cid == b"smpl":
            smpl = b[pos + 8:pos + 8 + sz]
        pos += 8 + sz + (sz & 1)
    return x, sr, sw, smpl


def check():
    bad = []
    joins = []
    total = 0
    nfiles = 0
    unity_seen = {}
    for p in sorted(OUT.glob("*/*.wav")):
        nfiles += 1
        total += p.stat().st_size
        rel = p.relative_to(OUT).as_posix()
        x, sr, sw, smpl = parse_wav(p)
        midi = int(p.stem.rsplit("_", 1)[1])
        if sr != SR or sw != 2:
            bad.append("%s: format %d Hz %d bytes" % (rel, sr, sw))
        if not np.isfinite(x).all():
            bad.append("%s: NaN/inf" % rel)
        if np.abs(x).max() > 0.9999:
            bad.append("%s: clipped" % rel)
        if smpl is None:
            bad.append("%s: no smpl chunk" % rel)
            continue
        u = struct.unpack("<9I", smpl[:36])
        unity, nloops = u[3], u[7]
        if unity != midi:
            bad.append("%s: unity %d != file name %d" % (rel, unity, midi))
        if p.parent.name.startswith("90 "):
            unity_seen.setdefault(unity, []).append(rel)
        if nloops > 1:
            bad.append("%s: %d loops" % (rel, nloops))
        if nloops == 1:
            _, typ, S, E, _, _ = struct.unpack("<6I", smpl[36:60])
            if typ != 0 or not (0 <= S < E <= len(x) - 1) or E - S + 1 < 1024:
                bad.append("%s: bad loop %d..%d of %d" % (rel, S, E, len(x)))
                continue
            w = min(32, E - S)
            worst = 0.0
            for c in range(x.shape[1]):
                jump = abs(x[S, c] - x[E, c])
                d = np.concatenate([np.diff(x[E - w:E + 1, c]), np.diff(x[S:S + w + 1, c])])
                local = math.sqrt(float(np.mean(d ** 2)))
                worst = max(worst, jump / (local + 2.0 / 32768))
            joins.append((worst, rel, S, E))
            if worst > JOIN_FAIL_RATIO:
                bad.append("%s: loop join ratio %.2f" % (rel, worst))
    for k, v in unity_seen.items():
        if len(v) > 1:
            bad.append("kit duplicate root %d: %s" % (k, v))
    joins.sort(reverse=True)
    print("checked %d files, %.2f MB" % (nfiles, total / 1048576.0))
    print("worst 5 loop joins (jump / local step; fail > %.1f):" % JOIN_FAIL_RATIO)
    for w, rel, S, E in joins[:5]:
        print("  %.2f  %s  loop %d..%d" % (w, rel, S, E))
    if total > MAX_BYTES:
        bad.append("ROM is %.2f MB (> 24 MB)" % (total / 1048576.0))
    if bad:
        print("FAIL:")
        for b in bad:
            print("  " + b)
        return 1
    print("OK: %d looped files, all joins within threshold" % len(joins))
    return 0


def main():
    ap = argparse.ArgumentParser(description="Generate the Stationz sound ROM")
    ap.add_argument("--check", action="store_true", help="verify the generated files")
    a = ap.parse_args()
    if a.check:
        sys.exit(check())
    generate()


if __name__ == "__main__":
    main()
