// MAGNETIC – audio engine: 6 channel strips, 4 send FX, master chain and the step sequencer.
// Port of the Web Audio graph in ui/index.html (initAudio / applyCh / applyFx / glitch / sched).
#pragma once
#include "Voices.h"
#include "ParamTable.h"
#include <juce_dsp/juce_dsp.h>
#include <atomic>
#include <cstring>
#include <string>

namespace mg
{
//==============================================================================
/** Indices into the flat parameter array, resolved once from kParams. */
struct ParamIndex
{
    enum V { wave, pitch, decay, chr, mod, atk, dec, sus, rel, vel, hpf, lpf, res, lrate, ldep, lshape, ldest, numV };
    enum M { low, mid, high, gain, rev, dly, dst, glt, vol, mute, solo, vin, tape, numM };
    int voice[6][6][numV] {};
    int mix[6][numM] {};
    int eng = -1, route = -1;
    int mVol = -1, mOut = -1, mLim = -1, mCeil = -1, mWid = -1, mBpm = -1, mSwing = -1;
    struct Fx { int send = -1, ret = -1, mix = -1, lc = -1, hc = -1, wid = -1, on = -1;
                int size = -1, decay = -1, pre = -1, damp = -1, diff = -1, er = -1;                       // rev
                int time = -1, sync = -1, div = -1, fb = -1, off = -1, pp = -1, filt = -1, mod = -1;       // dly (+glt filt/fb/div)
                int drive = -1, tone = -1, bias = -1, sym = -1, clip = -1, sat = -1, outg = -1;            // dst
                int rate = -1, trig = -1, rand = -1, rep = -1, buf = -1, grain = -1, pitch = -1, revp = -1, bits = -1, srr = -1; } fx[4];

    static int vIndex (const std::string& k)
    {
        static const char* n[] = { "wave","pitch","decay","char","mod","atk","dec","sus","rel","vel","hpf","lpf","res","lrate","ldep","lshape","ldest" };
        for (int i = 0; i < numV; ++i) if (k == n[i]) return i;
        return -1;
    }
    static int mIndex (const std::string& k)
    {
        static const char* n[] = { "low","mid","high","gain","rev","dly","dst","glt","vol","mute","solo","vin","tape" };
        for (int i = 0; i < numM; ++i) if (k == n[i]) return i;
        return -1;
    }
    ParamIndex()
    {
        for (int i = 0; i < kNumParams; ++i)
        {
            const auto& p = kParams[i];
            const std::string k = p.key;
            switch (p.kind)
            {
                case PK::voice:
                    if (p.ch < 5) for (int e = 0; e < 6; ++e) voice[p.ch][e][vIndex (k)] = i;
                    else voice[5][p.eng][vIndex (k)] = i;
                    break;
                case PK::mix: mix[p.ch][mIndex (k)] = i; break;
                case PK::engine: eng = i; break;
                case PK::route: route = i; break;
                case PK::master:
                    if (k == "vol") mVol = i; else if (k == "out") mOut = i; else if (k == "lim") mLim = i; else if (k == "ceil") mCeil = i;
                    else if (k == "wid") mWid = i; else if (k == "bpm") mBpm = i; else if (k == "swing") mSwing = i;
                    break;
                case PK::fx:
                {
                    auto& f = fx[p.fx];
                    int* slot = nullptr;
                    #define MG_F(name) if (k == #name) slot = &f.name;
                    MG_F(send) MG_F(ret) MG_F(mix) MG_F(lc) MG_F(hc) MG_F(wid) MG_F(on) MG_F(size) MG_F(decay) MG_F(pre) MG_F(damp)
                    MG_F(diff) MG_F(er) MG_F(time) MG_F(sync) MG_F(div) MG_F(fb) MG_F(off) MG_F(pp) MG_F(filt) MG_F(mod) MG_F(drive)
                    MG_F(tone) MG_F(bias) MG_F(sym) MG_F(clip) MG_F(sat) MG_F(outg) MG_F(rate) MG_F(trig) MG_F(rand) MG_F(rep) MG_F(buf)
                    MG_F(grain) MG_F(pitch) MG_F(revp) MG_F(bits) MG_F(srr)
                    #undef MG_F
                    if (slot) *slot = i;
                    break;
                }
            }
        }
    }
};
inline const ParamIndex& pidx() { static const ParamIndex p; return p; }

/** Note divisions used by delay sync and glitch clock, in beats. */
inline double divBeats (int d)
{
    static const double b[13] = { 4.0/64, 4.0/32, 4.0/16*2/3, 4.0/16, 4.0/16*1.5, 4.0/8*2/3, 4.0/8, 4.0/8*1.5, 4.0/4*2/3, 4.0/4, 4.0/4*1.5, 4.0/2, 4.0 };
    return b[std::clamp (d, 0, 12)];
}

//==============================================================================
struct Step { float on = 0, vel = 0.8f, p = 0, g = 0.5f; };
struct Lane { int len = 16; Step st[64]; };
/** Everything that is not a host parameter: the pattern and the FX chain order. */
struct Pattern
{
    int steps = 16;
    Lane lanes[6];
    int order[4] = { 2, 3, 1, 0 };   // dst, glt, dly, rev
};

struct TransportIn
{
    bool hostPlaying = false;
    double ppq = 0, bpm = 120;
    bool hasHostTempo = false;
};

/** Messages from the GUI / MIDI to the audio thread. */
struct Trigger { int ch; float vel; float pitch; double gate; int sampleOffset; int note; };

//==============================================================================
class Channel
{
public:
    void prepare (double sampleRate)
    {
        sr = (float) sampleRate;
        hp.set (Biquad::HP, 20, 0.7f, 0, sr); lp.b.set (Biquad::LP, 18000, 0.7f, 0, sr);
        eqL.set (Biquad::LS, 120, 1, 0, sr); eqM.set (Biquad::PK, 1400, 0.8f, 0, sr); eqH.set (Biquad::HS, 7000, 1, 0, sr);
        tBump.set (Biquad::LS, 90, 1, 3, sr); tHs.set (Biquad::HS, 8500, 1, -6, sr);
        tDelay.init ((size_t) (sampleRate * 0.05) + 4);
        wowF = 0.5 + hitRng().uni() * 0.3; flF = 6 + hitRng().uni();
        vHp.set (Biquad::HP, 50, 1, 0, sr); vLp.set (Biquad::LP, 10500, 1, 0, sr);
        crk.start (0.85 + hitRng().uni() * 0.3); crHp.set (Biquad::HP, 900, 1, 0, sr); ruLp.set (Biquad::LP, 35, 1, 0, sr);
        for (auto* s : { &sHp, &sLp, &sRes, &sLow, &sMid, &sHigh, &sTrim, &sMk, &sVol, &sCa, &sTin, &sTout, &sVa, &sVin, &sCr, &sRu, &sTremB, &sLfoA,
                         &sSend[0], &sSend[1], &sSend[2], &sSend[3] })
            s->setup (sampleRate, 0.015);
        first = true;
        for (auto& v : voices) v.active = false;
    }

    /** Pull this block's parameter targets (prototype: applyCh). */
    void update (const float* P, int ci, int eng, bool anySolo)
    {
        const auto& I = pidx();
        const int* vi = I.voice[ci][ci == 5 ? eng : 0];
        const int* mi = I.mix[ci];
        auto v = [&] (int k) { return P[vi[k]]; };
        auto m = [&] (int k) { return P[mi[k]]; };
        sHp.target = v (ParamIndex::hpf); sLp.target = v (ParamIndex::lpf); sRes.target = v (ParamIndex::res);
        sLow.target = m (ParamIndex::low); sMid.target = m (ParamIndex::mid); sHigh.target = m (ParamIndex::high);
        const float g = m (ParamIndex::gain);
        sTrim.target = dbToGain (g) * 0.6f; sMk.target = g > 0 ? dbToGain (-g * 0.45f) : 1.0f;
        // TAPE / VINYL amount 0..2 (1 = the original fixed level); same maps as TAPEMAP / VINMAP in ui/index.html.
        // Tape: drive grows with the amount, level-compensated so low settings stay clean (no dry/wet comb).
        const float ta = std::max (0.0f, m (ParamIndex::tape)), va = std::max (0.0f, m (ParamIndex::vin));
        if (ta <= 0.005f) { sCa.target = 1; sTin.target = 0; sTout.target = 0; }
        else
        {
            const float g = ta <= 1 ? 3 * ta : 3 * (1 + (ta - 1) * 1.5f);
            sCa.target = 0; sTin.target = g * 0.5f; sTout.target = ta <= 1 ? std::tanh (2.0f) * (1 + 1.49f * ta) / g : 0.8f;
        }
        // Vinyl: the band narrows and crackle / rumble scale with the amount.
        const bool vOn = va > 0.005f; const float vm = std::min (1.0f, va);
        sVa.target = vOn ? 0.0f : 1.0f; sVin.target = vOn ? 1.0f : 0.0f; sCr.target = 0.09f * va; sRu.target = 0.5f * va;
        vHp.setFreq (va <= 1 ? 20 * std::pow (2.5f, vm) : 50 * std::pow (1.8f, va - 1), sr);
        vLp.setFreq (va <= 1 ? 20000 * std::pow (0.525f, vm) : 10500 * std::pow (0.66f, va - 1), sr);
        const bool mute = m (ParamIndex::mute) > 0.5f, solo = m (ParamIndex::solo) > 0.5f;
        const bool audible = ! mute && (! anySolo || solo);
        sVol.target = audible ? faderGain (m (ParamIndex::vol)) : 0.0f;
        sSend[0].target = m (ParamIndex::rev); sSend[1].target = m (ParamIndex::dly);
        sSend[2].target = m (ParamIndex::dst); sSend[3].target = m (ParamIndex::glt);
        lfoType = (int) v (ParamIndex::lshape); lfoRate = v (ParamIndex::lrate);
        const int dest = (int) v (ParamIndex::ldest); const float dep = v (ParamIndex::ldep);
        lfoP = dest == 0 ? dep * 1200 : 0; lfoF = dest == 1 ? dep * 3600 : 0;
        sLfoA.target = dest == 2 ? dep * 0.5f : 0.0f; sTremB.target = dest == 2 ? 1 - dep * 0.5f : 1.0f;
        if (first)
        {
            for (auto* s : { &sHp, &sLp, &sRes, &sLow, &sMid, &sHigh, &sTrim, &sMk, &sVol, &sCa, &sTin, &sTout, &sVa, &sVin, &sCr, &sRu, &sTremB, &sLfoA,
                             &sSend[0], &sSend[1], &sSend[2], &sSend[3] })
                s->reset (s->target);
            first = false;
            fHp = sHp.v; fLp = sLp.v; fRes = sRes.v; fLow = sLow.v; fMid = sMid.v; fHigh = sHigh.v;
            refreshFilters (0);
        }
    }

    /** Start a hit now (prototype: hit()). */
    void trigger (int engineIndex, const VoiceParams& p, float baseFreq, float vel, float pitchShift, double gate)
    {
        auto& R = hitRng();
        const float f = std::min (18000.0f, baseFreq * std::pow (2.0f, (p.pitch + pitchShift) / 12.0f + (R.uni() - 0.5f) * 0.03f));
        const float amp = (1 - p.vel * (1 - vel)) * (1 + (R.uni() - 0.5f) * 0.14f);
        for (auto& v : voices) v.choke();
        Voice* slot = nullptr;
        for (auto& v : voices) if (! v.active) { slot = &v; break; }
        if (! slot)   // all busy: steal the one closest to its end
        {
            slot = &voices[0];
            for (auto& v : voices) if (v.end - v.t < slot->end - slot->t) slot = &v;
        }
        slot->start (engineIndex, p, f, amp, gate, sr);
        held = slot;
        flash = true;
    }
    void release() { if (held && held->active) held->release(); held = nullptr; }

    /** Render one sample: returns the post-fader signal; sends written to s[4]. */
    inline float tick (float* sends)
    {
        // LFO
        lfoPh += lfoRate / sr; lfoPh -= std::floor (lfoPh);
        const float lfo = lfoShape (lfoType, lfoPh);
        const float det = lfoP > 0 ? std::exp2 (lfo * lfoP / 1200.0f) : 1.0f;
        float x = 0;
        for (auto& v : voices) if (v.active) x += v.tick (det);

        fHp = sHp.next(); fLp = sLp.next(); fRes = sRes.next(); fLow = sLow.next(); fMid = sMid.next(); fHigh = sHigh.next();
        if ((++ctr & 15) == 0 || lfoF > 0) refreshFilters (lfo);
        x = hp (x);
        x = lp.b (x);
        x = eqH (eqM (eqL (x)));

        // TAPE (clean path crossfaded with saturated, bumped, rolled-off, wow/flutter path)
        const float ca = sCa.next(), ti = sTin.next(), to = sTout.next();
        float post = x * ca;
        if (ti > 1e-5f || tapeTail > 0)
        {
            float y = x * ti;
            y = std::tanh (2 * clamp1 (y)) / std::tanh (2.0f) + 0.04f * clamp1 (y) * clamp1 (y);
            y = tHs (tBump (y));
            tDelay.push (y);
            wowPh += wowF / sr; flPh += flF / sr; wowPh -= std::floor (wowPh); flPh -= std::floor (flPh);
            const double d = 0.006 + 0.0007 * std::sin (2 * kPi * wowPh) + 0.00012 * std::sin (2 * kPi * flPh);
            post += tDelay.read (d * sr) * to;
            tapeTail = ti > 1e-5f ? (int) (sr * 0.1f) : tapeTail - 1;
        }
        // VINYL
        const float va = sVa.next(), vi = sVin.next(), cr = sCr.next(), ru = sRu.next();
        float vb = post * va;
        if (vi > 1e-5f || cr > 1e-6f) vb += vLp (vHp (post * vi)) + crHp (crk()) * cr + ruLp (rumble()) * ru;

        float y = vb * sTrim.next();
        y = std::tanh (1.6f * clamp1 (y)) / std::tanh (1.6f);
        y *= sMk.next();
        y *= sTremB.next() + lfo * sLfoA.next();
        y *= sVol.next();
        for (int f = 0; f < 4; ++f) sends[f] = y * sSend[f].next();

        const float a = std::abs (y);
        peak = std::max (peak * 0.9995f, a);
        scope[scopeW] = y; scopeW = (scopeW + 1) & 511;
        return y;
    }

    // scope / meter (read by the GUI timer; benign races are fine for display)
    float scope[512] {};
    int scopeW = 0;
    float peak = 0;
    bool flash = false;

private:
    void refreshFilters (float lfo)
    {
        const float h = fHp, l = fLp, q = fRes, lo = fLow, mi = fMid, hi = fHigh;
        const float lpF = lfoF > 0 ? l * std::exp2 (lfo * lfoF / 1200.0f) : l;
        if (h != hp.f) hp.setFreq (h, sr);
        if (std::abs (lpF - lp.b.f) > lp.b.f * 0.0005f || q != lp.b.q) { lp.b.q = q; lp.b.f = lpF; lp.b.update (sr); }
        if (lo != eqL.g) { eqL.g = lo; eqL.update (sr); }
        if (mi != eqM.g) { eqM.g = mi; eqM.update (sr); }
        if (hi != eqH.g) { eqH.g = hi; eqH.update (sr); }
    }

    float sr = 48000;
    Voice voices[3];
    Voice* held = nullptr;
    Biquad hp, eqL, eqM, eqH, tBump, tHs, vHp, vLp, crHp, ruLp;
    ModFilter lp;
    DelayLine tDelay;
    double wowPh = 0, flPh = 0, wowF = 0.6, flF = 6.5, lfoPh = 0;
    int tapeTail = 0;
    Crackle crk; Noise rumble;
    Smooth sHp, sLp, sRes, sLow, sMid, sHigh, sTrim, sMk, sVol, sCa, sTin, sTout, sVa, sVin, sCr, sRu, sTremB, sLfoA, sSend[4];
    int lfoType = 0; float lfoRate = 2, lfoP = 0, lfoF = 0;
    float fHp = 20, fLp = 18000, fRes = 0.7f, fLow = 0, fMid = 0, fHigh = 0;
    unsigned ctr = 0;
    bool first = true;
};

//==============================================================================
/** The shared part of every send FX (prototype: shell): send, wet/dry, low/high cut, width, return, on. */
struct FxShell
{
    Smooth send, mix, ret, on, wid;
    Biquad lcL, lcR, hcL, hcR;
    float lcF = 20, hcF = 20000, sr = 48000;
    void prepare (double s)
    {
        sr = (float) s;
        for (auto* x : { &send, &mix, &ret, &on, &wid }) x->setup (s, 0.015);
        lcL.set (Biquad::HP, 20, 1, 0, sr); lcR = lcL; hcL.set (Biquad::LP, 20000, 1, 0, sr); hcR = hcL;
    }
    void update (const float* P, const ParamIndex::Fx& f, bool first)
    {
        send.target = P[f.send]; ret.target = P[f.ret]; on.target = P[f.on] > 0.5f ? 1.0f : 0.0f;
        mix.target = P[f.mix]; wid.target = f.wid >= 0 ? P[f.wid] : 1.0f;
        const float lc = f.lc >= 0 ? P[f.lc] : 20.0f, hc = f.hc >= 0 ? P[f.hc] : 20000.0f;
        if (lc != lcF) { lcF = lc; lcL.setFreq (lc, sr); lcR.setFreq (lc, sr); }
        if (hc != hcF) { hcF = hc; hcL.setFreq (hc, sr); hcR.setFreq (hc, sr); }
        if (first) for (auto* x : { &send, &mix, &ret, &on, &wid }) x->reset (x->target);
    }
    /** wet = processor output, dry = send signal; returns into l/r. */
    inline void finish (float& l, float& r, float wetL, float wetR, float dryL, float dryR)
    {
        const float m = mix.next();
        float L = wetL * m + dryL * (1 - m), R = wetR * m + dryR * (1 - m);
        L = hcL (lcL (L)); R = hcR (lcR (R));
        applyWidth (L, R, wid.next());
        const float g = ret.next() * on.next();
        l = L * g; r = R * g;
    }
};

//==============================================================================
class Engine
{
public:
    static constexpr int kChunk = 256;
    static constexpr float kBaseFreq[6] = { 48, 190, 410, 1400, 98, 55 };

    Engine() : conv (juce::dsp::Convolution::NonUniform { 512 }) {}

    void prepare (double sampleRate, int maxBlock)
    {
        sr = sampleRate;
        crackleTable().build (sampleRate);
        for (auto& c : channels) c.prepare (sampleRate);
        for (auto& s : shells) s.prepare (sampleRate);
        for (auto& b : fxIn) b.setSize (2, kChunk);
        for (auto& b : fxOut) b.setSize (2, kChunk);
        mixBuf.setSize (2, kChunk);
        juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) kChunk, 2 };
        conv.prepare (spec);
        revPre.init ((size_t) (sampleRate * 1.0) + 4); revPreR.init ((size_t) (sampleRate * 1.0) + 4);
        dlyL.init ((size_t) (sampleRate * 4.1)); dlyR.init ((size_t) (sampleRate * 4.1));
        dlyFL.set (Biquad::LP, 5000, 1, 0, (float) sr); dlyFR = dlyFL;
        for (auto* s : { &sDlyL, &sDlyR }) s->setup (sampleRate, 0.05);
        for (auto* s : { &sPre, &sDrive, &sBias, &sPost, &sFb, &sXfb, &sAL, &sBL, &sAR, &sDlyMod, &mVol, &mOut, &mLimOn, &mWid })
            s->setup (sampleRate, 0.015);
        dstDc.set (Biquad::HP, 15, 1, 0, (float) sr); dstDcR = dstDc; dstTone.set (Biquad::LP, 9000, 1, 0, (float) sr); dstToneR = dstTone;
        gL.assign ((size_t) (sampleRate * 8), 0.0f); gR = gL; gw = 0; gAct = false; gLastB = -1;
        laSamples = std::round (0.006 * sampleRate);
        for (auto* d : { &glueDL, &glueDR, &limDL, &limDR }) d->init ((size_t) laSamples + 8);
        glue.set (-10, 2, 6, 0.02f, 0.05f, sampleRate);
        lim.set (-1, 20, 0, 0.002f, 0.12f, sampleRate);
        roll.set (Biquad::HS, 11000, 1, -2.5f, (float) sr); rollR = roll;
        hissHp.set (Biquad::HP, 2500, 1, 0, (float) sr); hissLp.set (Biquad::LP, 9000, 1, 0, (float) sr);
        firstUpdate = true;
        internalPpq = 0;
        juce::ignoreUnused (maxBlock);
    }

    void reset() { conv.reset(); }
    /** Output latency in samples (the master look-ahead). */
    int latencySamples() const { return 2 * (int) laSamples; }

    /** Replace the reverb impulse (thread-safe; called from the message thread). */
    void loadReverb (juce::AudioBuffer<float>&& ir) { conv.loadImpulseResponse (std::move (ir), sr, juce::dsp::Convolution::Stereo::yes,
                                                                                juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::no); }

    /** Port of genIR(): noise-burst impulse with early reflections, normalised like a Web Audio ConvolverNode. */
    static juce::AudioBuffer<float> makeReverbIR (double sampleRate, float size, float decay, float damp, float diff, float er)
    {
        const int len = (int) (sampleRate * std::min (12.0f, decay * 1.25f + 0.15f));
        juce::AudioBuffer<float> b (2, len);
        float* L = b.getWritePointer (0); float* R = b.getWritePointer (1);
        Rng r (0xC0FFEEu ^ (uint32_t) (size * 1000 + decay * 77 + damp * 13 + diff * 7 + er * 3));
        const double fade = sampleRate * (0.002 + size * 0.06);
        const float dens = 0.03f + diff * 0.97f, sc = 1.0f / std::sqrt (dens);
        float sl = 0, sr2 = 0;
        for (int i = 0; i < len; ++i)
        {
            const double tt = i / sampleRate;
            const float e = (float) (std::exp (-6.9 * tt / decay) * std::min (1.0, i / fade));
            const float k = 1 - damp * 0.97f * (float) std::min (1.0, tt / decay * 2);
            const float a = r.uni() < dens ? r.bi() * sc : 0.0f, c = r.uni() < dens ? r.bi() * sc : 0.0f;
            sl += k * (a - sl); sr2 += k * (c - sr2);
            L[i] = sl * e; R[i] = sr2 * e;
        }
        const int ne = 6 + (int) std::lround (size * 10);
        for (int j = 0; j < ne; ++j)
        {
            const int ti = (int) (sampleRate * (0.003 + r.uni() * (0.012 + size * 0.07)));
            if (ti < len - 200)
            {
                const float a = er * (1 - (float) j / ne) * 0.9f * (r.uni() < 0.5f ? -1.0f : 1.0f);
                (j % 2 ? R : L)[ti] += a;
                (j % 2 ? L : R)[ti + (int) (r.uni() * sampleRate * 0.002)] += a * 0.6f;
            }
        }
        double e2 = 0;
        for (int i = 0; i < len; ++i) e2 += (double) L[i] * L[i] + (double) R[i] * R[i];
        // genIR's own energy normalisation followed by the ConvolverNode's (-58 dB calibration, 44.1 kHz reference)
        const double scale = std::sqrt (2.0 * len / std::max (1e-9, e2)) * std::pow (10.0, -58.0 / 20.0) * 44100.0 / sampleRate;
        b.applyGain ((float) scale);
        return b;
    }

    //==========================================================================
    struct Status { bool playing = false; long tick = -1; double bpm = 120; bool host = false; };

    /** Render a block. P = current real parameter values (kParams order). */
    void process (float* outL, float* outR, int numSamples, const float* P, const Pattern& pat,
                  const TransportIn& tr, const Trigger* trig, int numTrig, bool internalRun, Status& st)
    {
        const auto& I = pidx();
        const int eng = (int) P[I.eng];
        const double bpm = tr.hostPlaying || tr.hasHostTempo ? tr.bpm : (double) P[I.mBpm];
        bpmNow = bpm;
        const double beatsPerSample = bpm / 60.0 / sr;
        const bool hostRun = tr.hostPlaying;
        if (! hostRun && ! internalRun) { running = false; }
        else if (! hostRun && internalRun && ! running) { running = true; internalPpq = 0; lastTick = -1; }
        else if (hostRun) running = true;

        // channel + fx parameter targets
        bool anySolo = false;
        for (int c = 0; c < 6; ++c) anySolo |= P[I.mix[c][ParamIndex::solo]] > 0.5f;
        for (int c = 0; c < 6; ++c) channels[c].update (P, c, eng, anySolo);
        for (int f = 0; f < 4; ++f) shells[f].update (P, I.fx[f], firstUpdate);
        updateFx (P, bpm);
        firstUpdate = false;

        int done = 0;
        double ppq = hostRun ? tr.ppq : internalPpq;
        while (done < numSamples)
        {
            const int n = std::min (kChunk, numSamples - done);
            renderChunk (outL + done, outR + done, n, done, P, pat, trig, numTrig, eng, ppq, beatsPerSample, bpm);
            ppq += n * beatsPerSample;
            done += n;
        }
        if (! hostRun && running) internalPpq = ppq;
        st.playing = running; st.tick = lastTick; st.bpm = bpm; st.host = hostRun;
    }

    Channel channels[6];
    float masterPeak[2] {};

private:
    VoiceParams voiceParams (const float* P, int c, int eng) const
    {
        const int* vi = pidx().voice[c][c == 5 ? eng : 0];
        VoiceParams v;
        float* dst[] = { &v.wave, &v.pitch, &v.decay, &v.chr, &v.mod, &v.atk, &v.dec, &v.sus, &v.rel, &v.vel, &v.hpf, &v.lpf, &v.res, &v.lrate, &v.ldep, &v.lshape, &v.ldest };
        for (int k = 0; k < ParamIndex::numV; ++k) *dst[k] = P[vi[k]];
        return v;
    }
    void fire (const float* P, int c, int eng, float vel, float pitch, double gate)
    {
        channels[c].trigger (c == 5 ? 5 + eng : c, voiceParams (P, c, eng), kBaseFreq[c], vel, pitch, gate);
    }

    void updateFx (const float* P, double bpm)
    {
        const auto& I = pidx();
        { const auto& f = I.fx[0]; preSamples = P[f.pre] / 1000.0 * sr; }
        {
            const auto& f = I.fx[1];
            const double tm = P[f.sync] > 0.5f ? divBeats ((int) P[f.div]) * 60.0 / bpm : P[f.time] / 1000.0;
            auto c = [] (double v) { return std::clamp (v, 0.001, 3.9); };
            sDlyL.target = (float) c (tm); sDlyR.target = (float) c (tm + P[f.off] / 1000.0);
            const bool pp = P[f.pp] > 0.5f; const float fb = P[f.fb];
            sFb.target = pp ? 0 : fb; sXfb.target = pp ? fb : 0; sAL.target = pp ? 0.7f : 1; sBL.target = pp ? 0.7f : 0; sAR.target = pp ? 0 : 1;
            if (P[f.filt] != dlyFL.f) { dlyFL.setFreq (P[f.filt], (float) sr); dlyFR.setFreq (P[f.filt], (float) sr); }
            sDlyMod.target = P[f.mod] * 0.004f;
        }
        {
            const auto& f = I.fx[2];
            sPre.target = 1 + P[f.drive] * P[f.drive] * 60; sBias.target = P[f.bias] * 0.5f; sPost.target = dbToGain (P[f.outg]) * 0.8f;
            dSym = P[f.sym]; dClip = P[f.clip]; dSat = P[f.sat];
            if (P[f.tone] != dstTone.f) { dstTone.setFreq (P[f.tone], (float) sr); dstToneR.setFreq (P[f.tone], (float) sr); }
        }
        {
            const auto& f = I.fx[3];
            g.mix = P[f.mix]; g.rate = P[f.rate]; g.trig = (int) P[f.trig]; g.div = (int) P[f.div]; g.rand = P[f.rand]; g.rep = P[f.rep];
            g.buf = P[f.buf]; g.grain = P[f.grain]; g.pitch = P[f.pitch]; g.revp = P[f.revp]; g.bits = P[f.bits]; g.srr = P[f.srr];
            g.filt = P[f.filt]; g.fb = P[f.fb];
        }
        mVol.target = faderGain (P[pidx().mVol] / 0.8f * 0.75f); mOut.target = dbToGain (P[pidx().mOut]);
        mLimOn.target = P[pidx().mLim] > 0.5f ? 1.0f : 0.0f; mWid.target = P[pidx().mWid];
        const float ceil = P[pidx().mCeil];
        if (ceil != lim.thresh) { lim.thresh = ceil; lim.updateMakeup(); }   // limiter ceiling
        if (firstUpdate)
            for (auto* s : { &sDlyL, &sDlyR, &sPre, &sDrive, &sBias, &sPost, &sFb, &sXfb, &sAL, &sBL, &sAR, &sDlyMod, &mVol, &mOut, &mLimOn, &mWid })
                s->reset (s->target);
    }

    /** Sequencer: find step boundaries in [ppq0, ppq0 + n*bps) (prototype: sched / stepAt). */
    void sequence (int n, double ppq0, double bps, double bpm, const float* P, const Pattern& pat, int eng, int* evOff, int* evTick, int& nEv)
    {
        nEv = 0;
        if (! running) return;
        const double ppq1 = ppq0 + n * bps, swing = P[pidx().mSwing];
        const long k0 = (long) std::floor (ppq0 * 4) - 1, k1 = (long) std::floor (ppq1 * 4) + 1;
        for (long k = std::max (0L, k0); k <= k1 && nEv < 8; ++k)
        {
            const double at = k / 4.0 + ((k & 1) ? swing * 0.125 : 0.0);
            if (at >= ppq0 && at < ppq1)
            {
                evOff[nEv] = std::clamp ((int) ((at - ppq0) / bps), 0, n - 1);
                evTick[nEv++] = (int) k;
            }
        }
        juce::ignoreUnused (bpm, eng, pat);
    }

    void renderChunk (float* oL, float* oR, int n, int base, const float* P, const Pattern& pat, const Trigger* trig, int numTrig,
                      int eng, double ppq0, double bps, double bpm)
    {
        int evOff[8], evTick[8], nEv = 0;
        sequence (n, ppq0, bps, bpm, P, pat, eng, evOff, evTick, nEv);
        const double sd = 60.0 / bpm / 4.0;
        for (int b = 0; b < 4; ++b) fxIn[b].clear();
        mixBuf.clear();
        float* dL = mixBuf.getWritePointer (0);
        int e = 0;
        for (int i = 0; i < n; ++i)
        {
            while (e < nEv && evOff[e] == i)
            {
                const long tk = evTick[e++];
                for (int c = 0; c < 6; ++c)
                {
                    const auto& L = pat.lanes[c];
                    const auto& s = L.st[tk % std::max (1, L.len)];
                    if (s.on > 0.5f) fire (P, c, eng, s.vel, s.p, s.g * sd);
                }
                lastTick = tk;
            }
            for (int t = 0; t < numTrig; ++t)
                if (trig[t].sampleOffset == base + i)
                {
                    if (trig[t].vel <= 0) { if (trig[t].ch >= 0) channels[trig[t].ch].release(); }
                    else fire (P, trig[t].ch, eng, trig[t].vel, trig[t].pitch, trig[t].gate);
                }
            float sends[4], dry = 0;
            for (auto& c : channels)
            {
                dry += c.tick (sends);
                for (int f = 0; f < 4; ++f) fxIn[f].getWritePointer (0)[i] += sends[f];
            }
            dL[i] = dry;
        }
        for (int f = 0; f < 4; ++f) fxIn[f].copyFrom (1, 0, fxIn[f], 0, 0, n);

        // FX: parallel, or chained in the chosen order (each FX still gets its own channel sends)
        const bool chain = P[pidx().route] > 0.5f;
        for (int f = 0; f < 4; ++f) fxOut[f].clear();
        if (chain)
        {
            for (int j = 0; j < 4; ++j)
            {
                const int f = pat.order[j];
                runFx (f, n, ppq0, bps, bpm);
                if (j < 3) { const int nx = pat.order[j + 1]; for (int ch = 0; ch < 2; ++ch) fxIn[nx].addFrom (ch, 0, fxOut[f], ch, 0, n); }
            }
        }
        else for (int f = 0; f < 4; ++f) runFx (f, n, ppq0, bps, bpm);

        // master (prototype: N.dry .55 -> glue -> limiter -> tape -> roll-off -> hiss -> width -> out -> vol -> safety clip)
        const float* fL[4]; const float* fR[4];
        int outs[4]; int no = 0;
        if (chain) outs[no++] = pat.order[3]; else for (int f = 0; f < 4; ++f) outs[no++] = f;
        for (int j = 0; j < no; ++j) { fL[j] = fxOut[outs[j]].getReadPointer (0); fR[j] = fxOut[outs[j]].getReadPointer (1); }
        const float tapeN = 1.0f / std::tanh (1.3f);
        for (int i = 0; i < n; ++i)
        {
            float l = dL[i], r = dL[i];
            for (int j = 0; j < no; ++j) { l += fL[j][i]; r += fR[j][i]; }
            l *= 0.55f; r *= 0.55f;
            // glue compressor and limiter, each with the 6 ms look-ahead of a Web Audio DynamicsCompressorNode
            const float gg = glue.gainFor (std::max (std::abs (l), std::abs (r))) * 1.2f;
            glueDL.push (l); glueDR.push (r);
            l = glueDL.read (laSamples) * gg; r = glueDR.read (laSamples) * gg;
            const float lg = lim.gainFor (std::max (std::abs (l), std::abs (r))), on = mLimOn.next();
            limDL.push (l); limDR.push (r);
            l = limDL.read (laSamples); r = limDR.read (laSamples);
            const float k = on * lg + (1 - on);
            l *= k; r *= k;
            l = std::tanh (1.3f * clamp1 (l)) * tapeN; r = std::tanh (1.3f * clamp1 (r)) * tapeN;
            l = roll (l); r = rollR (r);
            const float hs = hissLp (hissHp (hiss())) * 0.0025f;
            l += hs; r += hs;
            applyWidth (l, r, mWid.next());
            const float og = mOut.next() * mVol.next();
            l = std::tanh (1.05f * clamp1 (l * og));
            r = std::tanh (1.05f * clamp1 (r * og));
            oL[i] = l; oR[i] = r;
            masterPeak[0] = std::max (masterPeak[0] * 0.9995f, std::abs (l));
            masterPeak[1] = std::max (masterPeak[1] * 0.9995f, std::abs (r));
        }
    }

    void runFx (int f, int n, double ppq0, double bps, double bpm)
    {
        auto& sh = shells[f];
        float* iL = fxIn[f].getWritePointer (0); float* iR = fxIn[f].getWritePointer (1);
        float* oL = fxOut[f].getWritePointer (0); float* oR = fxOut[f].getWritePointer (1);
        // send gain first (dry part of the shell is the sent signal)
        for (int i = 0; i < n; ++i) { const float s = sh.send.next(); iL[i] *= s; iR[i] *= s; }
        switch (f)
        {
            case 0: // reverb: pre-delay -> convolution
            {
                for (int i = 0; i < n; ++i)
                {
                    revPre.push (iL[i]); revPreR.push (iR[i]);
                    oL[i] = preSamples < 1 ? iL[i] : revPre.read (preSamples);
                    oR[i] = preSamples < 1 ? iR[i] : revPreR.read (preSamples);
                }
                juce::dsp::AudioBlock<float> blk (fxOut[f].getArrayOfWritePointers(), 2, (size_t) n);
                juce::dsp::ProcessContextReplacing<float> ctx (blk);
                conv.process (ctx);
                break;
            }
            case 1: // stereo delay with feedback filter, ping-pong and modulation
                for (int i = 0; i < n; ++i)
                {
                    dlyLfo += 0.7 / sr; dlyLfo -= std::floor (dlyLfo);
                    const float md = (float) std::sin (2 * kPi * dlyLfo) * sDlyMod.next();
                    const float tl = sDlyL.next() + md, tr = sDlyR.next() + md;
                    const float yl = dlyFL (dlyL.read (std::max (0.001f, tl) * sr)), yr = dlyFR (dlyR.read (std::max (0.001f, tr) * sr));
                    const float fb = sFb.next(), xf = sXfb.next();
                    dlyL.push (iL[i] * sAL.next() + iR[i] * sBL.next() + yl * fb + yr * xf);
                    dlyR.push (iR[i] * sAR.next() + yr * fb + yl * xf);
                    oL[i] = yl; oR[i] = yr;
                }
                break;
            case 2: // distortion
            {
                const float as = (dSym - 0.5f) * 1.4f;
                auto curve = [&] (float x) {
                    x = clamp1 (x);
                    x *= x >= 0 ? 1 + as : 1 - as;
                    float y = std::tanh (2.2f * x) * (1 - dClip) + std::clamp (1.6f * x, -1.0f, 1.0f) * dClip;
                    y += dSat * 0.35f * (y * y - 0.33f);
                    return y * 0.85f;
                };
                for (int i = 0; i < n; ++i)
                {
                    const float pre = sPre.next(), bias = sBias.next(), post = sPost.next();
                    // 2x oversampled shaper (linear interpolation up, average down)
                    const float xl = iL[i] * pre + bias, xr = iR[i] * pre + bias;
                    const float yl = 0.5f * (curve (0.5f * (xl + dPrevL)) + curve (xl)), yr = 0.5f * (curve (0.5f * (xr + dPrevR)) + curve (xr));
                    dPrevL = xl; dPrevR = xr;
                    oL[i] = dstTone (dstDc (yl)) * post; oR[i] = dstToneR (dstDcR (yr)) * post;
                }
                break;
            }
            default:
                glitch (iL, iR, oL, oR, n, ppq0, bps, bpm);
        }
        for (int i = 0; i < n; ++i) sh.finish (oL[i], oR[i], oL[i], oR[i], iL[i], iR[i]);
    }

    /** Port of the prototype's ScriptProcessor glitch (buffer repeat / granular / reverse / bit-crush). */
    void glitch (const float* iL, const float* iR, float* oL, float* oR, int n, double ppq0, double bps, double bpm)
    {
        auto& R = hitRng();
        const int BL = (int) gL.size();
        const double divB = divBeats (g.div);
        const int srr = (int) std::lround (g.srr);
        const float q = std::pow (2.0f, std::round (g.bits) - 1);
        const bool cr = g.bits < 15.5f;
        const float lpc = 1 - std::exp (-2 * (float) kPi * g.filt / (float) sr);
        juce::ignoreUnused (bpm);
        auto trigger = [&] {
            double len = g.buf * sr / 1000 * (1 + R.bi() * g.rand * 0.8);
            len = std::max (64.0, std::min ((double) BL / 3, std::floor (len)));
            gLen = len; gSt = std::fmod ((double) gw - len + BL, (double) BL);
            gTot = len * std::max (1.0, (double) std::lround (g.rep * (1 - R.uni() * g.rand * 0.5)));
            gRate = std::pow (2.0, (g.pitch + R.bi() * g.rand * 5) / 12.0);
            gRev = R.uni() < g.revp; gGl = std::min (len, std::floor (g.grain * sr / 1000)); gGi = -1; gEl = 0; gAct = true;
        };
        for (int i = 0; i < n; ++i)
        {
            const float xL = iL[i], xR = iR[i];
            if (g.trig < 2)
            {
                const long idx = (long) std::floor ((ppq0 + i * bps) / divB);
                if (idx != gLastB)
                {
                    gLastB = idx;
                    const float pr = g.trig == 0 ? g.rate : g.rate * R.uni() * 1.6f;
                    if (! gAct && R.uni() < pr) trigger();
                }
            }
            else
            {
                const float a = std::abs (xL) + std::abs (xR);
                gEnv = std::max (a, gEnv * 0.9995f);
                if (gCool > 0) --gCool;
                else if (! gAct && a > 0.6f - g.rate * 0.55f && a > gEnv * 0.7f) { trigger(); gCool = (int) (sr * 0.05); }
            }
            float yL = xL, yR = xR;
            if (gAct)
            {
                const double ph = gEl * gRate;
                double pos, loc, seg;
                if (gGl < gLen)
                {
                    seg = gGl;
                    const long gi = (long) std::floor (ph / seg);
                    if (gi != gGi) { gGi = gi; gGo = g.rand > 0.05f ? R.uni() * (gLen - seg) : std::fmod (gi * seg * 0.5, gLen - seg); }
                    loc = std::fmod (ph, seg); pos = gGo + (gRev ? seg - 1 - loc : loc);
                }
                else { seg = gLen; loc = std::fmod (ph, seg); pos = gRev ? seg - 1 - loc : loc; }
                const double fn = std::min (96.0, seg / 4);
                const float w = (float) std::min ({ 1.0, loc / fn, (seg - loc) / fn });
                const double rr = gSt + pos;
                const long i0 = (long) std::floor (rr);
                const float fr = (float) (rr - i0);
                const int a0 = (int) (((i0 % BL) + BL) % BL), a1 = (a0 + 1) % BL;
                yL = (gL[(size_t) a0] * (1 - fr) + gL[(size_t) a1] * fr) * w;
                yR = (gR[(size_t) a0] * (1 - fr) + gR[(size_t) a1] * fr) * w;
                if (++gEl >= gTot) gAct = false;
            }
            if (++gHc >= srr) { gHc = 0; gH0 = yL; gH1 = yR; }
            yL = gH0; yR = gH1;
            if (cr) { yL = std::round (yL * q) / q; yR = std::round (yR * q) / q; }
            gL0 += lpc * (yL - gL0); gL1 += lpc * (yR - gL1);
            yL = gL0; yR = gL1;
            const float fb = gAct ? g.fb : 0.0f;
            gL[(size_t) gw] = xL + yL * fb; gR[(size_t) gw] = xR + yR * fb;
            gw = (gw + 1) % BL;
            oL[i] = yL; oR[i] = yR;
        }
    }

    double sr = 48000, bpmNow = 120, internalPpq = 0;
    bool running = false, firstUpdate = true;
    long lastTick = -1;
    FxShell shells[4];
    juce::AudioBuffer<float> fxIn[4], fxOut[4], mixBuf;
    // reverb
    juce::dsp::Convolution conv;
    DelayLine revPre, revPreR; double preSamples = 0;
    // delay
    DelayLine dlyL, dlyR; Biquad dlyFL, dlyFR; double dlyLfo = 0;
    Smooth sDlyL, sDlyR, sFb, sXfb, sAL, sBL, sAR, sDlyMod;
    // distortion
    Smooth sPre, sDrive, sBias, sPost; Biquad dstDc, dstDcR, dstTone, dstToneR; float dSym = 0.5f, dClip = 0, dSat = 0, dPrevL = 0, dPrevR = 0;
    // glitch
    struct { float mix = 1, rate = 0.45f, rand = 0.3f, rep = 4, buf = 120, grain = 500, pitch = 0, revp = 0.15f, bits = 8, srr = 3, filt = 14000, fb = 0.15f; int trig = 0, div = 3; } g;
    std::vector<float> gL, gR; int gw = 0; bool gAct = false, gRev = false; long gLastB = -1, gGi = -1;
    double gLen = 0, gSt = 0, gTot = 0, gRate = 1, gGl = 0, gGo = 0, gEl = 0; float gEnv = 0, gH0 = 0, gH1 = 0, gL0 = 0, gL1 = 0; int gHc = 0, gCool = 0;
    // master
    Compressor glue, lim; Biquad roll, rollR, hissHp, hissLp; Noise hiss;
    DelayLine glueDL, glueDR, limDL, limDR; double laSamples = 288;
    Smooth mVol, mOut, mLimOn, mWid;
};
} // namespace mg
