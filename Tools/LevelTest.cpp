// Levels stay in step with the delayed sound, through the real processor (ctest levels.timing):
// Match, Calibration and Auto Gain change nothing audible while they act, the Output Trim still acts at
// once, the reported latency is the real one, and invalid numbers in a saved state fall back to the defaults.
#include "../Source/PluginProcessor.h"
#include <cstdio>
#include <limits>

using Values = std::vector<std::pair<const char*, float>>;
struct Change { int at; const char* id; float value; };
static int fails = 0;

static void check (bool ok, const juce::String& what)
{
    std::printf ("  %-72s %s\n", what.toRawUTF8(), ok ? "ok" : "FAIL");
    fails += ! ok;
}

static void set (LustreAudioProcessor& p, const char* id, float v)
{
    auto* q = p.apvts.getParameter (id);
    q->setValueNotifyingHost (q->convertTo0to1 (v));
}

static std::vector<float> run (const std::vector<float>& in, const Values& values, int block, const std::vector<Change>& changes, int* latency = nullptr, double rate = 48000.0)
{
    LustreAudioProcessor p;
    for (auto& v : values) set (p, v.first, v.second);
    p.setPlayConfigDetails (2, 2, rate, block);
    p.prepareToPlay (rate, block);
    if (latency) *latency = p.getLatencySamples();
    std::vector<float> out (in.size());
    juce::AudioBuffer<float> b (2, block); juce::MidiBuffer midi;
    size_t next = 0;
    for (int i = 0; i < (int) in.size(); i += block)
    {
        while (next < changes.size() && changes[next].at <= i) { set (p, changes[next].id, changes[next].value); ++next; }
        const int n = juce::jmin (block, (int) in.size() - i);
        juce::AudioBuffer<float> part (b.getArrayOfWritePointers(), 2, n);
        for (int c = 0; c < 2; ++c) std::copy_n (in.data() + i, n, part.getWritePointer (c));
        p.processBlock (part, midi);
        std::copy_n (part.getReadPointer (0), n, out.data() + i);
    }
    return out;
}

static std::vector<float> sine (int n, float peak)   // 1 kHz at 48 kHz: one cycle is 48 samples
{
    std::vector<float> x ((size_t) n);
    for (int i = 0; i < n; ++i) x[(size_t) i] = peak * (float) std::sin (juce::MathConstants<double>::twoPi * i / 48.0);
    return x;
}

static double level (const std::vector<float>& x, int from, int n)
{
    double s = 0;
    for (int i = from; i < from + n; ++i) s += (double) x[(size_t) i] * x[(size_t) i];
    return 10.0 * std::log10 (s / n + 1.0e-30);
}

// Level per cycle after a change at 1 s, in dB re the level before it
struct Swing { double lowest = 1e9, highest = -1e9, settled = 0; };
static Swing swing (const Values& values, int block, const std::vector<Change>& changes)
{
    const auto y = run (sine (120000, 0.1f), values, block, changes);
    const double before = level (y, 48000 - 4800, 4800);
    Swing s;
    for (int i = 48000; i + 48 <= 72000; i += 48)
    {
        const double l = level (y, i, 48) - before;
        s.lowest = std::min (s.lowest, l); s.highest = std::max (s.highest, l);
    }
    s.settled = level (y, 110400, 4800) - before;
    return s;
}

static juce::String describe (const juce::String& name, const Swing& s)
{
    return name + ": " + juce::String (s.lowest, 2) + " to " + juce::String (s.highest, 2) + ", then " + juce::String (s.settled, 2) + " dB";
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    constexpr int at = 48000;
    auto steady = [] (const Swing& s) { return s.lowest > -0.1 && s.highest < 0.1; };

    std::printf ("Match: first loud note after a quiet part\n");
    for (float quiet : { 0.0f, 0.01f, 0.05f })
    {
        auto x = sine (8 * 48000, 0.25f);
        for (int i = 0; i < 5 * 48000; ++i) x[(size_t) i] *= quiet / 0.25f;
        int latency = 0;
        const auto y = run (x, { { ParamIDs::loudMatch, 1.0f } }, 256, {}, &latency);
        const double settled = level (y, 8 * 48000 - 4800, 4800);
        double worst = 0;
        for (int ms : { 5, 20, 100, 500 })
        {
            const double d = level (y, 5 * 48000 + latency + ms * 48, 48) - settled;
            if (std::abs (d) > std::abs (worst)) worst = d;
        }
        check (std::abs (worst) < 0.3, "from " + juce::String (quiet, 2) + ": off by " + juce::String (worst, 2) + " dB at most");
    }

    std::printf ("Changes during playback\n");
    for (int block : { 64, 1024 })
    {
        const juce::String b = " (" + juce::String (block) + ")";
        for (float cal : { -26.0f, -14.0f })
        {
            const auto s = swing ({}, block, { { at, ParamIDs::calibration, cal } });
            check (steady (s), describe ("Calibration " + juce::String (cal, 0) + b, s));
        }
        for (float mix : { 100.0f, 50.0f })
            for (float input : { 6.0f, -6.0f })
            {
                const auto s = swing ({ { ParamIDs::mix, mix } }, block, { { at, ParamIDs::input, input } });
                check (steady (s), describe ("Auto Gain, Input " + juce::String (input, 0) + ", Blend " + juce::String (mix, 0) + b, s));
            }
        {   // two moves, the second before the first one has come out of the delay
            const auto s = swing ({}, block, { { at, ParamIDs::input, 6.0f }, { at + 2048, ParamIDs::input, 2.0f } });
            check (steady (s), describe ("Auto Gain, Input 6 then 2" + b, s));
        }
        {   // the Output Trim stops at -24, so 4 of the 12 dB get through
            const auto s = swing ({ { ParamIDs::output, -16.0f } }, block, { { at, ParamIDs::input, 12.0f } });
            check (s.lowest > -0.1 && s.highest < 4.1 && std::abs (s.settled - 4.0) < 0.1, describe ("Auto Gain at the Output's stop" + b, s));
        }
        {
            const auto s = swing ({ { ParamIDs::autoGain, 0.0f } }, block, { { at, ParamIDs::input, 6.0f } });
            check (s.lowest > -0.1 && s.highest < 6.1 && std::abs (s.settled - 6.0) < 0.1, describe ("Auto Gain off, Input 6" + b, s));
        }
        for (float autoGain : { 0.0f, 1.0f })
        {   // no waiting for the delay: 50 ms after the change the new level is there
            const auto y = run (sine (72000, 0.1f), { { ParamIDs::autoGain, autoGain } }, block, { { at, ParamIDs::output, -6.0f } });
            const double d = level (y, at + 1024 + 2400, 48) - level (y, at - 4800, 4800);
            check (std::abs (d + 6.0) < 0.1, "Output -6 acts at once, Auto Gain " + juce::String (autoGain, 0) + b + ": " + juce::String (d, 2) + " dB");
        }
    }

    std::printf ("Latency\n");
    for (auto& r : { std::pair<double, int> { 44100.0, 3355 }, { 48000.0, 3653 }, { 96000.0, 7236 }, { 192000.0, 14398 } })
    {
        std::vector<float> x (40000, 0.0f);
        x[0] = 0.01f;
        int latency = 0;
        const auto y = run (x, { { ParamIDs::redOn, 0.0f } }, 512, {}, &latency, r.first);
        const auto peak = (int) (std::max_element (y.begin(), y.end(), [] (float a, float b) { return std::abs (a) < std::abs (b); }) - y.begin());
        check (latency == r.second && std::abs (peak - latency) <= 4, juce::String (r.first, 0) + " Hz: reported " + juce::String (latency) + ", an impulse peaks at " + juce::String (peak));
    }

    std::printf ("Invalid numbers in a saved state\n");
    {
        LustreAudioProcessor source;
        juce::MemoryBlock good;
        source.getStateInformation (good);
        std::vector<juce::String> names;
        for (auto* q : source.getParameters()) names.push_back (dynamic_cast<juce::AudioProcessorParameterWithID*> (q)->paramID);
        for (auto* n : { "linkedInput", "pendingOutput", "uiScale" }) names.push_back (n);
        for (auto& name : names)
            for (const char* bad : { "nan", "inf" })
            {
                auto xml = juce::AudioProcessor::getXmlFromBinary (good.getData(), (int) good.getSize());
                auto* param = xml->getChildByAttribute ("id", name);
                if (param) param->setAttribute ("value", bad); else xml->setAttribute (name, bad);
                juce::MemoryBlock damaged;
                juce::AudioProcessor::copyXmlToBinary (*xml, damaged);
                LustreAudioProcessor p;
                const bool accepted = p.restoreState (damaged.getData(), (int) damaged.getSize());
                bool ok = accepted && std::isfinite (p.uiScale.load());
                for (auto* q : p.getParameters())
                {
                    auto* f = dynamic_cast<juce::RangedAudioParameter*> (q);
                    ok &= std::abs (f->getValue() - f->getDefaultValue()) < 1.0e-4f;
                }
                p.setPlayConfigDetails (2, 2, 48000.0, 512);
                p.prepareToPlay (48000.0, 512);
                juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer midi;
                const auto x = sine (512 * 30, 0.1f);
                for (int k = 0; k < 30; ++k)
                {
                    for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, x.data() + k * 512, 512);
                    p.processBlock (b, midi);
                }
                const float peak = b.getMagnitude (0, 0, 512);
                ok &= std::isfinite (peak) && std::abs (peak - 0.1f) < 0.01f;
                if (! ok) check (false, name + " = " + bad + ": peak " + juce::String (peak, 3) + ", expected 0.100 and default settings");
            }
        check (true, juce::String ((int) names.size()) + " values tried");
    }
    std::printf (fails ? "FAIL (%d)\n" : "PASS\n", fails);
    return fails ? 1 : 0;
}
