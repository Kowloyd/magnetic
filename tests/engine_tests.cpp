// MAGNETIC engine tests: every host parameter must audibly change the DSP output, and the sequencer must
// fire the right voices at the right sample positions (internal clock, tempo changes, swing, host sync).
//   magnetic_engine_tests <default_state.json> [report.md]
#include "TestCommon.h"

using namespace mgtest;
using mg::kParams;
using mg::PK;

namespace
{
constexpr double kSr = 48000.0;
constexpr int kBlock = 16;   // small blocks: the sequencer tests read trigger flags per block (0.33 ms resolution)

struct Hit { int at; int ch; float vel; double gate; };
struct Scene
{
    std::vector<float> P;
    mg::Pattern pat;
    bool run = false;          // internal sequencer running
    std::vector<Hit> hits;
    double seconds = 1.2;
    bool reverb = false;       // load the impulse response for the current reverb parameters first
};

Stereo render (const Scene& s, std::vector<std::array<int, 6>>* flashes = nullptr,
               const std::function<void (int, std::vector<float>&, mg::TransportIn&, bool&)>& perBlock = {})
{
    auto e = makeEngine (kSr, kBlock);
    auto P = s.P;
    if (s.reverb)
    {
        const auto& f = mg::pidx().fx[0];
        e->loadReverb (mg::Engine::makeReverbIR (kSr, P[(size_t) f.size], P[(size_t) f.decay], P[(size_t) f.damp], P[(size_t) f.diff], P[(size_t) f.er]));
        juce::Thread::sleep (250);   // the convolution engine swaps the impulse in on its background thread
    }
    const int total = (int) (s.seconds * kSr);
    Stereo out; out.L.assign ((size_t) total, 0.0f); out.R.assign ((size_t) total, 0.0f);
    mg::TransportIn tr; tr.bpm = P[(size_t) mg::pidx().mBpm];
    mg::Engine::Status st;
    bool run = s.run;
    for (int pos = 0; pos + kBlock <= total; pos += kBlock)
    {
        if (perBlock) perBlock (pos, P, tr, run);
        mg::Trigger trig[8]; int nt = 0;
        for (const auto& h : s.hits)
            if (h.at >= pos && h.at < pos + kBlock && nt < 8) trig[nt++] = { h.ch, h.vel, 0, h.gate, h.at - pos, -1 };
        e->process (out.L.data() + pos, out.R.data() + pos, kBlock, P.data(), s.pat, tr, trig, nt, run, st);
        if (flashes)
        {
            std::array<int, 6> f {};
            for (int c = 0; c < 6; ++c) { f[(size_t) c] = e->channels[c].flash ? 1 : 0; e->channels[c].flash = false; }
            flashes->push_back (f);
        }
    }
    return out;
}

void setP (std::vector<float>& P, const juce::String& id, float v)
{
    const int i = paramIndex (id);
    jassert (i >= 0);
    if (i >= 0) P[(size_t) i] = juce::jlimit (kParams[i].min, kParams[i].max, v);
}

mg::Pattern patternFrom (const juce::var& s)
{
    mg::Pattern pat;
    pat.steps = (int) s.getProperty ("steps", 16);
    for (int c = 0; c < 6; ++c)
    {
        const auto lane = s["seq"][c];
        pat.lanes[c].len = juce::jlimit (1, 64, (int) lane.getProperty ("len", 16));
        for (int k = 0; k < 64; ++k)
        {
            const auto x = lane["st"][k];
            pat.lanes[c].st[k] = { (float) (double) x.getProperty ("on", 0), (float) (double) x.getProperty ("vel", 0.8),
                                   (float) (double) x.getProperty ("p", 0), (float) (double) x.getProperty ("g", 0.5) };
        }
    }
    return pat;
}

/** The context in which parameter i is audible (e.g. LFO rate needs LFO depth, delay TIME needs SYNC off). */
Scene sceneFor (int i, const std::vector<float>& base, const mg::Pattern& pat)
{
    const auto& d = kParams[i];
    const juce::String key (d.key);
    Scene s; s.P = base; s.pat = pat;
    auto& P = s.P;
    // neutral start: no sends, all effects off
    for (int c = 0; c < 6; ++c) for (auto f : { "rev", "dly", "dst", "glt" }) setP (P, "c" + juce::String (c) + "_" + f, 0);
    for (auto f : { "rev", "dly", "dst", "glt" }) setP (P, juce::String ("fx_") + f + "_on", 0);

    auto chHits = [&] (int c) { s.hits = { { 0, c, 0.6f, 0.25 }, { (int) (0.6 * kSr), c, 0.6f, 0.25 } }; };
    auto allHits = [&] { for (int c = 0; c < 6; ++c) { s.hits.push_back ({ 0, c, 0.7f, 0.25 }); s.hits.push_back ({ (int) (0.5 * kSr), c, 0.7f, 0.25 }); } };

    if (d.kind == PK::voice)
    {
        const juce::String pre = d.ch == 5 ? "c5e" + juce::String (d.eng) + "_" : "c" + juce::String (d.ch) + "_";
        if (d.ch == 5) setP (P, "c5_eng", (float) d.eng);
        if (key == "lrate" || key == "lshape" || key == "ldest" || key == "ldep")
        {
            if (key != "ldep") setP (P, pre + "ldep", 0.8f);
            if (key != "ldest") setP (P, pre + "ldest", 1);
            setP (P, pre + "lpf", 1500); setP (P, pre + "lrate", key == "lrate" ? P[(size_t) i] : 9.0f);
        }
        if (key == "res") setP (P, pre + "lpf", 2000);
        if (key == "sus" || key == "rel") { setP (P, pre + "dec", 0.08f); setP (P, pre + "decay", 0.8f); }
        if (key == "rel") setP (P, pre + "sus", 0.6f);   // release only matters when something sustains
        chHits (d.ch);
        s.hits[0].gate = s.hits[1].gate = 0.35;
    }
    else if (d.kind == PK::mix)
    {
        const juce::String pre = "c" + juce::String (d.ch) + "_";
        if (key == "solo") allHits();
        else chHits (d.ch);
        if (key == "rev" || key == "dly" || key == "dst" || key == "glt")
        {
            setP (P, "fx_" + key + "_on", 1);
            if (key == "rev") s.reverb = true;
            if (key == "glt") { setP (P, "fx_glt_rate", 1); setP (P, "fx_glt_bits", 16); setP (P, "fx_glt_trig", 2); s.run = true; s.seconds = 2.0; }   // 8-bit crush rounds quiet sends to zero; INPUT trigger captures the hits themselves
        }
        if (key == "vin" || key == "tape") s.seconds = 1.0;
    }
    else if (d.kind == PK::engine) chHits (5);
    else if (d.kind == PK::master)
    {
        s.run = true; s.seconds = 2.0;
        if (key == "lim" || key == "ceil")
        {
            for (int c = 0; c < 6; ++c) setP (P, "c" + juce::String (c) + "_gain", 10);
            if (key == "lim") setP (P, "m_ceil", -12);
            else setP (P, "m_lim", 1);
        }
        if (key == "wid") { setP (P, "fx_dly_on", 1); setP (P, "fx_dly_pp", 1); for (int c = 0; c < 6; ++c) setP (P, "c" + juce::String (c) + "_dly", 0.5f); }
    }
    else if (d.kind == PK::fx || d.kind == PK::route)
    {
        s.run = true; s.seconds = 2.0;
        const juce::String f = d.kind == PK::route ? juce::String() : mg::state::fxName (d.fx);
        auto enable = [&] (const juce::String& fx) {
            setP (P, "fx_" + fx + "_on", 1);
            for (int c = 0; c < 6; ++c) setP (P, "c" + juce::String (c) + "_" + fx, 0.6f);
            if (fx == "rev") s.reverb = true;
            if (fx == "glt") setP (P, "fx_glt_rate", 1);
        };
        if (d.kind == PK::route) { for (auto fx : { "rev", "dly", "dst", "glt" }) enable (fx); }
        else
        {
            enable (f);
            if (f == "dly" && key == "time") setP (P, "fx_dly_sync", 0);
            if (f == "dly" && key == "div") setP (P, "fx_dly_sync", 1);
            if (f == "glt" && key == "rate") setP (P, "fx_glt_trig", 0);
            if (f == "glt" && key == "div") setP (P, "fx_glt_trig", 0);
            if (f == "glt" && key == "grain") setP (P, "fx_glt_buf", 600);
            if ((f == "dly" || f == "rev" || f == "dst" || f == "glt") && key != "mix" && key != "on") setP (P, "fx_" + f + "_mix", 1);
        }
    }
    return s;
}
} // namespace

int main (int argc, char** argv)
{
    Results R;
    if (argc < 2) { std::fprintf (stderr, "usage: magnetic_engine_tests default_state.json [report.md]\n"); return 2; }
    const auto state = loadJson (argv[1]);
    const juce::String report = argc > 2 && ! juce::String (argv[2]).startsWith ("--") ? argv[2] : "";
    juce::String only;   // --only=<text>: run only the parameter checks whose ID contains <text> (debugging)
    for (int a = 2; a < argc; ++a) if (juce::String (argv[a]).startsWith ("--only=")) only = juce::String (argv[a]).substring (7);
    R.check (state.isObject(), "setup", "default_state.json parses");
    const auto base = paramsFromState (state);
    const auto pat = patternFrom (state);

    //== 1. parameter table ===============================================================================
    {
        int bad = 0;
        std::set<std::string> ids;
        for (int i = 0; i < mg::kNumParams; ++i)
        {
            const auto& d = kParams[i];
            float v = 0;
            const bool has = mg::state::readParam (state, d, v);
            if (! (d.min < d.max) || ! ids.insert (d.id).second || (has && (v < d.min || v > d.max)) || (d.exp && d.min <= 0)) ++bad;
        }
        R.check (bad == 0, "params", juce::String (mg::kNumParams) + " parameters: unique IDs, min < max, defaults in range", juce::String (bad) + " bad");

        // state write/read round trip for every parameter at min, mid and max
        auto s = deepCopy (state);
        int rt = 0;
        for (int i = 0; i < mg::kNumParams; ++i)
            for (float n : { 0.0f, 0.5f, 1.0f })
            {
                const auto& d = kParams[i];
                float v = d.min + n * (d.max - d.min);
                if (d.step >= 1.0f) v = std::round (v);
                mg::state::writeParam (s, d, v);
                float back = -1e9f;
                if (! mg::state::readParam (s, d, back) || std::abs (back - v) > 1e-4f * (1 + std::abs (v))) ++rt;
            }
        R.check (rt == 0, "params", "state write/read round trip of every parameter (min, mid, max)", juce::String (rt) + " mismatches");
    }

    //== 2. determinism (needed for the audibility comparisons) ===========================================
    {
        Scene s; s.P = base; s.pat = pat; s.run = true; s.seconds = 1.5; s.reverb = true;
        const auto a = render (s), b = render (s);
        R.check (rmsDiff (a, b) == 0.0 && rms (a) > 1e-4, "engine", "two renders of the same state are bit-identical",
                 "rms " + juce::String (rms (a), 4) + ", diff " + juce::String (rmsDiff (a, b), 8));
        R.check (finite (a) && peakOf (a) < 1.01f, "engine", "factory preset 1 output finite and below 0 dBFS (safety clip)", "peak " + juce::String (peakOf (a), 3));
    }

    //== 3. every parameter changes the sound (min vs max in a context where it should be audible) ========
    {
        juce::StringArray quiet;
        int audible = 0;
        for (int i = 0; i < mg::kNumParams; ++i)
        {
            const auto& d = kParams[i];
            if (only.isNotEmpty() && ! juce::String (d.id).contains (only)) continue;
            auto s = sceneFor (i, base, pat);
            auto lo = s, hi = s;
            lo.P[(size_t) i] = d.min; hi.P[(size_t) i] = d.max;
            const auto a = render (lo), b = render (hi);
            const double rel = rmsDiff (a, b) / (rms (a) + rms (b) + 1e-12);
            const bool ok = finite (a) && finite (b) && peakOf (a) < 1.5f && peakOf (b) < 1.5f && rel > 1e-3;
            if (only.isNotEmpty()) std::printf ("  rms min %.6f  max %.6f  diff %.6f\n", rms (a), rms (b), rmsDiff (a, b));
            if (ok) ++audible;
            else quiet.add (d.id);
            R.check (ok, "dsp", juce::String (d.id) + " (" + d.name + ")",
                     "min " + juce::String (d.min, 3) + " vs max " + juce::String (d.max, 3) + ": difference " + juce::String (rel * 100, 2) + " %");
        }
        std::printf ("audible: %d / %d%s%s\n", audible, mg::kNumParams, quiet.isEmpty() ? "" : "  silent: ", quiet.joinIntoString (", ").toRawUTF8());
    }

    //== 4. sequencer =======================================================================================
    auto onsets = [] (const std::vector<std::array<int, 6>>& f, int ch) {
        std::vector<int> t; for (size_t b = 0; b < f.size(); ++b) if (f[b][(size_t) ch]) t.push_back ((int) b * kBlock); return t; };
    mg::Pattern kicks;   // kick on every 16th
    for (int k = 0; k < 64; ++k) kicks.lanes[0].st[k].on = 1;
    auto P120 = base; setP (P120, "m_bpm", 120); setP (P120, "m_swing", 0);

    {   // internal clock: 16th notes at 120 BPM = 6000 samples apart, first step on the first sample
        Scene s; s.P = P120; s.pat = kicks; s.run = true; s.seconds = 2.0;
        std::vector<std::array<int, 6>> fl; render (s, &fl);
        const auto t = onsets (fl, 0);
        bool ok = t.size() == 16 && t[0] == 0;
        int worst = 0;
        for (size_t k = 0; k < t.size(); ++k) worst = std::max (worst, std::abs (t[k] - (int) k * 6000));
        ok = ok && worst <= kBlock;
        R.check (ok, "sequencer", "START: internal clock fires 16 steps in 2 s at 120 BPM, starting at step 1",
                 juce::String ((int) t.size()) + " steps, max timing error " + juce::String (worst) + " samples");
    }
    {   // only the lanes that have steps play, each on its own voice
        mg::Pattern p; for (int c = 0; c < 6; ++c) p.lanes[c].st[c * 2].on = 1;
        Scene s; s.P = P120; s.pat = p; s.run = true; s.seconds = 1.9;
        std::vector<std::array<int, 6>> fl; render (s, &fl);
        bool ok = true; juce::String det;
        for (int c = 0; c < 6; ++c)
        {
            const auto t = onsets (fl, c);
            ok = ok && t.size() == 1 && std::abs (t[0] - c * 2 * 6000) <= kBlock;
            det << (c ? ", " : "") << (int) t.size();
        }
        R.check (ok, "sequencer", "each lane triggers only its own module (KICK..SYNTH) on the programmed step", "hits per lane: " + det);
    }
    {   // tempo change while running takes effect at once
        Scene s; s.P = P120; s.pat = kicks; s.run = true; s.seconds = 2.0;
        std::vector<std::array<int, 6>> fl;
        render (s, &fl, [] (int pos, std::vector<float>& P, mg::TransportIn& tr, bool&) {
            if (pos == 48000) { setP (P, "m_bpm", 60); tr.bpm = 60; } });
        const auto t = onsets (fl, 0);
        bool ok = t.size() >= 12;
        int before = 0, after = 0;
        for (size_t k = 1; k < t.size(); ++k) { const int d = t[k] - t[k - 1]; if (t[k] <= 48000) before = d; else after = d; }
        ok = ok && std::abs (before - 6000) <= kBlock && std::abs (after - 12000) <= kBlock;
        R.check (ok, "tempo", "tempo change while playing (120 -> 60 BPM) changes the step spacing immediately",
                 "spacing " + juce::String (before) + " -> " + juce::String (after) + " samples (expected 6000 -> 12000)");
    }
    for (double bpm : { 40.0, 90.0, 174.0, 240.0 })
    {
        auto P = base; setP (P, "m_bpm", (float) bpm); setP (P, "m_swing", 0);
        Scene s; s.P = P; s.pat = kicks; s.run = true; s.seconds = 1.5;
        std::vector<std::array<int, 6>> fl; render (s, &fl);
        const auto t = onsets (fl, 0);
        const double expect = 60.0 / bpm / 4.0 * kSr;
        const bool ok = t.size() >= 2 && std::abs ((t.back() - t.front()) / (double) (t.size() - 1) - expect) <= (double) kBlock / (double) (t.size() - 1) + 1.0;
        R.check (ok, "tempo", juce::String (bpm, 0) + " BPM: 16th-note spacing", juce::String (t.size() >= 2 ? (t.back() - t.front()) / (double) (t.size() - 1) : 0.0, 1)
                 + " samples (expected " + juce::String (expect, 1) + ")");
    }
    {   // swing delays every second 16th by swing * 1/8 beat
        auto P = P120; setP (P, "m_swing", 0.5f);
        Scene s; s.P = P; s.pat = kicks; s.run = true; s.seconds = 1.0;
        std::vector<std::array<int, 6>> fl; render (s, &fl);
        const auto t = onsets (fl, 0);
        const int expectOff = (int) (0.5 * 0.125 * 0.5 * kSr);   // 0.0625 beat at 120 BPM = 1500 samples
        const bool ok = t.size() >= 4 && std::abs (t[1] - (6000 + expectOff)) <= kBlock && std::abs (t[2] - 12000) <= kBlock;
        R.check (ok, "sequencer", "SWING 50 % delays the off-beat 16ths by 1/16 beat", t.size() >= 2 ? "step 2 at " + juce::String (t[1]) + " (expected " + juce::String (6000 + expectOff) + ")" : "no steps");
    }
    {   // STOP: no new steps; START again restarts from step 1
        Scene s; s.P = P120; s.pat = mg::Pattern(); s.pat.lanes[0].st[0].on = 1; s.pat.lanes[1].st[1].on = 1; s.run = true; s.seconds = 2.0;
        std::vector<std::array<int, 6>> fl;
        render (s, &fl, [] (int pos, std::vector<float>&, mg::TransportIn&, bool& run) {
            if (pos == 3008) run = false;          // stop after the first step
            if (pos == 40000) run = true; });       // start again
        const auto k = onsets (fl, 0), sn = onsets (fl, 1);
        const bool ok = k.size() == 2 && k[0] == 0 && std::abs (k[1] - 40000) <= kBlock && sn.size() == 1 && std::abs (sn[0] - 46000) <= kBlock;
        R.check (ok, "transport", "STOP halts the sequencer; START restarts from step 1",
                 "kick at " + juce::String (k.size() > 1 ? k[1] : -1) + ", snare at " + juce::String (sn.empty() ? -1 : sn[0]) + " (expected 40000, 46000)");
    }
    {   // lane length (polymeter): a 3-step lane repeats every 3 steps
        mg::Pattern p; p.lanes[2].len = 3; p.lanes[2].st[0].on = 1;
        Scene s; s.P = P120; s.pat = p; s.run = true; s.seconds = 1.1;
        std::vector<std::array<int, 6>> fl; render (s, &fl);
        const auto t = onsets (fl, 2);
        const bool ok = t.size() == 3 && std::abs (t[1] - 18000) <= kBlock && std::abs (t[2] - 36000) <= kBlock;
        R.check (ok, "sequencer", "lane length 3 repeats every 3 steps (polymeter)", juce::String ((int) t.size()) + " hits");
    }
    {   // 64-step pattern: step 40 plays on its 16th
        mg::Pattern p; p.steps = 64; p.lanes[4].len = 64; p.lanes[4].st[40].on = 1;
        Scene s; s.P = P120; s.pat = p; s.run = true; s.seconds = 5.2;
        std::vector<std::array<int, 6>> fl; render (s, &fl);
        const auto t = onsets (fl, 4);
        R.check (t.size() == 1 && std::abs (t[0] - 40 * 6000) <= kBlock, "sequencer", "64-step pattern: step 41 fires at its position", t.empty() ? "none" : juce::String (t[0]));
    }
    {   // host sync: follow the DAW's position and tempo, ignore the internal tempo
        mg::Pattern p; p.lanes[3].st[8].on = 1; p.lanes[3].st[12].on = 1;
        auto P = P120;
        Scene s; s.P = P; s.pat = p; s.run = false; s.seconds = 1.0;
        std::vector<std::array<int, 6>> fl;
        double ppq = 2.0 - 0.1;   // host starts just before beat 3 (step 9) at 100 BPM
        render (s, &fl, [&ppq] (int, std::vector<float>&, mg::TransportIn& tr, bool&) {
            tr.hostPlaying = true; tr.hasHostTempo = true; tr.bpm = 100; tr.ppq = ppq; ppq += kBlock * 100.0 / 60.0 / kSr; });
        const auto t = onsets (fl, 3);
        const int e1 = (int) std::round (0.1 * 60.0 / 100.0 * kSr), e2 = e1 + (int) std::round (1.0 * 60.0 / 100.0 * kSr);
        const bool ok = t.size() == 2 && std::abs (t[0] - e1) <= kBlock && std::abs (t[1] - e2) <= kBlock;
        R.check (ok, "host sync", "DAW transport: steps follow the host position (ppq) and host tempo (100 BPM)",
                 juce::String ((int) t.size()) + " hits at " + (t.size() == 2 ? juce::String (t[0]) + ", " + juce::String (t[1]) : juce::String()) + " (expected " + juce::String (e1) + ", " + juce::String (e2) + ")");
    }
    {   // host stopped: nothing plays even though a pattern is loaded
        Scene s; s.P = P120; s.pat = kicks; s.run = false; s.seconds = 0.5;
        std::vector<std::array<int, 6>> fl; render (s, &fl);
        R.check (onsets (fl, 0).empty(), "transport", "stopped transport: no sequencer steps", "");
    }
    {   // step velocity / pitch / gate reach the voice
        auto P = P120; setP (P, "c0_vel", 1);
        mg::Pattern a; a.lanes[0].st[0] = { 1, 1.0f, 0, 0.5f };
        mg::Pattern b = a; b.lanes[0].st[0].vel = 0.2f;
        Scene sa; sa.P = P; sa.pat = a; sa.run = true; sa.seconds = 0.12;
        Scene sb = sa; sb.pat = b;
        const double ra = rms (render (sa)), rb = rms (render (sb));
        R.check (ra > rb * 2, "sequencer", "step velocity 100 % vs 20 % (KICK VEL = 100 %)", "rms " + juce::String (ra, 4) + " vs " + juce::String (rb, 4));
        mg::Pattern c = a; c.lanes[0].st[0].p = 12;
        Scene sc = sa; sc.pat = c;
        R.check (rmsDiff (render (sa), render (sc)) > 1e-3, "sequencer", "step pitch +12 st changes the sound", "");
        auto Ps = P120; setP (Ps, "c5e0_sus", 0.8f); setP (Ps, "c5e0_dec", 0.05f); setP (Ps, "c5_eng", 0);
        mg::Pattern g1; g1.lanes[5].st[0] = { 1, 1, 0, 0.25f };
        mg::Pattern g2 = g1; g2.lanes[5].st[0].g = 3.0f;
        Scene s1; s1.P = Ps; s1.pat = g1; s1.run = true; s1.seconds = 0.12;   // only step 1 inside the window
        Scene s2 = s1; s2.pat = g2;
        R.check (rms (render (s2)) > rms (render (s1)) * 1.3, "sequencer", "step gate 3.0 holds the SYNTH longer than gate 0.25", "");
    }
    {   // pads / MIDI-style triggers and note-off
        Scene s; s.P = base; s.seconds = 0.3;
        for (int c = 0; c < 6; ++c) s.hits.push_back ({ c * 2000, c, 1.0f, 0.2 });
        std::vector<std::array<int, 6>> fl; render (s, &fl);
        bool ok = true;
        for (int c = 0; c < 6; ++c) { const auto t = onsets (fl, c); ok = ok && t.size() == 1 && std::abs (t[0] - c * 2000) <= kBlock; }
        R.check (ok, "pads", "pad / MIDI trigger plays the addressed module only", "");
        auto P = base; setP (P, "c5_eng", 3); setP (P, "c5e3_sus", 1); setP (P, "c5e3_rel", 0.05f);
        Scene held; held.P = P; held.seconds = 1.0; held.hits = { { 0, 5, 1.0f, 30.0 } };
        Scene rel = held; rel.hits.push_back ({ 9600, 5, 0.0f, 0 });   // note-off after 0.2 s
        Scene none = held; none.hits.clear();   // noise floor: master tape hiss
        const auto h = render (held), r = render (rel), z = render (none);
        double tailH = 0, tailR = 0, tailZ = 0;
        for (int i = 24000; i < 48000; ++i) { tailH += std::abs (h.L[(size_t) i]); tailR += std::abs (r.L[(size_t) i]); tailZ += std::abs (z.L[(size_t) i]); }
        tailH -= tailZ; tailR -= tailZ;
        R.check (tailH > 1.0 && tailR < tailH * 0.001, "pads", "MIDI note-off releases a held SYNTH note", "tail " + juce::String (tailH, 3) + " -> " + juce::String (tailR, 5));
    }
    {   // sample rates
        bool ok = true; juce::String det;
        for (double sr : { 44100.0, 48000.0, 96000.0 })
        {
            mg::hitRng() = mg::Rng (1);
            auto e = std::make_unique<mg::Engine>(); e->prepare (sr, 512);
            std::vector<float> L (512), Rr (512); mg::TransportIn tr; tr.bpm = 120; mg::Engine::Status st;
            double sum = 0; bool fin = true;
            for (int b = 0; b < (int) (sr / 512); ++b)
            {
                e->process (L.data(), Rr.data(), 512, base.data(), pat, tr, nullptr, 0, true, st);
                for (int i = 0; i < 512; ++i) { sum += std::abs (L[(size_t) i]); fin = fin && std::isfinite (L[(size_t) i]) && std::isfinite (Rr[(size_t) i]); }
            }
            ok = ok && fin && sum > 1.0; det << juce::String (sr / 1000.0, 1) << " kHz " << (fin && sum > 1.0 ? "ok " : "BAD ");
        }
        R.check (ok, "engine", "renders finite audio at 44.1, 48 and 96 kHz", det);
    }
    return R.finish ("MAGNETIC engine tests", report);
}
