// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2027 Holtackers
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

// The table beside the spectrum in the drawer: integrated loudness, true peak and the distance between them (PLR) of
// what the host sends in and of what it gets back, and the change. Nothing is corrected or levelled here. Measured all
// the time, for as long as the sound goes on; RESET starts both sides again.
class LoudnessView : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    enum Column { integrated, truePeak, peakToLoudness };
    static juce::String nothing() { return juce::String::fromUTF8 ("\xe2\x80\x93"); }

    explicit LoudnessView (EburklangTXAudioProcessor& p) : proc (p)
    {
        setOpaque (true);
        setTooltip ("Measured since RESET over the same stretch of sound: the input as the host sends it (before the input trim) and the finished output. Integrated loudness in LUFS (gated, ITU-R BS.1770), true peak in dBTP, PLR = true peak minus loudness. Match works with its own, quicker measurement");
        reset.setTooltip ("Starts measuring input and output again");
        reset.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff24262a));
        reset.setColour (juce::TextButton::textColourOffId, kBright);
        reset.onClick = [this] { proc.resetLoudness(); updateNow(); };
        addAndMakeVisible (reset);
        for (auto& row : texts) for (auto& t : row) t = nothing();
    }

    void setRunning (bool on) { if (on) { updateNow(); startTimerHz (5); } else stopTimer(); }
    juce::String text (int row, int column) const { return texts[row][column]; }   // rows: input, output, change
    juce::Button& getReset() noexcept { return reset; }

    void updateNow()
    {
        const auto r = proc.loudness();
        juce::String next[3][3];
        for (int c = 0; c < 3; ++c)
        {
            auto value = [c] (const eburklangtx::LoudnessMeter::Reading& m) { return c == integrated ? m.integrated : c == truePeak ? m.truePeak : m.peakToLoudness(); };
            const float in = value (r.in), out = value (r.out);
            next[0][c] = std::isfinite (in) ? juce::String (in, 2) : nothing();
            next[1][c] = std::isfinite (out) ? juce::String (out, 2) : nothing();
            next[2][c] = nothing();
            if (std::isfinite (in) && std::isfinite (out))   // of the numbers shown, so that they add up
            {
                const int d = juce::roundToInt (next[1][c].getDoubleValue() * 100) - juce::roundToInt (next[0][c].getDoubleValue() * 100);
                next[2][c] = (d > 0 ? "+" : "") + juce::String (d / 100.0, 2);
            }
        }
        bool changed = false;
        for (int i = 0; i < 9; ++i) if (next[i / 3][i % 3] != texts[i / 3][i % 3]) { texts[i / 3][i % 3] = next[i / 3][i % 3]; changed = true; }
        if (changed) repaint();
    }

    void resized() override { reset.setBounds (getWidth() - 46 - 58, 5, 58, 19); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff131416));
        g.setColour (kBright.withAlpha (0.16f));
        g.fillRect (0.0f, 12.0f, 1.0f, (float) getHeight() - 24.0f);
        auto font = [] (float size, bool bold) { juce::Font f (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain)); f.setExtraKerningFactor (bold ? 0.12f : 0.04f); return f; };
        const float left = 20.0f, first = 84.0f, width = ((float) getWidth() - 46.0f - first) / 3.0f;
        g.setColour (kBright);
        g.setFont (font (11.0f, true));
        g.drawText ("LOUDNESS", juce::Rectangle<float> (left, 6.0f, 120.0f, 16.0f), juce::Justification::centredLeft, false);
        static const char* const heads[3][2] { { "INTEGRATED", "LUFS" }, { "TRUE PEAK", "dBTP" }, { "PLR", "dB" } };
        static const char* const rows[3] { "INPUT", "OUTPUT", "CHANGE" };
        for (int c = 0; c < 3; ++c)
            for (int line = 0; line < 2; ++line)
            {
                g.setColour (kDim.withAlpha (line == 0 ? 1.0f : 0.8f));
                g.setFont (font (8.5f, false));
                g.drawText (heads[c][line], juce::Rectangle<float> (first + width * (float) c - 8.0f, 42.0f + 12.0f * (float) line, width + 8.0f, 12.0f), juce::Justification::centredRight, false);
            }
        for (int r = 0; r < 3; ++r)
        {
            const float y = 74.0f + 38.0f * (float) r;
            if (r == 2) { g.setColour (kBright.withAlpha (0.16f)); g.fillRect (left, y - 1.0f, (float) getWidth() - 46.0f - left, 1.0f); }
            g.setColour (kDim);
            g.setFont (font (9.5f, false));
            g.drawText (rows[r], juce::Rectangle<float> (left, y, 64.0f, 36.0f), juce::Justification::centredLeft, false);
            g.setColour (r == 2 ? juce::Colour (0xffffa21f) : kBright);
            g.setFont (font (16.0f, false));
            for (int c = 0; c < 3; ++c)
                g.drawText (texts[r][c], juce::Rectangle<float> (first + width * (float) c, y, width, 36.0f), juce::Justification::centredRight, false);
        }
    }

private:
    void timerCallback() override { updateNow(); }
    static inline const juce::Colour kBright { 0xfff3f2ee }, kDim { 0xffb4b3ae };
    EburklangTXAudioProcessor& proc;
    juce::TextButton reset { "RESET" };
    juce::String texts[3][3];
};
