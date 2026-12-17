#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "Engine.h"

/** MAGNETIC plugin: host parameters, state, pattern hand-over to the audio thread and the GUI bridge data. */
class MagneticProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    MagneticProcessor();
    ~MagneticProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "MAGNETIC"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    //== GUI bridge (message thread) ==========================================
    /** Full UI state (the prototype's S object) with every parameter patched in. */
    juce::var getUiState();
    /** A whole state pushed by the UI: params that the UI changed are applied, plus the pattern. */
    void applyUiState (const juce::var& s, int seq);
    /** One control moved in the UI. */
    void applyUiParam (const juce::String& id, float value);
    /** Parameters changed by the host since the UI last heard about them. */
    juce::Array<juce::var> collectParamDeltas (int& seqOut);
    void uiTrigger (int ch, float vel, float pitch, double gate);
    void setInternalRun (bool run) { internalRun.store (run); }
    juce::var storeAsVar() const;
    void storeSet (const juce::String& key, const juce::var& value);
    juce::Array<juce::var> drainMidiForUi();

    struct Meter { bool playing; long tick; double bpm; bool host; int flash; bool hostTempo; };
    Meter getMeter();
    void getScope (int ch, int* out128, int& peak);
    void getMasterPeaks (int& l, int& r);

    /** Bumped when the DAW loads a state, so an open editor reloads it. */
    std::atomic<int> stateGeneration { 0 };
    int editorW = 1600, editorH = 834;   // GUI is laid out at 1920 x 1000 and scales to the window

    juce::AudioProcessorValueTreeState apvts;

private:
    void timerCallback() override;
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void setParamReal (int i, float v);
    void loadPatternFromVar (const juce::var& s);
    void refreshReverbIfNeeded (bool force);
    void closeIdleGestures();

    mg::Engine engine;
    std::vector<std::atomic<float>*> raw;
    std::vector<juce::RangedAudioParameter*> params;
    float P[mg::kNumParams] {};

    // pattern hand-over
    juce::SpinLock patLock;
    mg::Pattern pendingPattern, audioPattern;
    std::atomic<bool> patternDirty { true };

    // GUI -> audio triggers
    juce::AbstractFifo trigFifo { 64 };
    std::array<mg::Trigger, 64> trigBuf;
    // audio -> GUI midi (3 bytes packed)
    juce::AbstractFifo midiFifo { 256 };
    std::array<juce::uint32, 256> midiBuf;

    std::atomic<bool> internalRun { false };
    std::atomic<bool> stPlaying { false }, stHost { false }, stHostTempo { false };
    std::atomic<long> stTick { -1 };
    std::atomic<double> stBpm { 120 };
    std::atomic<int> flashBits { 0 };

    // message-thread bookkeeping
    juce::var uiState;
    std::vector<float> uiKnown;          // value the UI is known to show, per param
    std::vector<int> deltaSeq;           // seq of the delta batch that last carried each param
    std::vector<juce::uint32> gestureTime;
    std::vector<bool> gestureOpen;
    int seqCounter = 0;
    float revLast[5] { -1, -1, -1, -1, -1 };
    juce::uint32 revChangedAt = 0;
    bool revPending = false;
    double sampleRateNow = 0;

    juce::File storeFile() const;
    juce::var store;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MagneticProcessor)
};
