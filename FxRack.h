#pragma once
#include "Dsp.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <vector>

namespace fxrack
{
constexpr int numRacks = 5;
constexpr int numLayers = 4;
constexpr int maxSlots = 8;
constexpr int maxParams = 10;
constexpr float pi = 3.14159265358979323846f;

enum class FxType : int
{
    none = 0,
    transient,
    disperser,
    eq3,
    comp3,
    saturation,
    eq5,
    comp,
    limiter,
    ring,
    flanger,
    chorus,
    gate,
    count
};

constexpr int numFxTypes = (int) FxType::count;

struct ParamInfo
{
    const char* key = "";
    const char* label = "";
    float minValue = 0.0f;
    float maxValue = 1.0f;
    float defaultValue = 0.0f;
    float skew = 1.0f;
    const char* unit = "";
    int steps = 0;
};

struct Desc
{
    FxType type = FxType::none;
    const char* id = "none";
    const char* name = "None";
    const char* shortName = "EMPTY";
    const char* description = "";
    int numParams = 0;
    std::array<ParamInfo, maxParams> params {};
};

inline const std::array<Desc, numFxTypes>& descriptors()
{
    static const std::array<Desc, numFxTypes> table = []
    {
        std::array<Desc, numFxTypes> d {};

        d[(int) FxType::none].type = FxType::none;
        d[(int) FxType::none].id = "none";
        d[(int) FxType::none].name = "None";
        d[(int) FxType::none].shortName = "EMPTY";
        d[(int) FxType::none].description = "Empty insert slot. Add an effect to start shaping this chain.";

        {
            auto& e = d[(int) FxType::transient];
            e.type = FxType::transient;
            e.id = "transient";
            e.name = "Transient Shaper";
            e.shortName = "TRANSIENT";
            e.description = "Shapes the attack and sustain of each hit with two envelope followers.";
            e.numParams = 3;
            e.params[0] = { "attack", "ATTACK", -100.0f, 100.0f, 40.0f, 1.0f, "%", 0 };
            e.params[1] = { "sustain", "SUSTAIN", -100.0f, 100.0f, 0.0f, 1.0f, "%", 0 };
            e.params[2] = { "sense", "SENSITIVITY", 0.0f, 100.0f, 50.0f, 1.0f, "%", 0 };
        }
        {
            auto& e = d[(int) FxType::disperser];
            e.type = FxType::disperser;
            e.id = "disperser";
            e.name = "Disperser";
            e.shortName = "DISPERSER";
            e.description = "Six cascaded all-pass stages smear phase around the selected frequency.";
            e.numParams = 3;
            e.params[0] = { "amount", "AMOUNT", 0.0f, 100.0f, 35.0f, 1.0f, "%", 0 };
            e.params[1] = { "freq", "FREQUENCY", 200.0f, 8000.0f, 1200.0f, 0.4f, "Hz", 0 };
            e.params[2] = { "mix", "MIX", 0.0f, 100.0f, 100.0f, 1.0f, "%", 0 };
        }
        {
            auto& e = d[(int) FxType::eq3];
            e.type = FxType::eq3;
            e.id = "eq3";
            e.name = "3-Band EQ";
            e.shortName = "3-BAND EQ";
            e.description = "Low shelf, mid bell and high shelf with independent gain and frequency.";
            e.numParams = 6;
            e.params[0] = { "lowGain", "LOW GAIN", -18.0f, 18.0f, 0.0f, 1.0f, "dB", 0 };
            e.params[1] = { "lowFreq", "LOW FREQ", 40.0f, 400.0f, 120.0f, 0.4f, "Hz", 0 };
            e.params[2] = { "midGain", "MID GAIN", -18.0f, 18.0f, 0.0f, 1.0f, "dB", 0 };
            e.params[3] = { "midFreq", "MID FREQ", 200.0f, 6000.0f, 900.0f, 0.35f, "Hz", 0 };
            e.params[4] = { "highGain", "HIGH GAIN", -18.0f, 18.0f, 0.0f, 1.0f, "dB", 0 };
            e.params[5] = { "highFreq", "HIGH FREQ", 1500.0f, 16000.0f, 6000.0f, 0.4f, "Hz", 0 };
        }
        {
            auto& e = d[(int) FxType::comp3];
            e.type = FxType::comp3;
            e.id = "comp3";
            e.name = "3-Band Comp";
            e.shortName = "3-BAND COMP";
            e.description = "Compresses low, mid and high bands separately to glue the tone together.";
            e.numParams = 3;
            e.params[0] = { "depth", "DEPTH", 0.0f, 100.0f, 45.0f, 1.0f, "%", 0 };
            e.params[1] = { "mix", "MIX", 0.0f, 100.0f, 100.0f, 1.0f, "%", 0 };
            e.params[2] = { "speed", "SPEED", 0.0f, 100.0f, 50.0f, 1.0f, "%", 0 };
        }
        {
            auto& e = d[(int) FxType::saturation];
            e.type = FxType::saturation;
            e.id = "saturation";
            e.name = "Saturation";
            e.shortName = "SATURATION";
            e.description = "Drives the signal into a symmetric tanh stage with a DC blocker.";
            e.numParams = 2;
            e.params[0] = { "drive", "DRIVE", 0.0f, 36.0f, 12.0f, 1.0f, "dB", 0 };
            e.params[1] = { "mix", "MIX", 0.0f, 100.0f, 100.0f, 1.0f, "%", 0 };
        }
        {
            auto& e = d[(int) FxType::eq5];
            e.type = FxType::eq5;
            e.id = "eq5";
            e.name = "5-Band EQ";
            e.shortName = "5-BAND EQ";
            e.description = "Five-band tone shaping with low/high shelves and three bell bands.";
            e.numParams = 10;
            e.params[0] = { "lowGain", "LOW GAIN", -18.0f, 18.0f, 0.0f, 1.0f, "dB", 0 };
            e.params[1] = { "lowFreq", "LOW FREQ", 30.0f, 300.0f, 90.0f, 0.5f, "Hz", 0 };
            e.params[2] = { "lowMidGain", "LOW MID GAIN", -18.0f, 18.0f, 0.0f, 1.0f, "dB", 0 };
            e.params[3] = { "lowMidFreq", "LOW MID FREQ", 120.0f, 1200.0f, 350.0f, 0.5f, "Hz", 0 };
            e.params[4] = { "midGain", "MID GAIN", -18.0f, 18.0f, 0.0f, 1.0f, "dB", 0 };
            e.params[5] = { "midFreq", "MID FREQ", 400.0f, 5000.0f, 1200.0f, 0.5f, "Hz", 0 };
            e.params[6] = { "highMidGain", "HIGH MID GAIN", -18.0f, 18.0f, 0.0f, 1.0f, "dB", 0 };
            e.params[7] = { "highMidFreq", "HIGH MID FREQ", 1200.0f, 10000.0f, 3500.0f, 0.5f, "Hz", 0 };
            e.params[8] = { "highGain", "HIGH GAIN", -18.0f, 18.0f, 0.0f, 1.0f, "dB", 0 };
            e.params[9] = { "highFreq", "HIGH FREQ", 3000.0f, 18000.0f, 9000.0f, 0.5f, "Hz", 0 };
        }
        {
            auto& e = d[(int) FxType::comp];
            e.type = FxType::comp;
            e.id = "comp";
            e.name = "Compressor";
            e.shortName = "COMP";
            e.description = "Stereo-linked peak compressor with threshold, ratio, attack, release, makeup and mix.";
            e.numParams = 6;
            e.params[0] = { "threshold", "THRESHOLD", -60.0f, 0.0f, -18.0f, 1.0f, "dB", 0 };
            e.params[1] = { "ratio", "RATIO", 1.0f, 20.0f, 4.0f, 0.6f, ":1", 0 };
            e.params[2] = { "attack", "ATTACK", 0.1f, 100.0f, 10.0f, 0.5f, "ms", 0 };
            e.params[3] = { "release", "RELEASE", 10.0f, 1000.0f, 120.0f, 0.5f, "ms", 0 };
            e.params[4] = { "makeup", "MAKEUP", 0.0f, 24.0f, 0.0f, 1.0f, "dB", 0 };
            e.params[5] = { "mix", "MIX", 0.0f, 100.0f, 100.0f, 1.0f, "%", 0 };
        }
        {
            auto& e = d[(int) FxType::limiter];
            e.type = FxType::limiter;
            e.id = "limiter";
            e.name = "Limiter";
            e.shortName = "LIMITER";
            e.description = "Stereo peak limiter with immediate attack, input drive and ceiling.";
            e.numParams = 4;
            e.params[0] = { "input", "INPUT", -12.0f, 24.0f, 0.0f, 1.0f, "dB", 0 };
            e.params[1] = { "ceiling", "CEILING", -12.0f, 0.0f, -1.0f, 1.0f, "dB", 0 };
            e.params[2] = { "release", "RELEASE", 10.0f, 500.0f, 80.0f, 0.5f, "ms", 0 };
            e.params[3] = { "mix", "MIX", 0.0f, 100.0f, 100.0f, 1.0f, "%", 0 };
        }
        {
            auto& e = d[(int) FxType::ring];
            e.type = FxType::ring;
            e.id = "ring";
            e.name = "Ring Mod";
            e.shortName = "RING MOD";
            e.description = "Multiplies both channels by a sine carrier with adjustable stereo phase spread.";
            e.numParams = 3;
            e.params[0] = { "freq", "FREQUENCY", 20.0f, 5000.0f, 440.0f, 0.4f, "Hz", 0 };
            e.params[1] = { "mix", "MIX", 0.0f, 100.0f, 100.0f, 1.0f, "%", 0 };
            e.params[2] = { "spread", "SPREAD", 0.0f, 100.0f, 50.0f, 1.0f, "%", 0 };
        }
        {
            auto& e = d[(int) FxType::flanger];
            e.type = FxType::flanger;
            e.id = "flanger";
            e.name = "Flanger";
            e.shortName = "FLANGER";
            e.description = "Short modulated delay with feedback and stereo LFO width.";
            e.numParams = 6;
            e.params[0] = { "rate", "RATE", 0.05f, 5.0f, 0.25f, 0.5f, "Hz", 0 };
            e.params[1] = { "depth", "DEPTH", 0.0f, 100.0f, 60.0f, 1.0f, "%", 0 };
            e.params[2] = { "feedback", "FEEDBACK", -95.0f, 95.0f, 45.0f, 1.0f, "%", 0 };
            e.params[3] = { "delay", "DELAY", 0.5f, 20.0f, 4.0f, 0.5f, "ms", 0 };
            e.params[4] = { "mix", "MIX", 0.0f, 100.0f, 50.0f, 1.0f, "%", 0 };
            e.params[5] = { "width", "WIDTH", 0.0f, 100.0f, 100.0f, 1.0f, "%", 0 };
        }
        {
            auto& e = d[(int) FxType::chorus];
            e.type = FxType::chorus;
            e.id = "chorus";
            e.name = "Chorus";
            e.shortName = "CHORUS";
            e.description = "Gentle modulated delay for width and movement without feedback.";
            e.numParams = 5;
            e.params[0] = { "rate", "RATE", 0.05f, 5.0f, 0.6f, 0.5f, "Hz", 0 };
            e.params[1] = { "depth", "DEPTH", 0.0f, 100.0f, 35.0f, 1.0f, "%", 0 };
            e.params[2] = { "delay", "DELAY", 5.0f, 40.0f, 14.0f, 1.0f, "ms", 0 };
            e.params[3] = { "mix", "MIX", 0.0f, 100.0f, 45.0f, 1.0f, "%", 0 };
            e.params[4] = { "width", "WIDTH", 0.0f, 100.0f, 100.0f, 1.0f, "%", 0 };
        }
        {
            auto& e = d[(int) FxType::gate];
            e.type = FxType::gate;
            e.id = "gate";
            e.name = "Sidechain Gate";
            e.shortName = "GATE";
            e.description = "Noise gate with hold and selectable internal or layer sidechain key.";
            e.numParams = 6;
            e.params[0] = { "threshold", "THRESHOLD", -80.0f, 0.0f, -35.0f, 1.0f, "dB", 0 };
            e.params[1] = { "range", "RANGE", -80.0f, 0.0f, -50.0f, 1.0f, "dB", 0 };
            e.params[2] = { "attack", "ATTACK", 0.1f, 50.0f, 2.0f, 0.5f, "ms", 0 };
            e.params[3] = { "hold", "HOLD", 0.0f, 500.0f, 40.0f, 1.0f, "ms", 0 };
            e.params[4] = { "release", "RELEASE", 5.0f, 1000.0f, 120.0f, 0.5f, "ms", 0 };
            e.params[5] = { "source", "SIDECHAIN", 0.0f, 5.0f, 0.0f, 1.0f, "", 6 };
        }

        return d;
    }();

    return table;
}

inline const Desc& descFor (FxType type) noexcept
{
    const auto index = (int) type;
    const auto& all = descriptors();
    return all[(size_t) juce::jlimit (0, numFxTypes - 1, index)];
}

inline juce::StringArray typeChoices()
{
    juce::StringArray choices;
    const auto& all = descriptors();

    for (int i = 0; i < numFxTypes; ++i)
        choices.add (all[(size_t) i].name);

    return choices;
}

inline float sanitize (float value) noexcept
{
    return std::isfinite (value) ? juce::jlimit (-8.0f, 8.0f, value) : 0.0f;
}

inline float dbToGain (float db) noexcept
{
    return std::pow (10.0f, db / 20.0f);
}

inline float gainToDb (float gain) noexcept
{
    return 20.0f * std::log10 (juce::jmax (1.0e-9f, gain));
}

inline float mixCoefficient (double sampleRate, float seconds) noexcept
{
    if (sampleRate <= 0.0 || seconds <= 0.0f)
        return 1.0f;

    return (float) (1.0 - std::exp (-1.0 / (sampleRate * (double) seconds)));
}

inline float frequencyToPole (float frequency, double sampleRate) noexcept
{
    const auto nyquist = sampleRate * 0.45;
    const auto f = juce::jlimit (20.0, nyquist, (double) frequency);
    return (float) (1.0 - std::exp (-2.0 * 3.14159265358979323846 * f / sampleRate));
}

inline float toReal (FxType type, int paramIndex, float normalized) noexcept
{
    const auto& desc = descFor (type);

    if (! juce::isPositiveAndBelow (paramIndex, desc.numParams))
        return 0.0f;

    const auto& info = desc.params[(size_t) paramIndex];
    const auto n = std::isfinite (normalized) ? juce::jlimit (0.0f, 1.0f, normalized) : 0.5f;

    if (info.steps > 1)
    {
        const auto index = (float) juce::jlimit (0, info.steps - 1, juce::roundToInt (n * (float) (info.steps - 1)));
        return info.minValue + (info.maxValue - info.minValue) * index / (float) (info.steps - 1);
    }

    return info.minValue + (info.maxValue - info.minValue) * std::pow (n, info.skew);
}

inline float toNormalized (FxType type, int paramIndex, float realValue) noexcept
{
    const auto& desc = descFor (type);

    if (! juce::isPositiveAndBelow (paramIndex, desc.numParams))
        return 0.5f;

    const auto& info = desc.params[(size_t) paramIndex];
    const auto span = info.maxValue - info.minValue;

    if (span <= 0.0f)
        return 0.5f;

    if (info.steps > 1)
    {
        const auto index = (float) juce::jlimit (0, info.steps - 1,
                                                 juce::roundToInt ((realValue - info.minValue) / span * (float) (info.steps - 1)));
        return index / (float) (info.steps - 1);
    }

    const auto linear = juce::jlimit (0.0f, 1.0f, (realValue - info.minValue) / span);
    return juce::jlimit (0.0f, 1.0f, std::pow (linear, 1.0f / juce::jmax (0.05f, info.skew)));
}

inline float defaultNormalized (FxType type, int paramIndex) noexcept
{
    const auto& desc = descFor (type);

    if (! juce::isPositiveAndBelow (paramIndex, desc.numParams))
        return 0.5f;

    return toNormalized (type, paramIndex, desc.params[(size_t) paramIndex].defaultValue);
}

inline juce::String formatParamValue (FxType type, int paramIndex, float normalized)
{
    const auto& desc = descFor (type);

    if (! juce::isPositiveAndBelow (paramIndex, desc.numParams))
        return {};

    if (type == FxType::gate && paramIndex == 5)
    {
        static const char* const sourceNames[] { "INTERNAL", "ONSET", "BODY", "THUMP", "TAIL", "ALL KEYS" };
        const auto index = juce::jlimit (0, 5, juce::roundToInt (toReal (type, paramIndex, normalized)));
        return sourceNames[index];
    }

    const auto& info = desc.params[(size_t) paramIndex];
    const auto value = toReal (type, paramIndex, normalized);
    const juce::String unit (info.unit);
    const auto absValue = std::abs (value);

    if (unit == "%")
        return juce::String (juce::roundToInt (value)) + "%";
    if (unit == "dB")
        return juce::String (value, absValue >= 10.0f ? 1 : 1) + " dB";
    if (unit == "Hz" && absValue >= 1000.0f)
        return juce::String (value / 1000.0f, value >= 10000.0f ? 1 : 2) + " kHz";
    if (unit == "Hz")
        return juce::String (juce::roundToInt (value)) + " Hz";
    if (unit == "ms")
        return juce::String (value, value < 10.0f ? 1 : 0) + " ms";
    if (unit == ":1")
        return juce::String (value, value < 10.0f ? 1 : 0) + ":1";

    return juce::String (value, 1) + (unit.isEmpty() ? juce::String() : " " + unit);
}

struct BiquadState
{
    float z1 = 0.0f;
    float z2 = 0.0f;
};

struct BiquadCoeff
{
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;

    float process (BiquadState& state, float x) const noexcept
    {
        const auto y = b0 * x + state.z1;
        state.z1 = b1 * x - a1 * y + state.z2;
        state.z2 = b2 * x - a2 * y;

        if (! std::isfinite (state.z1) || ! std::isfinite (state.z2))
            state = {};

        return std::isfinite (y) ? y : 0.0f;
    }
};

inline BiquadCoeff makeLowShelf (float gainDb, float frequency, double sampleRate)
{
    const auto A = std::pow (10.0, (double) juce::jlimit (-18.0f, 18.0f, gainDb) / 40.0);
    const auto w = 2.0 * 3.14159265358979323846
                   * juce::jlimit (20.0, sampleRate * 0.45, (double) frequency) / sampleRate;
    const auto cw = std::cos (w);
    const auto sw = std::sin (w);
    const auto alpha = sw * 0.5 * std::sqrt (2.0);
    const auto sqrtA = std::sqrt (A);

    const auto b0 = A * ((A + 1.0) - (A - 1.0) * cw + 2.0 * sqrtA * alpha);
    const auto b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cw);
    const auto b2 = A * ((A + 1.0) - (A - 1.0) * cw - 2.0 * sqrtA * alpha);
    const auto a0 = (A + 1.0) + (A - 1.0) * cw + 2.0 * sqrtA * alpha;
    const auto a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cw);
    const auto a2 = (A + 1.0) + (A - 1.0) * cw - 2.0 * sqrtA * alpha;

    return { (float) (b0 / a0), (float) (b1 / a0), (float) (b2 / a0),
             (float) (a1 / a0), (float) (a2 / a0) };
}

inline BiquadCoeff makeHighShelf (float gainDb, float frequency, double sampleRate)
{
    const auto A = std::pow (10.0, (double) juce::jlimit (-18.0f, 18.0f, gainDb) / 40.0);
    const auto w = 2.0 * 3.14159265358979323846
                   * juce::jlimit (20.0, sampleRate * 0.45, (double) frequency) / sampleRate;
    const auto cw = std::cos (w);
    const auto sw = std::sin (w);
    const auto alpha = sw * 0.5 * std::sqrt (2.0);
    const auto sqrtA = std::sqrt (A);

    const auto b0 = A * ((A + 1.0) + (A - 1.0) * cw + 2.0 * sqrtA * alpha);
    const auto b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw);
    const auto b2 = A * ((A + 1.0) + (A - 1.0) * cw - 2.0 * sqrtA * alpha);
    const auto a0 = (A + 1.0) - (A - 1.0) * cw + 2.0 * sqrtA * alpha;
    const auto a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cw);
    const auto a2 = (A + 1.0) - (A - 1.0) * cw - 2.0 * sqrtA * alpha;

    return { (float) (b0 / a0), (float) (b1 / a0), (float) (b2 / a0),
             (float) (a1 / a0), (float) (a2 / a0) };
}

inline BiquadCoeff makePeak (float gainDb, float frequency, double sampleRate)
{
    const auto A = std::pow (10.0, (double) juce::jlimit (-18.0f, 18.0f, gainDb) / 40.0);
    const auto w = 2.0 * 3.14159265358979323846
                   * juce::jlimit (20.0, sampleRate * 0.45, (double) frequency) / sampleRate;
    const auto cw = std::cos (w);
    const auto sw = std::sin (w);
    const auto alpha = sw / (2.0 * 0.9);

    const auto b0 = 1.0 + alpha * A;
    const auto b1 = -2.0 * cw;
    const auto b2 = 1.0 - alpha * A;
    const auto a0 = 1.0 + alpha / A;
    const auto a1 = -2.0 * cw;
    const auto a2 = 1.0 - alpha / A;

    return { (float) (b0 / a0), (float) (b1 / a0), (float) (b2 / a0),
             (float) (a1 / a0), (float) (a2 / a0) };
}

inline void fillEqCoefficients (BiquadCoeff* coeff, FxType type, const std::array<float, maxParams>& p, double sampleRate)
{
    if (type == FxType::eq3)
    {
        coeff[0] = makeLowShelf (p[0], p[1], sampleRate);
        coeff[1] = makePeak (p[2], p[3], sampleRate);
        coeff[2] = makeHighShelf (p[4], p[5], sampleRate);
    }
    else if (type == FxType::eq5)
    {
        coeff[0] = makeLowShelf (p[0], p[1], sampleRate);
        coeff[1] = makePeak (p[2], p[3], sampleRate);
        coeff[2] = makePeak (p[4], p[5], sampleRate);
        coeff[3] = makePeak (p[6], p[7], sampleRate);
        coeff[4] = makeHighShelf (p[8], p[9], sampleRate);
    }
}

inline bool eqIsActive (FxType type, const std::array<float, maxParams>& p) noexcept
{
    if (type == FxType::eq3)
        return std::abs (p[0]) >= 0.01f || std::abs (p[2]) >= 0.01f || std::abs (p[4]) >= 0.01f;

    if (type == FxType::eq5)
        return std::abs (p[0]) >= 0.01f || std::abs (p[2]) >= 0.01f || std::abs (p[4]) >= 0.01f
               || std::abs (p[6]) >= 0.01f || std::abs (p[8]) >= 0.01f;

    return false;
}

inline float biquadMagnitudeDb (const BiquadCoeff& c, double freq, double sampleRate) noexcept
{
    const auto w = 2.0 * 3.14159265358979323846 * freq / sampleRate;
    const auto cw = std::cos (w);
    const auto sw = std::sin (w);
    const auto c2 = std::cos (2.0 * w);
    const auto s2 = std::sin (2.0 * w);
    const auto numRe = c.b0 + c.b1 * cw + c.b2 * c2;
    const auto numIm = -c.b1 * sw - c.b2 * s2;
    const auto denRe = 1.0 + c.a1 * cw + c.a2 * c2;
    const auto denIm = -c.a1 * sw - c.a2 * s2;
    const auto num = std::sqrt (numRe * numRe + numIm * numIm);
    const auto den = std::sqrt (denRe * denRe + denIm * denIm);
    return (float) (20.0 * std::log10 (juce::jmax (1.0e-9, num / juce::jmax (1.0e-9, den))));
}

inline float eqResponseDb (FxType type, const std::array<float, maxParams>& norm, double sampleRate, double freq) noexcept
{
    if (type != FxType::eq3 && type != FxType::eq5)
        return 0.0f;

    std::array<float, maxParams> p {};
    const auto& desc = descFor (type);

    for (int i = 0; i < desc.numParams; ++i)
        p[(size_t) i] = toReal (type, i, norm[(size_t) i]);

    BiquadCoeff coeff[5] {};
    fillEqCoefficients (coeff, type, p, sampleRate);
    const auto bands = type == FxType::eq5 ? 5 : 3;
    float total = 0.0f;

    for (int i = 0; i < bands; ++i)
        total += biquadMagnitudeDb (coeff[i], freq, sampleRate);

    return total;
}

struct Insert
{
    shooter::EffectState legacy;
    BiquadState eq[2][5]{};
    AudioBuffer<float> delay;
    int cursor=0,hold=0;
    float gain=1,phase=0;
    FxType last=FxType::none;
    void clear(FxType type)
    {
        shooter::resetEffect(legacy);
        for(auto& channel:eq)for(auto& filter:channel)filter={};
        delay.clear();cursor=hold=0;gain=type==FxType::gate?0.f:1.f;phase=0;last=type;
    }
    void run(FxType type,const std::array<float,maxParams>& p,AudioBuffer<float>& audio,int n,const AudioBuffer<float>& keys)
    {
        if(type!=last)clear(type);
        if(type==FxType::none)return;
        if(type<=FxType::saturation)
        {
            std::array<float,shooter::maxEffectParams> values;
            std::copy_n(p.begin(),values.size(),values.begin());
            shooter::processEffect(legacy,static_cast<shooter::EffectType>(type),values,audio,n);
            return;
        }
        auto sr=legacy.sampleRate;
        auto samples=audio.getArrayOfWritePointers();
        if(type==FxType::eq5)
        {
            if(!eqIsActive(type,p))return;
            BiquadCoeff filters[5];
            fillEqCoefficients(filters,type,p,sr);
            for(int ch=0;ch<2;ch++)for(int k=0;k<n;k++)
                for(int b=0;b<5;b++)samples[ch][k]=filters[b].process(eq[ch][b],samples[ch][k]);
            return;
        }
        if(type==FxType::ring || type==FxType::chorus || type==FxType::flanger)
        {
            bool ring=type==FxType::ring,flange=type==FxType::flanger;
            float step=2*pi*p[0]/float(sr),spread=.01f*p[ring?2:flange?5:4]*pi;
            float mix=.01f*p[ring?1:flange?4:3],depth=.009f*p[1];
            float delaySamples=.001f*float(sr)*p[flange?3:2],feedback=flange?.01f*p[2]:0;
            int size=delay.getNumSamples();
            for(int k=0;k<n;k++)
            {
                for(int ch=0;ch<2;ch++)
                {
                    float x=samples[ch][k],lfo=std::sin(phase+ch*spread),y=x*lfo;
                    if(!ring)
                    {
                        float pos=cursor-jlimit(1.f,float(size-2),delaySamples*(1+depth*lfo));
                        if(pos<0)pos+=size;
                        int a=int(pos);
                        auto data=delay.getWritePointer(ch);
                        y=data[a]+(pos-a)*(data[(a+1)%size]-data[a]);
                        data[cursor]=sanitize(x+y*feedback);
                    }
                    samples[ch][k]=sanitize(x+mix*(y-x));
                }
                phase+=step;if(phase>=2*pi)phase-=2*pi;
                if(++cursor>=size)cursor=0;
            }
            return;
        }
        bool gate=type==FxType::gate,limit=type==FxType::limiter;
        float attack=limit?1.f:mixCoefficient(sr,.001f*p[2]);
        float release=mixCoefficient(sr,.001f*p[gate?4:limit?2:3]);
        float threshold=dbToGain(p[limit?1:0]),makeup=dbToGain(limit?p[0]:gate?0.f:p[4]);
        float mix=gate?1.f:.01f*p[limit?3:5],floor=dbToGain(p[1]);
        int source=gate?roundToInt(p[5]):0;
        for(int k=0;k<n;k++)
        {
            float peak=jmax(std::abs(samples[0][k]),std::abs(samples[1][k]))*makeup;
            float target=1;
            if(gate)
            {
                if(source==5)
                {
                    peak=0;
                    for(int i=0;i<4;i++)peak=jmax(peak,keys.getSample(i,k));
                }
                else if(source>0)peak=keys.getSample(source-1,k);
                if(peak>=threshold)hold=roundToInt(.001*sr*p[3]);
                else if(hold>0)--hold;
                else target=floor;
            }
            else if(limit)target=jmin(1.f,threshold/jmax(peak,.000001f));
            else if(peak>threshold*makeup)target=std::pow(threshold*makeup/peak,1.f-1.f/p[1]);
            gain+=(target-gain)*((gate?target>gain:target<gain)?attack:release);
            for(int ch=0;ch<2;ch++)
            {
                float x=samples[ch][k];float y=x*gain*makeup;
                if(limit)y=jlimit(-threshold,threshold,y);
                samples[ch][k]=sanitize(x+(y-x)*mix);
            }
        }
    }
};
} // namespace fxrack

struct FxRack
{
    using Type=fxrack::FxType;
    using Order=std::array<int,8>;
    struct Slot
    {
        std::atomic<float> *type{},*bypass{},*position{},*value[10]{};
        fxrack::Insert dsp;
        Type effect() const {return Type(jlimit(0,fxrack::numFxTypes-1,roundToInt(type->load())));}
    };
    Slot slot[5][8];
    State* state=nullptr;
    static String key(int lane,int index){return (lane==4?String("masterFx"):layer(lane)+"Fx")+String(index)+"_";}
    static void parameters(State::ParameterLayout& params)
    {
        for(int i=0;i<5;i++)for(int j=0;j<8;j++)
        {
            auto id=key(i,j),title=(i==4?String("Master"):names[i])+" FX "+String(j+1)+" ";
            params.add(std::make_unique<AudioParameterChoice>(ParameterID(id+"Type",1),title+"Type",fxrack::typeChoices(),0));
            params.add(std::make_unique<AudioParameterBool>(ParameterID(id+"Bypass",1),title+"Bypass",false));
            params.add(std::make_unique<AudioParameterInt>(ParameterID(id+"Order",1),title+"Order",0,7,j));
            for(int k=0;k<10;k++)
                params.add(std::make_unique<AudioParameterFloat>(ParameterID(id+String(k),1),title+"Control "+String(k+1),0.f,1.f,.5f));
        }
    }
    void bind(State& s)
    {
        state=&s;
        for(int i=0;i<5;i++)for(int j=0;j<8;j++)
        {
            auto id=key(i,j);
            auto& x=slot[i][j];x.type=s.getRawParameterValue(id+"Type");
            x.bypass=s.getRawParameterValue(id+"Bypass");x.position=s.getRawParameterValue(id+"Order");
            for(int k=0;k<10;k++)x.value[k]=s.getRawParameterValue(id+String(k));
        }
    }
    void prepare(double sr,int)
    {
        for(auto& lane:slot)for(auto& s:lane)
        {
            shooter::prepareEffect(s.dsp.legacy,sr);
            s.dsp.delay.setSize(2,roundToInt(sr*.08)+4);
        }
    }
    void reset(){for(auto& lane:slot)for(auto& s:lane)s.dsp.clear(Type::none);}
    Order order(int i) const
    {
        Order sorted{},pos{};
        for(int j=0;j<8;j++)
        {
            pos[j]=roundToInt(slot[i][j].position->load());
            int k=j;
            while(k>0 && pos[sorted[k-1]]>pos[j]){sorted[k]=sorted[k-1];--k;}
            sorted[k]=j;
        }
        return sorted;
    }
    void process(int i,AudioBuffer<float>& audio,int count,const AudioBuffer<float>& keys)
    {
        for(int j:order(i))
        {
            auto& s=slot[i][j];auto type=s.bypass->load()>.5f?Type::none:s.effect();
            if(type==Type::none && s.dsp.last==type)continue;
            std::array<float,10> p{};
            for(int k=0;k<fxrack::descFor(type).numParams;k++)p[k]=fxrack::toReal(type,k,s.value[k]->load());
            s.dsp.run(type,p,audio,count,keys);
        }
    }
    void set(String id,float value)
    {
        auto p=state->getParameter(id);
        p->beginChangeGesture();p->setValueNotifyingHost(p->convertTo0to1(value));p->endChangeGesture();
    }
    void assign(int i,int j,Type type)
    {
        auto id=key(i,j);
        set(id+"Bypass",1);
        for(int k=0;k<10;k++)set(id+String(k),fxrack::defaultNormalized(type,k));
        set(id+"Type",float(type));set(id+"Bypass",0);
    }
    std::unique_ptr<Component> editor();
};
#include "FxView.h"
