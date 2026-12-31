// Stationz.cpp - Stationz: a sound-ROM player for standalone MPCs in the style of a turn-of-the-century hardware
// ROM sound module: four ROM slots, 4-layer presets with key / velocity / real-time crossfades, 50
// filter types, three six-stage envelopes and two LFOs per layer, 24 patch cords per layer and 12 per preset,
// FX A (44 reverbs and delays) and FX B (32 choruses, flangers, delays, distortions), an arpeggiator, and the
// 16 real-time knobs A..P on the Q-Links. See README.md and docs/DESIGN.md.
//
// SPDX-License-Identifier: MIT
//
// Files:  st_common.h (data model)  st_params.h (parameters)  st_engine.h / st_voice.h / st_mod.h (sound)
//         st_filter.h  st_fx.h  st_arp.h  st_cords.h  st_load.h (bank loaders)  st_presets.h (factory presets)
//
// Threads (the house rules):
//   * The constructor loads the built-in Station ROM (Content/ROM, original sounds) into slot 1 and starts the
//     loader thread. Nothing else touches files on the host's or the audio thread.
//   * The loader thread reads banks the player picks (SoundFont 2 files, WAV multisample folders under
//     "Stationz ROMs" on any drive), publishes them into slots 2-4 with an atomic swap and frees the bank it replaced
//     only after the audio thread has finished two more blocks. It never calls the host.
//   * prepare() / reset() can arrive on the host's UI thread while process() runs: they only raise flags.
//   * A preset pick (ROM Slot / Preset) is applied on the audio thread at the start of the next block, then reported
//     to the host 48 parameters a block so the MPC's knobs follow. A pick that arrives inside a state load (project
//     open, MPC program pick) is cancelled: the loaded values win.
//   * After a bank load the audio thread reports the status line and resets the Load button (a handful of values).

#include "mpc_plugin.h"
#include "mpc_resources.h"
#include "gc_preset_report.h"   // the MPC's knobs follow a program pick in the MPC's PRESET menu

#include "st_common.h"
#include "st_engine.h"
#include "st_load.h"
#include "st_params.h"
#include "st_presets.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace st;

class Stationz : public mpc::Plugin
{
public:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "Stationz";
        i.vendor = "GreasyCratez";
        i.uniqueId = MPC_FOURCC('S', 't', 'n', 'z');   // == "uid" in plugin.json; never changes
        i.version = 1010;                               // 0.1.1
        i.isInstrument = true;
        i.numInputs = 0;
        i.numOutputs = 2;
        i.tailSamples = 0;
        return i;
    }

    Stationz() : mpc::Plugin(makeInfo()), engine_(roms_)
    {
        P_ = buildParams([this](const mpc::Param& p) { return addParam(p); });

        // Slot 1: the built-in Station ROM.
        pluginDir_ = mpc::detail::computePluginFolder();
        std::string err;
        std::unique_ptr<Bank> b = loadBank(builtinRomPath(pluginDir_), 0, err);
        if (!b) { b.reset(new Bank()); status_ = "Built-in ROM missing"; detail_ = err; }
        b->name = "Station ROM";
        factory_ = makeFactoryPresets();
        b->presets = factory_;
        owned_[0] = std::move(b);
        roms_.swap(0, owned_[0].get());
        slotName_[0] = "Station ROM";
        if (status_.empty())
        {
            char s[96];
            detail_ = "Slot 1: built-in Station ROM";
            std::snprintf(s, sizeof s, "%d instruments, %d presets", (int)owned_[0]->instruments.size(),
                          (int)owned_[0]->presets.size());
            status_ = s;
        }

        // The factory presets are also the MPC's PRESET menu.
        std::vector<float> defaults((size_t)numParams());
        for (int i = 0; i < numParams(); ++i) defaults[(size_t)i] = param(i).def;
        for (size_t f = 0; f < factory_.size(); ++f)
        {
            std::vector<float> v = defaults;
            presetToParams(P_, factory_[f], [&](int i, float x) { v[(size_t)i] = x; });
            v[(size_t)P_.romSlot] = 1.0f;
            v[(size_t)P_.presetNum] = (float)f;
            for (int k = 0; k < kLayerParams; ++k) v[(size_t)(P_.edit.instSlot + k)] = v[(size_t)(P_.layer[0].instSlot + k)];
            addProgram(factory_[f].name, std::move(v));
        }
        // Start on the first factory preset.
        presetToParams(P_, factory_[0], [this](int i, float x) { set(i, x); });
        lastSlot_ = 1; lastPreset_ = 0;
        for (int k = 0; k < kLayerParams; ++k) set(P_.edit.instSlot + k, get(P_.layer[0].instSlot + k));
        seedEdit();

        loader_ = std::thread([this] { loaderLoop(); });
        request(Req::kScan, 0, std::string());
    }

    ~Stationz() override
    {
        {
            std::lock_guard<std::mutex> g(m_);
            quit_ = true;
        }
        cv_.notify_all();
        if (loader_.joinable()) loader_.join();
        for (int s = 0; s < kNumSlots; ++s) roms_.swap(s, nullptr);
    }

    void prepare(double sampleRate, int) override { fsReq_.store((float)sampleRate, std::memory_order_release); }
    void reset() override { resetReq_.store(true, std::memory_order_release); cancelPick_.store(true, std::memory_order_release); }

    void parameterChanged(int index, float plain) override
    {
        if (applying_) return;
        if (index == P_.romSlot || index == P_.presetNum) pickReq_.store(true, std::memory_order_release);
        else if (index == P_.loadGo && plain >= 0.5f) loadReq_.store(true, std::memory_order_release);
        else if (index == P_.rescan && plain >= 0.5f) scanReq_.store(true, std::memory_order_release);
    }

    bool formatValue(int index, float plain, std::string& out) override
    {
        const int v = (int)std::lround(plain);
        if (index == P_.romSlot) { out = fit(std::to_string(v) + " " + slotLabel(v - 1)); return true; }
        if (index == P_.presetNum)
        {
            std::lock_guard<std::mutex> lk(listMutex_);   // the loader frees banks under this lock
            const Bank* b = roms_.get(clampi((int)std::lround(get(P_.romSlot)) - 1, 0, kNumSlots - 1));
            char s[48];
            if (b && v >= 0 && v < (int)b->presets.size()) std::snprintf(s, sizeof s, "%03d %s", v, b->presets[(size_t)v].name);
            else std::snprintf(s, sizeof s, "%03d (empty)", v);
            out = fit(s);
            return true;
        }
        for (int L = 0; L <= kNumLayers; ++L)
        {
            const LayerIdx& X = L < kNumLayers ? P_.layer[L] : P_.edit;
            if (index == X.instSlot) { out = fit(std::to_string(v) + " " + slotLabel(v - 1)); return true; }
            if (index != X.inst) continue;
            if (v < 0) { out = "Off"; return true; }
            std::lock_guard<std::mutex> lk(listMutex_);
            const Bank* b = roms_.get(clampi((int)std::lround(get(X.instSlot)) - 1, 0, kNumSlots - 1));
            char s[48];
            if (b && v < (int)b->instruments.size()) std::snprintf(s, sizeof s, "%03d %s", v, b->instruments[(size_t)v].name.c_str());
            else std::snprintf(s, sizeof s, "%03d (none)", v);
            out = fit(s);
            return true;
        }
        if (index == P_.browse)
        {
            std::lock_guard<std::mutex> g(listMutex_);
            if (list_.empty()) { out = "(no banks found)"; return true; }
            const int i = clampi(v, 0, (int)list_.size() - 1);
            out = fit(std::to_string(i + 1) + "/" + std::to_string(list_.size()) + " " + list_[(size_t)i].name);
            return true;
        }
        if (index == P_.loadSlot) { out = fit("Slot " + std::to_string(v) + " " + slotLabel(v - 1)); return true; }
        if (index == P_.status || index == P_.status2)
        {
            std::lock_guard<std::mutex> g(listMutex_);
            out = fit(index == P_.status ? status_ : detail_);
            return true;
        }
        return false;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        const float fs = fsReq_.load(std::memory_order_acquire);
        engine_.setSampleRate(fs > 0.0f ? fs : (float)ctx.sampleRate);
        if (resetReq_.exchange(false, std::memory_order_acq_rel)) { engine_.allNotesOff(); quietFrames_ = (int)(2.0 * ctx.sampleRate); }
        if (cancelPick_.exchange(false, std::memory_order_acq_rel))
        {
            pickReq_.store(false, std::memory_order_release);
            lastSlot_ = (int)std::lround(get(P_.romSlot));
            lastPreset_ = (int)std::lround(get(P_.presetNum));
            seedEdit();   // a state load restores the edit set with the layers; layer values win where they differ
        }
        if (pickReq_.exchange(false, std::memory_order_acq_rel)) applyPick();
        syncEdit();
        if (loadReq_.exchange(false, std::memory_order_acq_rel))
        {
            pendingSlot_.store((int)std::lround(get(P_.loadSlot)) - 1, std::memory_order_release);   // the loader polls these
            pendingKind_.store((int)Req::kLoad + 1, std::memory_order_release);
            set(P_.loadGo, 0.0f);
            queueReport(P_.loadGo);
        }
        if (scanReq_.exchange(false, std::memory_order_acq_rel)) { pendingKind_.store((int)Req::kScan + 1, std::memory_order_release); set(P_.rescan, 0.0f); queueReport(P_.rescan); }
        if (quietFrames_ > 0) quietFrames_ -= n;   // no reports for 2 s after open or a state load (house rule)
        if (quietFrames_ <= 0 && loadedSeq_.load(std::memory_order_acquire) != seenSeq_)
        {
            seenSeq_ = loadedSeq_.load(std::memory_order_acquire);
            set(P_.status, (float)(seenSeq_ % 1000));
            set(P_.status2, (float)(seenSeq_ % 1000));
            queueReport(P_.status); queueReport(P_.status2); queueReport(P_.romSlot); queueReport(P_.presetNum); queueReport(P_.browse); queueReport(P_.loadSlot);
            for (int L = 0; L < kNumLayers; ++L) queueReport(P_.layer[L].inst);
            queueReport(P_.edit.inst);
        }
        reportSome();

        paramsToPreset(P_, [this](int i) { return get(i); }, work_);
        Engine::BlockParams bp;
        bp.volumeDb = get(P_.volume);
        for (int k = 0; k < kNumKnobs; ++k) bp.knobs[k] = get(P_.knob[k]);
        bp.voiceLimit = (int)std::lround(get(P_.voices));
        bp.transpose = (int)std::lround(get(P_.transpose));
        bp.bendRange = (int)std::lround(get(P_.bendRange));
        bp.tempo = get(P_.tempo);
        int pos = 0;
        while (pos < n)
        {
            const int len = (n - pos) > Engine::kMaxBlock ? Engine::kMaxBlock : (n - pos);
            // MIDI for this slice (events are sorted by offset).
            int first = 0, count = 0;
            for (int i = 0; i < ctx.numMidiEvents; ++i)
            {
                const int o = ctx.midi[i].sampleOffset;
                if (o < pos) { first = i + 1; continue; }
                if (o >= pos + len) break;
                ++count;
            }
            for (int i = 0; i < count && i < kMidiScratch; ++i) { midiScratch_[i] = ctx.midi[first + i]; midiScratch_[i].sampleOffset -= pos; }
            engine_.process(work_, bp, midiScratch_, count < kMidiScratch ? count : kMidiScratch, ctx.transport, outL + pos, outR + pos, len);
            pos += len;
        }
    }

    void saveExtraState(std::vector<uint8_t>& out) override
    {
        // The ROM slots' bank paths, so a project reloads the banks it was made with.
        std::lock_guard<std::mutex> g(listMutex_);
        std::string s = "STNZ1\n";
        for (int i = 1; i < kNumSlots; ++i) s += slotPath_[i] + "\n";
        out.assign(s.begin(), s.end());
    }

    void loadExtraState(const uint8_t* data, size_t size) override
    {
        cancelPick_.store(true, std::memory_order_release);
        std::string s((const char*)data, size);
        if (s.compare(0, 6, "STNZ1\n") != 0) return;
        size_t p = 6;
        for (int i = 1; i < kNumSlots; ++i)
        {
            const size_t e = s.find('\n', p);
            if (e == std::string::npos) break;
            const std::string path = s.substr(p, e - p);
            p = e + 1;
            std::string cur;
            { std::lock_guard<std::mutex> g(listMutex_); cur = slotPath_[i]; }
            if (path != cur) request(path.empty() ? Req::kUnload : Req::kLoadPath, i, path);
        }
    }

private:
    struct Req { enum Kind { kScan, kLoad, kLoadPath, kUnload } kind; int slot; std::string path; };

    std::string slotLabel(int slot)
    {
        if (slot < 0 || slot >= kNumSlots) return std::string();
        std::lock_guard<std::mutex> g(listMutex_);
        return slotName_[slot].empty() ? std::string("(empty)") : slotName_[slot];
    }

    void request(Req::Kind k, int slot, std::string path)
    {
        // Host / UI thread only (the audio thread sets pendingKind_ instead).
        std::unique_lock<std::mutex> g(m_);
        if (reqs_.size() < 16) reqs_.push_back(Req{k, slot, std::move(path)});
        g.unlock();
        cv_.notify_one();
    }

    void applyPick()
    {
        const int slot = (int)std::lround(get(P_.romSlot));
        const int num = (int)std::lround(get(P_.presetNum));
        if (slot == lastSlot_ && num == lastPreset_) return;
        lastSlot_ = slot; lastPreset_ = num;
        const Bank* b = roms_.get(clampi(slot - 1, 0, kNumSlots - 1));
        if (!b || num < 0 || num >= (int)b->presets.size()) return;
        applying_ = true;
        presetToParams(P_, b->presets[(size_t)num], [this](int i, float x) { set(i, x); });
        applying_ = false;
        reportAll_ = 0;   // report every parameter, a few a block
    }

    void queueReport(int i) { if (nQueued_ < 64) queued_[nQueued_++] = i; }
    void reportSome()
    {
        for (int i = 0; i < nQueued_; ++i) notifyHostParameterChanged(queued_[i]);
        bool any = nQueued_ > 0;
        nQueued_ = 0;
        if (reportAll_ >= 0)
        {
            const int end = reportAll_ + 48 < numParams() ? reportAll_ + 48 : numParams();
            for (int i = reportAll_; i < end; ++i) notifyHostParameterChanged(i);
            reportAll_ = end >= numParams() ? -1 : end;
            any = any || reportAll_ < 0;
            if (reportAll_ >= 0) any = false;
        }
        if (quietFrames_ <= 0 && nEditDirty_ > 0)
        {
            int sent = 0;
            for (int k = 0; k < kLayerParams && sent < 48; ++k)
                if (editDirty_[k]) { editDirty_[k] = false; --nEditDirty_; ++sent; notifyHostParameterChanged(P_.edit.instSlot + k); }
            if (nEditDirty_ == 0) any = true;
        }
        if (any) requestDisplayUpdate();
    }

    // ---- the edit set ----------------------------------------------------------------------------------------
    // The touch pages and Q-Links show P_.edit, one set of layer controls; Edit Layer picks which layer they edit.
    // Every block: a new Edit Layer copies that layer into the set; a changed edit control writes its layer; a
    // layer changed from outside (preset pick, automation, program change) is copied into the set. Audio thread.
    int curEditLayer() const { return clampi((int)std::lround(get(P_.editLayer)), 0, kNumLayers - 1); }
    void seedEdit()
    {
        editLayer_ = curEditLayer();
        const int base = P_.layer[editLayer_].instSlot;
        for (int k = 0; k < kLayerParams; ++k)
        {
            const float lv = get(base + k);
            if (get(P_.edit.instSlot + k) != lv) { set(P_.edit.instSlot + k, lv); markEdit(k); }
            lastE_[k] = lastL_[k] = lv;
        }
    }
    void markEdit(int k) { if (!editDirty_[k]) { editDirty_[k] = true; ++nEditDirty_; } }
    void syncEdit()
    {
        const int L = curEditLayer();
        if (L != editLayer_) { seedEdit(); return; }
        const int base = P_.layer[L].instSlot, eb = P_.edit.instSlot;
        for (int k = 0; k < kLayerParams; ++k)
        {
            const float ev = get(eb + k), lv = get(base + k);
            if (lv != lastL_[k]) { if (ev != lv) { set(eb + k, lv); markEdit(k); } lastL_[k] = lastE_[k] = lv; }
            else if (ev != lastE_[k]) { set(base + k, ev); queueReport(base + k); lastL_[k] = lastE_[k] = ev; }
        }
    }

    // ---- loader thread --------------------------------------------------------------------------------------
    void loaderLoop()
    {
        for (;;)
        {
            Req r{Req::kScan, 0, std::string()};
            {
                std::unique_lock<std::mutex> g(m_);
                cv_.wait_for(g, std::chrono::milliseconds(200), [this] { return quit_ || !reqs_.empty() || pendingKind_.load() != 0; });
                if (quit_) return;
                const int pk = pendingKind_.exchange(0);
                if (pk) reqs_.push_back(Req{(Req::Kind)(pk - 1), pendingSlot_.load(), std::string()});
                if (reqs_.empty()) continue;
                r = reqs_.front();
                reqs_.erase(reqs_.begin());
            }
            if (r.kind == Req::kScan)
            {
                std::vector<BankEntry> l = findBanks(pluginDir_);
                std::lock_guard<std::mutex> g(listMutex_);
                list_ = std::move(l);
                char s[96];
                std::snprintf(s, sizeof s, "Found %d bank%s", (int)list_.size(), list_.size() == 1 ? "" : "s");
                status_ = s;
                detail_ = list_.empty() ? "Add them to 'Stationz ROMs'" : "Pick one with BANK FILE";
            }
            else if (r.kind == Req::kUnload) publish(r.slot, nullptr, std::string(), "Slot " + std::to_string(r.slot + 1) + " emptied", std::string());
            else
            {
                std::string path = r.path;
                if (r.kind == Req::kLoad)
                {
                    std::lock_guard<std::mutex> g(listMutex_);
                    const int i = (int)std::lround(get(P_.browse));
                    if (i >= 0 && i < (int)list_.size()) path = list_[(size_t)i].path;
                }
                const int slot = clampi(r.slot, 1, kNumSlots - 1);
                if (path.empty()) { setStatus("No bank picked", "Rescan, then pick a BANK FILE"); }
                else
                {
                    setStatus("Loading into slot " + std::to_string(slot + 1) + "...", ldr::baseName(path));
                    std::string err;
                    std::unique_ptr<Bank> b = loadBank(path, slot, err);
                    if (!b)
                    {
                        for (size_t q; (q = err.find(path)) != std::string::npos;) err.replace(q, path.size(), ldr::baseName(path));
                        setStatus("Could not load " + ldr::baseName(path), err);
                    }
                    else
                    {
                        for (PresetDef& p : b->presets) addImportDefaults(p);
                        char s[160];
                        std::snprintf(s, sizeof s, "Slot %d: %d inst, %d presets", slot + 1, (int)b->instruments.size(),
                                      (int)b->presets.size());
                        const std::string msg = s, name = b->name;
                        publish(slot, std::move(b), path, msg, name);
                    }
                }
            }
            loadedSeq_.fetch_add(1, std::memory_order_acq_rel);
        }
    }

    void setStatus(const std::string& s, const std::string& detail)
    {
        { std::lock_guard<std::mutex> g(listMutex_); status_ = s; detail_ = detail; }
        loadedSeq_.fetch_add(1, std::memory_order_acq_rel);
    }
    // The MPC shows at most 31 characters of a parameter's text.
    static std::string fit(const std::string& s) { return s.size() <= 31 ? s : s.substr(0, 28) + "..."; }

    // Imported presets get the house knob layout's first two knobs and a velocity cord, like the factory ones.
    static void addImportDefaults(PresetDef& p)
    {
        for (LayerDef& l : p.layer)
        {
            if (l.instrument < 0) continue;
            int n = 0;
            while (n < kLayerCords && l.cords[n].src != kSrcOff) ++n;
            auto add = [&](int s, int d, int a) { if (n < kLayerCords) l.cords[n++] = Cord{(int16_t)s, (int16_t)d, (int16_t)a}; };
            add(kSrcVelN, kDstAmpVol, 25);
            add(kSrcModWl, kDstPitch, 0);
            if (l.filterType == kFilterOff) { l.filterType = (uint8_t)kFilterLp4; l.filterFreq = 255; }
            add(kSrcMidiA, kDstFilFreq, 50);
            l.filterFreq = (uint8_t)clampi((int)l.filterFreq - 32, 0, 255);
            add(kSrcMidiB, kDstFilRes, 40);
        }
        p.knobInit[0] = 64; p.knobInit[1] = 0;
        p.fx.aAlg = 1; p.fx.aSend[0] = 15; p.fx.bAlg = 0;
    }

    void publish(int slot, std::unique_ptr<Bank> b, const std::string& path, const std::string& msg, const std::string& detail)
    {
        const Bank* old = roms_.swap(slot, b.get());
        // Wait until the audio thread has run two more blocks (or 2 s without audio) before freeing the old bank.
        const uint32_t e0 = engine_.blockEpoch();
        for (int i = 0; i < 200 && engine_.blockEpoch() - e0 < 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        (void)old;
        std::lock_guard<std::mutex> g(listMutex_);
        std::unique_ptr<Bank> drop = std::move(owned_[slot]);
        owned_[slot] = std::move(b);
        drop.reset();
        slotPath_[slot] = path;
        slotName_[slot] = owned_[slot] ? owned_[slot]->name : std::string();
        status_ = msg;
        detail_ = detail;
    }

    RomSet roms_;
    Engine engine_;
    ParamIdx P_;
    PresetDef work_;
    std::vector<PresetDef> factory_;
    std::string pluginDir_;
    std::unique_ptr<Bank> owned_[kNumSlots];

    std::atomic<float> fsReq_{0.0f};
    std::atomic<bool> resetReq_{false}, cancelPick_{true}, pickReq_{false}, loadReq_{false}, scanReq_{false};
    bool applying_ = false;
    int lastSlot_ = 1, lastPreset_ = 0;
    int reportAll_ = -1;
    int quietFrames_ = 96000;
    int queued_[64];
    int nQueued_ = 0;
    int editLayer_ = 0;
    float lastE_[kLayerParams] = {}, lastL_[kLayerParams] = {};
    bool editDirty_[kLayerParams] = {};
    int nEditDirty_ = 0;
    static constexpr int kMidiScratch = 1024;
    mpc::MidiEvent midiScratch_[kMidiScratch];

    std::thread loader_;
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<Req> reqs_;
    bool quit_ = false;
    std::atomic<int> pendingKind_{0}, pendingSlot_{0};
    std::atomic<uint32_t> loadedSeq_{0};
    uint32_t seenSeq_ = 0;

    std::mutex listMutex_;
    std::vector<BankEntry> list_;
    std::string slotName_[kNumSlots], slotPath_[kNumSlots];
    std::string status_, detail_;
};

GC_PLUGIN_ENTRY(Stationz)
