#include "PluginProcessor.h"
#if ! MAGNETIC_HEADLESS
 #include "PluginEditor.h"
#endif
#include <BinaryData.h>
#include "StateIO.h"

using namespace mg;

using namespace mg::state;

namespace
{
juce::var defaultState()
{
    static const juce::var s = juce::JSON::parse (juce::String::fromUTF8 (BinaryData::default_state_json, BinaryData::default_state_jsonSize));
    return s;
}
} // namespace

//==============================================================================
MagneticProcessor::MagneticProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "MAGNETIC", createLayout())
{
    for (int i = 0; i < kNumParams; ++i)
    {
        raw.push_back (apvts.getRawParameterValue (kParams[i].id));
        params.push_back (apvts.getParameter (kParams[i].id));
    }
    uiState = juce::JSON::parse (juce::JSON::toString (defaultState()));   // deep copy
    uiKnown.assign (kNumParams, 0.0f);
    deltaSeq.assign (kNumParams, 0);
    gestureTime.assign (kNumParams, 0);
    gestureOpen.assign (kNumParams, false);
    for (int i = 0; i < kNumParams; ++i) uiKnown[(size_t) i] = raw[(size_t) i]->load();
    loadPatternFromVar (uiState);

    store = juce::JSON::parse (storeFile());
    if (! store.isObject()) store = juce::var (new juce::DynamicObject());
    startTimerHz (10);
}

MagneticProcessor::~MagneticProcessor() { stopTimer(); }

juce::AudioProcessorValueTreeState::ParameterLayout MagneticProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    const auto def = defaultState();
    for (int i = 0; i < kNumParams; ++i)
    {
        const auto& d = kParams[i];
        juce::NormalisableRange<float> range;
        if (d.exp)
            range = juce::NormalisableRange<float> (d.min, d.max,
                [] (float s, float e, float n) { return s * std::pow (e / s, n); },
                [] (float s, float e, float v) { return std::log (v / s) / std::log (e / s); });
        else
            range = juce::NormalisableRange<float> (d.min, d.max, d.step);
        float dv = d.min;
        if (! readParam (def, d, dv)) dv = d.kind == PK::fx && juce::String (d.key) == "on" ? 1.0f : d.min;
        dv = juce::jlimit (d.min, d.max, dv);
        const ParamDef* dp = &kParams[i];
        auto attrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction ([dp] (float v, int) { return formatValue (*dp, v); });
        layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { d.id, 1 }, d.name, range, dv, attrs));
    }
    return layout;
}

//==============================================================================
bool MagneticProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void MagneticProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.prepare (sampleRate, samplesPerBlock);
    setLatencySamples (engine.latencySamples());
    const bool srChanged = sampleRate != sampleRateNow;
    sampleRateNow = sampleRate;
    refreshReverbIfNeeded (srChanged || revLast[0] < 0);
}

void MagneticProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    for (int i = 0; i < kNumParams; ++i) P[i] = raw[(size_t) i]->load (std::memory_order_relaxed);

    if (patternDirty.load())
    {
        const juce::SpinLock::ScopedTryLockType tl (patLock);
        if (tl.isLocked()) { audioPattern = pendingPattern; patternDirty.store (false); }
    }

    // triggers: GUI pads + MIDI notes
    Trigger trig[96];
    int nt = 0;
    {
        const auto scope = trigFifo.read (trigFifo.getNumReady());
        for (int i = 0; i < scope.blockSize1 && nt < 32; ++i) trig[nt++] = trigBuf[(size_t) (scope.startIndex1 + i)];
        for (int i = 0; i < scope.blockSize2 && nt < 32; ++i) trig[nt++] = trigBuf[(size_t) (scope.startIndex2 + i)];
    }
    for (const auto meta : midi)
    {
        const auto m = meta.getMessage();
        const int off = juce::jlimit (0, juce::jmax (0, n - 1), meta.samplePosition);
        if (m.isNoteOn() && nt < 96)
        {
            const int note = m.getNoteNumber();
            int ch = -1; float pitch = 0; double gate = 0.2;
            switch (note)
            {
                case 36: ch = 0; break;
                case 38: case 40: ch = 1; break;
                case 42: case 44: case 46: ch = 2; break;
                case 37: case 39: ch = 3; break;
                case 41: case 43: case 45: case 47: ch = 4; break;
                default: if (note >= 48) { ch = 5; pitch = (float) (note - 48); gate = 30.0; }
            }
            if (ch >= 0) trig[nt++] = { ch, m.getFloatVelocity(), pitch, gate, off, note };
        }
        else if (m.isNoteOff() && m.getNoteNumber() >= 48 && nt < 96)
            trig[nt++] = { 5, 0.0f, 0, 0, off, m.getNoteNumber() };

        if (m.isController() || m.isNoteOnOrOff() || m.isPitchWheel())
        {
            const auto* d = m.getRawData();
            const juce::uint32 packed = (juce::uint32) d[0] | ((juce::uint32) (m.getRawDataSize() > 1 ? d[1] : 0) << 8)
                                      | ((juce::uint32) (m.getRawDataSize() > 2 ? d[2] : 0) << 16);
            const auto w = midiFifo.write (1);
            if (w.blockSize1 > 0) midiBuf[(size_t) w.startIndex1] = packed;
        }
    }
    midi.clear();

    TransportIn tr;
    if (auto* ph = getPlayHead())
        if (const auto pos = ph->getPosition())
        {
            tr.hostPlaying = pos->getIsPlaying();
            if (const auto b = pos->getBpm()) { tr.bpm = *b; tr.hasHostTempo = true; }
            if (const auto q = pos->getPpqPosition()) tr.ppq = *q;
            else if (tr.hostPlaying) tr.hostPlaying = false;   // cannot follow a transport without a position
        }

    Engine::Status st;
    auto* L = buffer.getWritePointer (0);
    auto* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : L;
    engine.process (L, R, n, P, audioPattern, tr, trig, nt, internalRun.load(), st);
    for (int c = 2; c < buffer.getNumChannels(); ++c) buffer.clear (c, 0, n);

    int bits = 0;
    for (int c = 0; c < 6; ++c) if (engine.channels[c].flash) { bits |= 1 << c; engine.channels[c].flash = false; }
    flashBits.fetch_or (bits);
    stPlaying.store (st.playing); stTick.store (st.tick); stBpm.store (st.bpm); stHost.store (st.host); stHostTempo.store (tr.hasHostTempo);
    if (tr.hostPlaying) internalRun.store (false);   // the DAW took over the transport
}

//==============================================================================
void MagneticProcessor::setParamReal (int i, float v)
{
    auto* p = params[(size_t) i];
    const float norm = p->convertTo0to1 (juce::jlimit (kParams[i].min, kParams[i].max, v));
    if (std::abs (p->getValue() - norm) < 1e-7f) return;
    if (! gestureOpen[(size_t) i]) { p->beginChangeGesture(); gestureOpen[(size_t) i] = true; }
    p->setValueNotifyingHost (norm);
    gestureTime[(size_t) i] = juce::Time::getMillisecondCounter();
}

void MagneticProcessor::closeIdleGestures()
{
    const auto now = juce::Time::getMillisecondCounter();
    for (int i = 0; i < kNumParams; ++i)
        if (gestureOpen[(size_t) i] && now - gestureTime[(size_t) i] > 300)
        {
            params[(size_t) i]->endChangeGesture();
            gestureOpen[(size_t) i] = false;
        }
}

void MagneticProcessor::loadPatternFromVar (const juce::var& s)
{
    Pattern p;
    const int steps = (int) s.getProperty ("steps", 16);
    p.steps = (steps == 32 || steps == 64) ? steps : 16;
    const auto seq = s["seq"];
    for (int c = 0; c < 6; ++c)
    {
        const auto lane = seq[c];
        auto& L = p.lanes[c];
        L.len = juce::jlimit (1, 64, (int) lane.getProperty ("len", p.steps));
        const auto st = lane["st"];
        for (int k = 0; k < 64; ++k)
        {
            const auto x = st[k];
            if (! x.isObject()) continue;
            L.st[k].on = (float) (double) x.getProperty ("on", 0);
            L.st[k].vel = juce::jlimit (0.0f, 1.0f, (float) (double) x.getProperty ("vel", 0.8));
            L.st[k].p = juce::jlimit (-24.0f, 24.0f, (float) (double) x.getProperty ("p", 0));
            L.st[k].g = juce::jlimit (0.05f, 4.0f, (float) (double) x.getProperty ("g", 0.5));
        }
    }
    const auto order = s["route"]["order"];
    if (order.isArray() && order.size() == 4)
        for (int j = 0; j < 4; ++j)
        {
            const auto nm = order[j].toString();
            for (int f = 0; f < 4; ++f) if (nm == fxName (f)) p.order[j] = f;
        }
    const juce::SpinLock::ScopedLockType sl (patLock);
    pendingPattern = p;
    patternDirty.store (true);
}

juce::var MagneticProcessor::getUiState()
{
    for (int i = 0; i < kNumParams; ++i)
    {
        const float v = raw[(size_t) i]->load();
        writeParam (uiState, kParams[i], v);
        uiKnown[(size_t) i] = v;
    }
    return uiState;
}

void MagneticProcessor::applyUiState (const juce::var& s, int seq)
{
    if (! s.isObject() || ! s["ch"].isArray() || s["ch"].size() != 6 || ! s["seq"].isArray()) return;
    uiState = s;
    for (int i = 0; i < kNumParams; ++i)
    {
        float v;
        if (! readParam (s, kParams[i], v)) continue;
        if (seq < deltaSeq[(size_t) i]) continue;                    // stale: host moved it after this was sent
        if (std::abs (v - uiKnown[(size_t) i]) <= 1e-6f * (1 + std::abs (v))) continue;   // UI did not change it
        uiKnown[(size_t) i] = v;
        setParamReal (i, v);
    }
    loadPatternFromVar (s);
}

void MagneticProcessor::applyUiParam (const juce::String& id, float value)
{
    if (auto* p = apvts.getParameter (id))
        for (int i = 0; i < kNumParams; ++i)
            if (params[(size_t) i] == p) { uiKnown[(size_t) i] = value; setParamReal (i, value); writeParam (uiState, kParams[i], value); return; }
}

juce::Array<juce::var> MagneticProcessor::collectParamDeltas (int& seqOut)
{
    juce::Array<juce::var> list;
    std::vector<int> changed;
    for (int i = 0; i < kNumParams; ++i)
    {
        const float v = raw[(size_t) i]->load();
        if (std::abs (v - uiKnown[(size_t) i]) <= 1e-5f * (1 + std::abs (v))) continue;
        uiKnown[(size_t) i] = v;
        changed.push_back (i);
        juce::Array<juce::var> pair { juce::var (kParams[i].id), juce::var ((double) v) };
        list.add (juce::var (pair));
    }
    if (! changed.empty())
    {
        ++seqCounter;
        for (int i : changed) deltaSeq[(size_t) i] = seqCounter;
    }
    seqOut = seqCounter;
    return list;
}

void MagneticProcessor::uiTrigger (int ch, float vel, float pitch, double gate)
{
    if (ch < 0 || ch > 5) return;
    const auto w = trigFifo.write (1);
    if (w.blockSize1 > 0) trigBuf[(size_t) w.startIndex1] = { ch, juce::jlimit (0.01f, 1.0f, vel), pitch, juce::jlimit (0.01, 30.0, gate), 0, -1 };
}

juce::Array<juce::var> MagneticProcessor::drainMidiForUi()
{
    juce::Array<juce::var> out;
    const auto r = midiFifo.read (midiFifo.getNumReady());
    auto add = [&] (juce::uint32 p) {
        juce::Array<juce::var> d { (int) (p & 0xff), (int) ((p >> 8) & 0xff), (int) ((p >> 16) & 0xff) };
        out.add (juce::var (d));
    };
    for (int i = 0; i < r.blockSize1; ++i) add (midiBuf[(size_t) (r.startIndex1 + i)]);
    for (int i = 0; i < r.blockSize2; ++i) add (midiBuf[(size_t) (r.startIndex2 + i)]);
    return out;
}

MagneticProcessor::Meter MagneticProcessor::getMeter()
{
    return { stPlaying.load(), stTick.load(), stBpm.load(), stHost.load(), flashBits.exchange (0), stHostTempo.load() };
}

void MagneticProcessor::getScope (int ch, int* out128, int& peak)
{
    const auto& c = engine.channels[ch];
    const int w = c.scopeW;
    for (int j = 0; j < 128; ++j)
        out128[j] = (int) std::lround (juce::jlimit (-1.0f, 1.0f, c.scope[(w + j * 4) & 511]) * 1000.0f);
    peak = (int) std::lround (juce::jlimit (0.0f, 1.0f, c.peak) * 1000.0f);
}

void MagneticProcessor::getMasterPeaks (int& l, int& r)
{
    l = (int) std::lround (juce::jlimit (0.0f, 1.0f, engine.masterPeak[0]) * 1000.0f);
    r = (int) std::lround (juce::jlimit (0.0f, 1.0f, engine.masterPeak[1]) * 1000.0f);
}

//==============================================================================
juce::File MagneticProcessor::storeFile() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
               .getChildFile ("fiftyONE3").getChildFile ("MAGNETIC").getChildFile ("user-data.json");
}

juce::var MagneticProcessor::storeAsVar() const { return store; }

void MagneticProcessor::storeSet (const juce::String& key, const juce::var& value)
{
    if (! key.startsWith ("magnetic.")) return;
    if (auto* o = store.getDynamicObject())
    {
        if (value.isVoid() || value.isUndefined()) o->removeProperty (key);
        else o->setProperty (key, value.toString());
    }
    const auto f = storeFile();
    f.getParentDirectory().createDirectory();
    f.replaceWithText (juce::JSON::toString (store));
}

//==============================================================================
void MagneticProcessor::refreshReverbIfNeeded (bool force)
{
    const auto& f = pidx().fx[0];
    const float now[5] = { raw[(size_t) f.size]->load(), raw[(size_t) f.decay]->load(), raw[(size_t) f.damp]->load(),
                           raw[(size_t) f.diff]->load(), raw[(size_t) f.er]->load() };
    bool changed = false;
    for (int i = 0; i < 5; ++i) changed |= now[i] != revLast[i];
    if (changed) { std::copy (now, now + 5, revLast); revChangedAt = juce::Time::getMillisecondCounter(); revPending = true; }
    if (sampleRateNow <= 0) return;
    if (force || (revPending && juce::Time::getMillisecondCounter() - revChangedAt > 140))
    {
        revPending = false;
        engine.loadReverb (Engine::makeReverbIR (sampleRateNow, now[0], now[1], now[2], now[3], now[4]));
    }
}

void MagneticProcessor::timerCallback()
{
    refreshReverbIfNeeded (false);
    closeIdleGestures();
}

//==============================================================================
void MagneticProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("format", "magnetic-1");
    o->setProperty ("state", getUiState());
    o->setProperty ("w", editorW);
    o->setProperty ("h", editorH);
    juce::MemoryOutputStream out (dest, false);
    out << juce::JSON::toString (juce::var (o), true);
}

void MagneticProcessor::setStateInformation (const void* data, int size)
{
    const auto text = juce::String::fromUTF8 (static_cast<const char*> (data), size);
    const auto root = juce::JSON::parse (text);
    const auto s = root["state"];
    if (! s.isObject() || ! s["ch"].isArray() || s["ch"].size() != 6) return;
    uiState = s;
    for (int i = 0; i < kNumParams; ++i)
    {
        float v;
        if (! readParam (s, kParams[i], v)) continue;
        auto* p = params[(size_t) i];
        p->setValueNotifyingHost (p->convertTo0to1 (juce::jlimit (kParams[i].min, kParams[i].max, v)));
        uiKnown[(size_t) i] = raw[(size_t) i]->load();
    }
    loadPatternFromVar (s);
    editorW = juce::jlimit (960, 4000, (int) root.getProperty ("w", editorW));
    editorH = juce::jlimit (500, 3000, (int) root.getProperty ("h", editorH));
    ++stateGeneration;
}

#if MAGNETIC_HEADLESS   // the automated tests build the processor without the WebView editor
juce::AudioProcessorEditor* MagneticProcessor::createEditor() { return nullptr; }
#else
juce::AudioProcessorEditor* MagneticProcessor::createEditor() { return new MagneticEditor (*this); }
#endif

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MagneticProcessor(); }
