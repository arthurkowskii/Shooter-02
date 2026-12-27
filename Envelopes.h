#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include <algorithm>
#include <array>
#include <utility>

namespace shooter
{
inline constexpr int envPoints = 8;
inline constexpr float envMinGap = 0.002f;

inline const juce::Colour uiBg   { 0xff292d36 };
inline const juce::Colour uiCard { 0xff343945 };
inline const juce::Colour uiDark { 0xff191c23 };
inline const juce::Colour uiDim  { 0xffb4bbca };
inline const juce::Colour uiInk  { 0xfff0f3f8 };
inline const juce::Colour uiEdge { 0xff181b22 };

inline juce::String bankId (int bankIndex)
{
    return "B" + juce::String (bankIndex) + "_";
}

inline float envDefaultTime (int point)
{
    return float (point) / float (envPoints - 1);
}

inline juce::NormalisableRange<float> speedEnvRange()
{
    juce::NormalisableRange<float> range (0.25f, 4.0f, 0.001f);
    range.setSkewForCentre (1.0f);
    return range;
}

inline float speedValueToNorm (float value)
{
    static const auto range = speedEnvRange();
    return range.convertTo0to1 (juce::jlimit (0.25f, 4.0f, value));
}

inline void addCurve (juce::AudioProcessorValueTreeState::ParameterLayout& p, const juce::String& prefix,
                      const juce::String& namePrefix, bool speed)
{
    using namespace juce;
    const auto unit = NormalisableRange<float> (0.0f, 1.0f, 0.001f);
    for (int k = 0; k < envPoints; ++k)
    {
        const auto label = namePrefix + " env P" + String (k + 1);
        p.add (std::make_unique<AudioParameterFloat> (ParameterID (prefix + "V" + String (k), 1),
            label + " value", speed ? speedEnvRange() : unit, 1.0f));
        if (k > 0 && k < envPoints - 1)
            p.add (std::make_unique<AudioParameterFloat> (ParameterID (prefix + "T" + String (k), 1),
                label + " time", unit, envDefaultTime (k)));
    }
}

inline void addEnvelopeParameters (juce::AudioProcessorValueTreeState::ParameterLayout& p,
                                   int bankIndex, const juce::String& namePrefix)
{
    addCurve (p, bankId (bankIndex) + "EnvL_", namePrefix + "Level", false);
    addCurve (p, bankId (bankIndex) + "EnvS_", namePrefix + "Speed", true);
}

// Runtime snapshot used by the audio thread. Times are normalised 0..1.
struct EnvSnapshot
{
    std::array<float, envPoints> t {};
    std::array<float, envPoints> v {1,1,1,1,1,1,1,1};
    bool flat = true;

    float eval (float u) const noexcept
    {
        if (flat)
            return v[0];
        if (u <= t[0])
            return v[0];
        if (u >= t[envPoints - 1])
            return v[envPoints - 1];
        for (int i = 0; i + 1 < envPoints; ++i)
            if (u <= t[i + 1])
            {
                const float span = t[i + 1] - t[i];
                if (span <= 1.0e-6f)
                    return v[i + 1];
                return v[i] + (v[i + 1] - v[i]) * ((u - t[i]) / span);
            }
        return v[envPoints - 1];
    }
};

inline EnvSnapshot makeEnvelope (const float* values, const float* times)
{
    EnvSnapshot e;
    e.t[0] = 0.0f;
    e.v[0] = values[0];
    e.t[envPoints - 1] = 1.0f;
    e.v[envPoints - 1] = values[envPoints - 1];

    std::array<std::pair<float, float>, envPoints - 2> inner;
    for (int k = 1; k < envPoints - 1; ++k)
        inner[k - 1] = { juce::jlimit (0.0f, 1.0f, times[k]), values[k] };
    for (size_t i = 1; i < inner.size(); ++i)
        for (auto k = i; k > 0 && inner[k].first < inner[k - 1].first; --k)
            std::swap (inner[k], inner[k - 1]);
    for (int k = 1; k < envPoints - 1; ++k)
    {
        e.t[k] = inner[k - 1].first;
        e.v[k] = inner[k - 1].second;
    }

    e.flat = true;
    for (int k = 1; k < envPoints; ++k)
        if (e.v[k] != e.v[0])
        {
            e.flat = false;
            break;
        }
    return e;
}

class EnvelopeEditor : public juce::Component, private juce::Timer
{
public:
    EnvelopeEditor (juce::AudioProcessorValueTreeState& stateToUse, int bankIndex,
                    bool speedEnv, juce::Colour accentColour, juce::String key = {}, juce::String name = {})
        : state (stateToUse), bank (bankIndex), speed (speedEnv), accent (accentColour)
    {
        heading = name.isNotEmpty() ? name : (speed ? "SPEED ENVELOPE" : "LEVEL ENVELOPE");
        if (key.isEmpty()) key = bankId (bank) + (speed ? "EnvS_" : "EnvL_");
        for (int k = 0; k < envPoints; ++k)
        {
            valueParams[k] = state.getParameter (key + "V" + juce::String (k));
            if (k > 0 && k < envPoints - 1)
                timeParams[k] = state.getParameter (key + "T" + juce::String (k));
        }

        addAndMakeVisible (reset);
        reset.setButtonText ("RESET");
        reset.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff444955));
        reset.onClick = [this] { resetAll(); };
        if (name.isEmpty())
        {
            addAndMakeVisible (shapes);
            shapes.onClick = [this] { showShapes(); };
        }
        startTimerHz (20);
    }

    void resized() override
    {
        reset.setBounds (getWidth() - 68, 5, 58, 19);
        shapes.setBounds (205, 5, 168, 19);
    }

    void paint (juce::Graphics& g) override
    {
        using namespace juce;
        const auto bounds = getLocalBounds().toFloat();
        g.setColour (uiCard);
        g.fillRoundedRectangle (bounds, 4.0f);
        g.setColour (uiEdge);
        g.drawRoundedRectangle (bounds.reduced (0.5f), 4.0f, 1.0f);

        g.setColour (accent);
        g.setFont (FontOptions (13.0f, Font::bold));
        g.drawText (heading,
                    10, 5, 190, 19, Justification::centredLeft);

        const auto pr = plot();
        g.setColour (uiDark);
        g.fillRoundedRectangle (pr, 3.0f);

        // Horizontal and vertical grid.
        for (int i = 1; i < 4; ++i)
        {
            const float fy = float (i) / 4.0f;
            g.setColour (uiCard.withAlpha (0.9f));
            g.drawHorizontalLine (roundToInt (pr.getY() + pr.getHeight() * fy),
                                  pr.getX() + 1.0f, pr.getRight() - 1.0f);
        }
        for (int i = 1; i < 4; ++i)
        {
            const float fx = float (i) / 4.0f;
            g.setColour (uiCard.withAlpha (0.55f));
            g.drawVerticalLine (roundToInt (pr.getX() + pr.getWidth() * fx),
                                pr.getY() + 1.0f, pr.getBottom() - 1.0f);
        }
        if (speed)
        {
            const float oneY = pr.getBottom() - pr.getHeight() * speedValueToNorm (1.0f);
            g.setColour (uiDim.withAlpha (0.5f));
            g.drawHorizontalLine (roundToInt (oneY), pr.getX() + 1.0f, pr.getRight() - 1.0f);
        }

        // Axis labels.
        g.setFont (FontOptions (10.5f));
        if (speed)
        {
            g.setColour (uiDim);
            g.drawText ("x4", 4, roundToInt (pr.getY()) - 6, plotLeft - 9, 14, Justification::centredRight);
            g.drawText ("x1", 4, roundToInt (pr.getCentreY()) - 7, plotLeft - 9, 14, Justification::centredRight);
            g.drawText ("x0.25", 4, roundToInt (pr.getBottom()) - 8, plotLeft - 9, 14, Justification::centredRight);
        }
        else
        {
            g.setColour (uiDim);
            g.drawText ("1", 4, roundToInt (pr.getY()) - 6, plotLeft - 9, 14, Justification::centredRight);
            g.drawText ("0.5", 4, roundToInt (pr.getCentreY()) - 7, plotLeft - 9, 14, Justification::centredRight);
            g.drawText ("0", 4, roundToInt (pr.getBottom()) - 8, plotLeft - 9, 14, Justification::centredRight);
        }
        g.setColour (uiDim.withAlpha (0.8f));
        g.drawText ("0%", roundToInt (pr.getX()) - 4, getHeight() - 17, 40, 14, Justification::centredLeft);
        g.drawText ("50%", roundToInt (pr.getCentreX()) - 20, getHeight() - 17, 40, 14, Justification::centred);
        g.drawText ("100%", roundToInt (pr.getRight()) - 36, getHeight() - 17, 40, 14, Justification::centredRight);

        // Curve.
        float vals[envPoints], times[envPoints];
        for (int k = 0; k < envPoints; ++k)
        {
            vals[k] = getV (k);
            times[k] = getT (k);
        }
        const auto env = makeEnvelope (vals, times);
        const int wPix = jmax (1, roundToInt (pr.getWidth()));
        Path line, fill;
        for (int x = 0; x <= wPix; ++x)
        {
            const float u = float (x) / float (wPix);
            const float n = displayNorm (env.eval (u));
            const float px = pr.getX() + pr.getWidth() * u;
            const float py = pr.getBottom() - pr.getHeight() * n;
            if (x == 0)
            {
                line.startNewSubPath (px, py);
                fill.startNewSubPath (px, pr.getBottom());
                fill.lineTo (px, py);
            }
            else
            {
                line.lineTo (px, py);
                fill.lineTo (px, py);
            }
        }
        fill.lineTo (pr.getRight(), pr.getBottom());
        fill.closeSubPath();
        g.setColour (accent.withAlpha (0.14f));
        g.fillPath (fill);
        g.setColour (accent);
        g.strokePath (line, PathStrokeType (1.8f));

        // Points.
        for (int k = 0; k < envPoints; ++k)
        {
            const auto pos = pointPos (k);
            const bool isSelected = k == selected;
            const float radius = isSelected ? 5.5f : 4.0f;
            g.setColour (uiDark);
            g.fillEllipse (pos.x - radius, pos.y - radius, radius * 2.0f, radius * 2.0f);
            g.setColour (isSelected ? uiInk : accent);
            g.drawEllipse (pos.x - radius, pos.y - radius, radius * 2.0f, radius * 2.0f, isSelected ? 2.0f : 1.5f);
        }

        // Selected point readout.
        if (selected >= 0 && selected < envPoints)
        {
            String info = "P" + String (selected + 1) + "  " + String (getT (selected) * 100.0f, 1) + "%  ";
            if (speed)
                info += String (getV (selected), 2) + "x";
            else
                info += String (getV (selected), 2);
            g.setColour (uiDim);
            g.setFont (FontOptions (12.0f, Font::bold));
            int x = shapes.isVisible() ? 380 : 140;
            g.drawText (info, x, 5, getWidth() - x - 76, 19, Justification::centredRight);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const int hit = hitPoint (e.position);
        if (hit >= 0)
        {
            selected = hit;
            if (e.getNumberOfClicks() > 1)
            {
                resetPoint (hit);
                repaint();
                return;
            }
            dragging = hit;
            if (dragging > 0 && dragging < envPoints - 1)
                timeParams[dragging]->beginChangeGesture();
            valueParams[dragging]->beginChangeGesture();
        }
        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragging < 0)
            return;
        const auto pr = plot();
        const float nx = juce::jlimit (0.0f, 1.0f, (e.position.x - pr.getX()) / juce::jmax (1.0f, pr.getWidth()));
        const float ny = juce::jlimit (0.0f, 1.0f, (pr.getBottom() - e.position.y) / juce::jmax (1.0f, pr.getHeight()));
        if (dragging > 0 && dragging < envPoints - 1)
        {
            const float left = getT (dragging - 1) + envMinGap;
            const float right = getT (dragging + 1) - envMinGap;
            if (right >= left)
            {
                const float t = juce::jlimit (left, right, nx);
                if (auto* p = timeParams[dragging])
                    p->setValueNotifyingHost (p->convertTo0to1 (t));
            }
        }
        if (auto* p = valueParams[dragging])
            p->setValueNotifyingHost (p->convertTo0to1 (valueFromNorm (ny)));
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragging >= 0)
        {
            if (dragging > 0 && dragging < envPoints - 1 && timeParams[dragging])
                timeParams[dragging]->endChangeGesture();
            if (valueParams[dragging])
                valueParams[dragging]->endChangeGesture();
            dragging = -1;
        }
        repaint();
    }

private:
    void showShapes()
    {
        using namespace juce;
        PopupMenu m;
        m.addItem (1, speed ? "Pitch punch" : "Impact");
        m.addItem (2, speed ? "Rise" : "Swell");
        m.addItem (3, speed ? "Dive" : "Short snap");
        m.addSeparator();
        m.addItem (4, "Copy curve");
        auto clip = SystemClipboard::getTextFromClipboard();
        auto tag = speed ? String ("ShooterSpeed") : String ("ShooterLevel");
        m.addItem (5, "Paste curve", clip.startsWith (tag + ":"));
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&shapes),
            [safe = SafePointer<EnvelopeEditor> (this), clip, tag] (int id)
        {
            if (!safe || !id) return;
            if (id == 4)
            {
                String data = tag;
                for (int k = 0; k < envPoints; ++k)
                    data += ":" + String (safe->getT (k), 4) + ":" + String (safe->getV (k), 4);
                SystemClipboard::copyTextToClipboard (data);
                return;
            }
            auto fields = StringArray::fromTokens (clip, ":", "");
            if (id == 5 && fields.size() != 1 + envPoints * 2) return;
            constexpr float times[] {0, .01f, .05f, .12f, .25f, .45f, .72f, 1};
            constexpr float values[][8] {
                {0, 1, .84f, .57f, .38f, .24f, .09f, 0},
                {0, .1f, .38f, .72f, 1, .78f, .45f, 0},
                {0, 1, .47f, .2f, .09f, .03f, 0, 0},
                {2, 1.65f, 1.25f, 1, .91f, .86f, .8f, .75f},
                {.5f, .55f, .59f, .65f, .8f, 1, 1.45f, 2},
                {1.5f, 1.48f, 1.4f, 1.2f, 1, .8f, .55f, .25f}
            };
            auto change = [] (RangedAudioParameter* p, float v)
            {
                if (!p || !std::isfinite (v)) return;
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->convertTo0to1 (v));
                p->endChangeGesture();
            };
            for (int k = 0; k < envPoints; ++k)
            {
                change (safe->timeParams[k], id == 5 ? fields[k*2+1].getFloatValue() : times[k]);
                change (safe->valueParams[k], id == 5 ? fields[k*2+2].getFloatValue() : values[id-1+(safe->speed?3:0)][k]);
            }
        });
    }

    static constexpr int plotLeft = 50;
    static constexpr int plotRight = 12;
    static constexpr int plotTop = 30;
    static constexpr int plotBottom = 20;

    void timerCallback() override
    {
        if (isShowing())
            repaint();
    }

    juce::Rectangle<float> plot() const
    {
        const auto r = getLocalBounds().toFloat();
        return { r.getX() + float (plotLeft), r.getY() + float (plotTop),
                 juce::jmax (1.0f, r.getWidth() - float (plotLeft + plotRight)),
                 juce::jmax (1.0f, r.getHeight() - float (plotTop + plotBottom)) };
    }

    juce::Point<float> pointPos (int k) const
    {
        const auto pr = plot();
        return { pr.getX() + pr.getWidth() * getT (k),
                 pr.getBottom() - pr.getHeight() * displayNorm (getV (k)) };
    }

    int hitPoint (juce::Point<float> p) const
    {
        int best = -1;
        float bestDist = 14.0f * 14.0f;
        for (int k = 0; k < envPoints; ++k)
        {
            const float d = pointPos (k).getDistanceSquaredFrom (p);
            if (d < bestDist)
            {
                bestDist = d;
                best = k;
            }
        }
        return best;
    }

    float getV (int k) const
    {
        if (auto* p = valueParams[k])
            return p->convertFrom0to1 (p->getValue());
        return 1.0f;
    }

    float getT (int k) const
    {
        if (k <= 0)
            return 0.0f;
        if (k >= envPoints - 1)
            return 1.0f;
        if (auto* p = timeParams[k])
            return p->convertFrom0to1 (p->getValue());
        return envDefaultTime (k);
    }

    float displayNorm (float v) const
    {
        if (speed)
            return speedValueToNorm (v);
        return juce::jlimit (0.0f, 1.0f, v);
    }

    float valueFromNorm (float n) const
    {
        if (auto* p = valueParams[0])
            return p->convertFrom0to1 (juce::jlimit (0.0f, 1.0f, n));
        return n;
    }

    void resetPoint (int k)
    {
        if (k > 0 && k < envPoints - 1)
            if (auto* p = timeParams[k])
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->convertTo0to1 (envDefaultTime (k)));
                p->endChangeGesture();
            }
        if (auto* p = valueParams[k])
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 (1.0f));
            p->endChangeGesture();
        }
    }

    void resetAll()
    {
        for (int k = 0; k < envPoints; ++k)
            resetPoint (k);
        repaint();
    }

    juce::AudioProcessorValueTreeState& state;
    int bank = 0;
    bool speed = false;
    juce::Colour accent;
    juce::String heading;
    std::array<juce::RangedAudioParameter*, envPoints> valueParams {};
    std::array<juce::RangedAudioParameter*, envPoints> timeParams {};
    juce::TextButton reset;
    juce::TextButton shapes {"SHAPES  /  COPY  /  PASTE"};
    int selected = 0;
    int dragging = -1;
};

class BankEnvelopeEditor : public juce::Component
{
public:
    BankEnvelopeEditor (juce::AudioProcessorValueTreeState& stateToUse, int bankIndex,
                        const juce::String& headingText, juce::Colour accentColour)
        : state (stateToUse), bank (bankIndex), heading (headingText), accent (accentColour),
          level (stateToUse, bankIndex, false, accentColour),
          speed (stateToUse, bankIndex, true, accentColour)
    {
        addAndMakeVisible (level);
        addAndMakeVisible (speed);

        static const char* keys[] { "PitchVar", "GainVar", "Start", "End", "Attack",
                                    "Release", "Bend", "BendMs", "RandStart", "EnvMs" };
        static const char* labels[] { "VAR st", "VAR dB", "IN %", "OUT %", "FADE IN",
                                      "FADE OUT", "BEND st", "TIME ms", "RAND START", "ENV ms" };
        for (int i = 0; i < 10; ++i)
            addDial (i, labels[i], bankId (bank) + keys[i]);
        for (int i = 0; i < 2; ++i)
        {
            auto* fixed = new juce::ToggleButton (i ? "Fixed speed" : "Fixed level");
            widgets.add (fixed);
            addAndMakeVisible (fixed);
            fixed->setBounds (652 + 148 * i, 3, 144, 26);
            toggles.add (new juce::AudioProcessorValueTreeState::ButtonAttachment (
                state, bankId (bank) + (i ? "FixedSpeed" : "FixedLevel"), *fixed));
        }

        setSize (960, 522);
    }

    void paint (juce::Graphics& g) override
    {
        using namespace juce;
        g.fillAll (uiBg);
        g.setColour (accent);
        g.setFont (FontOptions (14.0f, Font::bold));
        g.drawText (heading, 14, 6, getWidth() - 28, 21, Justification::centredLeft);
        g.setColour (uiDim);
        g.setFont (FontOptions (11.5f, Font::bold));
        g.drawText ("BANK VARIATION & RANDOM START", 14, 398, 300, 16, Justification::centredLeft);
        g.drawText ("ENV ms: 0 follows the selected region", 550, 398, 390, 16, Justification::centredRight);
    }

    void resized() override
    {
        level.setBounds (12, 32, getWidth() - 24, 174);
        speed.setBounds (12, 214, getWidth() - 24, 174);
    }

private:
    void addDial (int index, const juce::String& title, const juce::String& id)
    {
        using namespace juce;
        const int x = 14 + index * 93;
        const int w = 90;
        auto* label = new Label ({}, title);
        widgets.add (label);
        addAndMakeVisible (label);
        label->setBounds (x, 418, w, 17);
        label->setFont (FontOptions (11.0f));
        label->setJustificationType (Justification::centred);
        label->setColour (Label::textColourId, uiDim);

        auto* slider = new Slider (Slider::RotaryHorizontalVerticalDrag, Slider::NoTextBox);
        widgets.add (slider);
        addAndMakeVisible (slider);
        slider->setBounds (x + (w - 62) / 2, 434, 62, 62);
        slider->setPopupDisplayEnabled (true, true, this);
        if (auto* p = state.getParameter (id))
            slider->setTooltip (p->getName (80));
        slider->setColour (Slider::rotarySliderFillColourId, accent);
        slider->setColour (Slider::thumbColourId, uiInk);
        attachments.add (new juce::AudioProcessorValueTreeState::SliderAttachment (state, id, *slider));
    }

    juce::AudioProcessorValueTreeState& state;
    int bank = 0;
    juce::String heading;
    juce::Colour accent;
    EnvelopeEditor level;
    EnvelopeEditor speed;
    juce::OwnedArray<juce::Component> widgets;
    juce::OwnedArray<juce::AudioProcessorValueTreeState::SliderAttachment> attachments;
    juce::OwnedArray<juce::AudioProcessorValueTreeState::ButtonAttachment> toggles;
};
}
