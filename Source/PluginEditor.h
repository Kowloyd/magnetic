#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
#include "PluginProcessor.h"

/** Shows the MAGNETIC HTML interface (ui/) in a native web view and bridges it to the processor. */
class MagneticEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit MagneticEditor (MagneticProcessor&);
    ~MagneticEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void onUiMessage (const juce::var& msg);
    static std::optional<juce::WebBrowserComponent::Resource> getResource (const juce::String& url);

    MagneticProcessor& proc;
    std::unique_ptr<juce::WebBrowserComponent> web;
    int seenGeneration = 0;
    bool ready = false;
    int frame = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MagneticEditor)
};
