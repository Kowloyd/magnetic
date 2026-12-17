#include "PluginEditor.h"
#include <BinaryData.h>
#include "AsciiHtml.h"

namespace
{
const char* mimeFor (const juce::String& name)
{
    if (name.endsWithIgnoreCase (".html")) return "text/html; charset=utf-8";
    if (name.endsWithIgnoreCase (".css")) return "text/css; charset=utf-8";
    if (name.endsWithIgnoreCase (".js")) return "text/javascript; charset=utf-8";
    if (name.endsWithIgnoreCase (".json")) return "application/json";
    if (name.endsWithIgnoreCase (".png")) return "image/png";
    if (name.endsWithIgnoreCase (".jpg")) return "image/jpeg";
    if (name.endsWithIgnoreCase (".woff2")) return "font/woff2";
    if (name.endsWithIgnoreCase (".svg")) return "image/svg+xml";
    return "application/octet-stream";
}

juce::File webViewDataFolder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
               .getChildFile ("fiftyONE3").getChildFile ("MAGNETIC").getChildFile ("WebView");
}
} // namespace

std::optional<juce::WebBrowserComponent::Resource> MagneticEditor::getResource (const juce::String& url)
{
    auto path = url.upToFirstOccurrenceOf ("?", false, false).fromLastOccurrenceOf ("/", false, false);
    if (path.isEmpty()) path = "index.html";
    for (int i = 0; i < BinaryData::namedResourceListSize; ++i)
    {
        if (path != BinaryData::originalFilenames[i]) continue;
        int size = 0;
        if (const auto* data = BinaryData::getNamedResource (BinaryData::namedResourceList[i], size))
        {
            std::string text (static_cast<const char*> (data), (size_t) size);
            if (path.endsWithIgnoreCase (".html")) text = mg::asciiHtml (text);   // see AsciiHtml.h
            std::vector<std::byte> bytes (text.size());
            std::memcpy (bytes.data(), text.data(), text.size());
            return juce::WebBrowserComponent::Resource { std::move (bytes), mimeFor (path) };
        }
    }
    return std::nullopt;
}

MagneticEditor::MagneticEditor (MagneticProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    seenGeneration = proc.stateGeneration.load();

    auto* init = new juce::DynamicObject();
    init->setProperty ("state", proc.getUiState());
    init->setProperty ("store", proc.storeAsVar());
    init->setProperty ("version", JucePlugin_VersionString);

    const auto options = juce::WebBrowserComponent::Options {}
        .withBackend (juce::WebBrowserComponent::Options::Backend::webview2)
        .withWinWebView2Options (juce::WebBrowserComponent::Options::WinWebView2 {}
                                     .withUserDataFolder (webViewDataFolder())
                                     .withBackgroundColour (juce::Colour (0xff0b0c0d))
                                     .withStatusBarDisabled())
        .withNativeIntegrationEnabled()
        .withKeepPageLoadedWhenBrowserIsHidden()
        .withInitialisationData ("magnetic", juce::var (init))
        .withEventListener ("mg", [this] (const juce::var& msg) { onUiMessage (msg); })
        .withResourceProvider ([] (const juce::String& url) { return getResource (url); });

    web = std::make_unique<juce::WebBrowserComponent> (options);
    addAndMakeVisible (*web);
    web->goToURL (juce::WebBrowserComponent::getResourceProviderRoot());

    // read the saved size first: setResizeLimits clamps the still 0 x 0 editor and resized() would overwrite it
    const int w = proc.editorW, h = proc.editorH;
    setResizable (true, true);
    setResizeLimits (960, 500, 3840, 2000);
    setSize (w, h);
    startTimerHz (30);
}

MagneticEditor::~MagneticEditor() { stopTimer(); }

void MagneticEditor::paint (juce::Graphics& g) { g.fillAll (juce::Colour (0xff0b0c0d)); }

void MagneticEditor::resized()
{
    if (web) web->setBounds (getLocalBounds());
    proc.editorW = getWidth();
    proc.editorH = getHeight();
}

void MagneticEditor::onUiMessage (const juce::var& msg)
{
    const auto t = msg["t"].toString();
    if (t == "p")             proc.applyUiParam (msg["id"].toString(), (float) (double) msg["v"]);
    else if (t == "state")    proc.applyUiState (msg["s"], (int) msg["seq"]);
    else if (t == "hit")      proc.uiTrigger ((int) msg["ch"], (float) (double) msg["vel"], (float) (double) msg["p"], (double) msg["g"]);
    else if (t == "transport") proc.setInternalRun ((int) msg["play"] != 0);
    else if (t == "store")    proc.storeSet (msg["k"].toString(), msg["v"]);
    else if (t == "ready")    ready = true;
}

void MagneticEditor::timerCallback()
{
    if (! ready || ! web) return;

    // the DAW loaded a project / preset: reload the whole interface state
    if (const int gen = proc.stateGeneration.load(); gen != seenGeneration)
    {
        seenGeneration = gen;
        int seq = 0;
        proc.collectParamDeltas (seq);
        auto* o = new juce::DynamicObject();
        o->setProperty ("t", "load");
        o->setProperty ("s", proc.getUiState());
        o->setProperty ("seq", seq);
        web->emitEventIfBrowserIsVisible ("mg", juce::var (o));
    }

    // host automation -> knobs
    int seq = 0;
    const auto deltas = proc.collectParamDeltas (seq);
    if (! deltas.isEmpty())
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("t", "params");
        o->setProperty ("seq", seq);
        o->setProperty ("list", deltas);
        web->emitEventIfBrowserIsVisible ("mg", juce::var (o));
    }

    // MIDI from the DAW track -> MIDI learn
    const auto midi = proc.drainMidiForUi();
    if (! midi.isEmpty())
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("t", "midi");
        o->setProperty ("list", midi);
        web->emitEventIfBrowserIsVisible ("mg", juce::var (o));
    }

    // transport, playhead, meters and scopes
    const auto m = proc.getMeter();
    auto* o = new juce::DynamicObject();
    o->setProperty ("t", "st");
    o->setProperty ("playing", m.playing ? 1 : 0);
    o->setProperty ("tick", (juce::int64) m.tick);
    o->setProperty ("bpm", m.bpm);
    o->setProperty ("host", m.host ? 1 : 0);
    o->setProperty ("ht", m.hostTempo ? 1 : 0);   // the DAW dictates the tempo: the GUI shows it and locks tempo editing
    o->setProperty ("fl", m.flash);
    juce::Array<juce::var> sc, pk;
    for (int c = 0; c < 6; ++c)
    {
        int pts[128], peak = 0;
        proc.getScope (c, pts, peak);
        juce::Array<juce::var> a;
        a.ensureStorageAllocated (128);
        for (int j = 0; j < 128; ++j) a.add (pts[j]);
        sc.add (juce::var (a));
        pk.add (peak);
    }
    o->setProperty ("sc", sc);
    o->setProperty ("pk", pk);
    int l = 0, r = 0;
    proc.getMasterPeaks (l, r);
    o->setProperty ("mL", l);
    o->setProperty ("mR", r);
    web->emitEventIfBrowserIsVisible ("mg", juce::var (o));
    ++frame;
}
