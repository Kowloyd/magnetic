// magnetic_render: renders a MAGNETIC state (preset JSON) through the plugin's audio engine to a WAV file.
// Used for testing the DSP without a DAW.
//   magnetic_render <state.json> <out.wav> [seconds=8] [sampleRate=48000] [hit=<channel>]
// With hit=<n> only channel n is triggered once at t=0 (no sequencer).
#include <juce_audio_formats/juce_audio_formats.h>
#include "../../Source/Engine.h"
#include "../../Source/StateIO.h"

int main (int argc, char** argv)
{
    if (argc < 3) { std::fprintf (stderr, "usage: magnetic_render state.json out.wav [seconds] [rate] [hit=N]\n"); return 1; }
    const auto state = juce::JSON::parse (juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]));
    if (! state.isObject()) { std::fprintf (stderr, "cannot parse %s\n", argv[1]); return 1; }
    const double seconds = argc > 3 ? std::atof (argv[3]) : 8.0;
    const double sr = argc > 4 ? std::atof (argv[4]) : 48000.0;
    int hitOnly = -1;
    for (int i = 3; i < argc; ++i) if (juce::String (argv[i]).startsWith ("hit=")) hitOnly = juce::String (argv[i]).substring (4).getIntValue();

    float P[mg::kNumParams];
    for (int i = 0; i < mg::kNumParams; ++i)
    {
        float v = mg::kParams[i].min;
        if (! mg::state::readParam (state, mg::kParams[i], v)) v = juce::String (mg::kParams[i].key) == "on" ? 1.0f : mg::kParams[i].min;
        P[i] = juce::jlimit (mg::kParams[i].min, mg::kParams[i].max, v);
    }
    mg::Pattern pat;
    pat.steps = (int) state.getProperty ("steps", 16);
    for (int c = 0; c < 6; ++c)
    {
        const auto lane = state["seq"][c];
        pat.lanes[c].len = juce::jlimit (1, 64, (int) lane.getProperty ("len", 16));
        for (int k = 0; k < 64; ++k)
        {
            const auto x = lane["st"][k];
            pat.lanes[c].st[k] = { (float) (double) x.getProperty ("on", 0), (float) (double) x.getProperty ("vel", 0.8),
                                   (float) (double) x.getProperty ("p", 0), (float) (double) x.getProperty ("g", 0.5) };
        }
    }
    const auto order = state["route"]["order"];
    for (int j = 0; j < 4 && order.isArray(); ++j)
        for (int f = 0; f < 4; ++f) if (order[j].toString() == mg::state::fxName (f)) pat.order[j] = f;

    const int block = 480, total = (int) (seconds * sr);
    juce::AudioBuffer<float> out (2, total + block);
    auto engine = std::make_unique<mg::Engine>();
    engine->prepare (sr, block);
    const auto& rf = mg::pidx().fx[0];
    engine->loadReverb (mg::Engine::makeReverbIR (sr, P[rf.size], P[rf.decay], P[rf.damp], P[rf.diff], P[rf.er]));
    juce::Thread::sleep (300);   // let the convolution engine pick up the impulse response

    mg::TransportIn tr;
    tr.bpm = P[mg::pidx().mBpm];
    mg::Engine::Status st;
    float peak = 0; double sum = 0; bool bad = false;
    for (int pos = 0; pos < total; pos += block)
    {
        mg::Trigger t { hitOnly, 1.0f, 0, 0.2, 0, -1 };
        const bool fireHit = hitOnly >= 0 && pos == 0;
        engine->process (out.getWritePointer (0, pos), out.getWritePointer (1, pos), block, P, pat, tr, fireHit ? &t : nullptr,
                         fireHit ? 1 : 0, hitOnly < 0, st);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < block; ++i)
            {
                const float s = out.getSample (c, pos + i);
                if (! std::isfinite (s)) bad = true;
                peak = std::max (peak, std::abs (s)); sum += (double) s * s;
            }
    }
    out.setSize (2, total, true);
    const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]);
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os (file.createOutputStream().release());
    if (auto* w = wav.createWriterFor (os.get(), sr, 2, 24, {}, 0))
    {
        os.release();
        std::unique_ptr<juce::AudioFormatWriter> writer (w);
        writer->writeFromAudioSampleBuffer (out, 0, total);
    }
    std::printf ("%s: peak %.3f rms %.4f%s\n", argv[2], peak, std::sqrt (sum / (2.0 * total)), bad ? " NON-FINITE!" : "");
    return bad ? 2 : 0;
}
