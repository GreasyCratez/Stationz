// load_test.cpp - generates a tiny SoundFont 2 and WAV folder banks under build/load_test/, loads them with
// st::loadBank and checks the result. Run from plugins/Stationz. Exit code != 0 on any FAIL.
// SPDX-License-Identifier: MIT
#include "st_load.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static int g_fail = 0;
static void check(bool ok, const std::string& what)
{
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_fail;
}
static bool approx(float a, float b, float tol = 0.01f) { return std::fabs(a - b) <= tol; }

// ---- little-endian byte builder ---------------------------------------------------------------------------------
struct Buf
{
    std::vector<uint8_t> d;
    void u8(uint32_t v) { d.push_back((uint8_t)v); }
    void u16(uint32_t v) { u8(v); u8(v >> 8); }
    void u32(uint32_t v) { u16(v); u16(v >> 16); }
    void str(const char* s, size_t n) { for (size_t i = 0; i < n; ++i) u8(i < std::strlen(s) ? (uint8_t)s[i] : 0); }
    void add(const Buf& o) { d.insert(d.end(), o.d.begin(), o.d.end()); }
};
static Buf chunk(const char* id, const Buf& payload)
{
    Buf b;
    b.str(id, 4);
    b.u32((uint32_t)payload.d.size());
    b.add(payload);
    if (payload.d.size() & 1) b.u8(0);
    return b;
}
static Buf list(const char* type, const Buf& content)
{
    Buf p;
    p.str(type, 4);
    p.add(content);
    return chunk("LIST", p);
}
static void saveFile(const std::string& path, const Buf& b)
{
    std::ofstream o(path, std::ios::binary);
    o.write((const char*)b.d.data(), (std::streamsize)b.d.size());
}

// ---- SoundFont --------------------------------------------------------------------------------------------------
static void gen(Buf& g, int oper, int amount) { g.u16((uint32_t)oper); g.u16((uint32_t)amount & 0xFFFF); }
static void shdrRec(Buf& s, const char* name, uint32_t st, uint32_t en, uint32_t ls, uint32_t le, uint32_t rate, int pitch,
                    int corr, int link, int type)
{
    s.str(name, 20); s.u32(st); s.u32(en); s.u32(ls); s.u32(le); s.u32(rate);
    s.u8((uint32_t)pitch); s.u8((uint32_t)corr); s.u16((uint32_t)link); s.u16((uint32_t)type);
}

static void writeSf2(const std::string& path)
{
    Buf info;
    { Buf v; v.u16(2); v.u16(1); info.add(chunk("ifil", v)); }
    { Buf v; v.str("GENERIC", 8); info.add(chunk("isng", v)); }
    { Buf v; v.str("TestFont", 9); info.add(chunk("INAM", v)); }

    Buf smpl;
    for (int i = 0; i < 200; ++i) smpl.u16((uint32_t)(int16_t)(i * 10));
    for (int i = 0; i < 46; ++i) smpl.u16(0);
    for (int i = 0; i < 200; ++i) smpl.u16((uint32_t)(int16_t)(-i * 10));
    for (int i = 0; i < 46; ++i) smpl.u16(0);
    for (int i = 0; i < 300; ++i) smpl.u16((uint32_t)(1000 + i));
    for (int i = 0; i < 46; ++i) smpl.u16(0);
    Buf sdta; sdta.add(chunk("smpl", smpl));

    Buf phdr;   // Grand (bank 0 prog 1) listed before Lead (bank 0 prog 0): presets must come out sorted
    { phdr.str("Grand", 20); phdr.u16(1); phdr.u16(0); phdr.u16(0); phdr.u32(0); phdr.u32(0); phdr.u32(0); }
    { phdr.str("Lead", 20); phdr.u16(0); phdr.u16(0); phdr.u16(2); phdr.u32(0); phdr.u32(0); phdr.u32(0); }
    { phdr.str("EOP", 20); phdr.u16(0); phdr.u16(0); phdr.u16(3); phdr.u32(0); phdr.u32(0); phdr.u32(0); }
    Buf pbag;
    for (int g : { 0, 2, 5, 6 }) { pbag.u16((uint32_t)g); pbag.u16(0); }
    Buf pgen;
    gen(pgen, 43, 0 | (127 << 8)); gen(pgen, 41, 0);
    gen(pgen, 43, 60 | (72 << 8)); gen(pgen, 44, 64 | (127 << 8)); gen(pgen, 41, 1);
    gen(pgen, 41, 1);
    gen(pgen, 0, 0);

    Buf inst;
    inst.str("Stereo Pad", 20); inst.u16(0);
    inst.str("Mono Lead", 20); inst.u16(2);
    inst.str("EOI", 20); inst.u16(4);
    Buf ibag;
    for (int g : { 0, 3, 6, 13, 15 }) { ibag.u16((uint32_t)g); ibag.u16(0); }
    Buf igen;
    gen(igen, 17, -500); gen(igen, 58, 60); gen(igen, 53, 0);                   // bag 0: left sample
    gen(igen, 17, 500); gen(igen, 58, 60); gen(igen, 53, 1);                    // bag 1: right sample
    gen(igen, 54, 1); gen(igen, 48, 100); gen(igen, 34, 0); gen(igen, 37, 200); // bag 2: global zone
    gen(igen, 38, 1200); gen(igen, 8, 6900); gen(igen, 9, 96);
    gen(igen, 43, 36 | (96 << 8)); gen(igen, 53, 2);                            // bag 3: the mono sample
    gen(igen, 0, 0);

    Buf shdr;
    shdrRec(shdr, "Pad L", 0, 200, 0, 0, 44100, 48, 0, 1, 4);
    shdrRec(shdr, "Pad R", 246, 446, 0, 0, 44100, 48, 0, 0, 2);
    shdrRec(shdr, "Lead", 492, 792, 542, 742, 22050, 69, -20, 0, 1);
    shdrRec(shdr, "EOS", 0, 0, 0, 0, 0, 0, 0, 0, 0);

    Buf pdta;
    pdta.add(chunk("phdr", phdr)); pdta.add(chunk("pbag", pbag)); pdta.add(chunk("pmod", Buf()));
    pdta.add(chunk("pgen", pgen)); pdta.add(chunk("inst", inst)); pdta.add(chunk("ibag", ibag));
    pdta.add(chunk("imod", Buf())); pdta.add(chunk("igen", igen)); pdta.add(chunk("shdr", shdr));

    Buf body;
    body.str("sfbk", 4);
    body.add(list("INFO", info)); body.add(list("sdta", sdta)); body.add(list("pdta", pdta));
    Buf file;
    file.add(chunk("RIFF", body));
    saveFile(path, file);
}

// ---- WAV --------------------------------------------------------------------------------------------------------
// interleaved integer samples; bits 16 or 24; smplUnity > 0 adds a smpl chunk with one loop (end inclusive)
static void writeWav(const std::string& path, int channels, int bits, uint32_t rate, const std::vector<int32_t>& data,
                     int smplUnity = 0, uint32_t loopStart = 0, uint32_t loopEndInclusive = 0)
{
    Buf fmt;
    fmt.u16(1); fmt.u16((uint32_t)channels); fmt.u32(rate); fmt.u32(rate * (uint32_t)channels * (uint32_t)bits / 8);
    fmt.u16((uint32_t)(channels * bits / 8)); fmt.u16((uint32_t)bits);
    Buf pcm;
    for (int32_t v : data)
    {
        if (bits == 16) pcm.u16((uint32_t)v);
        else { pcm.u8((uint32_t)v); pcm.u8((uint32_t)v >> 8); pcm.u8((uint32_t)v >> 16); }
    }
    Buf body;
    body.str("WAVE", 4);
    body.add(chunk("fmt ", fmt));
    if (smplUnity > 0)
    {
        Buf s;
        s.u32(0); s.u32(0); s.u32(22675); s.u32((uint32_t)smplUnity); s.u32(0); s.u32(0); s.u32(0); s.u32(1); s.u32(0);
        s.u32(0); s.u32(0); s.u32(loopStart); s.u32(loopEndInclusive); s.u32(0); s.u32(0);
        body.add(chunk("smpl", s));
    }
    body.add(chunk("data", pcm));
    Buf file;
    file.add(chunk("RIFF", body));
    saveFile(path, file);
}

int main()
{
    const std::string base = "build/load_test";
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base);

    // ================= SoundFont =================
    writeSf2(base + "/test.sf2");
    std::string err;
    std::unique_ptr<st::Bank> sf = st::loadBank(base + "/test.sf2", 1, err);
    check(sf != nullptr, "sf2 loads " + err);
    if (sf)
    {
        check(sf->name == "TestFont", "sf2 bank name from INAM");
        check(sf->instruments.size() == 2, "sf2 instrument count");
        check(sf->samples.size() == 3, "sf2 sample count");
        check(sf->presets.size() == 2, "sf2 preset count");
        check(std::string(sf->presets[0].name) == "Lead" && std::string(sf->presets[1].name) == "Grand",
              "sf2 presets sorted by bank/program");
        check(sf->instruments[0].name == "Stereo Pad" && sf->instruments[1].name == "Mono Lead", "sf2 instrument names");
        const st::Instrument& pad = sf->instruments[0];
        check(pad.zones.size() == 2, "stereo instrument has 2 zones");
        if (pad.zones.size() == 2)
        {
            check(approx(pad.zones[0].pan, -1.0f) && approx(pad.zones[1].pan, 1.0f), "stereo zones panned -1 / +1");
            check(approx(pad.zones[0].rootKey, 60.0f), "overridingRootKey wins over shdr pitch");
            check(pad.zones[0].loopMode == 0, "no sampleModes = one shot");
            check(pad.zones[0].sample == 0 && pad.zones[1].sample == 1, "stereo zones use separate samples");
            check(pad.zones[0].keyLo == 0 && pad.zones[0].keyHi == 127, "default key range");
        }
        const st::Instrument& lead = sf->instruments[1];
        check(lead.zones.size() == 1, "global zone is not a playable zone");
        if (lead.zones.size() == 1)
        {
            const st::Zone& z = lead.zones[0];
            check(z.keyLo == 36 && z.keyHi == 96, "zone key range");
            check(approx(z.rootKey, 69.2f), "root key = shdr pitch with correction");
            check(z.loopMode == 1, "global sampleModes applies (loop)");
            check(approx(z.gainDb, -10.0f), "initialAttenuation -> gainDb");
            const st::Sample& s = sf->samples[(size_t)z.sample];
            check(s.frames == 300 && s.loop && s.loopStart == 50 && s.loopEnd == 250, "loop points from shdr");
            check(approx(s.rate, 22050.0f, 0.5f), "sample rate");
            check(s.data[0] == 1000 && s.data[299] == 1299, "mono PCM round trip");
        }
        check(sf->samples[0].frames == 200 && sf->samples[0].data[5] == 50 && sf->samples[1].data[5] == -50,
              "stereo PCM round trip");
        bool guard = true;
        for (const st::Sample& s : sf->samples)
            for (uint32_t k = 0; k < st::Sample::kGuard; ++k) if (s.data[s.frames + k] != 0) guard = false;
        check(guard, "guard frames are zero");
        const st::PresetDef& grand = sf->presets[1];
        check(grand.layer[0].instrument == st::makeInstrument(1, 0) && grand.layer[1].instrument == st::makeInstrument(1, 1),
              "preset layers reference instruments with the slot");
        check(grand.layer[2].instrument == -1 && grand.layer[3].instrument == -1, "unused layers are -1");
        check(grand.layer[1].keyLo == 60 && grand.layer[1].keyHi == 72 && grand.layer[1].velLo == 64 && grand.layer[1].velHi == 127,
              "preset zone key/vel ranges");
        check(grand.layer[0].filterType == st::kFilterOff, "no filter on the pad");
        const st::LayerDef& ll = grand.layer[1];
        check(ll.filterType == st::kFilterLp4 && std::abs((int)ll.filterFreq - 114) <= 1 && ll.filterQ == 13,
              "filter cutoff and Q mapped");
        check(ll.env[0].rate[0] == st::envRateForSeconds(1.0f) && ll.env[0].level[0] == 100 && ll.env[0].level[1] == 100,
              "attack stage");
        check(ll.env[0].level[2] == 10 && ll.env[0].level[3] == 10 && ll.env[0].rate[1] == 0 && ll.env[0].rate[3] == 0,
              "sustain 200 cB = 10 %");
        check(ll.env[0].rate[4] == st::envRateForSeconds(2.0f) && ll.env[0].level[4] == 0 && ll.env[0].level[5] == 0,
              "release stage");
        check(grand.layer[0].env[0].rate[0] == 0 && grand.layer[0].env[0].level[2] == 100, "default envelope is instant/full");
        const st::PresetDef& leadP = sf->presets[0];
        check(leadP.layer[0].instrument == st::makeInstrument(1, 1) && leadP.layer[1].instrument == -1, "Lead preset layers");
    }

    // ================= WAV folder banks =================
    fs::create_directories(base + "/Saws");
    {
        std::vector<int32_t> a, b, c;
        for (int i = 0; i < 100; ++i) a.push_back((i - 50) * 100);
        for (int i = 0; i < 120; ++i) b.push_back(i * 50);
        for (int i = 0; i < 80; ++i) { c.push_back(i); c.push_back(-i); }
        writeWav(base + "/Saws/Saw C2.wav", 1, 16, 44100, a);
        writeWav(base + "/Saws/Saw C3.wav", 1, 16, 44100, b, 61, 10, 89);
        writeWav(base + "/Saws/Saw_72.wav", 2, 16, 48000, c);
    }
    std::unique_ptr<st::Bank> sw = st::loadBank(base + "/Saws", 2, err);
    check(sw != nullptr, "wav folder loads " + err);
    if (sw)
    {
        check(sw->name == "Saws" && sw->instruments.size() == 1 && sw->presets.size() == 1, "wav bank counts/names");
        check(sw->samples.size() == 4, "4 samples (stereo file = 2)");
        const st::Instrument& in = sw->instruments[0];
        check(in.name == "Saws" && in.zones.size() == 4, "zone count");
        if (in.zones.size() == 4)
        {
            check(approx(in.zones[0].rootKey, 48.0f) && in.zones[0].keyLo == 0 && in.zones[0].keyHi == 54, "C2 = 48, range 0..54");
            check(approx(in.zones[1].rootKey, 61.0f) && in.zones[1].keyLo == 55 && in.zones[1].keyHi == 66,
                  "smpl unity 61 beats name, range 55..66");
            check(in.zones[2].keyLo == 67 && in.zones[2].keyHi == 127 && approx(in.zones[2].rootKey, 72.0f), "_72 bare number, 67..127");
            check(approx(in.zones[2].pan, -1.0f) && approx(in.zones[3].pan, 1.0f), "stereo file zones panned");
            const st::Sample& l = sw->samples[(size_t)in.zones[2].sample];
            const st::Sample& r = sw->samples[(size_t)in.zones[3].sample];
            check(l.frames == 80 && l.data[3] == 3 && r.data[3] == -3 && approx(l.rate, 48000.0f, 0.5f), "stereo PCM round trip");
            const st::Sample& lp = sw->samples[(size_t)in.zones[1].sample];
            check(lp.loop && lp.loopStart == 10 && lp.loopEnd == 90, "smpl loop (end made exclusive)");
            check(!sw->samples[(size_t)in.zones[0].sample].loop, "no smpl chunk = no loop");
            check(sw->samples[(size_t)in.zones[0].sample].data[0] == -5000, "mono PCM round trip");
        }
        bool guard = true;
        for (const st::Sample& s : sw->samples)
            for (uint32_t k = 0; k < st::Sample::kGuard; ++k) if (s.data[s.frames + k] != 0) guard = false;
        check(guard, "wav guard frames are zero");
        const st::PresetDef& p = sw->presets[0];
        check(std::string(p.name) == "Saws" && p.layer[0].instrument == st::makeInstrument(2, 0) && p.layer[1].instrument == -1,
              "wav preset layer");
        check(p.layer[0].filterType == st::kFilterOff && p.layer[0].env[0].rate[4] == st::envRateForSeconds(0.3f) &&
                  p.layer[0].env[0].level[4] == 0 && p.layer[0].env[0].rate[0] == 0,
              "wav preset envelope");
    }

    fs::create_directories(base + "/Multi/A Tone");
    fs::create_directories(base + "/Multi/B Hit");
    {
        std::vector<int32_t> a(64, 0x123456), h(64, 1000);
        writeWav(base + "/Multi/A Tone/Tone A3.wav", 1, 24, 44100, a);
        writeWav(base + "/Multi/B Hit/Hit C3 f.wav", 1, 16, 44100, h);
        writeWav(base + "/Multi/B Hit/Hit C3 p.wav", 1, 16, 44100, h);
    }
    std::unique_ptr<st::Bank> mu = st::loadBank(base + "/Multi/", 0, err);
    check(mu != nullptr, "multi folder loads " + err);
    if (mu)
    {
        check(mu->instruments.size() == 2 && mu->presets.size() == 2, "one instrument per subfolder");
        check(mu->instruments[0].name == "A Tone" && mu->instruments[1].name == "B Hit", "subfolders sorted");
        check(mu->instruments[0].zones.size() == 1 && approx(mu->instruments[0].zones[0].rootKey, 69.0f), "A3 = 69");
        check(mu->samples[0].data[0] == 0x1234, "24-bit converted to 16-bit");
        const st::Instrument& hit = mu->instruments[1];
        check(hit.zones.size() == 2 && hit.zones[0].velLo == 0 && hit.zones[0].velHi == 63 && hit.zones[1].velLo == 64 &&
                  hit.zones[1].velHi == 127 && hit.zones[0].keyLo == 0 && hit.zones[0].keyHi == 127,
              "p/f velocity layers split evenly");
        check(mu->presets[1].layer[0].instrument == st::makeInstrument(0, 1), "second preset -> instrument 1");
    }

    // ================= errors =================
    {
        std::unique_ptr<st::Bank> bad = st::loadBank(base + "/nothere.sf2", 1, err);
        check(bad == nullptr && !err.empty(), "missing file reports an error");
        saveFile(base + "/junk.sf2", Buf());
        bad = st::loadBank(base + "/junk.sf2", 1, err);
        check(bad == nullptr && !err.empty(), "junk .sf2 reports an error");
    }

    // ================= findBanks =================
    {
        const std::string drive = base + "/drive";
        const std::string plugin = drive + "/VST2 Plugins/GreasyCratez - VST - Stationz";
        fs::create_directories(plugin + "/Content/User/NotABank");
        fs::create_directories(plugin + "/Content/User/Piano");
        fs::create_directories(drive + "/Stationz ROMs/alpha");
        fs::create_directories(drive + "/Stationz ROMs/empty");
        fs::copy_file(base + "/test.sf2", plugin + "/Content/User/UserBank.sf2");
        fs::copy_file(base + "/test.sf2", drive + "/Stationz ROMs/zeta.sf2");
        fs::copy_file(base + "/test.sf2", drive + "/Stationz ROMs/Beta.SF2");
        fs::copy_file(base + "/Saws/Saw C2.wav", drive + "/Stationz ROMs/alpha/x C3.wav");
        fs::copy_file(base + "/Saws/Saw C2.wav", plugin + "/Content/User/Piano/Piano C3.wav");
        std::ofstream(plugin + "/Content/User/NotABank/readme.txt") << "x";
        const std::vector<st::BankEntry> e = st::findBanks(plugin);
        check(e.size() == 5, "findBanks finds 5 banks (got " + std::to_string(e.size()) + ")");
        if (e.size() == 5)
        {
            check(e[0].name == "alpha" && e[0].isFolder && e[1].name == "Beta" && !e[1].isFolder && e[2].name == "Piano" &&
                      e[2].isFolder && e[3].name == "UserBank" && !e[3].isFolder && e[4].name == "zeta",
                  "findBanks sorted case-insensitively, folder flags");
        }
        check(st::builtinRomPath(plugin) == plugin + "/Content/ROM", "builtinRomPath");
        std::unique_ptr<st::Bank> viaFind = e.size() > 1 ? st::loadBank(e[1].path, 3, err) : nullptr;
        check(viaFind != nullptr, "bank found by findBanks loads");
    }

    std::printf("%s (%d failure%s)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
