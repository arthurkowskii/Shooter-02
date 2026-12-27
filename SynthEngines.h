#pragma once

#include "Envelopes.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <cmath>
#include <vector>

namespace shooter
{
inline const juce::StringArray synthWaveNames { "Sine", "Triangle", "Saw", "Square" };

inline juce::String layerId (int layerIndex)
{
    return "L" + juce::String (layerIndex) + "_";
}

inline void addSynthParameters (juce::AudioProcessorValueTreeState::ParameterLayout& p,
                                const juce::String& namePrefix, int layerIndex)
{
    using namespace juce;
    const auto prefix = layerId (layerIndex);
    addCurve (p, prefix + "SynPitch_", namePrefix + "Synth pitch", true);
    addCurve (p, prefix + "SynAmp_", namePrefix + "Synth amp", false);
    if (layerIndex < 2) addCurve (p, prefix + "SynFM_", namePrefix + "Synth FM", false);
    auto addFloat = [&] (const String& key, const String& name, float lo, float hi,
                         float def, float step = 0.001f)
    {
        p.add (std::make_unique<AudioParameterFloat> (
            ParameterID (prefix + key, 1), namePrefix + name,
            NormalisableRange<float> (lo, hi, step), def));
    };

    if (layerIndex == 0)
    {
        p.add (std::make_unique<AudioParameterInt> (
            ParameterID (prefix + "SynVoices", 1), namePrefix + "FM voices", 1, 4, 1));
        addFloat ("SynDetune", "FM detune cents", 0.0f, 100.0f, 0.0f, 0.1f);
        addFloat ("SynSpread", "FM stereo spread", 0.0f, 1.0f, 0.0f);
        addFloat ("SynFMDecay", "FM decay", 0.0f, 1.0f, 0.0f);
        for (int k = 0; k < 4; ++k)
        {
            addFloat ("OscPitch" + String (k), "Osc " + String (k+1) + " pitch st", -36, 36, 0, .01f);
            addFloat ("OscLevel" + String (k), "Osc " + String (k+1) + " gain", 0, 1, 1);
        }
    }
    if (layerIndex < 2)
    {
        p.add (std::make_unique<AudioParameterChoice> (
            ParameterID (prefix + "SynWave", 1), namePrefix + "FM wave", synthWaveNames, 0));
        p.add (std::make_unique<AudioParameterChoice> (
            ParameterID (prefix + "SynModWave", 1), namePrefix + "FM mod wave", synthWaveNames, 0));
        addFloat ("SynAM", "FM amp AM", 0.0f, 1.0f, 0.0f);
        addFloat ("SynAMRatio", "FM amp AM ratio", 0.1f, 12.0f, 1.0f, 0.01f);
    }
    else if (layerIndex == 2)
    {
        p.add (std::make_unique<AudioParameterChoice> (
            ParameterID (prefix + "SynWave", 1), namePrefix + "Sub wave", synthWaveNames, 0));
        addFloat ("SynDrive", "Sub drive", 0.0f, 1.0f, 0.0f);
        addFloat ("SynSub", "Sub octave mix", 0.0f, 1.0f, 0.0f);
    }
}

// wave: 0 Sine, 1 Triangle, 2 Saw, 3 Square
inline double waveValue (int wave, double phase) noexcept
{
    switch (wave)
    {
        case 1:
            return (2.0 / juce::MathConstants<double>::pi) * std::asin (std::sin (phase));
        case 2:
        {
            const double twoPi = juce::MathConstants<double>::twoPi;
            double p = std::fmod (phase, twoPi);
            if (p < 0.0)
                p += twoPi;
            return p / juce::MathConstants<double>::pi - 1.0;
        }
        case 3:
            return std::sin (phase) >= 0.0 ? 1.0 : -1.0;
        default:
            return std::sin (phase);
    }
}

struct SynthVoice
{
    int kind = 0; // 0 Onset FM, 1 Body FM, 2 Thump sub
    int voices = 1;
    std::array<double, 4> phase {};
    std::array<float, 4> detune { 1.0f, 1.0f, 1.0f, 1.0f };
    std::array<float, 4> panL { 1.0f, 1.0f, 1.0f, 1.0f };
    std::array<float, 4> panR { 1.0f, 1.0f, 1.0f, 1.0f };
    float fmDecay = 0.0f;
    int wave = 0;
    int modWave = 0;
    float am = 0.0f;
    float amRatio = 1.0f;
    float drive = 0.0f;
    float subMix = 0.0f;
    EnvSnapshot pitchCurve, ampCurve, fmCurve;

    void setupOnset (int count, float detuneCents, float spread, float decay)
    {
        kind = 0;
        voices = juce::jlimit (1, 4, count);
        fmDecay = decay;
        phase.fill (0.0);
        for (int k = 0; k < 4; ++k)
        {
            if (k >= voices)
            {
                detune[size_t (k)] = 1.0f;
                panL[size_t (k)] = 0.0f;
                panR[size_t (k)] = 0.0f;
                continue;
            }
            const float pos = voices > 1 ? (2.0f * float (k) / float (voices - 1) - 1.0f) : 0.0f;
            detune[size_t (k)] = std::exp2 (pos * detuneCents / 1200.0f);
            const float pan = pos * spread;
            const float weight = 1.0f / float (voices);
            panL[size_t (k)] = weight * juce::jmin (1.0f, 1.0f - pan);
            panR[size_t (k)] = weight * juce::jmin (1.0f, 1.0f + pan);
        }
    }

    void setupBody (int carrierWave, int modulatorWave, float amDepth, float amRatioValue)
    {
        kind = 1;
        voices = 1;
        wave = carrierWave;
        modWave = modulatorWave;
        am = amDepth;
        amRatio = amRatioValue;
        phase.fill (0.0);
    }

    void setupThump (int waveSelection, float driveAmount, float subAmount)
    {
        kind = 2;
        voices = 1;
        wave = waveSelection;
        drive = driveAmount;
        subMix = subAmount;
        phase.fill (0.0);
    }

    void render (float& left, float& right, int age, int end, float gain, float fm,
                 float ratio, double delta) noexcept
    {
        const float u = float (age) / float (end);
        delta *= pitchCurve.eval (u);
        fm *= fmCurve.eval (u);
        const float env = std::exp (-7.0f * age / end) * ampCurve.eval (u);

        if (kind == 0)
        {
            const float fmNow = fmDecay > 0.0f
                ? fm * std::exp (-fmDecay * 8.0f * age / end)
                : fm;
            float sumL = 0.0f, sumR = 0.0f;
            for (int k = 0; k < voices; ++k)
            {
                const double p = phase[size_t (k)];
                const double carrier = waveValue (wave, p + double (fmNow) * waveValue (modWave, p * ratio));
                const float mod = am > 0 ? float (1 - am + am * waveValue (modWave, p * amRatio)) : 1.f;
                const float v = float (carrier) * gain * env * mod;
                sumL += v * panL[size_t (k)];
                sumR += v * panR[size_t (k)];
                phase[size_t (k)] += juce::jmin (3.1, delta * double (detune[size_t (k)]));
            }
            left += sumL;
            right += sumR;
            return;
        }

        const double p = phase[0];

        if (kind == 1)
        {
            const double mod = waveValue (modWave, p * ratio);
            const double carrier = waveValue (wave, p + double (fm) * mod);
            float v = float (carrier);
            if (am > 0.0f)
            {
                const double amWave = waveValue (modWave, p * amRatio);
                v *= float (1.0 - double (am) + double (am) * amWave);
            }
            const float x = v * gain * env;
            left += x;
            right += x;
            phase[0] += juce::jmin (3.1, delta);
            return;
        }

        const double q = p + double (fm) * std::sin (p * ratio);
        double c = waveValue (wave, q);
        if (subMix > 0.0f)
            c = c * double (1.0f - 0.35f * subMix) + double (subMix) * std::sin (q * 0.5);
        float v = float (c);
        if (drive > 0.0f)
            v = std::tanh (v * (1.0f + 8.0f * drive)) / (1.0f + 4.0f * drive);
        const float x = v * gain * env;
        left += x;
        right += x;
        phase[0] += juce::jmin (3.1, delta);
    }
};

class SynthEditor : public juce::Component
{
public:
    SynthEditor (juce::AudioProcessorValueTreeState& stateToUse, int layerIndex,
                 juce::Colour accentColour)
        : state (stateToUse), layer (layerIndex), accent (accentColour)
    {
        struct Item
        {
            juce::String key;
            juce::String label;
            bool combo = false;
        };

        const auto prefix = layerId (layer);
        std::vector<Item> items;
        auto addDial = [&] (const char* key, const char* label)
        {
            items.push_back ({ prefix + key, label, false });
        };
        auto addCombo = [&] (const char* key, const char* label)
        {
            items.push_back ({ prefix + key, label, true });
        };

        addDial ("Synth", "GAIN");
        addDial ("Hz", "BASE Hz");
        addDial ("Sweep", "SWEEP st");
        addDial ("Length", "DECAY ms");
        addDial ("FM", "FM DEPTH");
        addDial ("Ratio", "FM RATIO");

        if (layer == 0)
        {
            addDial ("SynVoices", "VOICES 1-4");
            addDial ("SynDetune", "DETUNE ct");
            addDial ("SynSpread", "SPREAD");
            addDial ("SynFMDecay", "FM DECAY");
            for (int k = 0; k < 4; ++k)
            {
                auto n = juce::String (k);
                auto title = "OSC " + juce::String (k + 1);
                items.push_back ({prefix + "OscPitch" + n, title + " st"});
                items.push_back ({prefix + "OscLevel" + n, title + " LEVEL"});
            }
        }
        if (layer < 2)
        {
            addCombo ("SynWave", "CARRIER WAVE");
            addCombo ("SynModWave", "MOD WAVE");
            addDial ("SynAM", "AMP AM");
            addDial ("SynAMRatio", "AM RATIO");
        }
        else
        {
            addCombo ("SynWave", "SUB WAVE");
            addDial ("SynDrive", "DRIVE");
            addDial ("SynSub", "SUB OCTAVE");
        }

        constexpr int columns = 5, cellW = 148, cellH = 80, margin = 12, headerH = 40;
        const int rows = (int (items.size()) + columns - 1) / columns;
        auto top = headerH + rows * cellH;
        setSize (margin * 2 + columns * cellW, top + 214);
        for (int i = 0; i < (layer == 2 ? 2 : 3); ++i)
        {
            auto key = prefix + (i == 0 ? "SynPitch_" : i == 1 ? "SynAmp_" : "SynFM_");
            auto* curve = new EnvelopeEditor (state, 0, i == 0, accent, key,
                i == 0 ? "PITCH" : i == 1 ? "AMP" : "FM DEPTH");
            widgets.add (curve);
            addAndMakeVisible (curve);
            if (i == 0) curve->setBounds (12, top, 364, 202);
            else curve->setBounds (386, top + (i-1)*104, 366, layer == 2 ? 202 : 98);
        }

        int index = 0;
        for (const auto& item : items)
        {
            const int c = index % columns;
            const int r = index / columns;
            ++index;
            const juce::Rectangle<int> cell (margin + c * cellW, headerH + r * cellH, cellW, cellH);

            auto* label = new juce::Label ({}, item.label);
            widgets.add (label);
            addAndMakeVisible (label);
            label->setBounds (cell.getX() + 4, cell.getY(), cell.getWidth() - 8, 17);
            label->setFont (juce::FontOptions (11.0f));
            label->setJustificationType (juce::Justification::centred);
            label->setColour (juce::Label::textColourId, uiDim);

            if (item.combo)
            {
                auto* combo = new juce::ComboBox();
                widgets.add (combo);
                addAndMakeVisible (combo);
                combo->setBounds (cell.getX() + 8, cell.getY() + 38, cell.getWidth() - 16, 27);
                combo->addItemList (synthWaveNames, 1);
                if (auto* p = state.getParameter (item.key))
                    combo->setTooltip (p->getName (80));
                comboAttachments.add (new juce::AudioProcessorValueTreeState::ComboBoxAttachment (
                    state, item.key, *combo));
            }
            else
            {
                auto* slider = new juce::Slider (juce::Slider::RotaryHorizontalVerticalDrag,
                                                 juce::Slider::NoTextBox);
                widgets.add (slider);
                addAndMakeVisible (slider);
                slider->setBounds (cell.getX() + (cell.getWidth() - 58) / 2,
                                   cell.getY() + 21, 58, 58);
                slider->setPopupDisplayEnabled (true, true, this);
                slider->setColour (juce::Slider::rotarySliderFillColourId, accent);
                slider->setColour (juce::Slider::thumbColourId, uiInk);
                if (auto* p = state.getParameter (item.key))
                    slider->setTooltip (p->getName (80));
                sliderAttachments.add (new juce::AudioProcessorValueTreeState::SliderAttachment (
                    state, item.key, *slider));
            }
        }
    }

    void paint (juce::Graphics& g) override
    {
        using namespace juce;
        g.fillAll (uiBg);
        g.setColour (accent);
        g.setFont (FontOptions (14.0f, Font::bold));
        g.drawText (layer == 0 ? "ONSET  /  FM 4 VOICES"
                              : layer == 1 ? "BODY  /  FM PITCH + AM + WAVES"
                                           : "THUMP  /  SUB SYNTH",
                    12, 5, getWidth() - 24, 19, Justification::centredLeft);
        g.setColour (uiDim);
        g.setFont (FontOptions (11.0f));
        g.drawText (layer == 0 ? "Up to four detuned FM voices, stereo spread and decaying FM index"
                              : layer == 1 ? "Carrier and modulator waves, pitch FM, amplitude AM"
                                           : "Sub oscillator, alternate wave shapes, drive and sub octave",
                    12, 22, getWidth() - 24, 15, Justification::centredLeft);
    }

private:
    juce::AudioProcessorValueTreeState& state;
    int layer = 0;
    juce::Colour accent;
    juce::OwnedArray<juce::Component> widgets;
    juce::OwnedArray<juce::AudioProcessorValueTreeState::SliderAttachment> sliderAttachments;
    juce::OwnedArray<juce::AudioProcessorValueTreeState::ComboBoxAttachment> comboAttachments;
};
}
