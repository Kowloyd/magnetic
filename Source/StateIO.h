// Reading/writing host parameters inside the UI state object (the prototype's S).
#pragma once
#include <juce_core/juce_core.h>
#include "ParamTable.h"

namespace mg::state
{

inline const char* fxName (int f) { static const char* n[] = { "rev", "dly", "dst", "glt" }; return n[f]; }


/** Read the value of parameter `d` from a UI state object (the prototype's S). Returns false if missing. */
inline bool readParam (const juce::var& s, const ParamDef& d, float& out)
{
    juce::var v;
    switch (d.kind)
    {
        case PK::voice:  v = s["ch"][d.ch]["v"][d.ch == 5 ? d.eng : 0][d.key]; break;
        case PK::mix:    v = s["ch"][d.ch]["m"][d.key]; break;
        case PK::engine: v = s["ch"][5]["eng"]; break;
        case PK::master: v = s["m"][d.key]; break;
        case PK::fx:     v = s["fx"][fxName (d.fx)][d.key]; break;
        case PK::route:  { const auto m = s["route"]["mode"]; if (! m.isString()) return false; out = m.toString() == "chain" ? 1.0f : 0.0f; return true; }
    }
    if (v.isBool()) { out = (bool) v ? 1.0f : 0.0f; return true; }
    if (! (v.isInt() || v.isDouble() || v.isInt64())) return false;
    out = (float) (double) v;
    return std::isfinite (out);
}

inline void setProp (const juce::var& obj, const char* key, const juce::var& value)
{
    if (auto* o = obj.getDynamicObject()) o->setProperty (key, value);
}

inline void writeParam (const juce::var& s, const ParamDef& d, float value)
{
    const bool whole = d.step >= 1.0f;
    const juce::var v = whole ? juce::var ((int) std::lround (value)) : juce::var ((double) value);
    switch (d.kind)
    {
        case PK::voice:  setProp (s["ch"][d.ch]["v"][d.ch == 5 ? d.eng : 0], d.key, v); break;
        case PK::mix:    setProp (s["ch"][d.ch]["m"], d.key, v); break;
        case PK::engine: setProp (s["ch"][5], "eng", v); break;
        case PK::master: setProp (s["m"], d.key, v); break;
        case PK::fx:     setProp (s["fx"][fxName (d.fx)], d.key, v); break;
        case PK::route:  setProp (s["route"], "mode", value > 0.5f ? "chain" : "par"); break;
    }
}

inline juce::String formatValue (const ParamDef& d, float v)
{
    if (d.nOpts > 0)
    {
        const auto opts = juce::StringArray::fromTokens (d.opts, "|", "");
        return opts[juce::jlimit (0, opts.size() - 1, (int) std::lround (v))];
    }
    if (d.step >= 1.0f) return juce::String ((int) std::lround (v));
    return juce::String (v, std::abs (v) < 10 ? 3 : 1);
}
} // namespace mg::state
