// st_load.h - Stationz sound-bank loaders: SoundFont 2 files and WAV multisample folders become st::Bank objects,
// and findBanks() lists the banks a player has put on their drives. LOADER THREAD ONLY (allocates, does file I/O).
// SPDX-License-Identifier: MIT
//
// The SoundFont 2 reader is written from the public SF2.01 / 2.04 specification (no third-party code). File access
// uses only fopen/fread/fseek/ftell and opendir/readdir (FindFirstFile on Windows): no stat()/fstat(), whose 32-bit
// ARM ABI broke an earlier plugin. All binary data is parsed byte by byte (little endian), no struct reads.
//
// Layout of a built Bank: every sample's frames are followed by Sample::kGuard zero frames inside Bank::pcm, and
// Sample::data pointers are set only after pcm is complete (so vector growth never leaves them dangling).
#pragma once

#include "st_common.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dirent.h>
#endif

namespace st {

struct BankEntry
{
    std::string name, path;
    bool isFolder = false;
};

namespace ldr {

constexpr size_t kMaxPcmFrames = 134217728;   // 256 MB of 16-bit PCM
constexpr size_t kMaxInstruments = 4096;      // instrument index is 12 bits
constexpr size_t kMaxPresets = 1024;

// ---- small helpers ---------------------------------------------------------------------------------------------
inline std::string lowerOf(std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a'); return s; }
inline bool endsWithCI(const std::string& s, const char* suf)
{
    const size_t n = std::strlen(suf);
    return s.size() >= n && lowerOf(s.substr(s.size() - n)) == suf;
}
inline std::string trimSlash(std::string p) { while (p.size() > 1 && (p.back() == '/' || p.back() == '\\')) p.pop_back(); return p; }
inline std::string baseName(const std::string& p) { const size_t k = p.find_last_of('/'); return k == std::string::npos ? p : p.substr(k + 1); }
inline std::string dirOf(const std::string& p) { const size_t k = p.find_last_of('/'); return k == std::string::npos ? std::string() : p.substr(0, k); }
inline std::string stemOf(const std::string& p)
{
    const std::string b = baseName(p);
    const size_t k = b.find_last_of('.');
    return k == std::string::npos ? b : b.substr(0, k);
}

inline uint32_t le16(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
inline uint32_t le32(const uint8_t* p) { return le16(p) | (le16(p + 2) << 16); }

using FilePtr = std::unique_ptr<std::FILE, int (*)(std::FILE*)>;
inline FilePtr openRead(const std::string& path) { return FilePtr(std::fopen(path.c_str(), "rb"), &std::fclose); }

inline int64_t fileSize(std::FILE* f)
{
    if (std::fseek(f, 0, SEEK_END) != 0) return -1;
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    return n;
}
inline bool readAt(std::FILE* f, int64_t pos, void* buf, size_t n)
{
    if (n == 0) return true;
    if (pos < 0 || pos > 0x7FFFFFFF) return false;
    if (std::fseek(f, (long)pos, SEEK_SET) != 0) return false;
    return std::fread(buf, 1, n, f) == n;
}

struct DirItem
{
    std::string name;
    bool isDir = false;
};

// every entry of a folder (hidden names starting with '.' skipped), sorted case-insensitively; false = cannot open
inline bool listDir(const std::string& dir, std::vector<DirItem>& out)
{
    out.clear();
#if defined(_WIN32)
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "/*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    do
    {
        const std::string n = fd.cFileName;
        if (n.empty() || n[0] == '.') continue;
        DirItem it;
        it.name = n;
        it.isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        out.push_back(std::move(it));
    } while (FindNextFileA(h, &fd) != 0 && out.size() < 100000);
    FindClose(h);
#else
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    while (dirent* e = readdir(d))
    {
        const std::string n = e->d_name;
        if (n.empty() || n[0] == '.') continue;
        DirItem it;
        it.name = n;
        if (e->d_type == DT_DIR) it.isDir = true;
        else if (e->d_type != DT_REG)
        {
            if (DIR* t = opendir((dir + "/" + n).c_str())) { closedir(t); it.isDir = true; }
        }
        out.push_back(std::move(it));
        if (out.size() >= 100000) break;
    }
    closedir(d);
#endif
    std::sort(out.begin(), out.end(), [](const DirItem& a, const DirItem& b) {
        const std::string la = lowerOf(a.name), lb = lowerOf(b.name);
        return la != lb ? la < lb : a.name < b.name;
    });
    return true;
}
inline bool dirExists(const std::string& p) { std::vector<DirItem> t; return listDir(p, t); }

inline bool isWavName(const std::string& n) { return endsWithCI(n, ".wav") || endsWithCI(n, ".wave"); }

// a folder that directly holds .wav files
inline bool dirHasWav(const std::string& dir)
{
    std::vector<DirItem> items;
    if (!listDir(dir, items)) return false;
    for (const DirItem& it : items) if (!it.isDir && isWavName(it.name)) return true;
    return false;
}
// a WAV-instrument folder bank: wavs directly inside, or in a sub-folder
inline bool isWavBankFolder(const std::string& dir)
{
    std::vector<DirItem> items;
    if (!listDir(dir, items)) return false;
    for (const DirItem& it : items)
    {
        if (!it.isDir && isWavName(it.name)) return true;
        if (it.isDir && dirHasWav(dir + "/" + it.name)) return true;
    }
    return false;
}

inline void setPresetName(PresetDef& p, const std::string& n)
{
    std::memset(p.name, 0, sizeof(p.name));
    std::string t = n.substr(0, 16);
    while (!t.empty() && t.back() == ' ') t.pop_back();
    std::memcpy(p.name, t.data(), t.size());
}

inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Appends `frames` of silence-guarded PCM; false when the bank would pass 256 MB.
inline bool appendPcm(Bank& b, std::vector<size_t>& offs, const int16_t* src, size_t frames, std::string& error)
{
    if (b.pcm.size() + frames + Sample::kGuard > kMaxPcmFrames)
    {
        error = "bank is larger than 256 MB of sample data";
        return false;
    }
    offs.push_back(b.pcm.size());
    b.pcm.insert(b.pcm.end(), src, src + frames);
    b.pcm.insert(b.pcm.end(), Sample::kGuard, (int16_t)0);
    return true;
}
inline void finalizeSamples(Bank& b, const std::vector<size_t>& offs)
{
    for (size_t i = 0; i < b.samples.size() && i < offs.size(); ++i) b.samples[i].data = b.pcm.data() + offs[i];
}

// ============================================================ SoundFont 2 =========================================
struct SfGens
{
    bool has[64];
    uint16_t raw[64];
    SfGens() { std::memset(has, 0, sizeof(has)); std::memset(raw, 0, sizeof(raw)); }
    int geti(int g, int def) const { return has[g] ? (int)(int16_t)raw[g] : def; }
    int lo(int g, int def) const { return has[g] ? (int)(raw[g] & 255) : def; }
    int hi(int g, int def) const { return has[g] ? (int)(raw[g] >> 8) : def; }
};

inline void readGens(const std::vector<uint8_t>& gen, size_t from, size_t to, SfGens& z)
{
    for (size_t i = from; i < to; ++i)
    {
        if ((i + 1) * 4 > gen.size()) break;
        const uint32_t oper = le16(&gen[i * 4]);
        if (oper < 64) { z.has[oper] = true; z.raw[oper] = (uint16_t)le16(&gen[i * 4 + 2]); }
    }
}
inline SfGens mergeGens(const SfGens& g, const SfGens& z)
{
    SfGens r = g;
    for (int i = 0; i < 64; ++i) if (z.has[i]) { r.has[i] = true; r.raw[i] = z.raw[i]; }
    return r;
}

struct InstFx
{
    EnvDef env;
    uint8_t filterType = 0, filterFreq = 127, filterQ = 0;
};

inline InstFx fxFromGens(const SfGens& e)
{
    InstFx fx;
    auto secs = [&](int g) { return std::pow(2.0f, (float)clampi(e.geti(g, -12000), -12000, 8000) / 1200.0f); };
    const int sus = clampi(e.geti(37, 0), 0, 1440);
    const int lvl = (int)(100.0f * std::pow(10.0f, -(float)sus / 200.0f) + 0.5f);
    const int rates[6] = { envRateForSeconds(secs(34)), 0, envRateForSeconds(secs(36)), 0, envRateForSeconds(secs(38)), 0 };
    const int levels[6] = { 100, 100, lvl, lvl, 0, 0 };
    for (int i = 0; i < 6; ++i) { fx.env.rate[i] = (uint8_t)rates[i]; fx.env.level[i] = (int8_t)levels[i]; }
    const int fc = e.geti(8, 13500);
    if (fc < 13500)
    {
        float hz = 8.176f * std::pow(2.0f, (float)fc / 1200.0f);
        hz = std::min(20000.0f, std::max(20.0f, hz));
        fx.filterType = (uint8_t)kFilterLp4;
        fx.filterFreq = (uint8_t)clampi((int)(255.0f * std::log(hz / 20.0f) / std::log(1000.0f) + 0.5f), 0, 255);
        fx.filterQ = (uint8_t)clampi((int)((float)clampi(e.geti(9, 0), 0, 960) / 960.0f * 127.0f + 0.5f), 0, 127);
    }
    else fx.filterType = (uint8_t)kFilterOff;
    return fx;
}

inline std::unique_ptr<Bank> loadSf2(const std::string& path, int slot, std::string& error)
{
    FilePtr fh = openRead(path);
    std::FILE* f = fh.get();
    if (!f) { error = "cannot open " + path; return nullptr; }
    const int64_t fsz = fileSize(f);
    uint8_t hdr[12];
    if (fsz < 12 || !readAt(f, 0, hdr, 12) || std::memcmp(hdr, "RIFF", 4) != 0 || std::memcmp(hdr + 8, "sfbk", 4) != 0)
    {
        error = "not a SoundFont 2 file";
        return nullptr;
    }

    std::string inam;
    int64_t smplPos = -1, smplBytes = 0;
    std::vector<uint8_t> phdr, pbag, pgen, inst, ibag, igen, shdr;
    int64_t pos = 12;
    while (pos + 8 <= fsz)
    {
        uint8_t ch[8];
        if (!readAt(f, pos, ch, 8)) break;
        const int64_t sz = le32(ch + 4), dpos = pos + 8;
        if (std::memcmp(ch, "LIST", 4) == 0 && sz >= 4)
        {
            uint8_t ty[4];
            if (!readAt(f, dpos, ty, 4)) break;
            int64_t p2 = dpos + 4;
            const int64_t e2 = std::min(dpos + sz, fsz);
            while (p2 + 8 <= e2)
            {
                uint8_t c2[8];
                if (!readAt(f, p2, c2, 8)) break;
                const int64_t s2 = le32(c2 + 4), d2 = p2 + 8;
                auto grab = [&](std::vector<uint8_t>& v) {
                    if (s2 > 64 * 1024 * 1024 || d2 + s2 > fsz) return;
                    v.resize((size_t)s2);
                    if (!readAt(f, d2, v.data(), v.size())) v.clear();
                };
                if (std::memcmp(ty, "INFO", 4) == 0 && std::memcmp(c2, "INAM", 4) == 0)
                {
                    std::vector<uint8_t> t;
                    if (s2 <= 4096) { grab(t); for (uint8_t c : t) { if (!c) break; inam.push_back((char)c); } }
                }
                else if (std::memcmp(ty, "sdta", 4) == 0 && std::memcmp(c2, "smpl", 4) == 0)
                {
                    smplPos = d2;
                    smplBytes = std::min(s2, fsz - d2);
                }
                else if (std::memcmp(ty, "pdta", 4) == 0)
                {
                    if (std::memcmp(c2, "phdr", 4) == 0) grab(phdr);
                    else if (std::memcmp(c2, "pbag", 4) == 0) grab(pbag);
                    else if (std::memcmp(c2, "pgen", 4) == 0) grab(pgen);
                    else if (std::memcmp(c2, "inst", 4) == 0) grab(inst);
                    else if (std::memcmp(c2, "ibag", 4) == 0) grab(ibag);
                    else if (std::memcmp(c2, "igen", 4) == 0) grab(igen);
                    else if (std::memcmp(c2, "shdr", 4) == 0) grab(shdr);
                }
                p2 = d2 + s2 + (s2 & 1);
            }
        }
        pos = dpos + sz + (sz & 1);
    }

    const size_t nph = phdr.size() / 38, npbag = pbag.size() / 4, nin = inst.size() / 22, nibag = ibag.size() / 4,
                 nsh = shdr.size() / 46;
    if (smplPos < 0 || nph < 1 || npbag < 1 || nin < 1 || nibag < 1 || nsh < 1)
    {
        error = "SoundFont is incomplete (missing sample data or hit lists)";
        return nullptr;
    }
    const size_t nPresets = nph - 1, nInst = std::min(nin - 1, kMaxInstruments), nSamp = nsh - 1;
    const int64_t smplFrames = smplBytes / 2;

    auto bank = std::make_unique<Bank>();
    bank->path = path;
    bank->name = inam.empty() ? baseName(path) : inam;

    // ---- samples are created on demand, once per (shdr entry, address offsets) -----------------------------------
    struct Src { int64_t start; size_t frames; };
    std::vector<Src> srcs;
    std::map<std::tuple<int, int, int, int, int>, int> sampleMap;
    auto getSample = [&](int sid, int so, int eo, int lso, int leo) -> int {
        const auto key = std::make_tuple(sid, so, eo, lso, leo);
        const auto found = sampleMap.find(key);
        if (found != sampleMap.end()) return found->second;
        const uint8_t* h = &shdr[(size_t)sid * 46];
        const int64_t s0 = std::max<int64_t>(0, (int64_t)le32(h + 20) + so);
        const int64_t s1 = std::min<int64_t>(smplFrames, (int64_t)le32(h + 24) + eo);
        int idx = -1;
        if (s1 - s0 >= 1)
        {
            Sample sm;
            sm.frames = (uint32_t)(s1 - s0);
            const uint32_t r = le32(h + 36);
            sm.rate = (r >= 1000 && r <= 400000) ? (float)r : 44100.0f;
            const int64_t l0 = (int64_t)le32(h + 28) + lso - s0, l1 = (int64_t)le32(h + 32) + leo - s0;
            if (l0 >= 0 && l1 > l0 + 1 && l1 <= (int64_t)sm.frames)
            {
                sm.loop = true;
                sm.loopStart = (uint32_t)l0;
                sm.loopEnd = (uint32_t)l1;
            }
            idx = (int)bank->samples.size();
            bank->samples.push_back(sm);
            srcs.push_back({ s0, (size_t)sm.frames });
        }
        sampleMap[key] = idx;
        return idx;
    };

    // ---- instruments ----------------------------------------------------------------------------------------------
    std::vector<InstFx> instFx(nInst);
    for (size_t i = 0; i < nInst; ++i)
    {
        Instrument ins;
        {
            std::string nm;
            for (int k = 0; k < 20 && inst[i * 22 + (size_t)k]; ++k) nm.push_back((char)inst[i * 22 + (size_t)k]);
            while (!nm.empty() && nm.back() == ' ') nm.pop_back();
            ins.name = nm;
        }
        const size_t b0 = le16(&inst[i * 22 + 20]);
        const size_t b1 = std::min<size_t>(le16(&inst[(i + 1) * 22 + 20]), nibag - 1);
        SfGens global;
        bool fxDone = false;
        for (size_t b = b0; b < b1; ++b)
        {
            SfGens z;
            readGens(igen, le16(&ibag[b * 4]), le16(&ibag[(b + 1) * 4]), z);
            if (!z.has[53])
            {
                if (b == b0) global = z;
                continue;
            }
            const SfGens e = mergeGens(global, z);
            if (!fxDone) { instFx[i] = fxFromGens(e); fxDone = true; }
            const size_t sid = e.raw[53];
            if (sid >= nSamp) continue;
            const uint8_t* h = &shdr[sid * 46];
            const uint32_t type = le16(h + 44);
            if (type & 0x8000u) continue;   // ROM sample: nothing to play
            const int so = e.geti(0, 0) + e.geti(4, 0) * 32768, eo = e.geti(1, 0) + e.geti(12, 0) * 32768,
                      lso = e.geti(2, 0) + e.geti(45, 0) * 32768, leo = e.geti(3, 0) + e.geti(50, 0) * 32768;
            const int si = getSample((int)sid, so, eo, lso, leo);
            if (si < 0) continue;
            Zone zn;
            zn.keyLo = (uint8_t)e.lo(43, 0); zn.keyHi = (uint8_t)e.hi(43, 127);
            zn.velLo = (uint8_t)e.lo(44, 0); zn.velHi = (uint8_t)e.hi(44, 127);
            zn.sample = si;
            int root = e.has[58] ? e.geti(58, -1) : -1;
            if (root < 0 || root > 127) root = h[40] <= 127 ? (int)h[40] : 60;
            const int cents = e.geti(51, 0) * 100 + e.geti(52, 0) + (int)(int8_t)h[41];
            zn.rootKey = (float)root - (float)cents / 100.0f;
            zn.gainDb = std::max(-60.0f, -(float)clampi(e.geti(48, 0), 0, 1440) / 10.0f);
            const float side = type == 4 ? -1.0f : (type == 2 ? 1.0f : 0.0f);
            zn.pan = std::max(-1.0f, std::min(1.0f, side + (float)clampi(e.geti(17, 0), -500, 500) / 500.0f));
            const int mode = e.geti(54, 0) & 3;
            zn.loopMode = (int8_t)((mode == 1 || mode == 3) && bank->samples[(size_t)si].loop ? 1 : 0);
            ins.zones.push_back(zn);
        }
        bank->instruments.push_back(std::move(ins));
    }

    // ---- sample data ---------------------------------------------------------------------------------------------
    size_t total = 0;
    for (const Src& s : srcs) total += s.frames + Sample::kGuard;
    if (total > kMaxPcmFrames)
    {
        error = "bank is larger than 256 MB of sample data";
        return nullptr;
    }
    bank->pcm.assign(total, (int16_t)0);
    std::vector<size_t> offs;
    {
        size_t at = 0;
        std::vector<uint8_t> tmp;
        for (size_t i = 0; i < srcs.size(); ++i)
        {
            tmp.resize(srcs[i].frames * 2);
            if (!readAt(f, smplPos + srcs[i].start * 2, tmp.data(), tmp.size()))
            {
                error = "SoundFont sample data is truncated";
                return nullptr;
            }
            for (size_t k = 0; k < srcs[i].frames; ++k) bank->pcm[at + k] = (int16_t)le16(&tmp[k * 2]);
            offs.push_back(at);
            at += srcs[i].frames + Sample::kGuard;
        }
    }
    finalizeSamples(*bank, offs);

    // ---- presets (sorted by bank, then program number) -------------------------------------------------------------
    std::vector<size_t> order(nPresets);
    for (size_t i = 0; i < nPresets; ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const uint32_t ba = le16(&phdr[a * 38 + 22]), bb = le16(&phdr[b * 38 + 22]);
        return ba != bb ? ba < bb : le16(&phdr[a * 38 + 20]) < le16(&phdr[b * 38 + 20]);
    });
    for (size_t oi = 0; oi < order.size() && bank->presets.size() < kMaxPresets; ++oi)
    {
        const size_t i = order[oi];
        PresetDef pd;
        {
            std::string nm;
            for (int k = 0; k < 20 && phdr[i * 38 + (size_t)k]; ++k) nm.push_back((char)phdr[i * 38 + (size_t)k]);
            setPresetName(pd, nm);
        }
        for (LayerDef& l : pd.layer) l.instrument = -1;
        const size_t b0 = le16(&phdr[i * 38 + 24]);
        const size_t b1 = std::min<size_t>(le16(&phdr[(i + 1) * 38 + 24]), npbag - 1);
        SfGens global;
        int nl = 0;
        for (size_t b = b0; b < b1 && nl < kNumLayers; ++b)
        {
            SfGens z;
            readGens(pgen, le16(&pbag[b * 4]), le16(&pbag[(b + 1) * 4]), z);
            if (!z.has[41])
            {
                if (b == b0) global = z;
                continue;
            }
            const SfGens e = mergeGens(global, z);
            const size_t ii = e.raw[41];
            if (ii >= nInst) continue;
            LayerDef& l = pd.layer[nl++];
            l.instrument = makeInstrument(slot, (int)ii);
            l.keyLo = (uint8_t)e.lo(43, 0); l.keyHi = (uint8_t)e.hi(43, 127);
            l.velLo = (uint8_t)e.lo(44, 0); l.velHi = (uint8_t)e.hi(44, 127);
            const InstFx& fx = instFx[ii];
            l.env[0] = fx.env;
            l.filterType = fx.filterType;
            if (fx.filterType != kFilterOff) { l.filterFreq = fx.filterFreq; l.filterQ = fx.filterQ; }
        }
        if (nl > 0) bank->presets.push_back(pd);
    }
    return bank;
}

// ============================================================ WAV folders =========================================
struct WavData
{
    std::vector<int16_t> ch[2];
    int channels = 1;                 // 1 or 2 (extra channels dropped)
    uint32_t rate = 44100;
    bool hasUnity = false;
    int unity = 60;
    float frac = 0.0f;                // semitones above unity
    bool hasLoop = false;
    uint32_t loopStart = 0, loopEnd = 0;   // frames, end exclusive
    size_t frames() const { return ch[0].size(); }
};

inline bool readWav(const std::string& path, WavData& w, size_t maxFrames, std::string& err)
{
    FilePtr fh = openRead(path);
    std::FILE* f = fh.get();
    if (!f) { err = "cannot open " + path; return false; }
    const int64_t fsz = fileSize(f);
    uint8_t h[12];
    if (fsz < 12 || !readAt(f, 0, h, 12) || (std::memcmp(h, "RIFF", 4) != 0 && std::memcmp(h, "RF64", 4) != 0) ||
        std::memcmp(h + 8, "WAVE", 4) != 0)
    {
        err = "not a WAV file: " + path;
        return false;
    }
    uint32_t format = 0, channels = 0, rate = 0, bits = 0;
    int64_t dataPos = -1, dataLen = 0;
    int64_t pos = 12;
    bool smplSeen = false;
    uint8_t sm[60];
    std::memset(sm, 0, sizeof(sm));
    size_t smLen = 0;
    while (pos + 8 <= fsz)
    {
        uint8_t ch[8];
        if (!readAt(f, pos, ch, 8)) break;
        const int64_t sz = le32(ch + 4), dp = pos + 8;
        if (std::memcmp(ch, "fmt ", 4) == 0 && sz >= 16)
        {
            uint8_t fm[40] = { 0 };
            const size_t want = (size_t)std::min<int64_t>(sz, 40);
            if (!readAt(f, dp, fm, want)) break;
            format = le16(fm); channels = le16(fm + 2); rate = le32(fm + 4); bits = le16(fm + 14);
            if (format == 0xFFFE && sz >= 26) format = le16(fm + 24);
        }
        else if (std::memcmp(ch, "data", 4) == 0 && dataPos < 0)
        {
            dataPos = dp;
            dataLen = (sz == 0xFFFFFFFFLL || dp + sz > fsz) ? fsz - dp : sz;
        }
        else if (std::memcmp(ch, "smpl", 4) == 0 && sz >= 36)
        {
            smLen = (size_t)std::min<int64_t>(sz, 60);
            if (readAt(f, dp, sm, smLen)) smplSeen = true;
        }
        pos = dp + sz + (sz & 1);
    }
    const bool isFloat = format == 3 && bits == 32;
    if (dataPos < 0 || channels < 1 || channels > 16 || rate < 1000 || rate > 400000 ||
        !(isFloat || (format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32))))
    {
        err = "unsupported WAV format: " + path;
        return false;
    }
    const size_t bytes = bits / 8, block = bytes * channels;
    const size_t frames = (size_t)dataLen / block;
    if (frames < 1) { err = "empty WAV: " + path; return false; }
    if (frames > maxFrames) { err = "bank is larger than 256 MB of sample data"; return false; }
    w.channels = channels >= 2 ? 2 : 1;
    w.rate = rate;
    for (int c = 0; c < w.channels; ++c) w.ch[c].reserve(frames);
    std::vector<uint8_t> buf(block * 4096);
    auto conv = [&](const uint8_t* p) -> int16_t {
        if (isFloat)
        {
            uint32_t u = le32(p);
            float v;
            std::memcpy(&v, &u, 4);
            if (!(v == v)) return 0;
            v = std::floor(v * 32768.0f + 0.5f);
            return (int16_t)(v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v));
        }
        if (bits == 8) return (int16_t)(((int)p[0] - 128) * 256);
        if (bits == 16) return (int16_t)le16(p);
        if (bits == 24)
        {
            const int32_t v = (int32_t)(((uint32_t)p[0] << 8) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 24)) >> 8;
            return (int16_t)std::min(32767, (v + 128) >> 8);
        }
        const int64_t v = (int64_t)(int32_t)le32(p);
        return (int16_t)std::min<int64_t>(32767, (v + 32768) >> 16);
    };
    size_t done = 0;
    if (std::fseek(f, (long)dataPos, SEEK_SET) != 0) { err = "cannot read " + path; return false; }
    while (done < frames)
    {
        const size_t want = std::min<size_t>(4096, frames - done);
        const size_t got = std::fread(buf.data(), block, want, f);
        if (got == 0) break;
        for (size_t i = 0; i < got; ++i)
        {
            const uint8_t* p = buf.data() + i * block;
            w.ch[0].push_back(conv(p));
            if (w.channels == 2) w.ch[1].push_back(conv(p + bytes));
        }
        done += got;
    }
    if (w.ch[0].empty()) { err = "empty WAV: " + path; return false; }
    if (smplSeen)
    {
        const int u = (int)le32(sm + 12);
        if (u >= 1 && u <= 127)
        {
            w.hasUnity = true;
            w.unity = u;
            w.frac = (float)((double)le32(sm + 16) / 4294967296.0);
        }
        if (le32(sm + 28) >= 1 && smLen >= 52)
        {
            const uint32_t ls = le32(sm + 44), le = le32(sm + 48) + 1;
            if (le > ls + 1 && le <= w.ch[0].size()) { w.hasLoop = true; w.loopStart = ls; w.loopEnd = le; }
        }
    }
    return true;
}

// ---- reading root key and velocity from a file name ------------------------------------------------------------
struct NameTok { std::string s; char sep; };
inline std::vector<NameTok> tokenize(const std::string& stem)
{
    std::vector<NameTok> out;
    std::string cur;
    char sep = 0, prev = 0;
    for (char c : stem)
    {
        if (c == ' ' || c == '_' || c == '-' || c == '.' || c == '(' || c == ')' || c == '[' || c == ']')
        {
            if (!cur.empty()) { out.push_back({ cur, sep }); cur.clear(); }
            prev = c;
        }
        else
        {
            if (cur.empty()) sep = prev;
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back({ cur, sep });
    return out;
}
// "C3" = 60 (sampler / MPC convention); -1 when the token is not a note name
inline int noteToken(const std::string& s)
{
    if (s.size() < 2) return -1;
    const char c = s[0];
    int semi;
    switch (c)
    {
        case 'C': case 'c': semi = 0; break;
        case 'D': case 'd': semi = 2; break;
        case 'E': case 'e': semi = 4; break;
        case 'F': case 'f': semi = 5; break;
        case 'G': case 'g': semi = 7; break;
        case 'A': case 'a': semi = 9; break;
        case 'B': case 'b': semi = 11; break;
        default: return -1;
    }
    size_t i = 1;
    if (s[i] == '#') { ++semi; ++i; }
    else if (s[i] == 'b' && s.size() > 2) { --semi; ++i; }
    if (i >= s.size() || s.size() - i > 2) return -1;
    int oct = 0;
    for (size_t k = i; k < s.size(); ++k)
    {
        if (s[k] < '0' || s[k] > '9') return -1;
        oct = oct * 10 + (s[k] - '0');
    }
    const int m = (oct + 2) * 12 + semi;
    return (m >= 0 && m <= 127) ? m : -1;
}
inline int rootFromName(const std::string& stem)
{
    const std::vector<NameTok> t = tokenize(stem);
    for (size_t i = t.size(); i-- > 0;)
    {
        const int n = noteToken(t[i].s);
        if (n >= 0) return n;
        const std::string& s = t[i].s;
        if (s.size() <= 3 && t[i].sep != 0 && s.find_first_not_of("0123456789") == std::string::npos)
        {
            const int v = std::atoi(s.c_str());
            if (v >= 0 && v <= 127) return v;
        }
    }
    return 60;
}
// 0 = no marker; v1.. = that number; pp p mp mf f ff = 1..6
inline int velocityRank(const std::string& stem)
{
    const std::vector<NameTok> t = tokenize(stem);
    for (size_t i = t.size(); i-- > 0;)
    {
        const std::string s = lowerOf(t[i].s);
        if (s == "pp") return 1;
        if (s == "p") return 2;
        if (s == "mp") return 3;
        if (s == "mf") return 4;
        if (s == "f") return 5;
        if (s == "ff") return 6;
        if (s.size() >= 2 && s[0] == 'v' && s.find_first_not_of("0123456789", 1) == std::string::npos)
            return std::atoi(s.c_str() + 1);
    }
    return 0;
}

// One folder of wavs -> one Instrument + one PresetDef appended to the bank.
inline bool addWavInstrument(Bank& b, std::vector<size_t>& offs, const std::string& dir, const std::string& name,
                             std::string& error)
{
    std::vector<DirItem> items;
    if (!listDir(dir, items)) { error = "cannot open folder " + dir; return false; }
    struct Item { float root; int vel; int sL, sR; std::string file; };
    std::vector<Item> files;
    for (const DirItem& it : items)
    {
        if (it.isDir || !isWavName(it.name)) continue;
        const std::string full = dir + "/" + it.name;
        WavData w;
        const size_t room = kMaxPcmFrames > b.pcm.size() + Sample::kGuard ? kMaxPcmFrames - b.pcm.size() - Sample::kGuard : 0;
        if (!readWav(full, w, room, error)) return false;
        Item item;
        const std::string stem = stemOf(it.name);
        item.root = w.hasUnity ? (float)w.unity + w.frac : (float)rootFromName(stem);
        item.vel = velocityRank(stem);
        item.file = it.name;
        item.sL = item.sR = -1;
        for (int c = 0; c < w.channels; ++c)
        {
            Sample s;
            s.frames = (uint32_t)w.frames();
            s.rate = (float)w.rate;
            if (w.hasLoop) { s.loop = true; s.loopStart = w.loopStart; s.loopEnd = w.loopEnd; }
            if (!appendPcm(b, offs, w.ch[c].data(), w.frames(), error)) return false;
            (c == 0 ? item.sL : item.sR) = (int)b.samples.size();
            b.samples.push_back(s);
        }
        files.push_back(std::move(item));
    }
    std::stable_sort(files.begin(), files.end(), [](const Item& a, const Item& c) {
        if (a.root != c.root) return a.root < c.root;
        return a.vel != c.vel ? a.vel < c.vel : a.file < c.file;
    });
    // groups of one root
    std::vector<std::pair<size_t, size_t>> groups;   // [first, last+1)
    for (size_t i = 0; i < files.size();)
    {
        size_t j = i + 1;
        while (j < files.size() && files[j].root == files[i].root) ++j;
        groups.push_back({ i, j });
        i = j;
    }
    Instrument ins;
    ins.name = name;
    int lo = 0;
    for (size_t g = 0; g < groups.size(); ++g)
    {
        int hi = 127;
        if (g + 1 < groups.size())
            hi = clampi((int)std::floor((files[groups[g].first].root + files[groups[g + 1].first].root) * 0.5f), lo, 127);
        const size_t n = groups[g].second - groups[g].first;
        for (size_t k = 0; k < n; ++k)
        {
            const Item& it = files[groups[g].first + k];
            Zone z;
            z.keyLo = (uint8_t)lo; z.keyHi = (uint8_t)hi;
            z.velLo = (uint8_t)(k * 128 / n); z.velHi = (uint8_t)((k + 1) * 128 / n - 1);
            z.rootKey = it.root;
            z.sample = it.sL;
            z.pan = it.sR >= 0 ? -1.0f : 0.0f;
            ins.zones.push_back(z);
            if (it.sR >= 0) { z.sample = it.sR; z.pan = 1.0f; ins.zones.push_back(z); }
        }
        lo = clampi(hi + 1, 0, 127);
    }
    const int instIndex = (int)b.instruments.size();
    b.instruments.push_back(std::move(ins));
    if (b.presets.size() < kMaxPresets)
    {
        PresetDef pd;
        setPresetName(pd, name);
        for (LayerDef& l : pd.layer) l.instrument = -1;
        LayerDef& l = pd.layer[0];
        l.instrument = instIndex;   // slot patched by the caller
        EnvDef e;
        const int rates[6] = { 0, 0, 0, 0, envRateForSeconds(0.3f), 0 };
        const int levels[6] = { 100, 100, 100, 100, 0, 0 };
        for (int i = 0; i < 6; ++i) { e.rate[i] = (uint8_t)rates[i]; e.level[i] = (int8_t)levels[i]; }
        l.env[0] = e;
        l.filterType = (uint8_t)kFilterOff;
        b.presets.push_back(pd);
    }
    return true;
}

inline std::unique_ptr<Bank> loadWavFolder(const std::string& path, int slot, std::string& error)
{
    std::vector<DirItem> items;
    if (!listDir(path, items)) { error = "cannot open folder " + path; return nullptr; }
    std::vector<std::string> subs;
    bool rootWavs = false;
    for (const DirItem& it : items)
    {
        if (!it.isDir && isWavName(it.name)) rootWavs = true;
        else if (it.isDir && dirHasWav(path + "/" + it.name)) subs.push_back(it.name);
    }
    if (!rootWavs && subs.empty()) { error = "no .wav files in " + path; return nullptr; }
    auto bank = std::make_unique<Bank>();
    bank->path = path;
    bank->name = baseName(path);
    std::vector<size_t> offs;
    if (rootWavs && !addWavInstrument(*bank, offs, path, baseName(path), error)) return nullptr;
    for (const std::string& s : subs)
    {
        if (bank->instruments.size() >= kMaxInstruments) break;
        if (!addWavInstrument(*bank, offs, path + "/" + s, s, error)) return nullptr;
    }
    for (PresetDef& p : bank->presets)
        if (p.layer[0].instrument >= 0) p.layer[0].instrument = makeInstrument(slot, p.layer[0].instrument);
    finalizeSamples(*bank, offs);
    return bank;
}

} // namespace ldr

// ============================================================ public API ==========================================
// Loader thread only. A .sf2 file -> SoundFont 2 bank; a folder -> WAV multisample bank. Returns null and sets
// `error` on failure (including banks over 256 MB of sample data).
inline std::unique_ptr<Bank> loadBank(const std::string& pathIn, int slot, std::string& error)
{
    error.clear();
    const std::string path = ldr::trimSlash(pathIn);
    if (slot < 0 || slot >= kNumSlots) { error = "bad ROM slot"; return nullptr; }
    if (ldr::endsWithCI(path, ".sf2") && !ldr::dirExists(path)) return ldr::loadSf2(path, slot, error);
    if (ldr::dirExists(path)) return ldr::loadWavFolder(path, slot, error);
    error = "cannot open " + path;
    return nullptr;
}

inline std::string builtinRomPath(const std::string& pluginFolder) { return pluginFolder + "/Content/ROM"; }

// SoundFonts and WAV-instrument folders in "Stationz ROMs" on every drive and in <plugin>/Content/User.
inline std::vector<BankEntry> findBanks(const std::string& pluginFolder)
{
    std::vector<std::string> roots;
    const std::string drive = ldr::dirOf(ldr::dirOf(ldr::trimSlash(pluginFolder)));
    if (!drive.empty()) roots.push_back(drive + "/Stationz ROMs");
    for (const char* top : { "/media", "/mnt" })
    {
        std::vector<ldr::DirItem> ds;
        if (ldr::listDir(top, ds))
            for (const ldr::DirItem& d : ds) if (d.isDir) roots.push_back(std::string(top) + "/" + d.name + "/Stationz ROMs");
    }
    roots.push_back(pluginFolder + "/Content/User");
    roots.push_back(pluginFolder + "/Content/Banks");                    // the GreasyCratez standard place
    roots.push_back(pluginFolder + "/Banks");
    std::vector<BankEntry> out;
    for (const std::string& r : roots)
    {
        std::vector<ldr::DirItem> items;
        if (!ldr::listDir(r, items)) continue;
        for (const ldr::DirItem& it : items)
        {
            BankEntry e;
            e.path = r + "/" + it.name;
            if (!it.isDir && ldr::endsWithCI(it.name, ".sf2")) { e.name = ldr::stemOf(it.name); e.isFolder = false; }
            else if (it.isDir && ldr::isWavBankFolder(e.path)) { e.name = it.name; e.isFolder = true; }
            else continue;
            out.push_back(std::move(e));
        }
    }
    std::sort(out.begin(), out.end(), [](const BankEntry& a, const BankEntry& b) {
        const std::string la = ldr::lowerOf(a.name), lb = ldr::lowerOf(b.name);
        if (la != lb) return la < lb;
        return a.path < b.path;
    });
    out.erase(std::unique(out.begin(), out.end(), [](const BankEntry& a, const BankEntry& b) { return a.path == b.path; }),
              out.end());
    return out;
}

} // namespace st
