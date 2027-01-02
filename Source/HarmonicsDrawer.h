#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "PluginProcessor.h"
#include "LoudnessView.h"

// ---------------------------------------------------------------------------
// The Harmonics drawer: a tab at the bottom edge of the panel; clicked, the window grows downwards and
// shows beneath the panel, live, the spectrum of the clean signal (grey: an exact clean twin
// of the signal path) and of what Eburklang's saturation adds to it (amber: the engine's output minus
// that twin). Both are the mid signal, (left + right) / 2: of opposite sides only the added even
// harmonics are left. Both are taken after the input trim and the Cashmere / Zener, before Blend, the
// output trim and Match, so only what changes the drive moves the picture.
// While open it asks the processor for the analysis (EburklangTXAudioProcessor::analysisOpen); closed,
// nothing is computed anywhere.
//
// Level: 0 dB = a full-scale sine. Each point is the power in a 1/12-octave band around it (divided
// by the Hann window's noise bandwidth, so a sine reads its own level); where the band is narrower
// than an FFT bin, the bin power is interpolated instead.
class SpectrumView : public juce::Component, private juce::Timer
{
public:
    explicit SpectrumView (EburklangTXAudioProcessor&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void setRunning (bool);
    // Fills the curves from whatever is in the processor's ring now (no smoothing); for snapshots.
    void updateNow();

    static constexpr int kPoints = 320;
    static constexpr float kMinDb = -100.0f, kMaxDb = 6.0f;

private:
    void timerCallback() override;
    void analyse (bool smooth);
    void prepareFft (double sampleRate);
    juce::Rectangle<float> plotArea() const;
    float xFor (double hz) const;
    float yFor (float db) const;

    EburklangTXAudioProcessor& proc;
    double rate = 0.0;
    int order = 0, size = 0;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> win, bufOut, bufAdd, fftData, powOut, powAdd, cumOut, cumAdd;
    std::array<float, kPoints> dbOut {}, dbAdd {};
    juce::Image grid;   // background, legends and grid, drawn once per size
};

class HarmonicsDrawer : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit HarmonicsDrawer (EburklangTXAudioProcessor&);

    // The tab lies on the panel's bottom edge. Open, the drawer adds kOpenHeight beneath the panel.
    static constexpr int kTabW = 66, kTabH = 18, kOpenHeight = 214, kLoudnessWidth = 320;

    void setOpen (bool);
    bool isOpen() const noexcept { return open; }
    int extraHeight() const noexcept { return open ? kOpenHeight : 0; }
    std::function<void()> onToggle;   // the editor changes the window's height
    // Call from the editor's resized(): the panel's size.
    void place (int panelWidth, int panelHeight);

    void paint (juce::Graphics&) override;
    bool hitTest (int x, int y) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint (tabArea()); }
    void mouseExit (const juce::MouseEvent&) override { repaint (tabArea()); }
    void mouseMove (const juce::MouseEvent&) override { repaint (tabArea()); }

    SpectrumView& getView() noexcept { return view; }
    LoudnessView& getLoudness() noexcept { return loudness; }

private:
    juce::Rectangle<int> tabArea() const { return { (getWidth() - kTabW) / 2, 0, kTabW, kTabH }; }
    juce::Rectangle<int> panelArea() const { return getLocalBounds().withTrimmedTop (kTabH); }

    EburklangTXAudioProcessor& proc;
    SpectrumView view;
    LoudnessView loudness;
    bool open = false;
};
