// MAGNETIC – the 11 voice engines (5 drum voices + 6 synth engines).
// Each one is a direct port of the matching builder in the prototype (ui/index.html, const VO).
#pragma once
#include "Dsp.h"
#include <variant>

namespace mg
{
struct VoiceParams
{
    float wave = 0, pitch = 0, decay = 0.12f, chr = 0.5f, mod = 0.5f, atk = 0.001f, dec = 0.4f, sus = 0, rel = 0.1f, vel = 0.6f,
          hpf = 20, lpf = 18000, res = 0.7f, lrate = 2, ldep = 0, lshape = 0, ldest = 1;
};

struct VCtx
{
    float sr, f;          // sample rate, voice base frequency
    double end;           // seconds after start at which the sources stop
    const VoiceParams* v;
};

/** Short high-passed noise tick on every hit (the "EM click"). */
struct Transient
{
    Noise n; Biquad hp; Env e;
    void init (float lv, float hpF, float dur, float sr) { hp.set (Biquad::HP, hpF, 1, 0, sr); e.set (lv, dur, 0.0002f); }
    inline float tick (double t) { const float x = hp (n()); return t < 0.08 ? x * e.at (t) : 0.0f; }
};

/** Filter whose cutoff is modulated (detune / ramps): coefficients refreshed every 8 samples. */
struct ModFilter
{
    Biquad b; int cnt = 0;
    inline float tick (float x, float freq, float sr)
    {
        if ((cnt++ & 7) == 0 && std::abs (freq - b.f) > b.f * 0.0005f) b.setFreq (freq, sr);
        return b (x);
    }
};

inline float freqOf (const VCtx& c, float ratio) { return std::min (16000.0f, c.f * ratio); }

//==============================================================================
/** Noise / hum layer of the SYNTH engines: fades with time constant DECAY x 25 (prototype: LY()). */
struct Layer
{
    float g = 1, k = 1;
    void start (float decay, float sr) { g = 1; k = std::exp (-1.0f / (std::max (0.01f, decay * 25.0f) * sr)); }
    inline float next() { const float y = g; g *= k; return y; }
};

struct Kick
{
    Osc o, z; ExpRamp oR, zR; Drive d; Env ez, eth, emb, ec;
    Noise nth, nmb; Biquad lpth, bpmb, hpc; Transient tr; Crackle c;
    void init (const VCtx& x)
    {
        const auto& v = *x.v;
        o.type = (int) v.wave; oR.set (x.f * (1 + v.mod * 14), x.f, v.decay + 0.002);
        d.set (1.2f + v.chr * 2);
        zR.set (3200 + v.chr * 2500, 120, 0.012); ez.set (0.5f + v.chr * 0.5f, 0.01f, 0.0002f);
        lpth.set (Biquad::LP, 520, 1, 0, x.sr); eth.set (0.9f, 0.04f, 0.0002f);
        bpmb.set (Biquad::BP, 900 + v.chr * 1500, 0.8f, 0, x.sr); emb.set (0.25f + v.chr * 0.5f, 0.05f, 0.0002f);
        tr.init (0.35f + v.chr * 0.6f, 2500, 0.0035f, x.sr);
        c.start (3); hpc.set (Biquad::HP, 1500, 1, 0, x.sr); ec.set (0.3f + v.chr * 1.2f, 0.05f);
    }
    inline float tick (const VCtx& x, double t, float det)
    {
        float y = d (o.tick (oR.at (t) * det, x.sr));
        y += z.tick (zR.at (t), x.sr) * ez.at (t);
        y += lpth (nth()) * eth.at (t);
        y += bpmb (nmb()) * emb.at (t);
        y += tr.tick (t);
        y += hpc (c()) * ec.at (t);
        return y;
    }
};

struct Snare
{
    Osc o1, o2, r1, r2, h; ExpRamp o1R; Env bg, enz, erg, eh, ec;
    Noise nz; Biquad hpn, bpn, bpr, bph; Transient tr; Crackle c; float f = 0;
    void init (const VCtx& x)
    {
        const auto& v = *x.v; f = x.f;
        o1.type = (int) v.wave; o1R.set (f, f * 0.75, v.decay * 0.6 + 0.002); o2.type = 0;
        bg.set (0.8f - v.chr * 0.4f, v.decay, 0.0002f);
        hpn.set (Biquad::HP, 900, 1, 0, x.sr); bpn.set (Biquad::BP, 2200 + v.chr * 3000, 0.5f, 0, x.sr); enz.set (1 + v.chr * 1.4f, v.decay * 2.4f + 0.05f, 0.0002f);
        r1.type = r2.type = 3; bpr.set (Biquad::BP, 4200, 1.4f, 0, x.sr); erg.set (v.mod * 0.8f, v.decay * 1.2f + 0.02f, 0.0002f);
        h.type = 2; bph.set (Biquad::BP, 600, 2, 0, x.sr); eh.set (0.15f + v.mod * 0.3f, v.decay + 0.02f, 0.0002f);
        tr.init (0.7f + v.chr * 0.5f, 2200, 0.0035f, x.sr);
        c.start (2.2); ec.set (0.6f + v.chr * 1.4f, v.decay * 2.5f + 0.04f);
    }
    inline float tick (const VCtx& x, double t, float det)
    {
        float y = (o1.tick (o1R.at (t) * det, x.sr) + o2.tick (f * 1.47 * det, x.sr)) * bg.at (t);
        y += bpn (hpn (nz())) * enz.at (t);
        y += bpr (r1.tick (f * 2.31 * det, x.sr) * r2.tick (f * 3.53 * det, x.sr)) * erg.at (t);
        y += bph (h.tick (100, x.sr)) * eh.at (t);
        y += tr.tick (t);
        y += c() * ec.at (t);
        return y;
    }
};

struct HiHat
{
    Osc os[6], sq, lf; Noise nz, nz2; Crackle hc; Biquad bpm, hp; Env e; Transient tr;
    float mg = 0, nzG = 0, hcG = 0, rmG = 0, amBase = 1, lfG = 0, lfF = 100, f = 0;
    static constexpr float R[6] = { 2, 3, 4.16f, 5.43f, 6.79f, 8.21f };
    void init (const VCtx& x)
    {
        const auto& v = *x.v; f = x.f;
        for (auto& o : os) o.type = (int) v.wave;
        sq.type = 3; lf.type = 3;
        mg = v.chr * 0.25f; nzG = (1 - v.chr) * 0.8f + 0.6f; hc.start (4); hcG = 0.3f + v.chr * 0.8f;
        bpm.set (Biquad::BP, 9500, 0.9f, 0, x.sr); rmG = 0.3f + v.mod * 0.5f;
        amBase = 1 - v.mod * 0.6f; lfF = 60 + hitRng().uni() * 240; lfG = v.mod * 0.6f;
        hp.set (Biquad::HP, 6500, 1, 0, x.sr); e.set (1, v.decay * 1.3f + 0.008f, 0.0002f);
        tr.init (0.5f, 7000, 0.002f, x.sr);
    }
    inline float tick (const VCtx& x, double t, float det)
    {
        float m = 0;
        for (int i = 0; i < 6; ++i) m += os[i].tick (f * R[i] * det, x.sr);
        float mix = nz() * nzG + hc() * hcG + bpm (m * mg);
        mix += nz2() * sq.tick (f * 7.3 * det, x.sr) * rmG;
        mix *= amBase + lf.tick (lfF, x.sr) * lfG;
        return hp (mix) * e.at (t) + tr.tick (t);
    }
};

struct NoiseV
{
    Noise nz, wn, n2; ModFilter bp; ExpRamp bpR; Biquad hpw, hp2, bph; Osc lf, h; Crackle c; Drive d3, dOut; Env e; Transient tr;
    float bpG = 2.4f, wnG = 0, chG = 0, cG = 0, hG = 0, lfF = 20, hF = 50;
    void init (const VCtx& x)
    {
        const auto& v = *x.v;
        bp.b.set (Biquad::BP, x.f * (1 + v.mod * 6), 2 + v.mod * 8, 0, x.sr);
        bpR.set (x.f * (1 + v.mod * 6), std::max (60.0f, x.f * 0.6f), v.decay + 0.01);
        hpw.set (Biquad::HP, 400, 1, 0, x.sr); wnG = 0.35f + v.chr * 0.4f;
        hp2.set (Biquad::HP, 2000, 1, 0, x.sr); lf.type = 3; lfF = 20 + hitRng().uni() * 120 * v.mod; chG = 0.6f + v.chr * 0.8f;
        c.start (1 + hitRng().uni() * 1.5); cG = 0.9f + v.chr * 2.2f;
        h.type = (int) v.wave; hF = 50 * std::pow (2.0f, v.pitch / 12); d3.set (3); bph.set (Biquad::BP, 400, 1.2f, 0, x.sr); hG = 0.15f + v.chr * 0.3f;
        dOut.set (1.3f + v.mod * 2.5f); e.set (1, v.decay * 2.6f + 0.02f, 0.0002f);
        tr.init (0.6f + v.chr * 0.4f, 1500, 0.0035f, x.sr);
    }
    inline float tick (const VCtx& x, double t, float det)
    {
        float bus = bp.tick (nz(), (float) bpR.at (t) * det, x.sr) * bpG;
        bus += hpw (wn()) * wnG;
        bus += hp2 (n2()) * (lf.tick (lfF, x.sr) * 0.5f) * chG;
        bus += c() * cG;
        bus += bph (d3 (h.tick (hF * det, x.sr))) * hG;
        return dOut (bus) * e.at (t) + tr.tick (t);
    }
};

struct Tom
{
    Osc o, h; ExpRamp oR; Noise ex, sk; Env e2, eh, esk; Biquad r2, lph, bpsk; Drive d; Transient tr;
    float r2G = 0, f = 0;
    void init (const VCtx& x)
    {
        const auto& v = *x.v; f = x.f;
        o.type = (int) v.wave; oR.set (f * 2, f, v.decay * 0.5 + 0.002);
        e2.set (1, 0.004f + v.chr * 0.01f, 0.0002f); r2.set (Biquad::BP, freqOf (x, 2.71f), 30 + v.mod * 120, 0, x.sr); r2G = v.mod * 8;
        h.type = 3; lph.set (Biquad::LP, 900, 1, 0, x.sr); eh.set (0.2f + v.chr * 0.3f, v.decay * 0.8f + 0.01f, 0.0002f);
        bpsk.set (Biquad::BP, f * 3, 1.2f, 0, x.sr); esk.set (0.5f + v.chr * 0.6f, v.decay * 0.9f + 0.02f, 0.0002f);
        d.set (1.2f + v.chr * 2);
        tr.init (0.5f + v.chr * 0.6f, 1800, 0.0035f, x.sr);
    }
    inline float tick (const VCtx& x, double t, float det)
    {
        float bus = o.tick (oR.at (t) * det, x.sr);
        bus += r2 (ex() * e2.at (t)) * r2G;
        bus += lph (h.tick (f * 0.5 * det, x.sr)) * eh.at (t);
        bus += bpsk (sk()) * esk.at (t);
        return d (bus) + tr.tick (t);
    }
};

//== synth engines =============================================================
struct EmBass
{
    Osc o, o2, s; ExpRamp oR; Noise bn; Biquad lp; Drive d; Transient tr; float sG = 0, bnG = 0, f = 0;
    void init (const VCtx& x)
    {
        const auto& v = *x.v; f = x.f;
        o.type = (int) v.wave; oR.set (f * 2, f, v.decay * 0.25); o2.type = 3; s.type = 0; sG = v.mod * 0.7f;
        lp.set (Biquad::LP, f * 8, 2, 0, x.sr); bnG = 0.3f + v.chr * 0.4f;
        d.set (1.3f + v.chr * 4); tr.init (0.5f, 1500, 0.0035f, x.sr);
    }
    inline float tick (const VCtx& x, double t, float det)
    {
        float m = o.tick (oR.at (t) * det, x.sr) + o2.tick (f * 1.004 * det, x.sr) + s.tick (f * 0.5 * det, x.sr) * sG + lp (bn()) * bnG;
        return d (m * 0.5f) * 0.7f + tr.tick (t);
    }
};

struct RadioPulse
{
    Osc o1, o2, l; Noise nz; Biquad bp; Crackle c; Transient tr; Layer ly; float f = 0, r2 = 1, amB = 1, lG = 0, lF = 8, nzG = 0, cG = 0;
    void init (const VCtx& x)
    {
        const auto& v = *x.v; f = x.f;
        o1.type = (int) v.wave; o2.type = 3; r2 = 1.003f + v.chr * 0.5f;
        amB = 1 - v.mod * 0.5f; l.type = 3; lF = 8 + v.mod * 60; lG = v.mod * 0.5f;
        bp.set (Biquad::BP, std::min (16000.0f, f * 8), 3, 0, x.sr); nzG = 0.35f + v.mod * 0.6f; ly.start (v.decay, x.sr);
        c.start (1.6); cG = 0.2f + v.chr * 0.5f;
        tr.init (0.6f, 2000, 0.0035f, x.sr);
    }
    inline float tick (const VCtx& x, double t, float det)
    {
        const float am = amB + l.tick (lF, x.sr) * lG;
        float y = (o1.tick (f * det, x.sr) + o2.tick (f * r2 * det, x.sr)) * 0.35f;
        y += bp (nz()) * nzG * ly.next() + c() * cG;
        return y * am + tr.tick (t);
    }
};

struct ResMetal
{
    Noise ex; Env e, ec; ModFilter rs[3]; float rr[3] {}, f = 0; Osc c; ModFilter bpc; Transient tr;
    static constexpr float G[3] = { 10, 7, 5 };
    void init (const VCtx& x)
    {
        const auto& v = *x.v; f = x.f;
        e.set (1, 0.003f + v.mod * 0.006f, 0.0001f);
        rr[0] = 1; rr[1] = 2.32f + v.chr * 1.5f; rr[2] = 4.17f + v.chr * 3;
        for (int i = 0; i < 3; ++i) rs[i].b.set (Biquad::BP, std::min (16000.0f, f * rr[i]), 60 + v.mod * 200, 0, x.sr);
        c.type = (int) v.wave; bpc.b.set (Biquad::BP, f * 3, 4, 0, x.sr); ec.set (0.25f, v.decay * 0.6f + 0.01f, 0.0002f);
        tr.init (0.8f, 3000, 0.002f, x.sr);
    }
    inline float tick (const VCtx& x, double t, float det)
    {
        const float exc = t < 0.25 ? ex() * e.at (t) : 0.0f;
        float y = 0;
        for (int i = 0; i < 3; ++i) y += rs[i].tick (exc, std::min (16000.0f, f * rr[i]) * det, x.sr) * G[i];
        y += bpc.tick (c.tick (f * det, x.sr), f * 3 * det, x.sr) * ec.at (t);
        return y + tr.tick (t);
    }
};

struct EDrone
{
    Osc a, b, h, l; Noise dn; Biquad bp, hp; Drive d; Transient tr; Layer ly; float f = 0, dA = 1, dB = 1, amB = 1, lG = 0, dnG = 0;
    void init (const VCtx& x)
    {
        const auto& v = *x.v; f = x.f;
        const float det = v.chr * 20;
        a.type = b.type = (int) v.wave; h.type = 2; dA = std::pow (2.0f, -det / 1200); dB = std::pow (2.0f, det / 1200);
        amB = 1 - v.mod * 0.6f; l.type = 3; lG = v.mod * 0.6f;
        bp.set (Biquad::BP, f * 4, 2, 0, x.sr); dnG = 0.4f + v.mod * 0.4f; ly.start (v.decay, x.sr);
        d.set (1.5f + v.chr * 2); hp.set (Biquad::HP, f * 0.8f, 1, 0, x.sr);
        tr.init (0.7f, 1500, 0.0035f, x.sr);
    }
    inline float tick (const VCtx& x, double t, float det)
    {
        float m = a.tick (f * dA * det, x.sr) + b.tick (f * dB * det, x.sr) + h.tick (f * 2 * det, x.sr) * 0.3f;
        m += bp (dn()) * dnG * ly.next();
        m *= 0.4f;
        m *= amB + l.tick (100, x.sr) * lG;
        return hp (d (m)) + tr.tick (t);
    }
};

struct FmV
{
    Osc c, m; Noise fn; Biquad hp; Env e; Transient tr; float f = 0, ratio = 1, mg0 = 0, mg1 = 0, mgTau = 0.01f, fnG = 0;
    void init (const VCtx& x)
    {
        static constexpr float RS[9] = { 0.5f, 1, 1.5f, 2, 3, 3.5f, 4, 5, 7 };
        const auto& v = *x.v; f = x.f;
        ratio = RS[std::clamp ((int) std::lround (v.chr * 8), 0, 8)];
        c.type = (int) v.wave; m.type = 0;
        mg0 = f * v.mod * 20; mg1 = f * v.mod * 0.8f; mgTau = v.decay * 0.6f + 0.005f; fnG = f * v.mod * 0.6f;
        hp.set (Biquad::HP, 2500, 1, 0, x.sr); e.set (0.4f, v.decay + 0.02f, 0.0002f);
        tr.init (0.5f, 2000, 0.0035f, x.sr);
    }
    inline float tick (const VCtx& x, double t, float det)
    {
        const float idx = mg1 + (mg0 - mg1) * std::exp (-(float) t / mgTau);
        const float nz = fn();
        const double fc = f * det + m.tick (f * ratio * det, x.sr) * idx + nz * fnG;
        return c.tick (fc, x.sr) * 0.7f + hp (nz) * e.at (t) + tr.tick (t);
    }
};

struct Experim
{
    Osc o, sh; Noise nz; Biquad hp; Fold fold; Transient tr; Layer ly;
    float f = 0, cur = 0, nzG = 0, stepT = 0.05f, chr = 0; double next = 0; int hops = 0;
    void init (const VCtx& x)
    {
        const auto& v = *x.v; f = cur = x.f; chr = v.chr;
        o.type = (int) v.wave; sh.type = 3; stepT = 1.0f / (15 + v.chr * 60); next = stepT; hops = 0;
        hp.set (Biquad::HP, 1500, 1, 0, x.sr); nzG = 0.35f + 0.6f * v.mod; ly.start (v.decay, x.sr);
        fold.set (1 + v.mod * 4); tr.init (0.7f, 2500, 0.002f, x.sr);
    }
    inline float tick (const VCtx& x, double t, float det)
    {
        if (t >= next && hops < 96 && next < x.end)
        {
            cur = f * std::pow (2.0f, std::floor (hitRng().uni() * 24) * chr / 4);
            next += stepT; ++hops;
        }
        float y = hp (nz() * sh.tick (1.0 / stepT, x.sr)) * nzG * ly.next();
        y += fold (o.tick (cur * det, x.sr) * 0.6f) * 0.6f;
        return y + tr.tick (t);
    }
};

using AnyVoice = std::variant<std::monostate, Kick, Snare, HiHat, NoiseV, Tom, EmBass, RadioPulse, ResMetal, EDrone, FmV, Experim>;

//==============================================================================
/** One sounding hit: the engine plus the VCA envelope of the prototype's hit(). */
struct Voice
{
    AnyVoice eng;
    VoiceParams v;
    VCtx ctx {};
    bool active = false;
    double t = 0, dt = 0, a = 0.001, ge = 0.2, end = 0.3, chokeAt = -1;
    float amp = 1, gAtGe = 0, gAtChoke = 0;

    void start (int engineIndex, const VoiceParams& p, float freq, float ampIn, double gate, float sr)
    {
        v = p; amp = ampIn; t = 0; dt = 1.0 / sr; chokeAt = -1;
        a = std::max (0.0005f, v.atk);
        ge = std::max (gate, a + 0.002);
        end = ge + v.rel * 1.3 + 0.03;
        if (v.sus < 0.01f) end = std::min (end, a + v.dec * 1.6 + 0.04);
        end = std::max (end, 0.03);
        ctx = { sr, freq, end, &v };
        gAtGe = vcaRaw (ge);
        switch (engineIndex)
        {
            case 0: eng.emplace<Kick>(); break;     case 1: eng.emplace<Snare>(); break;
            case 2: eng.emplace<HiHat>(); break;    case 3: eng.emplace<NoiseV>(); break;
            case 4: eng.emplace<Tom>(); break;      case 5: eng.emplace<EmBass>(); break;
            case 6: eng.emplace<RadioPulse>(); break; case 7: eng.emplace<ResMetal>(); break;
            case 8: eng.emplace<EDrone>(); break;   case 9: eng.emplace<FmV>(); break;
            default: eng.emplace<Experim>(); break;
        }
        std::visit ([this] (auto& e) { if constexpr (! std::is_same_v<std::decay_t<decltype (e)>, std::monostate>) e.init (ctx); }, eng);
        active = true;
    }

    /** ADSR before release/choke: attack ramp, then setTarget towards sustain. */
    float vcaRaw (double tt) const
    {
        if (tt < a) return amp * (float) (tt / a);
        const float s = amp * v.sus, tau = std::max (1e-4f, v.dec / 3.5f);
        return s + (amp - s) * std::exp (-(float) (tt - a) / tau);
    }
    float vca (double tt) const
    {
        float g = tt < ge ? vcaRaw (tt) : gAtGe * std::exp (-(float) (tt - ge) / std::max (1e-4f, v.rel / 3.5f));
        if (chokeAt >= 0 && tt >= chokeAt) g = gAtChoke * std::exp (-(float) (tt - chokeAt) / 0.004f);
        return g;
    }
    /** A new hit on the same channel: fade this one out in ~4 ms and stop it 40 ms later. */
    void choke()
    {
        if (! active || chokeAt >= 0) return;
        gAtChoke = vca (t); chokeAt = t; end = std::min (end, t + 0.04);
    }

    /** Note-off for held (MIDI) notes: start the release stage now. */
    void release()
    {
        if (! active || chokeAt >= 0 || t >= ge) return;
        gAtGe = vca (t); ge = t;
        end = std::max (t + 0.005, ge + v.rel * 1.3 + 0.03);
    }

    inline float tick (float detMul)
    {
        if (! active) return 0;
        if (t >= end) { active = false; eng.emplace<std::monostate>(); return 0; }
        const float g = vca (t);
        const float y = std::visit ([&] (auto& e) -> float {
            if constexpr (std::is_same_v<std::decay_t<decltype (e)>, std::monostate>) return 0.0f;
            else return e.tick (ctx, t, detMul);
        }, eng);
        t += dt;
        return y * g;
    }
};
} // namespace mg
