// MAGNETIC – DSP building blocks.
// These mirror the Web Audio nodes the GUI prototype was voiced with (BiquadFilterNode formulas,
// WaveShaper curves, AudioParam ramps), so the plugin sounds like the prototype.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace mg
{
constexpr double kPi = 3.14159265358979323846;

inline float dbToGain (float db) { return std::pow (10.0f, db / 20.0f); }
inline float faderGain (float v) { return v <= 0.0f ? 0.0f : (v / 0.75f) * (v / 0.75f); }
inline float clamp1 (float x) { return x < -1.0f ? -1.0f : (x > 1.0f ? 1.0f : x); }

//==============================================================================
struct Rng
{
    uint32_t s;
    explicit Rng (uint32_t seed = 0x9E3779B9u) : s (seed ? seed : 1u) {}
    inline uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    inline float uni() { return (float) (next() >> 8) * (1.0f / 16777216.0f); }   // [0,1)
    inline float bi() { return uni() * 2.0f - 1.0f; }                               // [-1,1)
};

/** Shared random source for per-hit decisions (audio thread only). */
inline Rng& hitRng() { static Rng r (0xA341316Cu); return r; }
inline uint32_t newSeed() { return hitRng().next() | 1u; }

//==============================================================================
/** Waveshaper curves (input clamped to [-1,1] like a WaveShaperNode). */
inline float quarter (float k) { return std::round (k * 4.0f) / 4.0f; }
struct Drive
{
    float k = 1, norm = 1;
    void set (float amount) { k = std::max (0.25f, quarter (amount)); norm = 1.0f / std::tanh (k); }
    inline float operator() (float x) const { return std::tanh (k * clamp1 (x)) * norm; }
};
struct Fold
{
    float k = 1;
    void set (float amount) { k = quarter (amount) * (float) kPi * 0.5f; }
    inline float operator() (float x) const { return std::sin (clamp1 (x) * k); }
};
inline float tanhCurve (float x, float k) { return std::tanh (k * clamp1 (x)) / std::tanh (k); }

//==============================================================================
/** Biquad with the coefficient formulas of the Web Audio BiquadFilterNode.
    Lowpass/highpass Q is in dB (as in Web Audio); bandpass/peaking Q is linear. */
struct Biquad
{
    enum Type { LP, HP, BP, LS, HS, PK };
    Type type = LP;
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    float f = 1000, q = 1, g = 0;

    void set (Type t, float freq, float Q, float gainDb, float sr)
    {
        type = t; f = freq; q = Q; g = gainDb;
        update (sr);
    }
    void setFreq (float freq, float sr) { if (freq != f) { f = freq; update (sr); } }

    void update (float sr)
    {
        const double nyq = sr * 0.5;
        const double fr = std::clamp ((double) f, 1.0, nyq * 0.9995);
        const double w0 = 2.0 * kPi * fr / sr, cw = std::cos (w0), sw = std::sin (w0);
        double B0, B1, B2, A0, A1, A2;
        switch (type)
        {
            case LP: case HP:
            {
                const double G = std::pow (10.0, q / 20.0), alpha = sw / (2.0 * G);
                if (type == LP) { B0 = (1 - cw) / 2; B1 = 1 - cw; B2 = (1 - cw) / 2; }
                else            { B0 = (1 + cw) / 2; B1 = -(1 + cw); B2 = (1 + cw) / 2; }
                A0 = 1 + alpha; A1 = -2 * cw; A2 = 1 - alpha;
                break;
            }
            case BP:
            {
                const double alpha = sw / (2.0 * std::max (0.0001, (double) q));
                B0 = alpha; B1 = 0; B2 = -alpha; A0 = 1 + alpha; A1 = -2 * cw; A2 = 1 - alpha;
                break;
            }
            case PK:
            {
                const double A = std::pow (10.0, g / 40.0), alpha = sw / (2.0 * std::max (0.0001, (double) q));
                B0 = 1 + alpha * A; B1 = -2 * cw; B2 = 1 - alpha * A; A0 = 1 + alpha / A; A1 = -2 * cw; A2 = 1 - alpha / A;
                break;
            }
            default: // shelves, slope S = 1
            {
                const double A = std::pow (10.0, g / 40.0), alpha = sw / 2.0 * std::sqrt (2.0), sa = 2.0 * std::sqrt (A) * alpha;
                if (type == LS)
                {
                    B0 = A * ((A + 1) - (A - 1) * cw + sa); B1 = 2 * A * ((A - 1) - (A + 1) * cw); B2 = A * ((A + 1) - (A - 1) * cw - sa);
                    A0 = (A + 1) + (A - 1) * cw + sa;       A1 = -2 * ((A - 1) + (A + 1) * cw);    A2 = (A + 1) + (A - 1) * cw - sa;
                }
                else
                {
                    B0 = A * ((A + 1) + (A - 1) * cw + sa); B1 = -2 * A * ((A - 1) + (A + 1) * cw); B2 = A * ((A + 1) + (A - 1) * cw - sa);
                    A0 = (A + 1) - (A - 1) * cw + sa;       A1 = 2 * ((A - 1) - (A + 1) * cw);      A2 = (A + 1) - (A - 1) * cw - sa;
                }
            }
        }
        b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
    }

    inline float operator() (float x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return (float) y;
    }
    void reset() { z1 = z2 = 0; }
};

//==============================================================================
/** Oscillator: 0 sine, 1 triangle, 2 saw, 3 square (poly-BLEP band limiting). */
struct Osc
{
    int type = 0;
    double ph = 0;

    static inline double blep (double t, double dt)
    {
        if (t < dt) { t /= dt; return t + t - t * t - 1.0; }
        if (t > 1.0 - dt) { t = (t - 1.0) / dt; return t * t + t + t + 1.0; }
        return 0.0;
    }
    inline float tick (double freq, double sr)
    {
        const double dt = freq / sr, adt = std::min (0.5, std::abs (dt));
        double v;
        switch (type)
        {
            case 0: v = std::sin (2.0 * kPi * ph); break;
            case 1: v = ph < 0.5 ? 4.0 * ph - 1.0 : 3.0 - 4.0 * ph; break;
            // saw and square are scaled like Web Audio's band-limited tables, which are normalised to a peak
            // of 1 including the Gibbs overshoot (about 1.18), so their body sits at about 0.85
            case 2: v = 2.0 * ph - 1.0; if (adt > 0) v -= blep (ph, adt); v *= 0.85; break;
            default:
                v = ph < 0.5 ? 1.0 : -1.0;
                if (adt > 0) { v += blep (ph, adt); v -= blep (std::fmod (ph + 0.5, 1.0), adt); }
                v *= 0.85;
        }
        ph += dt;
        ph -= std::floor (ph);
        return (float) v;
    }
};

/** Simple (non band-limited) LFO shapes, same order as the oscillator. */
inline float lfoShape (int type, double ph)
{
    switch (type)
    {
        case 0: return (float) std::sin (2.0 * kPi * ph);
        case 1: return (float) (ph < 0.5 ? 4.0 * ph - 1.0 : 3.0 - 4.0 * ph);
        case 2: return (float) (2.0 * ph - 1.0);
        default: return ph < 0.5 ? 1.0f : -1.0f;
    }
}

struct Noise
{
    Rng r;
    Noise() : r (newSeed()) {}
    void reseed() { r = Rng (newSeed()); }
    inline float operator()() { return r.bi(); }
};

//==============================================================================
/** Crackle buffer: sparse decaying impulses over a faint noise floor (4 s, looped). */
struct CrackleTable
{
    std::vector<float> d;
    double sr = 0;
    void build (double sampleRate)
    {
        if (sr == sampleRate && ! d.empty()) return;
        sr = sampleRate;
        d.assign ((size_t) (sampleRate * 4), 0.0f);
        Rng r (0x5EEDu);
        const size_t n = d.size();
        for (size_t i = 0; i < n; ++i)
        {
            if (r.uni() < 0.0009f)
            {
                const float a = r.bi();
                const int l = 1 + (int) (r.uni() * 6);
                for (int j = 0; j < l && i + (size_t) j < n; ++j) d[i + (size_t) j] += a * (1.0f - (float) j / (float) l);
            }
            else d[i] += r.bi() * 0.004f;
        }
    }
};
inline CrackleTable& crackleTable() { static CrackleTable t; return t; }

struct Crackle
{
    double pos = 0, rate = 1;
    void start (double r) { rate = r; const auto& t = crackleTable(); pos = hitRng().uni() * std::min<double> (t.d.size(), t.sr * 3.0); }
    inline float operator()()
    {
        const auto& t = crackleTable();
        const size_t n = t.d.size();
        if (n == 0) return 0.0f;
        const size_t i0 = (size_t) pos, i1 = (i0 + 1) % n;
        const float fr = (float) (pos - (double) i0);
        const float y = t.d[i0] * (1 - fr) + t.d[i1] * fr;
        pos += rate;
        if (pos >= (double) n) pos -= (double) n;
        return y;
    }
};

//==============================================================================
/** Envelope used by the voices: linear attack to pk in `a`, then exponential decay (tau = dec/3.5). */
struct Env
{
    float pk = 0, a = 0.0008f, tau = 0.01f;
    void set (float peak, float dec, float att = 0.0008f) { pk = peak; a = att; tau = std::max (0.001f, dec / 3.5f); }
    inline float at (double t) const
    {
        if (t < 0) return 0;
        if (t < a) return pk * (float) (t / a);
        return pk * std::exp (-(float) (t - a) / tau);
    }
};

/** AudioParam.exponentialRampToValueAtTime from v0 at 0 to v1 at t1. */
struct ExpRamp
{
    double v0 = 1, v1 = 1, t1 = 0.001;
    void set (double a, double b, double time) { v0 = std::max (1e-6, a); v1 = std::max (1e-6, b); t1 = std::max (1e-6, time); }
    inline double at (double t) const { return t >= t1 ? v1 : v0 * std::pow (v1 / v0, t / t1); }
};

/** One-pole smoother, like AudioParam.setTargetAtTime with a fixed time constant. */
struct Smooth
{
    float v = 0, target = 0, coef = 0;
    void setup (double sr, double tau) { coef = (float) std::exp (-1.0 / (tau * sr)); }
    void reset (float x) { v = target = x; }
    inline float next() { v = target + (v - target) * coef; return v; }
    bool moving() const { return std::abs (v - target) > 1e-6f * (1.0f + std::abs (target)); }
};

//==============================================================================
/** Fractional delay line (linear interpolation). */
struct DelayLine
{
    std::vector<float> b;
    size_t w = 0;
    void init (size_t n) { b.assign (n, 0.0f); w = 0; }
    inline void push (float x) { b[w] = x; if (++w >= b.size()) w = 0; }
    inline float read (double delaySamples) const
    {
        const size_t n = b.size();
        delaySamples = std::clamp (delaySamples, 1.0, (double) n - 2.0);
        double r = (double) w - delaySamples;
        while (r < 0) r += (double) n;
        const size_t i0 = (size_t) r, i1 = (i0 + 1) % n;
        const float fr = (float) (r - (double) i0);
        return b[i0] * (1 - fr) + b[i1] * fr;
    }
    void clear() { std::fill (b.begin(), b.end(), 0.0f); }
};

//==============================================================================
/** Feed-forward compressor modelled on the Web Audio DynamicsCompressorNode (Chromium):
    the same exponential knee curve, ratio slope above the knee, and automatic make-up gain. */
struct Compressor
{
    float thresh = -24, ratio = 12, knee = 30, attack = 0.003f, release = 0.25f;
    float env = 0, makeup = 1, aC = 0, rC = 0;
    double lt = 0.063, kt = 0.063, ktDb = -24, ykDb = -24, k = 5, slope = 1.0 / 12;

    void setup (double sr) { aC = (float) std::exp (-1.0 / (attack * sr)); rC = (float) std::exp (-1.0 / (release * sr)); updateMakeup(); }
    void set (float t, float r, float kn, float a, float rel, double sr) { thresh = t; ratio = r; knee = kn; attack = a; release = rel; setup (sr); }

    double kneeCurve (double x, double kk) const { return x < lt ? x : lt + (1.0 - std::exp (-kk * (x - lt))) / kk; }
    static double toDb (double x) { return 20.0 * std::log10 (std::max (1e-12, x)); }
    double saturate (double x) const
    {
        if (x < kt) return kneeCurve (x, k);
        return std::pow (10.0, (ykDb + slope * (toDb (x) - ktDb)) / 20.0);
    }
    void updateMakeup()
    {
        lt = std::pow (10.0, thresh / 20.0); ktDb = thresh + knee; kt = std::pow (10.0, ktDb / 20.0); slope = 1.0 / ratio;
        auto slopeAt = [this] (double x, double kk) { const double x2 = x * 1.001; return (toDb (kneeCurve (x2, kk)) - toDb (kneeCurve (x, kk))) / (toDb (x2) - toDb (x)); };
        double lo = 0.1, hi = 10000.0; k = 5.0;
        for (int i = 0; i < 15; ++i) { if (slopeAt (kt, k) < slope) hi = k; else lo = k; k = std::sqrt (lo * hi); }
        ykDb = toDb (kneeCurve (kt, k));
        makeup = (float) std::pow (1.0 / saturate (1.0), 0.6);
    }
    /** Returns the gain to apply for a detector input level (linear). */
    inline float gainFor (float level)
    {
        const float c = level > env ? aC : rC;
        env = level + (env - level) * c;
        if (env <= lt) return makeup;
        return (float) (saturate (env) / env) * makeup;
    }
};

/** Stereo width (the prototype's M/S matrix): a = (1+w)/2, b = (1-w)/2. */
inline void applyWidth (float& l, float& r, float w)
{
    const float a = (1 + w) * 0.5f, b = (1 - w) * 0.5f, L = l, R = r;
    l = a * L + b * R;
    r = b * L + a * R;
}
} // namespace mg
