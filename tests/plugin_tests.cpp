// MAGNETIC plugin tests: the real MagneticProcessor (built without the WebView editor) driven like a DAW would:
// parameters and automation, state save/restore, MIDI notes, host transport/tempo, the GUI message bridge,
// instantiation/removal and concurrent GUI + audio thread use.
//   magnetic_plugin_tests [report.md] [gui-messages.json]
// gui-messages.json (written by tests/gui/gui_test.js) holds the messages the GUI sent for every control; they
// are replayed here through the same entry points the editor uses, closing the GUI -> DSP chain.
#include "TestCommon.h"
#include "../Source/PluginProcessor.h"
#include "../Source/AsciiHtml.h"
#include <BinaryData.h>

using namespace mgtest;

namespace
{
constexpr double kSr = 48000.0;
constexpr int kBlock = 512;

struct HostHead : juce::AudioPlayHead
{
    bool playing = false; double ppq = 0, bpm = 120;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        p.setIsPlaying (playing);
        p.setBpm (bpm);
        p.setPpqPosition (ppq);
        p.setTimeSignature (TimeSignature { 4, 4 });
        return p;
    }
};

struct Run { int flash = 0; double rms = 0; float peak = 0; bool finite = true; MagneticProcessor::Meter last {}; };

Run runBlocks (MagneticProcessor& p, int blocks, HostHead* head = nullptr, std::function<void (int, juce::MidiBuffer&)> midiAt = {})
{
    Run r;
    juce::AudioBuffer<float> buf (2, kBlock);
    p.setPlayHead (head);
    double sum = 0; long n = 0;
    p.getMeter();   // clear old flash bits
    for (int b = 0; b < blocks; ++b)
    {
        buf.clear();
        juce::MidiBuffer midi;
        if (midiAt) midiAt (b, midi);
        p.processBlock (buf, midi);
        if (head && head->playing) head->ppq += kBlock * head->bpm / 60.0 / kSr;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < kBlock; ++i)
            {
                const float s = buf.getSample (c, i);
                r.finite = r.finite && std::isfinite (s);
                sum += (double) s * s; ++n; r.peak = std::max (r.peak, std::abs (s));
            }
        const auto m = p.getMeter();
        r.flash |= m.flash; r.last = m;
    }
    r.rms = std::sqrt (sum / std::max (1L, n));
    return r;
}

std::unique_ptr<MagneticProcessor> makeProc()
{
    auto p = std::make_unique<MagneticProcessor>();
    p->setRateAndBufferSizeDetails (kSr, kBlock);
    p->prepareToPlay (kSr, kBlock);
    juce::Thread::sleep (200);   // reverb impulse loads on the convolution thread
    return p;
}

float rawOf (MagneticProcessor& p, int i) { return p.apvts.getRawParameterValue (mg::kParams[i].id)->load(); }

void setReal (MagneticProcessor& p, const juce::String& id, float v)
{
    auto* par = p.apvts.getParameter (id);
    par->setValueNotifyingHost (par->convertTo0to1 (v));
}
} // namespace

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    Results R;
    const juce::String report = argc > 1 ? argv[1] : "";
    const juce::String guiLog = argc > 2 ? argv[2] : "";
    juce::Random rnd (1234);

    //== parameters ===========================================================================================
    {
        auto p = makeProc();
        R.check (p->getParameters().size() == mg::kNumParams, "params", "host sees every parameter",
                 juce::String (p->getParameters().size()) + " of " + juce::String (mg::kNumParams));
        int badRange = 0, badText = 0;
        for (int i = 0; i < mg::kNumParams; ++i)
        {
            auto* par = p->apvts.getParameter (mg::kParams[i].id);
            const auto& rg = par->getNormalisableRange();
            if (std::abs (rg.start - mg::kParams[i].min) > 1e-6f || std::abs (rg.end - mg::kParams[i].max) > 1e-6f) ++badRange;
            for (float n : { 0.0f, 0.37f, 1.0f })
            {
                const float v = rg.convertFrom0to1 (n);
                if (std::abs (rg.convertTo0to1 (v) - n) > 1e-3f || par->getText (n, 32).isEmpty()) ++badText;
            }
        }
        R.check (badRange == 0, "params", "host ranges equal the GUI ranges (min/max of all parameters)", juce::String (badRange) + " differ");
        R.check (badText == 0, "params", "normalised <-> real mapping round trips and every value has display text", juce::String (badText) + " bad");
        R.check (p->getLatencySamples() == (int) std::round (0.006 * kSr) * 2, "plugin", "reports the limiter look-ahead as latency",
                 juce::String (p->getLatencySamples()) + " samples");
    }

    //== transport: internal START/STOP and DAW sync =========================================================
    {
        auto p = makeProc();
        auto idle = runBlocks (*p, 40);
        R.check (idle.flash == 0, "transport", "loaded plugin is silent until START (no host transport)", "flash bits " + juce::String (idle.flash));
        p->setInternalRun (true);
        auto run = runBlocks (*p, 200);
        R.check (run.last.playing && run.flash != 0 && run.rms > 1e-3 && run.finite, "transport", "START (GUI) runs the internal sequencer and makes sound",
                 "rms " + juce::String (run.rms, 4) + ", voices " + juce::String::toHexString (run.flash));
        R.check (std::abs (run.last.bpm - 124.0) < 1e-6, "tempo", "internal clock uses the preset tempo (Coil Pulse 124 BPM)", juce::String (run.last.bpm));
        setReal (*p, "m_bpm", 150);
        auto fast = runBlocks (*p, 10);
        R.check (std::abs (fast.last.bpm - 150.0) < 1e-6, "tempo", "tempo parameter change reaches the running sequencer at once", juce::String (fast.last.bpm));
        p->setInternalRun (false);
        runBlocks (*p, 2);
        auto stopped = runBlocks (*p, 100);
        R.check (! stopped.last.playing && stopped.flash == 0, "transport", "STOP (GUI) halts the sequencer", "");

        HostHead head; head.playing = true; head.bpm = 97; head.ppq = 8.0;
        auto host = runBlocks (*p, 200, &head);
        R.check (host.last.host && host.last.playing && std::abs (host.last.bpm - 97) < 1e-9 && host.flash != 0, "host sync",
                 "DAW playing: follows host transport and host tempo (97 BPM), ignores internal tempo",
                 "host " + juce::String ((int) host.last.host) + ", bpm " + juce::String (host.last.bpm) + ", tick " + juce::String ((juce::int64) host.last.tick));
        const long expectTick = (long) std::floor ((head.ppq - kBlock * 97 / 60.0 / kSr) * 4);
        R.check (std::abs (host.last.tick - expectTick) <= 1, "host sync", "sequencer step follows the host position (ppq)",
                 "tick " + juce::String ((juce::int64) host.last.tick) + " vs ppq*4 = " + juce::String ((juce::int64) expectTick));
        p->setInternalRun (true);
        runBlocks (*p, 2, &head);
        head.playing = false;
        auto hostStop = runBlocks (*p, 60, &head);
        R.check (! hostStop.last.playing && hostStop.flash == 0, "host sync", "DAW stop stops MAGNETIC (internal run is released when the DAW takes over)", "");
        head.playing = true; head.ppq = 0;
        auto relocate = runBlocks (*p, 1, &head);
        R.check (relocate.last.tick == 0, "host sync", "DAW relocates to bar 1: sequencer jumps to step 1", juce::String ((juce::int64) relocate.last.tick));
        p->setPlayHead (nullptr);
    }

    //== MIDI notes ===========================================================================================
    {
        auto p = makeProc();
        const std::vector<std::pair<int, int>> map { { 36, 0 }, { 38, 1 }, { 40, 1 }, { 42, 2 }, { 44, 2 }, { 46, 2 }, { 37, 3 }, { 39, 3 },
                                                     { 41, 4 }, { 43, 4 }, { 45, 4 }, { 47, 4 }, { 48, 5 }, { 60, 5 }, { 72, 5 } };
        int bad = 0; juce::String det;
        for (auto [note, ch] : map)
        {
            auto r = runBlocks (*p, 2, nullptr, [note = note] (int b, juce::MidiBuffer& m) { if (b == 0) m.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 10); });
            if (r.flash != (1 << ch)) { ++bad; det << note << "->" << juce::String::toHexString (r.flash) << " "; }
            runBlocks (*p, 2, nullptr, [note = note] (int b, juce::MidiBuffer& m) { if (b == 0) m.addEvent (juce::MidiMessage::noteOff (1, note), 0); });
        }
        R.check (bad == 0, "midi", "note map: 36 KICK, 38/40 SNARE, 42/44/46 HI-HAT, 37/39 NOISE, 41-47 TOM, 48+ SYNTH", bad ? det : "15 notes ok");
        auto other = runBlocks (*p, 2, nullptr, [] (int b, juce::MidiBuffer& m) { if (b == 0) m.addEvent (juce::MidiMessage::noteOn (1, 30, (juce::uint8) 100), 0); });
        R.check (other.flash == 0, "midi", "unmapped notes below 36 are ignored", "");

        auto loud = runBlocks (*p, 20, nullptr, [] (int b, juce::MidiBuffer& m) { if (b == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, (juce::uint8) 127), 0); });
        runBlocks (*p, 200);
        auto soft = runBlocks (*p, 20, nullptr, [] (int b, juce::MidiBuffer& m) { if (b == 0) m.addEvent (juce::MidiMessage::noteOn (1, 36, (juce::uint8) 20), 0); });
        R.check (loud.rms > soft.rms * 1.2, "midi", "note velocity changes the hit level", juce::String (loud.rms, 4) + " vs " + juce::String (soft.rms, 4));
        auto ui = runBlocks (*p, 1, nullptr, [&p] (int b, juce::MidiBuffer&) { if (b == 0) p->uiTrigger (4, 1.0f, 0, 0.2); });
        R.check (ui.flash == (1 << 4), "pads", "GUI pad hit plays its module (TOM)", juce::String::toHexString (ui.flash));
        const auto fwd = p->drainMidiForUi();
        R.check (fwd.size() > 10, "midi", "MIDI from the DAW track is forwarded to the GUI (MIDI learn)", juce::String (fwd.size()) + " messages");
    }

    //== automation and state =================================================================================
    {
        auto p = makeProc();
        p->setInternalRun (true);
        const double before = runBlocks (*p, 100).rms;
        setReal (*p, "m_vol", 0);
        runBlocks (*p, 10);
        const double after = runBlocks (*p, 50).rms;
        R.check (before > 1e-3 && after < before * 1e-3, "automation", "host automation of MASTER VOLUME to 0 silences the output",
                 juce::String (before, 4) + " -> " + juce::String (after, 6));
        int seq = 0;
        auto deltas = p->collectParamDeltas (seq);
        bool hasVol = false;
        for (auto& d : deltas) hasVol |= d[0].toString() == "m_vol";
        R.check (hasVol, "automation", "host automation is reported to the GUI (knob follows)", juce::String (deltas.size()) + " deltas");

        // random values for every parameter, save, restore into a fresh instance
        for (int i = 0; i < mg::kNumParams; ++i)
            p->apvts.getParameter (mg::kParams[i].id)->setValueNotifyingHost (rnd.nextFloat());
        juce::MemoryBlock mb;
        p->getStateInformation (mb);
        auto q = makeProc();
        q->setStateInformation (mb.getData(), (int) mb.getSize());
        int diff = 0;
        for (int i = 0; i < mg::kNumParams; ++i) if (std::abs (rawOf (*p, i) - rawOf (*q, i)) > 1e-4f * (1 + std::abs (rawOf (*p, i)))) ++diff;
        R.check (diff == 0, "state", "save/restore (DAW project) restores every parameter", juce::String (diff) + " differ");
        const auto a = juce::JSON::toString (p->getUiState()["seq"]), b = juce::JSON::toString (q->getUiState()["seq"]);
        R.check (a == b && a.length() > 1000, "state", "save/restore restores the sequencer pattern", juce::String (a.length()) + " chars");
        R.check (q->stateGeneration.load() == 1, "state", "restoring a state tells an open editor to reload", "");
        std::vector<float> keep; for (int i = 0; i < mg::kNumParams; ++i) keep.push_back (rawOf (*q, i));
        q->setStateInformation ("garbage", 7);
        q->setStateInformation ("{\"state\":{\"ch\":[1,2]}}", 25);
        int diff2 = 0;
        for (int i = 0; i < mg::kNumParams; ++i) if (rawOf (*q, i) != keep[(size_t) i]) ++diff2;
        R.check (diff2 == 0, "state", "invalid state data is ignored without changing anything", "");
    }

    //== GUI bridge: every parameter through the editor's entry points ======================================
    {
        auto p = makeProc();
        int bad = 0;
        std::vector<float> want ((size_t) mg::kNumParams);
        for (int i = 0; i < mg::kNumParams; ++i)
        {
            const auto& d = mg::kParams[i];
            float v = d.min + rnd.nextFloat() * (d.max - d.min);
            if (d.exp) v = d.min * std::pow (d.max / d.min, rnd.nextFloat());
            if (d.step >= 1) v = std::round (v);
            want[(size_t) i] = v;
            p->applyUiParam (d.id, v);   // the 'p' message a knob sends
            if (std::abs (rawOf (*p, i) - v) > 1e-4f * (1 + std::abs (v))) ++bad;
        }
        R.check (bad == 0, "bridge", "GUI 'p' message sets each of the " + juce::String (mg::kNumParams) + " parameters exactly", juce::String (bad) + " wrong");
        auto s = deepCopy (p->getUiState());
        int seq = 0; p->collectParamDeltas (seq);
        mg::state::setProp (s["m"], "bpm", 133);
        mg::state::setProp (s["ch"][2]["m"], "vol", 0.25);
        p->applyUiState (s, seq);
        R.check (std::abs (p->apvts.getRawParameterValue ("m_bpm")->load() - 133) < 1e-4f && std::abs (p->apvts.getRawParameterValue ("c2_vol")->load() - 0.25f) < 1e-6f,
                 "bridge", "GUI full-state push applies changed values (tempo, HI-HAT volume)", "");
        setReal (*p, "m_bpm", 90);   // host moves it after the GUI sent its (now stale) state
        p->collectParamDeltas (seq);
        auto stale = deepCopy (s);
        p->applyUiState (stale, seq - 1);
        R.check (std::abs (p->apvts.getRawParameterValue ("m_bpm")->load() - 90) < 1e-4f, "bridge", "a stale GUI state does not overwrite newer host automation", "");

        if (guiLog.isNotEmpty())
        {
            const auto log = loadJson (guiLog);
            int n = 0, wrong = 0; juce::StringArray miss;
            for (auto& m : *log["params"].getArray())
            {
                const auto id = m["id"].toString(); const float v = (float) (double) m["v"];
                const int i = paramIndex (id);
                if (i < 0) { miss.add (id); continue; }
                p->applyUiParam (id, v);
                ++n;
                if (std::abs (rawOf (*p, i) - juce::jlimit (mg::kParams[i].min, mg::kParams[i].max, v)) > 1e-4f * (1 + std::abs (v))) ++wrong;
            }
            R.check (n > 0 && wrong == 0 && miss.isEmpty(), "bridge", "replay of the messages the real GUI sent when every control was moved",
                     juce::String (n) + " messages, " + juce::String (wrong) + " wrong, unknown IDs: " + (miss.isEmpty() ? "none" : miss.joinIntoString (",")));
            // engine choice and FX routing are not single knobs: the GUI sends them inside its full-state push
            int ns = 0, wrongS = 0;
            std::set<juce::String> covered;
            if (auto* vs = log["viaState"].getArray())
                for (auto& m : *vs)
                {
                    const auto id = m["id"].toString(); const int i = paramIndex (id);
                    int sq = 0; p->collectParamDeltas (sq);
                    p->applyUiState (m["s"], sq);
                    ++ns;
                    if (i < 0 || std::abs (rawOf (*p, i) - (float) (double) m["v"]) > 1e-4f) ++wrongS; else covered.insert (id);
                }
            R.check (ns > 0 && wrongS == 0, "bridge", "replay of the GUI state pushes (SYNTH engine buttons, FX routing) sets their parameters",
                     juce::String (ns) + " states, " + juce::String (wrongS) + " wrong");
            for (auto& m : *log["params"].getArray()) covered.insert (m["id"].toString());
            juce::StringArray notCovered;
            for (int i = 0; i < mg::kNumParams; ++i) if (! covered.count (mg::kParams[i].id)) notCovered.add (mg::kParams[i].id);
            R.check (notCovered.isEmpty(), "bridge", "every host parameter has a GUI control that sends it",
                     notCovered.isEmpty() ? juce::String (mg::kNumParams) + " of " + juce::String (mg::kNumParams) : "missing: " + notCovered.joinIntoString (", "));
        }
    }

    //== robustness ===========================================================================================
    {
        bool ok = true;
        for (int k = 0; k < 12; ++k)
        {
            auto p = std::make_unique<MagneticProcessor>();
            p->prepareToPlay (k % 3 == 0 ? 44100.0 : k % 3 == 1 ? 48000.0 : 96000.0, 64 << (k % 4));
            juce::AudioBuffer<float> b (2, 64 << (k % 4)); juce::MidiBuffer m;
            p->setInternalRun (true);
            for (int i = 0; i < 20; ++i) { b.clear(); p->processBlock (b, m); }
            for (int c = 0; c < 2; ++c) for (int i = 0; i < b.getNumSamples(); ++i) ok = ok && std::isfinite (b.getSample (c, i));
            p->releaseResources();
        }
        R.check (ok, "plugin", "12 create / prepare / play / destroy cycles at 44.1-96 kHz and 64-512 sample blocks", "");

        auto p = makeProc();
        p->setInternalRun (true);
        std::atomic<bool> stop { false }, finiteOut { true };
        std::thread audio ([&] {
            juce::AudioBuffer<float> b (2, 256); juce::MidiBuffer m;
            while (! stop)
            {
                b.clear(); p->processBlock (b, m);
                for (int i = 0; i < 256; ++i) if (! std::isfinite (b.getSample (0, i))) finiteOut = false;
            }
        });
        const auto t0 = juce::Time::getMillisecondCounter();
        int ops = 0;
        while (juce::Time::getMillisecondCounter() - t0 < 2000)
        {
            const int i = rnd.nextInt (mg::kNumParams);
            const auto& d = mg::kParams[i];
            p->applyUiParam (d.id, d.min + rnd.nextFloat() * (d.max - d.min));
            if (ops % 50 == 0) { int s = 0; p->collectParamDeltas (s); p->applyUiState (p->getUiState(), s); p->uiTrigger (rnd.nextInt (6), 1, 0, 0.1); }
            ++ops;
        }
        stop = true; audio.join();
        R.check (finiteOut.load(), "threads", "2 s of GUI/host parameter traffic while the audio thread runs: no crash, finite output",
                 juce::String (ops) + " parameter changes");
    }
    {   // the page the editor serves: pure ASCII so that every web view shows the same characters
        int size = 0;
        const auto* data = BinaryData::getNamedResource ("index_html", size);
        const std::string src (data ? data : "", (size_t) size), out = mg::asciiHtml (src);
        size_t nonAscii = 0, highOut = 0;
        for (size_t i = 0; i < src.size(); ++i) if (((unsigned char) src[i] & 0xC0) == 0xC0) ++nonAscii;   // UTF-8 lead bytes
        for (char ch : out) if ((unsigned char) ch >= 0x80) ++highOut;
        R.check (size > 0 && nonAscii > 0 && highOut == 0, "editor", "served GUI page is pure ASCII (special characters escaped for any web view)",
                 juce::String ((int) nonAscii) + " characters escaped, " + juce::String ((int) highOut) + " non-ASCII bytes left");
        if (report.isNotEmpty())   // the GUI test checks this page renders exactly like the original
            juce::File::getCurrentWorkingDirectory().getChildFile (report).getSiblingFile ("index.ascii.html").replaceWithData (out.data(), out.size());
    }
    return R.finish ("MAGNETIC plugin tests", report);
}
