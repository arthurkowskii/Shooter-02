#pragma once

// SCULPT — procedural impact engine for Shooter 02.
//
// Header-only, offline, deterministic. A recording is analysed (regions +
// spectral profile), a region is selected, and a Recipe describes how that
// source is sculpted into a four-layer impact:
//
//   Layer 0 "Onset" : transient / click
//   Layer 1 "Body"  : source-derived body, identity-preserving
//   Layer 2 "Thump" : sub oscillator + low-passed source thump
//   Layer 3 "Tail"  : diffusion/reverb tail, air and granular bursts
//
// All macro and detail values are normalised to [0, 1]. Use generate() to get
// a family preset, mutate() to derive a seeded variation, and render() to get
// four stems plus their exact sum in Render::mix. All output is stereo
// (two channels), even for mono input. Output is peak-normalised to about
// -1 dBFS; silent input yields silent stems of the normal calculated length.
//
// Persistence: sculpt::save(recipe) returns a juce::ValueTree of type
// "SCULPT" (version 1). sculpt::load(tree) validates and clamps every field;
// missing or invalid properties fall back to Recipe{} defaults.

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <vector>

namespace sculpt
{

//==============================================================================
// Public constants
//==============================================================================

static constexpr int kNumLayers   = 4;
static constexpr int kNumMacros   = 6;
static constexpr int kNumDetails  = 16;
static constexpr int kNumFamilies = 7;
static constexpr int kMaxRegions  = 64;
static constexpr float kOutputPeak = 0.891251f; // -1 dBFS

// Macro order is contractual: Punch, Weight, Length, Pitch, Chaos, Character.
static constexpr const char* macroNames[] = {
    "Punch", "Weight", "Length", "Pitch", "Chaos", "Character"
};

// Advanced parameters. See the comments in Recipe / the section below for the
// exact mapping of each 0..1 value.
static constexpr const char* detailNames[] = {
    "Attack",    // 0 soft/rounded  | 0.5 natural | 1 hard, clicky transient
    "Decay",     // 0 gated/tight   | 0.5 natural | 1 sustained/blooming body
    "Grain",     // 0 no grains     | 1 dense granular burst cloud
    "GrainSize", // 0 ~6 ms grains  | 1 ~146 ms grains (log-ish)
    "Scatter",   // 0 tight bursts  | 1 wide, late, randomised bursts
    "PitchEnv",  // 0 no sub/modal drop | 1 strong downward pitch envelope
    "Tone",      // 0 dark          | 0.5 neutral | 1 bright
    "FilterEnv", // 0 static filter | 1 strong transient-to-decay filter sweep
    "Resonance", // 0 clean         | 1 high-Q resonant filter + modal ring
    "Sub",       // 0 no sub oscillator | 1 full sub oscillator
    "SubTune",   // sub base frequency, 0 = 30 Hz .. 1 = 90 Hz (log)
    "Tail",      // 0 no reverb/air tail | 1 maximum tail/reverb/air level
    "Space",     // 0 tight/short diffusion | 1 large/diffuse space
    "Drive",     // 0 clean         | 1 heavy saturation
    "Identity",  // 0 free stylisation | 1 maximum source spectral conservation
    "Width"      // 0 mono          | 0.5 natural stereo | 1 wide (x1.8 side)
};

// Family order matches familyNames[] and generate(family, seed).
static constexpr const char* familyNames[] = {
    "Tight", "Heavy", "Metallic", "Organic", "Glitch", "Cinematic", "Fireball"
};

static constexpr const char* layerNames[] = {
    "Onset", "Body", "Thump", "Tail"
};

enum class Macro : int { Punch = 0, Weight, Length, Pitch, Chaos, Character };
enum class Detail : int
{
    Attack = 0, Decay, Grain, GrainSize, Scatter, PitchEnv, Tone, FilterEnv,
    Resonance, Sub, SubTune, Tail, Space, Drive, Identity, Width
};
enum class Layer : int { Onset = 0, Body, Thump, Tail };
enum class Family : int { Tight = 0, Heavy, Metallic, Organic, Glitch, Cinematic, Fireball };

static constexpr const char* kRecipeTreeType = "SCULPT";
static constexpr int kRecipeVersion = 1;

//==============================================================================
// Data types
//==============================================================================

struct Recipe
{
    int family = 0;
    std::uint32_t seed = 0;     // seeds all deterministic variation in render/mutate
    float macro[kNumMacros] = { 0.5f, 0.5f, 0.5f, 0.5f, 0.25f, 0.5f };

    // Defaults describe a balanced, moderately source-faithful impact.
    float detail[kNumDetails] = {
        0.5f,  // Attack
        0.5f,  // Decay
        0.0f,  // Grain
        0.35f, // GrainSize
        0.3f,  // Scatter
        0.25f, // PitchEnv
        0.5f,  // Tone
        0.35f, // FilterEnv
        0.25f, // Resonance
        0.35f, // Sub
        0.5f,  // SubTune
        0.4f,  // Tail
        0.45f, // Space
        0.25f, // Drive
        0.65f, // Identity
        0.5f   // Width
    };

    int region = -1;           // -1 = auto (Analysis::bestRegion), else region index (clamped)
    bool lockAttack = false;   // preserve the source attack; also locks Punch/Attack in mutate()
    std::shared_ptr<const Recipe> onset;

    bool operator== (const Recipe& o) const noexcept
    {
        if (family != o.family || seed != o.seed || region != o.region || lockAttack != o.lockAttack)
            return false;
        for (int i = 0; i < kNumMacros; ++i)
            if (macro[i] != o.macro[i]) return false;
        for (int i = 0; i < kNumDetails; ++i)
            if (detail[i] != o.detail[i]) return false;
        return true;
    }
    bool operator!= (const Recipe& o) const noexcept { return ! (*this == o); }
};

struct Region
{
    int startSample = 0;         // inclusive, in input samples
    int endSample = 0;           // exclusive, in input samples
    float startSeconds = 0.0f;
    float durationSeconds = 0.0f;
    float peak = 0.0f;           // linear, all channels
    float rms = 0.0f;            // linear, all channels
    float centroidHz = 0.0f;     // spectral centroid (20 Hz..min(20 kHz, Nyquist))
    float lowRatio = 0.0f;       // < 200 Hz energy share
    float midRatio = 0.0f;       // 200 Hz..2 kHz energy share
    float highRatio = 0.0f;      // > 2 kHz energy share (ratios sum to 1)
    float noisiness = 0.0f;      // 0 tonal .. 1 noise-like (spectral flatness, mapped)
    float impactScore = 0.0f;    // 0..1, used for automatic region selection
    int attackSamples = 0;       // samples from region start to sample peak

    int getLengthSamples() const noexcept { return endSample - startSample; }
};

struct Analysis
{
    double sampleRate = 0.0;
    int numSamples = 0;
    int numChannels = 0;
    std::vector<Region> regions; // chronological, at most kMaxRegions
    int bestRegion = -1;         // index of highest impactScore, -1 if silent/empty
    float peak = 0.0f;
    float centroidHz = 0.0f;
    float lowRatio = 0.0f;
    float midRatio = 0.0f;
    float highRatio = 0.0f;
    float noisiness = 0.0f;

    bool empty() const noexcept { return regions.empty(); }
};

struct Render
{
    std::array<juce::AudioBuffer<float>, kNumLayers> layers; // 2 channels, same length as mix
    juce::AudioBuffer<float> mix;                           // exact sum of layers
};

//==============================================================================
// Internal helpers
//==============================================================================

namespace impl
{

static constexpr double kPi = 3.14159265358979323846;
static constexpr double kTwoPi = 6.28318530717958647692;

inline float clamp01 (float v) noexcept
{
    return v <= 0.0f ? 0.0f : (v >= 1.0f ? 1.0f : v);
}

inline float clampf (float v, float lo, float hi) noexcept
{
    return v < lo ? lo : (v > hi ? hi : v);
}

inline double clampd (double v, double lo, double hi) noexcept
{
    return v < lo ? lo : (v > hi ? hi : v);
}

inline float finiteOr (float v, float fallback) noexcept
{
    return std::isfinite (v) ? v : fallback;
}

inline Recipe makeDefaultRecipe() noexcept
{
    return Recipe{};
}

inline Recipe sanitise (const Recipe& in) noexcept
{
    const Recipe def;
    Recipe r = in;
    r.family = juce::jlimit (0, kNumFamilies - 1, r.family);
    r.region = juce::jlimit (-1, kMaxRegions - 1, r.region);
    for (int i = 0; i < kNumMacros; ++i)
        r.macro[i] = clamp01 (finiteOr (r.macro[i], def.macro[i]));
    for (int i = 0; i < kNumDetails; ++i)
        r.detail[i] = clamp01 (finiteOr (r.detail[i], def.detail[i]));
    return r;
}

// SplitMix64 — small, portable, explicitly specified PRNG. Never use
// juce::Random or std::distributions here: render() must be reproducible.
struct Rng
{
    std::uint64_t state;

    explicit Rng (std::uint64_t s) noexcept : state (s) {}

    std::uint64_t nextU64() noexcept
    {
        state += 0x9E3779B97F4A7C15ULL;
        std::uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    std::uint32_t nextU32() noexcept { return static_cast<std::uint32_t> (nextU64() >> 32); }

    // [0, 1)
    float nextFloat() noexcept { return static_cast<float> (nextU32() >> 8) * (1.0f / 16777216.0f); }

    // [-1, 1)
    float bipolar() noexcept { return nextFloat() * 2.0f - 1.0f; }

    // Uniform in [0, n), n > 0
    int below (int n) noexcept { return n <= 1 ? 0 : static_cast<int> (nextU64() % static_cast<std::uint64_t> (n)); }

    // Approximate unit-variance normal via sum of four uniforms (Irwin-Hall).
    float normal() noexcept
    {
        return (nextFloat() + nextFloat() + nextFloat() + nextFloat() - 2.0f) * 1.7320508f;
    }
};

inline std::uint64_t seedFor (std::uint32_t seed, std::uint64_t stream) noexcept
{
    Rng r ((static_cast<std::uint64_t> (seed) << 32) ^ stream ^ 0x5343554C50544453ULL);
    return r.nextU64();
}

// TPT state-variable filter (Zavalishin). Double precision state for stability
// at high resonance. lp() = low-pass, bp() = unity-peak band-pass, hp() = high-pass.
struct Svf
{
    double g = 1.0, k = 1.41421356237, a1 = 0.5, a2 = 0.0, a3 = 0.0;
    double ic1 = 0.0, ic2 = 0.0;

    void reset() noexcept { ic1 = ic2 = 0.0; }

    void set (double cutoffHz, double q, double sampleRate) noexcept
    {
        cutoffHz = clampd (cutoffHz, 10.0, 0.45 * sampleRate);
        g = std::tan (kPi * cutoffHz / sampleRate);
        k = 1.0 / std::max (0.05, q);
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    struct Out { double lp, bp, hp; };

    inline Out process (double v0) noexcept
    {
        const double v3 = v0 - ic2;
        const double v1 = a1 * ic1 + a2 * v3;
        const double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        Out o;
        o.bp = k * v1;
        o.lp = v2;
        o.hp = v0 - k * v1 - v2;
        return o;
    }
};

// Coherent FFT spectrum accumulator used for analysis and band profiles.
struct SpectrumSummary
{
    float centroidHz = 0.0f, lowRatio = 0.0f, midRatio = 0.0f, highRatio = 0.0f, noisiness = 0.0f;
};

inline SpectrumSummary summariseSpectrum (const std::vector<double>& power, int fftSize, double sampleRate)
{
    SpectrumSummary s;
    const double binHz = sampleRate / static_cast<double> (fftSize);
    const double nyq = 0.5 * sampleRate;
    const double fMax = std::min (20000.0, nyq);
    const double lowEnd = 20.0;

    double magSum = 0.0, centroidNum = 0.0;
    double low = 0.0, mid = 0.0, high = 0.0;

    const int maxBin = std::min (fftSize / 2, static_cast<int> (fMax / binHz));
    for (int b = 1; b <= maxBin; ++b)
    {
        const double f = b * binHz;
        if (f < lowEnd) continue;
        const double mag = std::sqrt (std::max (0.0, power[static_cast<size_t> (b)]));
        magSum += mag;
        centroidNum += f * mag;
        const double p = std::max (0.0, power[static_cast<size_t> (b)]);
        if (f < 200.0) low += p;
        else if (f < 2000.0) mid += p;
        else high += p;
    }

    if (magSum > 1e-20)
        s.centroidHz = static_cast<float> (clampd (centroidNum / magSum, 0.0, fMax));

    const double total = low + mid + high;
    if (total > 1e-20)
    {
        s.lowRatio  = static_cast<float> (low / total);
        s.midRatio  = static_cast<float> (mid / total);
        s.highRatio = static_cast<float> (high / total);
    }

    // Spectral flatness over 100 Hz..min(12 kHz, 0.45 sr), mapped from log10.
    double logSum = 0.0, arith = 0.0;
    int count = 0;
    const double flatLo = 100.0;
    const double flatHi = std::min (12000.0, 0.45 * sampleRate);
    for (int b = 1; b <= fftSize / 2; ++b)
    {
        const double f = b * binHz;
        if (f < flatLo) continue;
        if (f > flatHi) break;
        const double p = std::max (0.0, power[static_cast<size_t> (b)]);
        logSum += std::log (p + 1e-20);
        arith += p;
        ++count;
    }
    if (count > 0 && arith > 1e-20)
    {
        const double geo = std::exp (logSum / count);
        const double flat = clampd (geo / (arith / count), 1e-9, 1.0);
        s.noisiness = static_cast<float> (clampd ((std::log10 (flat) + 3.0) / 2.5, 0.0, 1.0));
    }
    return s;
}

// Analyse a mono mix of input[channel(s)] over [start, end). Frames are evenly
// spaced, Hann-windowed and zero-padded when necessary. Deterministic.
inline SpectrumSummary analyseRange (const juce::AudioBuffer<float>& input, int start, int end,
                                     double sampleRate, int fftOrder = 11)
{
    SpectrumSummary empty;
    const int n = input.getNumSamples();
    const int ch = input.getNumChannels();
    start = juce::jlimit (0, n, start);
    end = juce::jlimit (start, n, end);
    const int len = end - start;
    if (len <= 0 || ch <= 0 || sampleRate <= 0.0) return empty;

    const int fftSize = 1 << fftOrder;
    juce::dsp::FFT fft (fftOrder);
    std::vector<float> data (static_cast<size_t> (2 * fftSize), 0.0f);
    std::vector<double> power (static_cast<size_t> (fftSize / 2 + 1), 0.0);
    std::vector<float> window (static_cast<size_t> (fftSize));
    for (int i = 0; i < fftSize; ++i)
        window[static_cast<size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (kTwoPi * i / fftSize));

    const int maxFrames = 16;
    const int frames = len <= fftSize ? 1 : std::min (maxFrames, 1 + (len - 1) / std::max (1, fftSize / 2));
    for (int f = 0; f < frames; ++f)
    {
        const int frameStart = frames == 1 ? start
            : start + static_cast<int> ((static_cast<std::int64_t> (len - fftSize > 0 ? len - fftSize : 0) * f) / std::max (1, frames - 1));
        std::fill (data.begin(), data.end(), 0.0f);
        for (int i = 0; i < fftSize; ++i)
        {
            const int idx = frameStart + i;
            if (idx < start || idx >= end) continue;
            double m = 0.0;
            for (int c = 0; c < ch; ++c)
                m += static_cast<double> (input.getSample (c, idx));
            m /= static_cast<double> (ch);
            data[static_cast<size_t> (i)] = static_cast<float> (m) * window[static_cast<size_t> (i)];
        }
        fft.performRealOnlyForwardTransform (data.data(), true);
        for (int b = 0; b <= fftSize / 2; ++b)
        {
            const double re = data[static_cast<size_t> (2 * b)];
            const double im = data[static_cast<size_t> (2 * b + 1)];
            power[static_cast<size_t> (b)] += re * re + im * im;
        }
    }
    return summariseSpectrum (power, fftSize, sampleRate);
}

// Log-spaced band profile (bandCount bands from 40 Hz to 18 kHz / Nyquist).
// Returns relative band levels in dB: strongest band = 0 dB, floor = -80 dB.
inline std::vector<float> computeBandProfile (const juce::AudioBuffer<float>& buffer, int start, int length,
                                              double sampleRate, int bandCount = 20, int fftOrder = 10)
{
    std::vector<float> out (static_cast<size_t> (std::max (1, bandCount)), -80.0f);
    const int n = buffer.getNumSamples();
    const int ch = buffer.getNumChannels();
    if (n <= 0 || ch <= 0 || length <= 0 || sampleRate <= 0.0) return out;

    start = juce::jlimit (0, n, start);
    const int end = juce::jlimit (start, n, start + length);
    const int len = end - start;
    if (len <= 0) return out;

    const int fftSize = 1 << fftOrder;
    juce::dsp::FFT fft (fftOrder);
    std::vector<float> data (static_cast<size_t> (2 * fftSize), 0.0f);
    std::vector<double> power (static_cast<size_t> (fftSize / 2 + 1), 0.0);
    std::vector<float> window (static_cast<size_t> (fftSize));
    for (int i = 0; i < fftSize; ++i)
        window[static_cast<size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (kTwoPi * i / fftSize));

    const int frames = len <= fftSize ? 1 : std::min (24, 1 + (len - 1) / std::max (1, fftSize / 2));
    for (int f = 0; f < frames; ++f)
    {
        const int maxStart = std::max (0, len - fftSize);
        const int local = frames == 1 ? 0 : static_cast<int> ((static_cast<std::int64_t> (maxStart) * f) / (frames - 1));
        std::fill (data.begin(), data.end(), 0.0f);
        for (int i = 0; i < fftSize; ++i)
        {
            const int idx = start + local + i;
            if (idx >= end) break;
            double m = 0.0;
            for (int c = 0; c < ch; ++c)
                m += static_cast<double> (buffer.getSample (c, idx));
            m /= static_cast<double> (ch);
            data[static_cast<size_t> (i)] = static_cast<float> (m) * window[static_cast<size_t> (i)];
        }
        fft.performRealOnlyForwardTransform (data.data(), true);
        for (int b = 0; b <= fftSize / 2; ++b)
        {
            const double re = data[static_cast<size_t> (2 * b)];
            const double im = data[static_cast<size_t> (2 * b + 1)];
            power[static_cast<size_t> (b)] += re * re + im * im;
        }
    }

    const double binHz = sampleRate / static_cast<double> (fftSize);
    const double fLo = 40.0;
    const double fHi = std::min (18000.0, 0.48 * sampleRate);
    const int nb = std::max (1, bandCount);
    std::vector<double> raw (static_cast<size_t> (nb), 0.0);
    for (int b = 0; b < nb; ++b)
    {
        const double e0 = fLo * std::pow (fHi / fLo, static_cast<double> (b) / nb);
        const double e1 = fLo * std::pow (fHi / fLo, static_cast<double> (b + 1) / nb);
        double sum = 0.0;
        int count = 0;
        for (int k = 1; k <= fftSize / 2; ++k)
        {
            const double f = k * binHz;
            if (f < e0) continue;
            if (f >= e1) break;
            sum += std::max (0.0, power[static_cast<size_t> (k)]);
            ++count;
        }
        raw[static_cast<size_t> (b)] = std::sqrt (count > 0 ? sum / count : sum);
    }

    double maxAmp = 0.0;
    for (double v : raw) maxAmp = std::max (maxAmp, v);
    const double floorAmp = std::max (maxAmp * 1e-4, 1e-12);
    double maxDb = -1.0e9;
    std::vector<double> db (static_cast<size_t> (nb), -80.0);
    for (int b = 0; b < nb; ++b)
    {
        const double amp = std::max (raw[static_cast<size_t> (b)], floorAmp);
        db[static_cast<size_t> (b)] = 20.0 * std::log10 (amp);
        maxDb = std::max (maxDb, db[static_cast<size_t> (b)]);
    }
    // Relative band levels: strongest band = 0 dB, floor = -80 dB.
    for (int b = 0; b < nb; ++b)
        out[static_cast<size_t> (b)] = static_cast<float> (clampd (db[static_cast<size_t> (b)] - maxDb, -80.0, 0.0));
    return out;
}

// STFT zero-phase spectral-envelope EQ. Multiplies every bin by a smooth gain
// curve interpolated across the log-spaced band centres. Identity gains
// reconstruct the signal to float precision.
inline void applyBandEq (juce::AudioBuffer<float>& buffer, double sampleRate,
                         const std::vector<float>& bandGainDb)
{
    const int n = buffer.getNumSamples();
    const int ch = buffer.getNumChannels();
    const int nb = static_cast<int> (bandGainDb.size());
    if (n <= 0 || ch <= 0 || nb <= 0 || sampleRate <= 0.0) return;

    constexpr int order = 10;
    constexpr int fftSize = 1 << order;
    constexpr int hop = fftSize / 4;
    juce::dsp::FFT fft (order);

    std::vector<float> window (fftSize);
    for (int i = 0; i < fftSize; ++i)
        window[static_cast<size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (kTwoPi * i / fftSize));

    const double fLo = 40.0;
    const double fHi = std::min (18000.0, 0.48 * sampleRate);
    const double logRange = std::log (fHi / fLo);

    // Gain for each non-negative bin, interpolated linearly in log-frequency.
    std::vector<float> binGain (fftSize / 2 + 1, 1.0f);
    for (int b = 0; b <= fftSize / 2; ++b)
    {
        const double f = b * sampleRate / fftSize;
        float gDb;
        if (f <= fLo) gDb = 0.0f;
        else
        {
            const double pos = juce::jlimit (0.0, 1.0, std::log (f / fLo) / std::max (1e-9, logRange)) * nb;
            const int i0 = juce::jlimit (0, nb - 1, static_cast<int> (std::floor (pos)));
            const int i1 = std::min (nb - 1, i0 + 1);
            const float t = static_cast<float> (juce::jlimit (0.0, 1.0, pos - i0));
            gDb = bandGainDb[static_cast<size_t> (i0)] * (1.0f - t) + bandGainDb[static_cast<size_t> (i1)] * t;
        }
        binGain[static_cast<size_t> (b)] = std::pow (10.0f, gDb / 20.0f);
    }

    std::vector<float> frameData (static_cast<size_t> (2 * fftSize));
    std::vector<float> out (static_cast<size_t> (n), 0.0f);
    std::vector<float> norm (static_cast<size_t> (n), 0.0f);
    std::vector<float> source (static_cast<size_t> (n), 0.0f);

    for (int c = 0; c < ch; ++c)
    {
        std::copy (buffer.getReadPointer (c), buffer.getReadPointer (c) + n, source.begin());
        std::fill (out.begin(), out.end(), 0.0f);
        std::fill (norm.begin(), norm.end(), 0.0f);

        for (int frameStart = -(fftSize - hop); frameStart < n; frameStart += hop)
        {
            std::fill (frameData.begin(), frameData.end(), 0.0f);
            for (int i = 0; i < fftSize; ++i)
            {
                const int idx = frameStart + i;
                if (idx < 0 || idx >= n) continue;
                frameData[static_cast<size_t> (i)] = source[static_cast<size_t> (idx)] * window[static_cast<size_t> (i)];
            }
            fft.performRealOnlyForwardTransform (frameData.data(), false);
            for (int k = 0; k < fftSize; ++k)
            {
                const int mirrored = k <= fftSize / 2 ? k : fftSize - k;
                const float g = binGain[static_cast<size_t> (mirrored)];
                frameData[static_cast<size_t> (2 * k)]     *= g;
                frameData[static_cast<size_t> (2 * k + 1)] *= g;
            }
            fft.performRealOnlyInverseTransform (frameData.data());
            for (int i = 0; i < fftSize; ++i)
            {
                const int idx = frameStart + i;
                if (idx < 0 || idx >= n) continue;
                const float w = window[static_cast<size_t> (i)];
                out[static_cast<size_t> (idx)] += frameData[static_cast<size_t> (i)] * w;
                norm[static_cast<size_t> (idx)] += w * w;
            }
        }

        auto* dst = buffer.getWritePointer (c);
        for (int i = 0; i < n; ++i)
            dst[i] = norm[static_cast<size_t> (i)] > 1e-6f ? out[static_cast<size_t> (i)] / norm[static_cast<size_t> (i)] : source[static_cast<size_t> (i)];
    }
}

// Boosts/cuts bands so the processed buffer's average spectral envelope moves
// toward the source profile. strength = 0 leaves it untouched.
inline void matchSpectralIdentity (juce::AudioBuffer<float>& processed, int validLength,
                                   const std::vector<float>& sourceProfileDb,
                                   const std::vector<float>& processedProfileDb,
                                   float strength, double sampleRate)
{
    const int nb = static_cast<int> (sourceProfileDb.size());
    if (nb <= 0 || static_cast<int> (processedProfileDb.size()) != nb) return;
    strength = clamp01 (strength);
    if (strength < 0.001f) return;

    std::vector<float> gains (static_cast<size_t> (nb), 0.0f);
    for (int b = 0; b < nb; ++b)
    {
        // Profiles are relative dB; keep corrections within +/-12 dB per band.
        const float diff = juce::jlimit (-12.0f, 12.0f, sourceProfileDb[static_cast<size_t> (b)] - processedProfileDb[static_cast<size_t> (b)]);
        gains[static_cast<size_t> (b)] = diff * strength;
    }
    // Light smoothing across neighbouring bands avoids narrow spikes.
    std::vector<float> smooth (gains);
    for (int b = 0; b < nb; ++b)
    {
        const float l = gains[static_cast<size_t> (std::max (0, b - 1))];
        const float r = gains[static_cast<size_t> (std::min (nb - 1, b + 1))];
        smooth[static_cast<size_t> (b)] = 0.25f * l + 0.5f * gains[static_cast<size_t> (b)] + 0.25f * r;
    }

    juce::AudioBuffer<float> tmp (processed.getNumChannels(), std::max (1, validLength));
    for (int c = 0; c < processed.getNumChannels(); ++c)
        tmp.copyFrom (c, 0, processed, c, 0, tmp.getNumSamples());
    applyBandEq (tmp, sampleRate, smooth);
    for (int c = 0; c < processed.getNumChannels(); ++c)
    {
        processed.copyFrom (c, 0, tmp, c, 0, tmp.getNumSamples());
        // Keep any tail beyond validLength untouched (normally zero).
    }
}

} // namespace impl

//==============================================================================
// Analysis
//==============================================================================

// Detect active regions (events separated by >= ~45 ms below threshold),
// measure each region's level and spectral profile, and pick the best impact.
// Regions are chronological and capped at kMaxRegions; if there are more they
// are merged across the smallest gaps. Silent input yields no regions.
inline Analysis analyze (const juce::AudioBuffer<float>& input, double sampleRate)
{
    Analysis a;
    a.sampleRate = sampleRate;
    a.numSamples = input.getNumSamples();
    a.numChannels = input.getNumChannels();
    const int n = a.numSamples;
    const int ch = a.numChannels;
    if (n <= 0 || ch <= 0 || sampleRate <= 0.0) return a;

    // Sample peak across all channels (non-finite samples count as zero).
    float globalPeak = 0.0f;
    for (int c = 0; c < ch; ++c)
    {
        const float* p = input.getReadPointer (c);
        for (int i = 0; i < n; ++i)
        {
            const float v = std::isfinite (p[i]) ? std::abs (p[i]) : 0.0f;
            if (v > globalPeak) globalPeak = v;
        }
    }
    a.peak = globalPeak;
    if (globalPeak < 1e-6f) return a; // silent (< -120 dBFS)

    // Global spectral summary over the whole input.
    {
        const auto s = impl::analyseRange (input, 0, n, sampleRate, 11);
        a.centroidHz = s.centroidHz;
        a.lowRatio = s.lowRatio; a.midRatio = s.midRatio; a.highRatio = s.highRatio;
        a.noisiness = s.noisiness;
    }

    // Frame RMS envelope: window 4 ms, hop 2 ms (hop grows only for very long
    // inputs so memory stays bounded).
    const int hop = std::max ({ 1, static_cast<int> (std::lround (sampleRate * 0.002)), n / 2000000 });
    const int win = std::max (2, static_cast<int> (std::lround (sampleRate * 0.004)));
    const int frames = (n + hop - 1) / hop;
    std::vector<float> env (static_cast<size_t> (frames), 0.0f);
    for (int f = 0; f < frames; ++f)
    {
        const int s0 = f * hop;
        const int s1 = std::min (n, s0 + win);
        double e = 0.0;
        int count = 0;
        for (int c = 0; c < ch; ++c)
        {
            const float* p = input.getReadPointer (c);
            for (int i = s0; i < s1; ++i)
            {
                const float v = p[i];
                if (std::isfinite (v)) e += static_cast<double> (v) * v;
                ++count;
            }
        }
        env[static_cast<size_t> (f)] = count > 0 ? static_cast<float> (std::sqrt (std::max (0.0, e / count))) : 0.0f;
    }

    const float highThr = std::max (globalPeak * 0.05f, 1e-6f);
    const float lowThr  = std::max (globalPeak * 0.012f, 1e-7f);
    const int minQuietFrames = std::max (1, static_cast<int> (std::lround (0.045 * sampleRate / hop)));

    struct Span { int f0, f1; }; // [f0, f1) frames
    std::vector<Span> spans;
    int f = 0;
    while (f < frames)
    {
        while (f < frames && env[static_cast<size_t> (f)] < highThr) ++f;
        if (f >= frames) break;
        const int f0 = f;
        int lastLoud = f;
        int quietRun = 0;
        ++f;
        while (f < frames)
        {
            if (env[static_cast<size_t> (f)] >= lowThr)
            {
                lastLoud = f;
                quietRun = 0;
            }
            else if (++quietRun >= minQuietFrames)
                break;
            ++f;
        }
        spans.push_back ({ f0, lastLoud + 1 });
        ++f;
    }

    // Measure a sample span: level, RMS, attack position and total energy.
    auto measure = [&] (int s, int e, double& energyOut) -> Region
    {
        Region r;
        s = juce::jlimit (0, n, s);
        e = juce::jlimit (s, n, e);
        r.startSample = s;
        r.endSample = e;
        r.startSeconds = static_cast<float> (s / sampleRate);
        r.durationSeconds = static_cast<float> ((e - s) / sampleRate);
        int peakPos = s;
        float pk = 0.0f;
        double sq = 0.0;
        for (int c = 0; c < ch; ++c)
        {
            const float* p = input.getReadPointer (c);
            for (int i = s; i < e; ++i)
            {
                const float v = std::isfinite (p[i]) ? p[i] : 0.0f;
                const float av = std::abs (v);
                if (av > pk) { pk = av; peakPos = i; }
                sq += static_cast<double> (v) * v;
            }
        }
        const int len = std::max (1, e - s);
        r.peak = pk;
        r.rms = static_cast<float> (std::sqrt (sq / (static_cast<double> (len) * ch)));
        r.attackSamples = std::max (0, peakPos - s);
        energyOut = sq / ch;
        return r;
    };

    struct RawRegion { Region region; double energy; };
    std::vector<RawRegion> raws;
    raws.reserve (spans.size());
    const int preRoll  = static_cast<int> (std::lround (0.004 * sampleRate));
    const int postRoll = static_cast<int> (std::lround (0.010 * sampleRate));
    for (const auto& sp : spans)
    {
        RawRegion pr;
        int s = juce::jlimit (0, n, sp.f0 * hop - preRoll);
        int e = juce::jlimit (0, n, sp.f1 * hop + win + postRoll);
        if (e - s < 1) { s = 0; e = n; }
        pr.region = measure (s, e, pr.energy);
        raws.push_back (pr);
    }
    if (raws.empty())
    {
        // Non-silent input but no frame crossed the threshold (e.g. isolated click):
        // use the active sample span, padded, as a single region.
        auto isLoud = [&] (int idx)
        {
            for (int c = 0; c < ch; ++c)
            {
                const float v = input.getSample (c, idx);
                if (std::isfinite (v) && std::abs (v) >= lowThr) return true;
            }
            return false;
        };
        int first = 0, last = n - 1;
        while (first < n && ! isLoud (first)) ++first;
        if (first < n)
        {
            while (last > first && ! isLoud (last)) --last;
            const int pad = static_cast<int> (std::lround (0.004 * sampleRate));
            RawRegion pr;
            const int s = juce::jlimit (0, n, first - pad);
            const int e = juce::jlimit (s, n, last + 1 + pad);
            pr.region = measure (s, e, pr.energy);
            raws.push_back (pr);
        }
    }

    while (static_cast<int> (raws.size()) > kMaxRegions)
    {
        // Merge the adjacent pair with the smallest gap.
        int best = 0;
        int bestGap = std::numeric_limits<int>::max();
        for (int i = 0; i + 1 < static_cast<int> (raws.size()); ++i)
        {
            const int gap = raws[static_cast<size_t> (i + 1)].region.startSample - raws[static_cast<size_t> (i)].region.endSample;
            if (gap < bestGap) { bestGap = gap; best = i; }
        }
        const int s = raws[static_cast<size_t> (best)].region.startSample;
        const int e = raws[static_cast<size_t> (best + 1)].region.endSample;
        double energy = 0.0;
        raws[static_cast<size_t> (best)].region = measure (s, e, energy);
        raws[static_cast<size_t> (best)].energy = energy;
        raws.erase (raws.begin() + best + 1);
    }

    a.regions.reserve (raws.size());
    float maxRms = 0.0f;
    double maxEnergy = 0.0;
    for (const auto& r : raws)
    {
        maxRms = std::max (maxRms, r.region.rms);
        maxEnergy = std::max (maxEnergy, r.energy);
    }
    for (const auto& r : raws)
    {
        Region reg = r.region;
        const auto s = impl::analyseRange (input, reg.startSample, reg.endSample, sampleRate, 11);
        reg.centroidHz = s.centroidHz;
        reg.lowRatio = s.lowRatio; reg.midRatio = s.midRatio; reg.highRatio = s.highRatio;
        reg.noisiness = s.noisiness;

        const double attackSec = reg.attackSamples / sampleRate;
        const float sharpness = static_cast<float> (1.0 / (1.0 + attackSec / 0.020));
        const float rmsN = maxRms > 1e-12f ? reg.rms / maxRms : 0.0f;
        const float energyN = maxEnergy > 1e-20 ? static_cast<float> (std::sqrt (r.energy / maxEnergy)) : 0.0f;
        const float dur = reg.durationSeconds;
        const float durationWeight = impl::clamp01 (dur / 0.04f) * (dur > 2.0f ? impl::clamp01 (2.5f / dur) : 1.0f);
        reg.impactScore = impl::clamp01 ((0.55f * rmsN + 0.45f * energyN)
                                         * (0.55f + 0.45f * sharpness)
                                         * (0.65f + 0.35f * durationWeight));
        a.regions.push_back (reg);
    }

    a.bestRegion = 0;
    for (int i = 1; i < static_cast<int> (a.regions.size()); ++i)
        if (a.regions[static_cast<size_t> (i)].impactScore > a.regions[static_cast<size_t> (a.bestRegion)].impactScore)
            a.bestRegion = i;
    return a;
}

//==============================================================================
// Generation, mutation, persistence
//==============================================================================

// Generate a family preset with seeded musical variation. family is clamped to
// 0..5. Recipe::seed is stored as given; the same (family, seed) always returns
// the same Recipe.
inline Recipe generate (int family, std::uint32_t seed)
{
    struct Preset { float macro[kNumMacros]; float detail[kNumDetails]; float macroJitter; float detailJitter; };
    // Order matches macroNames[]: Punch, Weight, Length, Pitch, Chaos, Character
    // and detailNames[].
    static constexpr Preset presets[kNumFamilies] = {
        // Tight: short, dry, clicky.
        { { 0.78f, 0.35f, 0.28f, 0.50f, 0.12f, 0.60f },
          { 0.74f, 0.28f, 0.03f, 0.18f, 0.10f, 0.35f, 0.62f, 0.55f, 0.20f, 0.22f, 0.45f, 0.18f, 0.30f, 0.32f, 0.62f, 0.42f },
          0.07f, 0.06f },
        // Heavy: low, saturated, weighty.
        { { 0.68f, 0.90f, 0.46f, 0.38f, 0.18f, 0.40f },
          { 0.60f, 0.50f, 0.03f, 0.30f, 0.15f, 0.42f, 0.34f, 0.38f, 0.32f, 0.82f, 0.28f, 0.42f, 0.42f, 0.72f, 0.68f, 0.55f },
          0.06f, 0.06f },
        // Metallic: resonant, inharmonic, ringing.
        { { 0.58f, 0.45f, 0.55f, 0.58f, 0.40f, 0.82f },
          { 0.72f, 0.62f, 0.12f, 0.40f, 0.40f, 0.12f, 0.78f, 0.50f, 0.88f, 0.28f, 0.45f, 0.52f, 0.62f, 0.46f, 0.45f, 0.65f },
          0.07f, 0.07f },
        // Organic: source-faithful, natural, woody.
        { { 0.46f, 0.50f, 0.48f, 0.50f, 0.14f, 0.40f },
          { 0.42f, 0.52f, 0.00f, 0.35f, 0.20f, 0.18f, 0.45f, 0.28f, 0.20f, 0.35f, 0.50f, 0.40f, 0.45f, 0.18f, 0.92f, 0.50f },
          0.06f, 0.05f },
        // Glitch: granular stutters and fragments.
        { { 0.62f, 0.38f, 0.42f, 0.55f, 0.82f, 0.72f },
          { 0.68f, 0.35f, 0.82f, 0.22f, 0.80f, 0.30f, 0.60f, 0.70f, 0.40f, 0.30f, 0.50f, 0.45f, 0.52f, 0.50f, 0.30f, 0.68f },
          0.07f, 0.07f },
        // Cinematic: big sub drop, long diffuse tail.
        { { 0.64f, 0.82f, 0.78f, 0.42f, 0.30f, 0.58f },
          { 0.55f, 0.72f, 0.12f, 0.45f, 0.50f, 0.65f, 0.48f, 0.48f, 0.45f, 0.85f, 0.35f, 0.80f, 0.80f, 0.55f, 0.60f, 0.85f },
          0.06f, 0.06f },
        { { .76f, .65f, .49f, .31f, .34f, .54f },
          { .86f, .54f, .42f, .48f, .25f, .82f, .43f, .89f, .22f, .43f, .51f, .34f, .40f, .30f, .78f, .64f },
          .055f, .06f }
    };

    family = juce::jlimit (0, kNumFamilies - 1, family);
    const Preset& p = presets[family];
    Recipe r;
    r.family = family;
    r.seed = seed;
    r.region = -1;
    r.lockAttack = false;

    impl::Rng rng (impl::seedFor (seed, 0x47454E4552415445ULL + static_cast<std::uint64_t> (family)));
    for (int i = 0; i < kNumMacros; ++i)
    {
        // Keep Pitch variations small: it is a bipolar tune control.
        const float scale = i == static_cast<int> (Macro::Pitch) ? 0.35f : 1.0f;
        r.macro[i] = impl::clamp01 (p.macro[i] + rng.normal() * p.macroJitter * scale);
    }
    for (int i = 0; i < kNumDetails; ++i)
        r.detail[i] = impl::clamp01 (p.detail[i] + rng.normal() * p.detailJitter);

    // Keep a few identity-critical relations stable after jitter.
    if (family == static_cast<int> (Family::Organic))
        r.detail[static_cast<int> (Detail::Identity)] = impl::clampf (r.detail[static_cast<int> (Detail::Identity)], 0.82f, 1.0f);
    if (family == static_cast<int> (Family::Glitch))
        r.detail[static_cast<int> (Detail::Grain)] = impl::clampf (r.detail[static_cast<int> (Detail::Grain)], 0.65f, 1.0f);
    r = impl::sanitise (r);
    r.seed = seed;
    return r;
}

// Derive a seeded variation of base. Family and region are preserved, family
// macros/details are nudged around their current values (never replaced by a
// fresh preset). seed becomes the new Recipe::seed.
//
// lockAttack == true:
//   - sets Recipe::lockAttack = true (render guarantees the source attack is
//     left dry before processing resumes);
//   - leaves macro Punch and detail Attack untouched, and skips their mutation.
// lockAttack == false clears Recipe::lockAttack.
inline Recipe mutate (const Recipe& base, std::uint32_t seed, bool lockAttack)
{
    Recipe r = impl::sanitise (base);
    if (!lockAttack) r.onset.reset();
    else if (!r.onset) r.onset = std::make_shared<Recipe> (r);
    r.seed = seed;
    r.lockAttack = lockAttack;

    // Seed depends on the new seed and the current recipe values, so mutating
    // from the same base with the same seed is reproducible and non-cyclic.
    std::uint64_t h = impl::seedFor (seed, 0x4D5554415445ULL ^ static_cast<std::uint64_t> (r.family));
    h ^= static_cast<std::uint64_t> (r.lockAttack ? 1u : 0u) * 0x9E3779B97F4A7C15ULL;
    impl::Rng rng (h);

    auto nudge = [&rng] (float value, float sigma) -> float
    {
        const float before = value;
        float delta = rng.normal() * sigma;
        if (rng.nextFloat() < 0.18f)
            delta += (rng.nextFloat() < 0.5f ? -1.0f : 1.0f) * (0.08f + 0.10f * rng.nextFloat());
        float after = impl::clamp01 (before + delta);
        if (std::abs (after - before) < 0.012f)
        {
            // Guarantee a visible step at boundaries too.
            float dir = delta < 0.0f ? -1.0f : 1.0f;
            if (before + dir * 0.02f < 0.0f || before + dir * 0.02f > 1.0f) dir = -dir;
            after = impl::clamp01 (before + dir * 0.02f);
        }
        return after;
    };

    for (int i = 0; i < kNumMacros; ++i)
    {
        if (lockAttack && i == static_cast<int> (Macro::Punch)) continue;
        const float sigma = (i == static_cast<int> (Macro::Pitch)) ? 0.035f : 0.075f;
        r.macro[i] = nudge (r.macro[i], sigma);
    }
    for (int i = 0; i < kNumDetails; ++i)
    {
        if (lockAttack && i == static_cast<int> (Detail::Attack)) continue;
        const float sigma = (i == static_cast<int> (Detail::Identity)) ? 0.045f : 0.065f;
        r.detail[i] = nudge (r.detail[i], sigma);
    }
    r = impl::sanitise (r);
    r.seed = seed;
    r.lockAttack = lockAttack;
    return r;
}

// Serialise a Recipe to a ValueTree of type "SCULPT". Values are sanitised
// before writing. Macros and details are stored as named properties
// (macroNames[i] / detailNames[i]), plus family, seed (int64), region and
// lockAttack. version = 1.
inline juce::ValueTree save (const Recipe& recipe)
{
    const Recipe r = impl::sanitise (recipe);
    juce::ValueTree tree { juce::Identifier (kRecipeTreeType) };
    tree.setProperty ("version", kRecipeVersion, nullptr);
    tree.setProperty ("family", r.family, nullptr);
    tree.setProperty ("seed", static_cast<juce::int64> (static_cast<std::uint64_t> (r.seed)), nullptr);
    tree.setProperty ("region", r.region, nullptr);
    tree.setProperty ("lockAttack", r.lockAttack, nullptr);
    if (r.onset) tree.appendChild (save (*r.onset), nullptr);
    for (int i = 0; i < kNumMacros; ++i)
        tree.setProperty (macroNames[i], r.macro[i], nullptr);
    for (int i = 0; i < kNumDetails; ++i)
        tree.setProperty (detailNames[i], r.detail[i], nullptr);
    return tree;
}

namespace impl
{
inline bool varToDouble (const juce::var& v, double& out) noexcept
{
    if (v.isBool()) { out = static_cast<bool> (v) ? 1.0 : 0.0; return true; }
    if (v.isInt() || v.isInt64() || v.isDouble())
    {
        out = static_cast<double> (v);
        return std::isfinite (out);
    }
    if (v.isString())
    {
        const juce::String s = v.toString().trim();
        if (s.isEmpty()) return false;
        const juce::CharPointer_UTF8 utf8 (s.toRawUTF8());
        char* end = nullptr;
        const double d = std::strtod (utf8.getAddress(), &end);
        if (end == utf8.getAddress() || ! std::isfinite (d)) return false;
        while (*end != 0 && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')) ++end;
        if (*end != 0) return false;
        out = d;
        return true;
    }
    return false;
}

inline bool varToInt64 (const juce::var& v, juce::int64& out) noexcept
{
    if (v.isInt64()) { out = static_cast<juce::int64> (v); return true; }
    if (v.isInt()) { out = static_cast<juce::int64> (static_cast<int> (v)); return true; }
    double d = 0.0;
    if (! varToDouble (v, d)) return false;
    if (d >= 9.2233720368547758e18 || d <= -9.2233720368547758e18) return false;
    out = static_cast<juce::int64> (std::llround (d));
    return true;
}
} // namespace impl

// Restore a Recipe from a ValueTree. Missing, wrong-typed, non-finite or
// out-of-range values are replaced/clamped: family 0..5, macros and details
// 0..1, region -1..kMaxRegions-1, seed wraps to uint32, lockAttack is boolean.
// Any valid tree is accepted; a missing/invalid tree returns Recipe{} defaults.
inline Recipe load (const juce::ValueTree& tree, bool withOnset = true)
{
    Recipe r; // defaults for everything missing
    if (! tree.isValid()) return r;

    auto readInt = [&] (const juce::Identifier& id, int fallback) -> int
    {
        juce::int64 v = 0;
        if (tree.hasProperty (id) && impl::varToInt64 (tree.getProperty (id), v))
            v = juce::jlimit<juce::int64> (static_cast<juce::int64> (std::numeric_limits<int>::min()),
                                          static_cast<juce::int64> (std::numeric_limits<int>::max()), v);
        else
            return fallback;
        return static_cast<int> (v);
    };

    r.family = juce::jlimit (0, kNumFamilies - 1, readInt ("family", 0));
    r.region = juce::jlimit (-1, kMaxRegions - 1, readInt ("region", -1));

    juce::int64 seed64 = 0;
    if (tree.hasProperty ("seed") && impl::varToInt64 (tree.getProperty ("seed"), seed64))
        r.seed = static_cast<std::uint32_t> (static_cast<std::uint64_t> (seed64) & 0xFFFFFFFFULL);
    else
        r.seed = 0;

    if (tree.hasProperty ("lockAttack"))
    {
        const juce::var v = tree.getProperty ("lockAttack");
        if (v.isBool()) r.lockAttack = static_cast<bool> (v);
        else
        {
            double d = 0.0;
            if (impl::varToDouble (v, d)) r.lockAttack = d != 0.0;
        }
    }
    if (withOnset && r.lockAttack && tree.getNumChildren() && tree.getChild (0).hasType (kRecipeTreeType))
        r.onset = std::make_shared<Recipe> (load (tree.getChild (0), false));

    const Recipe def;
    for (int i = 0; i < kNumMacros; ++i)
    {
        double d = 0.0;
        if (tree.hasProperty (macroNames[i]) && impl::varToDouble (tree.getProperty (macroNames[i]), d))
            r.macro[i] = impl::clamp01 (static_cast<float> (d));
        else
            r.macro[i] = def.macro[i];
    }
    for (int i = 0; i < kNumDetails; ++i)
    {
        double d = 0.0;
        if (tree.hasProperty (detailNames[i]) && impl::varToDouble (tree.getProperty (detailNames[i]), d))
            r.detail[i] = impl::clamp01 (static_cast<float> (d));
        else
            r.detail[i] = def.detail[i];
    }
    return impl::sanitise (r);
}

//==============================================================================
// Synthesis (offline, deterministic)
//==============================================================================

namespace impl
{

inline float readLinearZero (const juce::AudioBuffer<float>& b, int ch, double pos) noexcept
{
    const int n = b.getNumSamples();
    if (n <= 0 || pos < 0.0 || pos > static_cast<double> (n - 1)) return 0.0f;
    const int i0 = static_cast<int> (pos);
    const float t = static_cast<float> (pos - i0);
    if (i0 >= n - 1) return b.getSample (ch, n - 1);
    const float* p = b.getReadPointer (ch);
    return p[i0] * (1.0f - t) + p[i0 + 1] * t;
}

inline float readLinearWrapped (const juce::AudioBuffer<float>& b, int ch, double pos) noexcept
{
    const int n = b.getNumSamples();
    if (n <= 0) return 0.0f;
    if (pos < 0.0 || pos >= static_cast<double> (n))
    {
        pos = std::fmod (pos, static_cast<double> (n));
        if (pos < 0.0) pos += n;
    }
    const int i0 = static_cast<int> (pos);
    const int i1 = (i0 + 1) % n;
    const float t = static_cast<float> (pos - i0);
    const float* p = b.getReadPointer (ch);
    return p[i0] * (1.0f - t) + p[i1] * t;
}

inline float fastSin (double phase) noexcept
{
    return static_cast<float> (std::sin (phase));
}

inline float fastCos (double phase) noexcept
{
    return static_cast<float> (std::cos (phase));
}

// Raised-cosine fade-out/in helpers (weight 1 -> 0 or 0 -> 1).
inline float fadeOutWeight (int i, int total) noexcept
{
    if (total <= 1) return i >= total - 1 ? 0.0f : 1.0f;
    const float u = clamp01 (static_cast<float> (i) / static_cast<float> (total - 1));
    const float c = std::cos (0.5f * static_cast<float> (kPi) * u);
    return c * c;
}

inline float fadeInWeight (int i, int total) noexcept
{
    if (total <= 1) return 1.0f;
    const float u = clamp01 (static_cast<float> (i) / static_cast<float> (total - 1));
    const float s = std::sin (0.5f * static_cast<float> (kPi) * u);
    return s * s;
}

inline void applyEndFade (juce::AudioBuffer<float>& b, int fadeSamples) noexcept
{
    const int n = b.getNumSamples();
    const int f = std::min (n, std::max (0, fadeSamples));
    if (f <= 1) return;
    for (int c = 0; c < b.getNumChannels(); ++c)
    {
        auto* p = b.getWritePointer (c);
        for (int k = 0; k < f; ++k)
            p[n - f + k] *= fadeOutWeight (k, f);
    }
}

inline void applyWidth (juce::AudioBuffer<float>& b, float sideGain) noexcept
{
    if (b.getNumChannels() < 2) return;
    auto* l = b.getWritePointer (0);
    auto* r = b.getWritePointer (1);
    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const float m = 0.5f * (l[i] + r[i]);
        const float s = 0.5f * (l[i] - r[i]) * sideGain;
        l[i] = m + s;
        r[i] = m - s;
    }
}

struct Traits
{
    float onsetGain, bodyGain, thumpGain, tailGain;
    float onsetLength, clickAmount, clickLength;
    float subLength, subDropBonus, subTuneScale;
    float modalMix, inharm;
    float saturationBias;
    float tailLength;
    float grainBias;
};

inline Traits traitsFor (int family) noexcept
{
    static constexpr Traits t[kNumFamilies] = {
        // Tight
        { 1.12f, 0.92f, 0.85f, 0.78f, 0.78f, 0.78f, 0.82f, 0.82f, 0.0f, 1.08f, 0.05f, 1.41f, 0.05f, 0.85f, 0.70f },
        // Heavy
        { 0.95f, 1.05f, 1.18f, 0.92f, 0.95f, 0.55f, 0.95f, 1.05f, 2.0f, 0.90f, 0.10f, 1.33f, 0.24f, 0.95f, 0.80f },
        // Metallic
        { 1.00f, 0.97f, 0.78f, 1.00f, 0.95f, 0.68f, 1.00f, 0.90f, 0.0f, 1.00f, 0.80f, 1.57f, 0.08f, 1.00f, 0.90f },
        // Organic
        { 0.82f, 1.12f, 0.90f, 0.85f, 1.00f, 0.22f, 1.05f, 0.95f, 0.0f, 1.00f, 0.12f, 1.50f, 0.00f, 0.92f, 0.60f },
        // Glitch
        { 0.98f, 0.86f, 0.80f, 1.05f, 0.80f, 0.65f, 0.78f, 0.85f, 0.0f, 1.00f, 0.22f, 1.73f, 0.10f, 0.90f, 1.25f },
        // Cinematic
        { 0.90f, 1.00f, 1.12f, 1.20f, 0.95f, 0.42f, 0.90f, 1.20f, 3.0f, 0.92f, 0.20f, 1.50f, 0.12f, 1.20f, 0.85f },
        { 1.05f, 1.25f, .86f, .92f, .87f, .23f, .66f, .85f, 2.f, 1.06f, .08f, 1.38f, .05f, .9f, .95f }
    };
    return t[juce::jlimit (0, kNumFamilies - 1, family)];
}

// Shared derived values for one render pass. References stay valid for the
// duration of render(); nothing here is static or mutable global state.
struct Ctx
{
    const Recipe& r;
    double sr;
    float srF;
    int n;                    // output length in samples
    int procStart;            // processed content begins here (lock attack window)
    int lockCore;             // dry attack core in samples
    int lockFade;             // crossfade after lockCore
    int srcStart;             // source read offset for processed body (== lockCore when locked)
    int bodySamples;
    int tailSamples;
    int srcLen;
    float punch, weight, length, chaos, character;
    float pitchRatio;
    float centroidHz;
    Traits traits;

    float D (Detail d) const noexcept { return r.detail[static_cast<int> (d)]; }
};

// Onset layer for non-locked renders: high-passed source transient + a seeded
// synthetic click coloured by Character / source centroid. Locked renders get
// the dry source attack instead (handled in render()).
inline void renderOnset (const Ctx& c, const juce::AudioBuffer<float>& src, juce::AudioBuffer<float>& layer)
{
    const int srcLen = c.srcLen;
    if (srcLen <= 0 || c.n <= 0) return;

    const float attack = c.D (Detail::Attack);
    const float decay = c.D (Detail::Decay);
    const float onsetDur = clampf ((0.018f + 0.075f * attack + 0.04f * c.punch + 0.025f * decay)
                                   * (0.80f + 0.40f * c.length) * c.traits.onsetLength, 0.012f, 0.28f);
    const int nOn = std::min (c.n, std::max (1, static_cast<int> (std::lround (onsetDur * c.sr))));
    const double sr = c.sr;

    // Source transient.
    const float tauSrc = onsetDur / 4.2f;
    const float riseSrc = 0.00025f + (1.0f - attack) * 0.004f;
    Svf hp[2];
    for (int ch = 0; ch < 2; ++ch)
        hp[ch].set (110.0 + 60.0 * c.character, 0.7071, sr);

    // Synthetic click.
    const float srcCentroid = c.centroidHz > 0.0f ? c.centroidHz : 1200.0f;
    const float clickCenter = clampf (900.0f + 2500.0f * c.character + 0.35f * clampf (srcCentroid, 300.0f, 8000.0f)
                                       + 1200.0f * c.punch, 600.0f, std::min (9000.0f, 0.4f * c.srF));
    const float clickQ = 1.0f + 1.2f * c.character + 0.8f * c.chaos;
    Svf noiseBp[2];
    for (int ch = 0; ch < 2; ++ch)
        noiseBp[ch].set (clickCenter, clickQ, sr);
    const float clickDur = std::min (onsetDur, (0.004f + 0.032f * attack + 0.012f * c.punch)
                                     * (0.75f + 0.50f * c.length) * c.traits.clickLength);
    const int clickN = std::max (1, static_cast<int> (std::lround (clickDur * c.srF)));
    const float tauClick = clickDur * (0.10f + 0.08f * attack);

    Rng rng (seedFor (c.r.seed, 0x4F4E534554ULL));
    const float srcGain = 0.55f + 0.45f * attack;
    const float clickGain = (0.10f + 0.55f * attack + 0.35f * c.punch) * c.traits.clickAmount
                            + 0.10f * std::max (0.0f, c.character - 0.5f);
    const float layerGain = c.traits.onsetGain * (0.55f + 0.90f * c.punch);
    const float noiseNorm = 0.75f + 0.55f * std::sqrt (clickQ);
    const float tickFreq = clampf (clickCenter * 1.5f, 500.0f, 0.40f * c.srF);
    const int endFadeSamples = std::max (1, std::min (nOn, static_cast<int> (std::lround (0.004f * c.srF))));
    double tickPhase = 0.0;

    // Smooth end fade for the click envelope.
    const float clickFadeSec = 0.15f * clickDur;

    for (int i = 0; i < nOn; ++i)
    {
        const float t = static_cast<float> (i / sr);
        float envS = (1.0f - std::exp (-t / riseSrc)) * std::exp (-t / tauSrc);
        const int fadeRem = nOn - i;
        if (fadeRem < endFadeSamples)
            envS *= static_cast<float> (fadeRem) / static_cast<float> (endFadeSamples);

        const double pos = i * static_cast<double> (c.pitchRatio);
        const float sl = readLinearZero (src, 0, pos);
        const float sr0 = readLinearZero (src, 1, pos);
        const float hl = static_cast<float> (hp[0].process (sl).hp);
        const float hr = static_cast<float> (hp[1].process (sr0).hp);

        float cl = 0.0f, cr = 0.0f;
        if (i < clickN)
        {
            const float tc = static_cast<float> (i / sr);
            float envC = (1.0f - std::exp (-tc / 0.00015f)) * std::exp (-tc / tauClick);
            const float rem = static_cast<float> (clickN - i - 1) / c.srF;
            if (rem < clickFadeSec)
                envC *= clamp01 (rem / std::max (1e-6f, clickFadeSec));
            const float nCommon = rng.bipolar();
            const float nL = nCommon + 0.32f * rng.bipolar();
            const float nR = nCommon + 0.32f * rng.bipolar();
            const float bl = static_cast<float> (noiseBp[0].process (nL).bp);
            const float br = static_cast<float> (noiseBp[1].process (nR).bp);
            const float tick = fastSin (tickPhase);
            tickPhase += static_cast<double> (kTwoPi) * tickFreq / sr;
            cl = (bl * noiseNorm + 0.45f * tick) * envC;
            cr = (br * noiseNorm + 0.45f * tick) * envC;
        }

        layer.getWritePointer (0)[i] += (hl * srcGain + cl * clickGain) * layerGain;
        layer.getWritePointer (1)[i] += (hr * srcGain + cr * clickGain) * layerGain;
    }
}

// Build the source-derived body: identity copy when pitch/stretch are neutral,
// otherwise transient-preserving granular OLA resampling/time-stretch with
// wrap-around for stretches longer than the source. Returns logical body buffer.
inline void buildBodySource (const Ctx& c, const juce::AudioBuffer<float>& src, juce::AudioBuffer<float>& out)
{
    const int bodyN = c.bodySamples;
    out.setSize (2, bodyN);
    out.clear();
    const int srcLen = c.srcLen;
    if (srcLen <= 0 || bodyN <= 0) return;

    int srcStart = c.srcStart;
    if (srcStart < 0 || srcStart >= srcLen) srcStart = 0;
    const int srcAvail = srcLen - srcStart;
    if (srcAvail <= 0) return;

    const double stretch = static_cast<double> (bodyN) / static_cast<double> (srcAvail);
    const bool fireball = c.r.family == int (Family::Fireball);
    const bool bypass = !fireball && std::abs (c.pitchRatio - 1.0f) < 0.002f && std::abs (stretch - 1.0) < 0.015;
    const double sweepTime = .047 * c.sr;
    const double drop = fireball ? 1.8 * c.D (Detail::PitchEnv) : 0.;
    auto travel = [&] (int frame)
    {
        return c.pitchRatio * (frame + (fireball ? drop * sweepTime * (1. - std::exp (-frame / sweepTime)) : 0.));
    };

    if (bypass)
    {
        const int copyN = std::min (bodyN, srcAvail);
        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, 0, src, ch, srcStart, copyN);
        return;
    }

    // Grain length ~25-45 ms scaled to source length; Hann window, 50% overlap.
    const int minGrain = std::max (32, static_cast<int> (std::lround (0.012 * c.sr)));
    const int maxGrain = std::max (minGrain, static_cast<int> (std::lround (0.045 * c.sr)));
    const int grainLen = std::min (maxGrain, std::max (minGrain, static_cast<int> (std::lround (srcAvail * 0.45))));
    const int hop = std::max (1, grainLen / 2);
    std::vector<float> win (static_cast<size_t> (grainLen));
    for (int k = 0; k < grainLen; ++k)
        win[static_cast<size_t> (k)] = static_cast<float> (0.5 - 0.5 * std::cos (kTwoPi * k / grainLen));

    juce::AudioBuffer<float> ola (2, bodyN);
    ola.clear();
    const double ha = static_cast<double> (hop) / std::max (1e-9, stretch);

    for (int g = 0; g * hop < bodyN; ++g)
    {
        const double grainStart = srcStart + static_cast<double> (g) * ha;
        const int base = g * hop;
        const double initial = travel (base);
        for (int k = 0; k < grainLen; ++k)
        {
            const int oi = base + k;
            if (oi >= bodyN) break;
            const double pos = grainStart + travel (oi) - initial;
            const float w = win[static_cast<size_t> (k)];
            ola.getWritePointer (0)[oi] += readLinearWrapped (src, 0, pos) * w;
            ola.getWritePointer (1)[oi] += readLinearWrapped (src, 1, pos) * w;
        }
    }

    // Transient-preserving prefix: direct resampled source crossfades into OLA.
    const int prefixN = std::min (bodyN, std::max (1, static_cast<int> (std::lround (0.022 * c.sr))));
    for (int i = 0; i < bodyN; ++i)
    {
        if (i < prefixN)
        {
            const float inW = fadeInWeight (i, prefixN);
            const float outW = fadeOutWeight (i, prefixN);
            const double pos = srcStart + travel (i);
            for (int ch = 0; ch < 2; ++ch)
            {
                const float direct = readLinearWrapped (src, ch, pos);
                out.getWritePointer (ch)[i] = ola.getReadPointer (ch)[i] * inW + direct * outW;
            }
        }
        else
        {
            for (int ch = 0; ch < 2; ++ch)
                out.getWritePointer (ch)[i] = ola.getReadPointer (ch)[i];
        }
    }
}

// Full Body processing: source build, envelope, dynamic resonant low-pass sweep,
// inharmonic modal bank, tilt, saturation, then STFT identity matching.
inline void renderBody (const Ctx& c, const juce::AudioBuffer<float>& src, juce::AudioBuffer<float>& layer)
{
    if (c.bodySamples <= 0 || c.srcLen <= 0) return;
    const int bodyN = c.bodySamples;
    const double sr = c.sr;
    const float dur = static_cast<float> (bodyN / sr);

    juce::AudioBuffer<float> body (2, bodyN);
    buildBodySource (c, src, body);

    const float attack = c.D (Detail::Attack);
    const float decay = c.D (Detail::Decay);
    const float tone = c.D (Detail::Tone);
    const float filterEnv = c.D (Detail::FilterEnv);
    const float resonance = c.D (Detail::Resonance);
    const float pitchEnv = c.D (Detail::PitchEnv);
    const float driveD = c.D (Detail::Drive);
    const float identity = c.D (Detail::Identity);
    const float charSigned = 2.0f * c.character - 1.0f;

    // 1) Amplitude envelope: natural at Decay 0.5, gated when low, sustained when high.
    const float softRise = std::max (0.00025f, (0.5f - attack) * 2.0f * 0.012f);
    const float tauEnv = dur * (0.12f + 0.62f * decay);
    const float endFadeSec = 0.010f + 0.02f * dur;

    // 2) Dynamic filter setup.
    const float toneOff = tone - 0.5f;
    const float baseCut = clampf (4500.0f * std::pow (2.0f, toneOff * 3.0f + (c.character - 0.5f) * 2.0f),
                                  60.0f, 0.45f * c.srF);
    const float sweepOct = filterEnv * 3.0f;
    const float filterQ = 0.70710678f + 11.0f * resonance * resonance + 1.5f * std::max (0.0f, c.character - 0.5f);
    const float filterTau = std::max (0.012f, dur * 0.30f);
    // Chaos adds a seeded, always-on filter wobble to the body, so the macro
    // changes the result even when Grain is zero. At Chaos = 0 it is silent.
    Rng rngWobble (seedFor (c.r.seed, 0x4348414F534C4649ULL));
    const float wobRate1 = 4.5f + 5.0f * rngWobble.nextFloat();
    const float wobRate2 = 9.0f + 8.0f * rngWobble.nextFloat();
    const double wobPhase1 = rngWobble.nextFloat() * kTwoPi;
    const double wobPhase2 = rngWobble.nextFloat() * kTwoPi;
    Svf dyn[2];

    for (int i = 0; i < bodyN; ++i)
    {
        const float t = static_cast<float> (i / sr);
        const float rise = 1.0f - std::exp (-t / softRise);
        const float dec = std::exp (-t / tauEnv);
        const float rem = dur - t;
        const float endW = rem < endFadeSec ? clamp01 (rem / endFadeSec) : 1.0f;
        const float env = rise * dec * endW;
        for (int ch = 0; ch < 2; ++ch)
            body.getWritePointer (ch)[i] *= env;
    }

    for (int i = 0; i < bodyN; ++i)
    {
        if ((i & 15) == 0)
        {
            const float t = static_cast<float> (i / sr);
            const float fe = std::exp (-t / filterTau);
            const float wobble = c.chaos * (0.90f * fastSin (kTwoPi * wobRate1 * t + wobPhase1)
                                            + 0.55f * fastSin (kTwoPi * wobRate2 * t + wobPhase2));
            const float cut = clampf (baseCut * std::pow (2.0f, sweepOct * fe + wobble), 30.0f, 0.45f * c.srF);
            dyn[0].set (cut, filterQ, sr);
            dyn[1].set (cut, filterQ, sr);
        }
        for (int ch = 0; ch < 2; ++ch)
        {
            const float x = body.getReadPointer (ch)[i];
            body.getWritePointer (ch)[i] = static_cast<float> (dyn[ch].process (x).lp);
        }
    }

    // 3) Inharmonic modal ring (Metallic-biased, raised strongly by Resonance).
    const float modalAmt = clampf (c.traits.modalMix * (0.25f + 0.75f * resonance) + 0.25f * resonance, 0.0f, 1.25f);
    if (modalAmt > 0.002f)
    {
        const float centroid = c.centroidHz > 0.0f ? c.centroidHz : 900.0f;
        const float modalBase = clampf ((centroid * 0.45f + 90.0f) * std::sqrt (c.pitchRatio), 140.0f, 1300.0f);
        Rng rngModal (seedFor (c.r.seed, 0x4D4F44414CULL));
        const float ratio = clampf (c.traits.inharm + 0.10f * c.chaos * rngModal.bipolar(), 1.18f, 1.95f);
        const float modeQ = clampf (8.0f + 55.0f * resonance + 15.0f * c.traits.modalMix, 4.0f, 95.0f);
        const float dropSemis = pitchEnv * 18.0f;
        const float dropTau = 0.035f + 0.05f * c.D (Detail::Space);
        const float bendAmt = dropSemis * 0.55f; // modal ring bends about half as far as the sub
        const int numModes = 5;
        Svf modes[2][5];
        float modeFreq[5], modeWeight[5];
        float weightSum = 0.0f;
        float f = modalBase;
        for (int k = 0; k < numModes; ++k)
        {
            modeFreq[k] = f;
            modeWeight[k] = 1.0f / (1.0f + 0.55f * k);
            weightSum += modeWeight[k];
            f *= ratio;
        }
        for (int k = 0; k < numModes; ++k)
            modeWeight[k] /= std::max (1e-6f, weightSum);

        for (int i = 0; i < bodyN; ++i)
        {
            if ((i & 15) == 0)
            {
                const float t = static_cast<float> (i / sr);
                const float bend = std::pow (2.0f, (bendAmt / 12.0f) * std::exp (-t / dropTau));
                for (int k = 0; k < numModes; ++k)
                {
                    const float fk = clampf (modeFreq[k] * bend, 30.0f, 0.42f * c.srF);
                    modes[0][k].set (fk, modeQ, sr);
                    modes[1][k].set (fk, modeQ, sr);
                }
            }
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = body.getReadPointer (ch)[i];
                float sum = 0.0f;
                for (int k = 0; k < numModes; ++k)
                    sum += static_cast<float> (modes[ch][k].process (x).bp) * modeWeight[k];
                body.getWritePointer (ch)[i] = x + sum * modalAmt * 0.85f;
            }
        }
    }

    // 4) Tilt EQ: Tone + Character (0.5 Tone / 0.5 Character = exact identity).
    const float hiDb = toneOff * 8.0f + charSigned * 3.5f;
    const float loDb = -toneOff * 4.0f - charSigned * 2.0f;
    if (std::abs (hiDb) > 0.01f || std::abs (loDb) > 0.01f)
    {
        const float hiGain = std::pow (10.0f, hiDb / 20.0f);
        const float loGain = std::pow (10.0f, loDb / 20.0f);
        Svf tilt[2];
        for (int ch = 0; ch < 2; ++ch) tilt[ch].set (900.0, 0.7071, sr);
        for (int i = 0; i < bodyN; ++i)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = body.getReadPointer (ch)[i];
                const float low = static_cast<float> (tilt[ch].process (x).lp);
                const float high = x - low;
                body.getWritePointer (ch)[i] = low * loGain + high * hiGain;
            }
        }
    }

    // 5) Saturation (clean at Drive 0 unless Weight/Character/family bias it).
    const float driveAmt = clamp01 (0.85f * driveD + c.traits.saturationBias
                                    + 0.35f * std::max (0.0f, c.weight - 0.5f)
                                    + 0.30f * std::max (0.0f, c.character - 0.5f)
                                    + 0.15f * std::max (0.0f, c.punch - 0.5f));
    if (driveAmt > 0.001f)
    {
        const float pre = 1.0f + 7.0f * driveAmt;
        const float norm = 1.0f / std::max (1e-6f, std::tanh (pre));
        for (int ch = 0; ch < 2; ++ch)
        {
            auto* p = body.getWritePointer (ch);
            for (int i = 0; i < bodyN; ++i)
            {
                const float x = p[i];
                const float wet = std::tanh (pre * x) * norm;
                p[i] = x + driveAmt * (wet - x);
            }
        }
    }

    // 6) Identity conservation: spectral-envelope matching to the selected
    //    source region. Strength is Identity reduced by Chaos.
    const float identityStrength = identity * (1.0f - 0.30f * c.chaos);
    if (identityStrength > 0.005f)
    {
        int srcStart = c.srcStart;
        if (srcStart < 0 || srcStart >= c.srcLen) srcStart = 0;
        const int srcAvail = c.srcLen - srcStart;
        const auto srcProfile = computeBandProfile (src, srcStart, srcAvail, sr, 20, 10);
        const auto bodyProfile = computeBandProfile (body, 0, bodyN, sr, 20, 10);
        matchSpectralIdentity (body, bodyN, srcProfile, bodyProfile, identityStrength, sr);
    }

    // 7) Layer balance and placement.
    const float layerGain = c.traits.bodyGain * (0.85f + 0.30f * c.weight);
    const int fadeN = c.lockFade;
    for (int ch = 0; ch < 2; ++ch)
    {
        const float* bp = body.getReadPointer (ch);
        float* lp = layer.getWritePointer (ch) + c.procStart;
        for (int i = 0; i < bodyN; ++i)
        {
            float g = layerGain;
            if (c.lockCore > 0 && fadeN > 1)
                g *= (i < fadeN ? fadeInWeight (i, fadeN) : 1.0f);
            lp[i] += bp[i] * g;
        }
    }
}

// Thump layer: pitch-dropping sine sub oscillator + low-passed source thump.
inline void renderThump (const Ctx& c, const juce::AudioBuffer<float>& src, juce::AudioBuffer<float>& layer)
{
    const int remaining = c.n - c.procStart;
    if (remaining <= 0 || c.srcLen <= 0) return;

    const float subD = c.D (Detail::Sub);
    const float subTune = c.D (Detail::SubTune);
    const float pitchEnv = c.D (Detail::PitchEnv);
    const float resonance = c.D (Detail::Resonance);
    const float driveD = c.D (Detail::Drive);
    const float toneOff = c.D (Detail::Tone) - 0.5f;

    const float thumpDur = clampf ((0.055f + 0.20f * c.length + 0.12f * c.weight + 0.12f * subD + 0.05f * pitchEnv)
                                   * c.traits.subLength, 0.08f, 1.60f);
    const int nThump = std::min (remaining, std::max (1, static_cast<int> (std::lround (thumpDur * c.srF))));
    const double sr = c.sr;
    const float srF = c.srF;

    const float subFreq = clampf (30.0f * std::pow (3.0f, subTune) * c.traits.subTuneScale, 20.0f, 0.10f * srF);
    const float dropSemis = pitchEnv * 18.0f + c.traits.subDropBonus;
    const float dropTau = 0.030f + 0.055f * c.D (Detail::Space) + 0.020f * c.length;
    const float tauSub = thumpDur / 4.2f;
    const float attackSub = 0.0008f + 0.0030f * (1.0f - c.punch);
    const float tauSrc = thumpDur / 3.8f;
    const float endFadeSec = 0.012f + 0.020f * thumpDur;

    // Sub = 0 disables the sub oscillator entirely (only low-passed source
    // thump remains); Weight also scales the oscillator and the thump body.
    const float oscAmp = c.traits.thumpGain * clampf (0.30f + 0.65f * c.weight, 0.0f, 1.0f) * subD * 1.25f;
    const float srcAmp = c.traits.thumpGain * (0.20f + 0.50f * c.weight + 0.08f * resonance) * (1.0f + 0.15f * subD);
    const float pre = 0.60f + 1.40f * c.weight + 0.80f * driveD + c.traits.saturationBias;
    const float tanhPre = std::max (1e-6f, std::tanh (pre));
    const float satMix = clamp01 (0.35f + 0.50f * c.weight + 0.40f * driveD);

    const float lpCut = clampf (90.0f + 140.0f * c.weight + 60.0f * subTune + 500.0f * toneOff, 50.0f, std::min (900.0f, 0.40f * srF));
    const float lpQ = 0.7071f + 1.8f * resonance;
    Svf lowpass[2];
    for (int ch = 0; ch < 2; ++ch) lowpass[ch].set (lpCut, lpQ, sr);

    const int srcStart = (c.srcStart >= 0 && c.srcStart < c.srcLen) ? c.srcStart : 0;
    double phase = 0.0;
    const int fadeN = c.lockFade;
    const bool useFade = c.lockCore > 0 && fadeN > 1;

    for (int i = 0; i < nThump; ++i)
    {
        const float t = static_cast<float> (i / sr);
        const float rem = thumpDur - t;
        const float endW = rem < endFadeSec ? clamp01 (rem / endFadeSec) : 1.0f;
        const float envSub = (1.0f - std::exp (-t / attackSub)) * std::exp (-t / tauSub) * endW;
        const float envSrc = (1.0f - std::exp (-t / 0.002f)) * std::exp (-t / tauSrc) * endW;

        const float f = subFreq * std::pow (2.0f, (dropSemis / 12.0f) * std::exp (-t / dropTau));
        const float raw = fastSin (phase);
        phase += static_cast<double> (kTwoPi) * f / sr;
        if (phase > static_cast<double> (kTwoPi) * 4096.0) phase -= static_cast<double> (kTwoPi) * 4096.0;
        const float wave = raw * (1.0f - satMix) + (std::tanh (pre * raw) / tanhPre) * satMix;

        const double srcPos = srcStart + i * static_cast<double> (c.pitchRatio);
        float srcL = readLinearZero (src, 0, srcPos);
        float srcR = readLinearZero (src, 1, srcPos);
        srcL = static_cast<float> (lowpass[0].process (srcL).lp);
        srcR = static_cast<float> (lowpass[1].process (srcR).lp);

        float g = 1.0f;
        if (useFade && i < fadeN) g = fadeInWeight (i, fadeN);
        const int oi = c.procStart + i;
        layer.getWritePointer (0)[oi] += (oscAmp * wave * envSub + srcAmp * srcL * envSrc) * g;
        layer.getWritePointer (1)[oi] += (oscAmp * wave * envSub + srcAmp * srcR * envSrc) * g;
    }
}

// Seeded-style damped feedback comb and Schroeder allpass for the tail network.
struct CombFilter
{
    std::vector<double> buf;
    int idx = 0;
    double lpState = 0.0;

    void init (int size)
    {
        buf.assign (static_cast<size_t> (std::max (1, size)), 0.0);
        idx = 0; lpState = 0.0;
    }

    inline double process (double x, double feedback, double dampCoef) noexcept
    {
        const double y = buf[static_cast<size_t> (idx)];
        lpState += dampCoef * (y - lpState);
        buf[static_cast<size_t> (idx)] = x + lpState * feedback;
        if (++idx >= static_cast<int> (buf.size())) idx = 0;
        return y;
    }
};

struct AllpassFilter
{
    std::vector<double> buf;
    int idx = 0;

    void init (int size)
    {
        buf.assign (static_cast<size_t> (std::max (1, size)), 0.0);
        idx = 0;
    }

    inline double process (double x, double g) noexcept
    {
        const double delayed = buf[static_cast<size_t> (idx)];
        const double y = -g * x + delayed;
        buf[static_cast<size_t> (idx)] = x + g * y;
        if (++idx >= static_cast<int> (buf.size())) idx = 0;
        return y;
    }
};

// Tail layer: parallel-comb/allpass diffusion of the processed dry layers,
// seeded granular burst cloud, and coloured air noise. Never contributes
// before procStart, so a locked attack stays dry.
inline void renderTail (const Ctx& c, const std::array<juce::AudioBuffer<float>, kNumLayers>& layers,
                        const juce::AudioBuffer<float>& src, juce::AudioBuffer<float>& tail)
{
    const int n = c.n;
    const int procStart = c.procStart;
    const int remaining = n - procStart;
    if (remaining <= 0 || c.srcLen <= 0) return;
    const double sr = c.sr;
    const float srF = c.srF;
    const float length = c.length, space = c.D (Detail::Space), tailD = c.D (Detail::Tail);
    const float tone = c.D (Detail::Tone), chaos = c.chaos, character = c.character;
    const float width = c.D (Detail::Width);
    const float tailScale = c.traits.tailGain * tailD * (0.60f + 0.55f * length);

    // ---- Reverb / diffusion -------------------------------------------------
    if (tailScale > 0.0001f)
    {
        const float spaceScale = clampf (0.65f + 0.85f * space + 0.25f * length, 0.55f, 1.85f);
        const float fb = clampf (0.62f + 0.26f * space + 0.12f * length, 0.55f, 0.92f);
        const float dampCut = clampf (2600.0f + 7500.0f * tone
                                      + 3500.0f * std::max (0.0f, character - 0.5f)
                                      - 2500.0f * std::max (0.0f, 0.5f - character)
                                      + 0.15f * c.centroidHz, 800.0f, 0.45f * srF);
        const double dampCoef = 1.0 - std::exp (-kTwoPi * dampCut / sr);
        const int predelay = std::max (0, static_cast<int> (std::lround ((0.003 + 0.020 * space) * sr)));

        static constexpr double combMs[2][4] = {
            { 29.7, 37.1, 41.1, 43.7 },
            { 30.9, 38.5, 42.6, 45.3 }
        };
        static constexpr double apMs[2][2] = {
            { 5.0, 1.7 },
            { 5.6, 1.9 }
        };

        Rng rngRev (seedFor (c.r.seed, 0x524556455242ULL));
        CombFilter combs[2][4];
        AllpassFilter allpasses[2][2];
        for (int ch = 0; ch < 2; ++ch)
        {
            const double seedScale = 1.0 + 0.015 * rngRev.bipolar();
            for (int k = 0; k < 4; ++k)
                combs[ch][k].init (static_cast<int> (std::lround (combMs[ch][k] * 0.001 * spaceScale * sr * seedScale)));
            for (int k = 0; k < 2; ++k)
                allpasses[ch][k].init (static_cast<int> (std::lround (apMs[ch][k] * 0.001 * spaceScale * sr)));
        }

        Svf revHp[2];
        for (int ch = 0; ch < 2; ++ch) revHp[ch].set (110.0, 0.7071, sr);

        const float* dry[3][2];
        for (int l = 0; l < 3; ++l)
            for (int ch = 0; ch < 2; ++ch)
                dry[l][ch] = layers[static_cast<size_t> (l)].getReadPointer (ch);

        const double reverbGain = static_cast<double> (tailScale) * 2.25;
        for (int i = 0; i < n; ++i)
        {
            const int idx = i - predelay;
            double inL = 0.0, inR = 0.0;
            if (idx >= procStart && idx < n)
            {
                inL = 0.55 * dry[0][0][idx] + 0.85 * dry[1][0][idx] + 0.12 * dry[2][0][idx];
                inR = 0.55 * dry[0][1][idx] + 0.85 * dry[1][1][idx] + 0.12 * dry[2][1][idx];
                inL = revHp[0].process (inL).hp;
                inR = revHp[1].process (inR).hp;
            }
            const double in[2] = { inL, inR };
            for (int ch = 0; ch < 2; ++ch)
            {
                double sum = 0.0;
                for (int k = 0; k < 4; ++k)
                    sum += combs[ch][k].process (in[ch] * 0.55, fb, dampCoef);
                sum *= 0.25;
                for (int k = 0; k < 2; ++k)
                    sum = allpasses[ch][k].process (sum, 0.5);
                tail.getWritePointer (ch)[i] += static_cast<float> (sum * reverbGain);
            }
        }

        // ---- Coloured stereo air noise -------------------------------------
        const float airCenter = clampf (700.0f + 3200.0f * tone + 2500.0f * std::max (0.0f, character - 0.5f)
                                        + 0.15f * c.centroidHz, 250.0f, std::min (9000.0f, 0.4f * srF));
        const float airQ = 0.7f + 0.8f * chaos;
        Svf airBp[2];
        for (int ch = 0; ch < 2; ++ch) airBp[ch].set (airCenter, airQ, sr);
        Rng rngAir (seedFor (c.r.seed, 0x4149524E4F495345ULL));
        const float airAmp = tailScale * (0.24f + 0.10f * space + 0.08f * chaos);
        const float riseTau = 0.012f + 0.030f * space;
        const float tauAir = 0.10f + 0.30f * length + 0.30f * space + 0.12f * tailD;
        const float airEnd = 0.030f + 0.03f * space;
        for (int i = 0; i < remaining; ++i)
        {
            const float t = static_cast<float> (i / sr);
            const float rem = remaining / srF - t;
            const float endW = rem < airEnd ? clamp01 (rem / airEnd) : 1.0f;
            const float env = (1.0f - std::exp (-t / riseTau)) * std::exp (-t / tauAir) * endW;
            const int oi = procStart + i;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float white = rngAir.bipolar();
                const float band = static_cast<float> (airBp[ch].process (white).bp);
                tail.getWritePointer (ch)[oi] += band * (airAmp * env * 1.35f);
            }
        }
    }

    // ---- Granular bursts ----------------------------------------------------
    const float grainAmt = clamp01 (c.D (Detail::Grain) * c.traits.grainBias);
    if (grainAmt > 0.01f)
    {
        const float grainSize = c.D (Detail::GrainSize);
        const float scatter = c.D (Detail::Scatter);
        const float tailForDecay = std::max (tailD, 0.2f);

        Rng rng (seedFor (c.r.seed, 0x475241494E425552ULL));
        const int numGrains = juce::jlimit (1, 56, 1 + static_cast<int> (std::lround (30.0f * std::pow (grainAmt, 1.25f) + 10.0f * chaos * grainAmt)));
        const int lead = juce::jlimit (0, std::max (0, remaining - 1),
                                       static_cast<int> (std::lround ((0.006 + 0.020 * scatter) * sr)));
        const int span = std::max (1, remaining - lead);
        const int numClusters = juce::jlimit (1, 10, 1 + static_cast<int> (std::lround (1.0f + 4.0f * grainAmt + 3.0f * chaos * grainAmt)));

        std::vector<int> anchor (static_cast<size_t> (numClusters), lead);
        const double bias = 1.25 + 1.15 * (1.0 - chaos) * (1.0 - 0.5 * scatter);
        anchor[0] = lead + static_cast<int> (std::lround (span * 0.04 * scatter * rng.nextFloat()));
        for (int k = 1; k < numClusters; ++k)
        {
            const double frac = std::pow (static_cast<double> (rng.nextFloat()), bias);
            anchor[static_cast<size_t> (k)] = lead + static_cast<int> (std::lround (frac * std::max (1, span - 1)));
        }

        const float clusterWidthSec = 0.004f + 0.055f * scatter + 0.020f * grainSize;
        const float baseGrainSec = 0.006f + 0.140f * std::pow (grainSize, 1.8f);
        const float grainEnvTau = 0.12f + 0.55f * length + 0.20f * tailForDecay + 0.30f * scatter;
        const float panSpan = clamp01 (width * 1.25f);
        const float grainLevel = 0.50f + 0.45f * grainAmt;
        const int maxGrainLen = std::max (32, static_cast<int> (std::lround (0.26 * sr)));

        for (int g = 0; g < numGrains; ++g)
        {
            const int cluster = g % numClusters;
            const float jitter = rng.normal() * 0.45f * clusterWidthSec * srF;
            int startRel = anchor[static_cast<size_t> (cluster)] + static_cast<int> (std::lround (jitter));
            startRel = juce::jlimit (lead, remaining - 1, startRel);

            float gSec = baseGrainSec * (1.0f + 0.30f * chaos * rng.bipolar());
            int gLen = static_cast<int> (std::lround (gSec * srF));
            gLen = juce::jlimit (32, maxGrainLen, gLen);
            gLen = std::min (gLen, remaining - startRel);
            if (gLen < 2) continue;

            const float semis = rng.bipolar() * 12.0f * chaos * (0.5f + 0.5f * scatter);
            const float gRatio = clampf (c.pitchRatio * std::pow (2.0f, semis / 12.0f), 0.25f, 4.0f);
            const double maxSrcStart = std::max (0.0, static_cast<double> (c.srcLen - 1) - gLen * static_cast<double> (gRatio));
            double srcPos = maxSrcStart > 0.0
                                ? maxSrcStart * std::pow (static_cast<double> (rng.nextFloat()), 1.5 - 0.7 * scatter)
                                : 0.0;
            if (g == 0 && numClusters <= 3)
                srcPos = static_cast<double> (c.srcStart); // first grain echoes the attack region

            const float gAmp = 0.55f + 0.45f * rng.nextFloat();
            const double startSec = startRel / sr;
            const float decay = static_cast<float> (std::exp (-startSec / std::max (0.02, static_cast<double> (grainEnvTau))));
            const float pan = rng.bipolar() * panSpan * (0.35f + 0.65f * clamp01 (scatter + 0.5f * chaos));
            const float panAngle = (pan + 1.0f) * 0.25f * static_cast<float> (kPi);
            const float panL = std::cos (panAngle), panR = std::sin (panAngle);

            for (int k = 0; k < gLen; ++k)
            {
                const float u = static_cast<float> (k) / static_cast<float> (gLen - 1);
                const float w = 0.5f - 0.5f * std::cos (static_cast<float> (kTwoPi) * u);
                const double readPos = srcPos + k * static_cast<double> (gRatio);
                const float vl = readLinearWrapped (src, 0, readPos);
                const float vr = readLinearWrapped (src, 1, readPos);
                const float amp = w * gAmp * decay * grainLevel;
                const int oi = procStart + startRel + k;
                tail.getWritePointer (0)[oi] += vl * amp * panL * 1.35f;
                tail.getWritePointer (1)[oi] += vr * amp * panR * 1.35f;
            }
        }
    }
}

} // namespace impl

//==============================================================================
// Offline render
//==============================================================================

// Render four stereo stems and their exact sum. Deterministic: same input,
// sampleRate and sanitised Recipe produce bit-identical output. sampleRate is
// assumed to be the input's sample rate. Out-of-range Recipe fields are
// clamped; non-finite audio samples are treated as zero. Empty/invalid input
// returns empty two-channel buffers. Silent input returns silent stems with the
// normal computed length. Regions are padded/faded cleanly; all stems share
// one length. The dry attack (first min(25 ms, region length)) is preserved
// when Recipe::lockAttack is true and processing begins only afterwards.
inline Render render (const juce::AudioBuffer<float>& input, double sampleRate, const Recipe& recipe,
                      const Analysis* cached = nullptr)
{
    Render out;
    out.mix.setSize (2, 0);
    for (auto& l : out.layers) l.setSize (2, 0);

    const int inN = input.getNumSamples();
    const int inCh = input.getNumChannels();
    if (inN <= 0 || inCh <= 0 || ! (sampleRate > 0.0) || ! std::isfinite (sampleRate)) return out;

    using namespace impl;
    Recipe r = sanitise (recipe);
    const Analysis computed = cached ? Analysis{} : analyze (input, sampleRate);
    const Analysis& analysis = cached ? *cached : computed;

    // Resolve the selected region. If analysis found no region (silence) or the
    // input is too short, fall back to the whole input.
    Region region;
    if (! analysis.regions.empty())
    {
        int idx = r.region < 0 ? analysis.bestRegion : r.region;
        idx = juce::jlimit (0, static_cast<int> (analysis.regions.size()) - 1, idx);
        region = analysis.regions[static_cast<size_t> (idx)];
    }
    else
    {
        region.startSample = 0;
        region.endSample = inN;
        region.startSeconds = 0.0f;
        region.durationSeconds = static_cast<float> (inN / sampleRate);
        region.centroidHz = analysis.centroidHz;
    }
    region.startSample = juce::jlimit (0, inN, region.startSample);
    region.endSample = juce::jlimit (region.startSample, inN, region.endSample);
    const int srcLen = region.endSample - region.startSample;
    if (srcLen <= 0) return out;

    // Source as two channels (mono duplicated, first two channels kept for >2ch).
    juce::AudioBuffer<float> src (2, srcLen);
    for (int ch = 0; ch < 2; ++ch)
    {
        const int sc = (inCh == 1) ? 0 : std::min (ch, inCh - 1);
        const float* sp = input.getReadPointer (sc) + region.startSample;
        float* dp = src.getWritePointer (ch);
        for (int i = 0; i < srcLen; ++i)
            dp[i] = std::isfinite (sp[i]) ? sp[i] : 0.0f;
    }

    const float srcPeak = src.getMagnitude (0, srcLen);
    if (srcPeak > 1.e-7f) src.applyGain (0.85f / srcPeak);
    const Traits traits = traitsFor (r.family);
    const float punch = r.macro[static_cast<int> (Macro::Punch)];
    const float weight = r.macro[static_cast<int> (Macro::Weight)];
    const float length = r.macro[static_cast<int> (Macro::Length)];
    const float pitchM = r.macro[static_cast<int> (Macro::Pitch)];
    const float chaos = r.macro[static_cast<int> (Macro::Chaos)];
    const float character = r.macro[static_cast<int> (Macro::Character)];
    const float pitchRatio = std::pow (2.0f, (pitchM - 0.5f) * 2.0f); // 0.5..2.0 = -12..+12 st

    const float bodyDurSec = .045f * std::exp2 (5.2f * length);
    const float tailDurSec = .07f + (.22f + 1.65f * length * length)
        * r.detail[static_cast<int> (Detail::Tail)]
        * (.55f + r.detail[static_cast<int> (Detail::Space)]) * traits.tailLength;

    const int lockCore = r.lockAttack && !r.onset ? std::min (srcLen, static_cast<int> (std::lround (0.025 * sampleRate))) : 0;
    const int lockFade = lockCore > 0 ? std::max (1, static_cast<int> (std::lround (0.004 * sampleRate))) : 0;
    const int procStart = lockCore;
    const int srcStart = (lockCore > 0 && lockCore < srcLen) ? lockCore : 0;
    const int bodySamples = std::max (1, static_cast<int> (std::lround (bodyDurSec * sampleRate)));
    const int tailSamples = std::max (1, static_cast<int> (std::lround (tailDurSec * sampleRate)));
    const std::int64_t total64 = static_cast<std::int64_t> (procStart) + bodySamples + tailSamples;
    if (total64 > static_cast<std::int64_t> (std::numeric_limits<int>::max() / 2)) return out;
    const int n = static_cast<int> (total64);

    for (auto& l : out.layers) { l.setSize (2, n); l.clear(); }
    out.mix.setSize (2, n); out.mix.clear();
    if (srcPeak <= 1.e-7f) return out;

    const Ctx c { r, sampleRate, static_cast<float> (sampleRate), n, procStart, lockCore, lockFade, srcStart,
                  bodySamples, tailSamples, srcLen, punch, weight, length, chaos, character,
                  pitchRatio, region.centroidHz, traits };

    // ---- Onset -------------------------------------------------------------
    if (r.onset)
    {
        const auto& parent = *r.onset;
        const auto& m = parent.macro;
        const Ctx original { parent, sampleRate, c.srF, n, 0, 0, 0, 0,
            bodySamples, tailSamples, srcLen, m[0], m[1], m[2], m[4], m[5],
            std::exp2 ((m[3] - 0.5f) * 2.0f), region.centroidHz, traitsFor (parent.family) };
        renderOnset (original, src, out.layers[0]);
    }
    else if (c.lockCore > 0)
    {
        // Dry, unprocessed source attack. During [0, lockCore) the other layers
        // are still silent, so the locked attack is exactly the source scaled
        // only by the final common normalisation.
        const int fadeN = c.lockFade;
        const int dryN = std::min (srcLen, c.lockCore + fadeN);
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* sp = src.getReadPointer (ch);
            float* dp = out.layers[0].getWritePointer (ch);
            for (int i = 0; i < dryN; ++i)
            {
                float g = 1.0f;
                if (i >= c.lockCore && fadeN > 1)
                {
                    const int fi = i - c.lockCore;
                    if (fi >= fadeN) { g = 0.0f; }
                    else g = fadeOutWeight (fi, fadeN);
                }
                dp[i] = sp[i] * g;
            }
        }
    }
    else
    {
        renderOnset (c, src, out.layers[0]);
    }

    // ---- Body / Thump / Tail ----------------------------------------------
    renderBody (c, src, out.layers[1]);
    renderThump (c, src, out.layers[2]);
    renderTail (c, out.layers, src, out.layers[3]);

    // Clean endings.
    const int endFade = std::min (n, std::max (2, static_cast<int> (std::lround (0.015 * sampleRate))));
    const int tailEndFade = std::min (n, std::max (2, static_cast<int> (std::lround (0.025 * sampleRate))));
    applyEndFade (out.layers[3], tailEndFade);
    for (auto& l : out.layers) applyEndFade (l, endFade);

    // Stereo width: side gain 0 (Width=0) .. 1 (0.5) .. 1.8 (1).
    const float width = r.detail[static_cast<int> (Detail::Width)];
    const float sideGain = width < 0.5f ? width * 2.0f : 1.0f + (width - 0.5f) * 1.6f;
    for (int i = 0; i < kNumLayers; ++i)
    {
        float w = sideGain;
        if (i == 0 && r.onset)
        {
            const float p = r.onset->detail[static_cast<int> (Detail::Width)];
            w = p < .5f ? 2*p : 1 + (p-.5f)*1.6f;
        }
        if (std::abs (w - 1.0f) > 1e-5f) applyWidth (out.layers[i], w);
    }

    // Exact mix = sum of layers, then one common peak normalisation.
    auto sumMix = [&out, n]()
    {
        out.mix.clear();
        for (const auto& l : out.layers)
            for (int ch = 0; ch < 2; ++ch)
                out.mix.addFrom (ch, 0, l, ch, 0, n);
    };
    sumMix();

    float peak = 0.0f;
    for (int ch = 0; ch < 2; ++ch)
        peak = std::max (peak, out.mix.getMagnitude (ch, 0, n));
    if (! std::isfinite (peak))
    {
        // Defensive: never return non-finite output.
        for (auto& l : out.layers) l.clear();
        out.mix.clear();
        return out;
    }
    if (peak > 1e-8f)
    {
        const float gain = kOutputPeak / peak;
        for (auto& l : out.layers) l.applyGain (gain);
        sumMix();
    }
    return out;
}

} // namespace sculpt
