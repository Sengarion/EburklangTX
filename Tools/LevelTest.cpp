// Levels stay in step with the delayed sound, through the real processor (ctest levels.timing):
// Match, Calibration and Auto Gain change nothing audible while they act, the Output Trim still acts at
// once, the reported latency is the real one, and invalid numbers in a saved state fall back to the defaults.
#include <thread>
#include "../Source/PluginProcessor.h"
#include <complex>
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

static void set (EburklangTXAudioProcessor& p, const char* id, float v)
{
    auto* q = p.apvts.getParameter (id);
    q->setValueNotifyingHost (q->convertTo0to1 (v));
}

static std::vector<float> run (const std::vector<float>& in, const Values& values, int block, const std::vector<Change>& changes, int* latency = nullptr, double rate = 48000.0)
{
    EburklangTXAudioProcessor p;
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

// Runs a processor block by block on a quiet tone (32 samples per cycle, 1.5 kHz at 48 kHz), with real parameter moves
// between the blocks. The colours are off and the tone is quiet, so every level follows from the trims.
struct Live
{
    const int block;
    EburklangTXAudioProcessor p;
    juce::AudioBuffer<float> b;
    juce::MidiBuffer midi;
    float tone;
    int64_t t = 0;
    double highest = -1e9, lowest = 1e9;   // level per cycle since the last clear(), in dB re the tone
    bool finite = true;

    explicit Live (float mix, bool colours = false, double rate = 48000.0, int size = 256) : block (size), b (2, size), tone (0.01f)
    {
        set (p, ParamIDs::mix, mix);
        if (! colours) set (p, ParamIDs::redOn, 0.0f);
        p.setPlayConfigDetails (2, 2, rate, block);
        p.prepareToPlay (rate, block);
        play (32);
    }
    void clear() { highest = -1e9; lowest = 1e9; }
    void input (float v)    { set (p, ParamIDs::input, v); p.followInputTrim(); }
    void output (float v)   { set (p, ParamIDs::output, v); }
    void autoGain (bool on) { set (p, ParamIDs::autoGain, on ? 1.0f : 0.0f); }
    float value (const char* id) const { return p.apvts.getRawParameterValue (id)->load(); }
    float total() const { return value (ParamIDs::input) + value (ParamIDs::output); }

    float play (int blocks)   // the peak of the last block
    {
        for (int k = 0; k < blocks; ++k)
        {
            for (int i = 0; i < block; ++i, ++t)
                for (int c = 0; c < 2; ++c) b.setSample (c, i, tone * (float) std::sin (juce::MathConstants<double>::twoPi * (double) (t % 32) / 32.0));
            p.processBlock (b, midi);
            for (int i = 0; i < block; i += 32)
            {
                double s = 0;
                for (int j = i; j < i + 32; ++j) { const double v = b.getSample (0, j); s += v * v; }
                const double l = 10.0 * std::log10 (s / 16.0 / (tone * tone) + 1.0e-30);
                finite &= std::isfinite (s);
                highest = std::max (highest, l); lowest = std::min (lowest, l);
            }
        }
        return b.getMagnitude (0, 0, block);
    }
};

static double re (float a, float b) { return 20.0 * std::log10 (a / b + 1.0e-15); }

// Moves that end where they began must leave the level where it was, however often they are repeated
static void repeatedMoves()
{
    std::printf ("Repeated trim moves (peak after each round)\n");
    struct Run { float mix; double rate; int block; };
    for (auto& r : { Run { 0, 48000, 256 }, Run { 100, 48000, 256 }, Run { 100, 44100, 256 }, Run { 100, 96000, 512 }, Run { 100, 192000, 1024 } })
    {
        Live x (r.mix, true, r.rate, r.block);
        const float before = x.play (1);
        juce::String peaks;
        bool ok = true;
        for (int round = 0; round < 7; ++round)
        {
            x.input (24.0f);  x.play (32);
            x.output (12.0f); x.play (32);
            x.input (0.0f);   x.play (32);
            x.output (0.0f);
            const float now = x.play (32);
            peaks << " " << juce::String (now, 6);
            ok &= x.finite && std::abs (x.total()) < 1.0e-4f && std::abs (re (now, before)) < 0.1;
        }
        std::printf ("  before %.6f, then%s\n", before, peaks.toRawUTF8());
        check (ok, "Input 24, Output 12, Input 0, Output 0, seven times, Blend " + juce::String (r.mix, 0) + ", " + juce::String (r.rate, 0) + " Hz");
    }
}

// Every level heard since clear() lies between lo and hi, and the last one is the sum of the two trims
static void checkRange (Live& x, double lo, double hi, const juce::String& what)
{
    const double settled = re (x.play (1), x.tone);
    check (x.finite && x.lowest > lo - 0.1 && x.highest < hi + 0.1 && std::abs (settled - x.total()) < 0.1,
           what + ": " + juce::String (x.lowest, 2) + " to " + juce::String (x.highest, 2) + ", then " + juce::String (settled, 2) + " (trims " + juce::String (x.total(), 1) + ")");
}

static void trimMoves()
{
    std::printf ("Trim moves (level heard in dB, Blend 0)\n");
    auto rounds = [] (const juce::String& name, int n, double lo, double hi, auto&& moves)
    {
        Live x (0.0f);
        x.clear();
        for (int i = 0; i < n; ++i) moves (x);
        x.play (32);
        checkRange (x, lo, hi, name + ", " + juce::String (n) + " times");
    };
    rounds ("Reversed: Input -12, Output -24, Input 0, Output 0", 12, -36, 0, [] (Live& x)
        { x.input (-12); x.play (32); x.output (-24); x.play (32); x.input (0); x.play (32); x.output (0); x.play (32); });
    rounds ("The same moves 11 ms apart", 12, -36, 0, [] (Live& x)
        { x.input (-12); x.play (2); x.output (-24); x.play (2); x.input (0); x.play (2); x.output (0); x.play (2); });
    rounds ("Input 24, Output 12, Input 0, Output 0, 11 ms apart", 12, 0, 36, [] (Live& x)
        { x.input (24); x.play (2); x.output (12); x.play (2); x.input (0); x.play (2); x.output (0); x.play (2); });
    rounds ("Small steps at the upper stop: Input 3, Output 12, Input 0", 45, 0, 15, [] (Live& x)
        { x.input (3); x.play (8); x.output (12); x.play (8); x.input (0); x.play (8); });
    rounds ("Small steps at the lower stop: Input -3, Output -24, Input 0", 45, -27, 0, [] (Live& x)
        { x.input (-3); x.play (8); x.output (-24); x.play (8); x.input (0); x.play (8); });
    rounds ("Input 24 with Auto Gain, back to 0 without it", 12, -24, 0, [] (Live& x)
        { x.autoGain (true); x.input (24); x.play (32); x.autoGain (false); x.input (0); x.play (32); x.output (0); x.play (32); });

    {
        Live x (0.0f); x.clear();
        x.input (12); x.autoGain (false); x.play (32);
        checkRange (x, 0, 0, "Input 12, Auto Gain off before the next block");
    }
    {
        Live x (0.0f); x.clear();
        x.input (12); x.play (3); x.autoGain (false); x.play (3); x.autoGain (true); x.play (32);
        checkRange (x, 0, 0, "Input 12, Auto Gain off and on while it is still in the delay");
    }
    {
        Live x (0.0f); x.autoGain (false); x.clear();
        x.input (-6); x.play (3); x.autoGain (true); x.play (3); x.input (6); x.play (32);
        checkRange (x, -6, 0, "Input -6 without Auto Gain, then on, Input 6");
    }
    {   // a host playing back both lanes: the pair arrives in the same block
        Live x (0.0f); x.clear();
        for (int k = 0; k < 480; ++k)
        {
            const float v = 12.0f - 12.0f * (float) std::cos (juce::MathConstants<double>::twoPi * k / 160.0);
            set (x.p, ParamIDs::input, v); set (x.p, ParamIDs::output, -v); x.play (1);
        }
        set (x.p, ParamIDs::input, 0.0f); set (x.p, ParamIDs::output, 0.0f); x.play (32);
        checkRange (x, -0.1, 0.1, "Both trims automated against each other, 0 to 24 dB");
    }
    {
        Live x (0.0f);
        x.input (24); x.play (2); x.output (12); x.play (1);
        x.p.reset(); x.play (32); x.clear(); x.play (32);
        checkRange (x, 36, 36, "Reset with moves still in the delay");
    }
    {
        EburklangTXAudioProcessor source;
        juce::MemoryBlock state;
        set (source, ParamIDs::input, 9.0f); source.followInputTrim(); set (source, ParamIDs::mix, 0.0f); set (source, ParamIDs::redOn, 0.0f);
        source.getStateInformation (state);
        Live x (0.0f);
        for (int i = 0; i < 6; ++i) { x.input (24); x.play (4); x.output (12); x.play (4); x.input (0); x.play (4); x.output (0); x.play (4); }
        x.play (32); x.clear();
        check (x.p.restoreState (state.getData(), (int) state.getSize()), "state accepted during playback");
        x.play (32);
        checkRange (x, 0, 0, "State recalled during playback: Input 9, Output -9");
    }

    // Any order of moves with Auto Gain on: what you hear never leaves the range of the settings that were
    // current while it was on its way (the latency plus the 30 ms ramp)
    juce::Random random (3);
    int bad = 0, moves = 0;
    double worst = 0;
    for (int run = 0; run < 12; ++run)
    {
        Live x (0.0f);
        std::vector<float> totals ((size_t) 24, x.total());
        for (int k = 0; k < 160; ++k)
        {
            const float v = 0.1f * (float) random.nextInt (361);
            if (random.nextInt (3)) x.input (v - 12.0f); else x.output (v - 24.0f);
            ++moves;
            for (int n = 1 + random.nextInt (random.nextBool() ? 6 : 40); --n >= 0;)
            {
                totals.erase (totals.begin()); totals.push_back (x.total());
                x.clear(); x.play (1);
                const auto range = std::minmax_element (totals.begin(), totals.end());
                const double off = std::max (x.highest - *range.second, *range.first - x.lowest);
                worst = std::max (worst, off);
                bad += ! x.finite || off > 0.1;
            }
        }
        x.play (32);
        const double off = std::abs (re (x.play (1), x.tone) - x.total());
        worst = std::max (worst, off);
        bad += off > 0.1;
    }
    check (bad == 0, juce::String (moves) + " random moves: outside the range by " + juce::String (worst, 2) + " dB at most, " + juce::String (bad) + " times");
}

// Both trims changed before the same block, in either order, as a host does when both lanes are automated:
// what the host asked for Output counts. Moves with time in between are gestures: there Output follows Input.
static void trimOrder()
{
    std::printf ("Both trims in one block, either order (dB)\n");
    for (float mix : { 0.0f, 100.0f })
        for (bool linked : { true, false })
            for (float in : { 6.0f, -6.0f })
            {
                double settled[2] {}, low[2] {}, high[2] {};
                bool ok = true;
                for (int outputFirst = 0; outputFirst < 2; ++outputFirst)
                {
                    Live x (mix), y (0.0f);
                    x.autoGain (linked); x.play (40);
                    const float before = x.play (1);
                    x.clear();
                    if (outputFirst) { x.output (-in); set (x.p, ParamIDs::input, in); }
                    else             { set (x.p, ParamIDs::input, in); x.output (-in); }
                    x.play (40);
                    settled[outputFirst] = re (x.play (1), before);
                    low[outputFirst] = x.lowest; high[outputFirst] = x.highest;
                    x.p.followInputTrim();
                    juce::MemoryBlock state;
                    x.p.getStateInformation (state);
                    ok &= x.finite && std::abs (settled[outputFirst]) < 0.1 && std::abs (x.total()) < 1.0e-4f
                       && std::abs (x.value (ParamIDs::output) + in) < 1.0e-4f
                       && y.p.restoreState (state.getData(), (int) state.getSize()) && std::abs (y.total()) < 1.0e-4f;
                }
                ok &= std::abs (low[0] - low[1]) < 0.01 && std::abs (high[0] - high[1]) < 0.01;
                check (ok, "Input " + juce::String (in, 0) + ", Output " + juce::String (-in, 0) + ", Auto Gain " + (linked ? "on" : "off") + ", Blend " + juce::String (mix, 0)
                           + ": Input first " + juce::String (settled[0], 2) + ", Output first " + juce::String (settled[1], 2));
            }

    auto gesture = [] (const juce::String& name, float total, auto&& moves)
    {
        Live x (0.0f);
        moves (x);
        x.play (40);
        x.p.followInputTrim();
        const double settled = re (x.play (1), x.tone);
        check (x.finite && std::abs (settled - total) < 0.1 && std::abs (x.total() - total) < 1.0e-4f,
               name + ": " + juce::String (settled, 2) + ", expected " + juce::String (total, 0));
    };
    gesture ("Both, then both back to 0 (a rewind), Output first", 0, [] (Live& x)
    {
        x.output (-6); set (x.p, ParamIDs::input, 6); x.play (40); x.p.followInputTrim();
        x.output (0); set (x.p, ParamIDs::input, 0);
    });
    gesture ("Output -6, a block later Input 6", -6, [] (Live& x) { x.output (-6); x.play (1); set (x.p, ParamIDs::input, 6); });
    gesture ("Output -6, 150 ms later Input 6, no audio in between", -6, [] (Live& x) { x.output (-6); juce::Thread::sleep (150); set (x.p, ParamIDs::input, 6); });
    gesture ("Output -6 from another thread, then Input 6", -6, [] (Live& x) { std::thread ([&] { x.output (-6); }).join(); set (x.p, ParamIDs::input, 6); });
    gesture ("Output -6, then the plugin's own Input knob to 6 at once", -6, [] (Live& x)
    {
        auto* knob = x.p.apvts.getParameter (ParamIDs::input);
        x.output (-6);
        knob->beginChangeGesture(); set (x.p, ParamIDs::input, 6); knob->endChangeGesture();
    });
    gesture ("Output -6 and Input 6 twice in one block", 0, [] (Live& x) { for (float v : { 3.0f, 6.0f }) { x.output (-v); set (x.p, ParamIDs::input, v); } });
    gesture ("Both in one block, then Input alone", 0, [] (Live& x) { x.output (-6); set (x.p, ParamIDs::input, 6); x.play (1); set (x.p, ParamIDs::input, 10); });
    gesture ("Both at the stops: Output 12, Input 24", 36, [] (Live& x) { x.output (12); set (x.p, ParamIDs::input, 24); });
    gesture ("Both lanes moving, Output first", 0, [] (Live& x)
    {
        for (int k = 0; k <= 160; ++k)
        {
            const float v = k == 160 ? 0.0f : 0.1f * (float) std::lround (120.0 - 120.0 * std::cos (juce::MathConstants<double>::twoPi * k / 80.0));
            x.output (-v); set (x.p, ParamIDs::input, v); x.play (1);
        }
    });
}

// The documented loss of the very top between Blend 0 and 100 %: Blend 50 re Blend 0 at the same frequency,
// colours off, 48 kHz, 4x. Two aligned signals would give 6.02 dB.
static void blendTop()
{
    std::printf ("Blend 50 re Blend 0, 48 kHz, 4x\n");
    for (auto& r : { std::pair<double, double> { 1000.0, 6.03 }, { 15000.0, 4.16 }, { 18000.0, 1.53 } })
    {
        std::vector<float> x (28800);
        for (size_t i = 0; i < x.size(); ++i) x[i] = 0.003f * (float) std::sin (juce::MathConstants<double>::twoPi * r.first * (double) i / 48000.0);
        for (float law : { 0.0f, 1.0f })   // balanced as documented, linear 6.02 dB below it
        {
            double l[2] {};
            for (int k = 0; k < 2; ++k) l[k] = level (run (x, { { ParamIDs::redOn, 0.0f }, { ParamIDs::blendLaw, law }, { ParamIDs::mix, k ? 50.0f : 0.0f } }, 512, {}), 19200, 4800);
            const double documented = r.second - (law > 0.5f ? 6.02 : 0.0);
            check (std::abs (l[1] - l[0] - documented) < 0.1, juce::String (r.first, 0) + (law > 0.5f ? " Hz, linear: " : " Hz, balanced: ") + juce::String (l[1] - l[0], 2) + " dB, documented " + juce::String (documented, 2));
        }
    }
}

// VST3: the host moves Input on the audio thread. The next block reports the new Output, so the timer and the
// plugin's window have to stay out of it, even if they run just between the two: a second report, as a knob gesture, makes hosts hold back
// their own Output lane. Only when no block follows does the timer report.
static void reportOnce (bool openWindow)
{
    struct Gestures : juce::AudioProcessorParameter::Listener
    {
        std::atomic<int> n { 0 };
        void parameterValueChanged (int, float) override {}
        void parameterGestureChanged (int, bool starting) override { n += starting; }
    } gestures;
    juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_VST3);
    EburklangTXAudioProcessor p;
    juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Undefined);
    set (p, ParamIDs::autoGain, 1);
    p.setPlayConfigDetails (2, 2, 48000.0, 256);
    p.prepareToPlay (48000.0, 256);
    auto* out = p.apvts.getParameter (ParamIDs::output);
    out->addListener (&gestures);
    auto output = [&] { return out->convertFrom0to1 (out->getValue()); };
    // Timers run several times slower on a busy machine: wait for the result, then a little longer for a second report.
    auto settle = [&] (int reports, float value)
    {
        auto there = [&] { return gestures.n >= reports && std::abs (output() - value) < 0.01f; };
        for (int i = 0; i < 1000 && ! there(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
        return gestures.n == reports && there();
    };

    std::atomic<bool> done { false };
    int late = 0;
    std::thread audio ([&]
    {
        juce::AudioBuffer<float> b (2, 256); juce::MidiBuffer midi;
        for (int i = 0; i < 20; ++i)
        {
            const float in = i % 2 ? 3.0f : -3.0f;
            set (p, ParamIDs::input, in);
            juce::Thread::sleep (40);   // two timer ticks
            b.clear(); p.processBlock (b, midi);
            late += std::abs (output() + in) > 0.01f;
        }
        done = true;
    });
    while (! done)
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        if (openWindow) p.followInputTrim();   // the Input knob on screen moves too, and asks for it
    }
    audio.join();
    check (gestures.n == 0 && late == 0, juce::String ("VST3") + (openWindow ? ", window open" : "") + ": Output reported by the next block (late " + juce::String (late) + "), otherwise " + juce::String (gestures.n.load()) + " times");
    if (openWindow) { out->removeListener (&gestures); return; }

    std::thread ([&] { set (p, ParamIDs::input, 6); }).join();
    check (settle (1, -6), "VST3: no block follows, so the timer reports Output once");
    set (p, ParamIDs::input, -6);
    check (settle (2, 6), "VST3: Input moved on the message thread, the timer reports at once");

    // The window's report is still due when the host moves Input with Auto Gain off, and audio keeps running.
    { juce::AudioBuffer<float> b (2, 256); juce::MidiBuffer midi; b.clear(); p.processBlock (b, midi); }   // nothing left over from above
    set (p, ParamIDs::input, 0); settle (3, 0);
    set (p, ParamIDs::input, 6); set (p, ParamIDs::autoGain, 0);
    std::thread ([&] { set (p, ParamIDs::input, 3); }).join();   // before the timer can run
    done = false;
    std::thread host ([&]
    {
        juce::AudioBuffer<float> b (2, 256); juce::MidiBuffer midi;
        for (int i = 0; i < 2000 && (i < 40 || std::abs (output() + 6) > 0.01f); ++i) { b.clear(); p.processBlock (b, midi); juce::Thread::sleep (5); }
        done = true;
    });
    while (! done) juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
    host.join();
    check (std::abs (output() + 6) < 0.01f, "VST3: a report that is still due arrives while audio runs (" + juce::String (output(), 1) + " dB)");
    out->removeListener (&gestures);
}

// The CLAP wrapper cuts a block at automation events. The meters show the whole block, not its last piece.
// The Harmonics drawer's two curves are made from the mid signal, (left + right) / 2, of the clean sound and of
// what the saturation adds. So sound on one side reads 6 dB lower, and of opposite sides only the even harmonics are left.
static void scopeIsMid()
{
    constexpr int n = 48000, last = 4800;   // 0.1 s, full cycles of 1 kHz
    struct Curves { std::vector<float> clean, added; };
    auto curves = [&] (float left, float right)
    {
        EburklangTXAudioProcessor p;
        for (auto& v : Values { { ParamIDs::redOn, 1.0f }, { ParamIDs::blueOn, 1.0f }, { ParamIDs::red, 20.0f }, { ParamIDs::blue, 20.0f }, { ParamIDs::tolerance, 0.0f }, { ParamIDs::depth, 0.0f } }) set (p, v.first, v.second);
        p.analysisOpen = true;
        p.setPlayConfigDetails (2, 2, 48000.0, 512);
        p.prepareToPlay (48000.0, 512);
        const auto x = sine (n, 0.5f);
        juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer midi;
        for (int i = 0; i + 512 <= n; i += 512)
        {
            for (int k = 0; k < 512; ++k) { b.setSample (0, k, left * x[(size_t) (i + k)]); b.setSample (1, k, right * x[(size_t) (i + k)]); }
            p.processBlock (b, midi);
        }
        Curves c { std::vector<float> (last), std::vector<float> (last) };
        check (p.copyScope (c.clean.data(), c.added.data(), last) == last, "the curves' signals are there");
        return c;
    };
    auto harmonic = [] (const std::vector<float>& x, int k)   // dB of the k-th harmonic of 1 kHz
    {
        std::complex<double> s = 0;
        for (int i = 0; i < last; ++i) s += (double) x[(size_t) i] * std::polar (1.0, -juce::MathConstants<double>::twoPi * k * i / 48.0);
        return 20.0 * std::log10 (std::abs (s) * 2.0 / last + 1.0e-12);
    };
    const auto equal = curves (1, 1), opposite = curves (1, -1), left = curves (1, 0);
    const double whole = level (equal.clean, 0, last), added = level (equal.added, 0, last);
    const double one = level (left.clean, 0, last) - whole, oneAdded = level (left.added, 0, last) - added;
    check (std::abs (whole - 20.0 * std::log10 (0.5 / std::sqrt (2.0))) < 0.05, "equal sides: the clean curve is the signal, " + juce::String (whole, 2) + " dB RMS");
    check (std::abs (one + 6.02) < 0.05 && std::abs (oneAdded + 6.02) < 0.05, "left only: clean " + juce::String (one, 2) + " dB, added " + juce::String (oneAdded, 2) + " dB re equal sides");
    check (level (opposite.clean, 0, last) - whole < -100.0, "opposite sides: the clean curve is gone, " + juce::String (level (opposite.clean, 0, last) - whole, 1) + " dB");
    for (int k : { 2, 3 })
    {
        const double d = harmonic (opposite.added, k) - harmonic (equal.added, k);
        check (k == 2 ? std::abs (d) < 0.1 : d < -60.0, "opposite sides: harmonic " + juce::String (k) + " of the added curve " + juce::String (d, 1) + " dB re equal sides");
    }
}

// Settings that a host restores while it plays (an undo, a preset): Match must go on as if its button had been pressed.
static void matchRestored()
{
    constexpr int n = 4 * 48000 / 256 * 256, at = n / 2 / 256 * 256;
    const Values values { { ParamIDs::autoGain, 0.0f }, { ParamIDs::input, 9.0f }, { ParamIDs::redOn, 1.0f }, { ParamIDs::red, 15.0f } };
    const auto x = sine (n, 0.25f);
    for (float before : { 0.0f, 1.0f })
    {
        auto play = [&] (bool restore)
        {
            EburklangTXAudioProcessor p;
            for (auto& v : values) set (p, v.first, v.second);
            juce::MemoryBlock state;
            set (p, ParamIDs::loudMatch, 1.0f - before); p.getStateInformation (state);
            set (p, ParamIDs::loudMatch, before);
            p.setPlayConfigDetails (2, 2, 48000, 256); p.prepareToPlay (48000, 256);
            std::vector<float> out; juce::AudioBuffer<float> b (2, 256); juce::MidiBuffer midi;
            for (int i = 0; i < n; i += 256)
            {
                if (i == at && restore) p.setStateInformation (state.getData(), (int) state.getSize());
                else if (i == at) set (p, ParamIDs::loudMatch, 1.0f - before);
                for (int c = 0; c < 2; ++c) std::copy_n (x.data() + i, 256, b.getWritePointer (c));
                p.processBlock (b, midi);
                out.insert (out.end(), b.getReadPointer (0), b.getReadPointer (0) + 256);
            }
            return out;
        };
        const auto pressed = play (false), restored = play (true);
        check (pressed == restored && std::abs (level (restored, at - 4800, 4800) - level (restored, n - 4800, 4800)) > 3.0,
               juce::String ("settings restored while playing switch Match ") + (before > 0.5f ? "off" : "on") + " like its button");
    }
}

static void meterPieces()
{
    EburklangTXAudioProcessor p;
    set (p, ParamIDs::mix, 0);
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);
    juce::AudioBuffer<float> loud (2, 500), quiet (2, 12); juce::MidiBuffer midi;
    auto play = [&] (juce::AudioBuffer<float>& b, float level, bool earlier, bool later)
    {
        for (int c = 0; c < 2; ++c) juce::FloatVectorOperations::fill (b.getWritePointer (c), level, b.getNumSamples());
        p.setPieceOfHostBlock (earlier, later);
        p.processBlock (b, midi);
    };
    play (loud, 0.5f, false, true); play (quiet, 0.0f, true, false);
    const float whole = p.inPeak[0];
    play (quiet, 0.0f, false, false);
    check (std::abs (whole - 0.5f) < 0.01f && p.inPeak[0] == 0.0f, "Meters: a block cut in two shows its louder piece (" + juce::String (whole, 2) + "), the next block starts afresh");
}

// What a host loads or sets between preparing the plugin and the first audio counts from the first sample: nothing has
// sounded yet that a control could glide from. So the output is that of a plugin that had these settings when it was
// prepared, bit for bit. With `report`, prints how far apart they are instead.
static juce::String legacyStates;
static int olderProjects = 0;
enum class Start { state, controls, emptyBlocks, afterReset };
static void firstBlock (bool report)
{
    using namespace ParamIDs;
    struct Case { const char* name; Values values; bool opposite = false, bypassed = false; };
    const Values colours { { redOn, 1 }, { blueOn, 1 }, { red, 27 }, { blue, 24 }, { harmonics, 20 }, { zener, 1 } };
    auto with = [] (Values a, const Values& b) { a.insert (a.end(), b.begin(), b.end()); return a; };
    const std::vector<Case> cases {
        { "Match on, Output +12", { { autoGain, 0 }, { output, 12 }, { loudMatch, 1 } } },
        { "Match on, Output -18", { { autoGain, 0 }, { output, -18 }, { loudMatch, 1 } } },
        { "Match off, Output +6", { { autoGain, 0 }, { output, 6 }, { loudMatch, 0 } } },
        { "Match on, colours", with (colours, { { autoGain, 0 }, { input, 9 }, { loudMatch, 1 } }) },
        { "Match on, Blend dry", { { autoGain, 0 }, { output, 6 }, { mix, 0 }, { loudMatch, 1 } } },
        { "Input +24, Output -24, linked", { { autoGain, 1 }, { input, 24 }, { output, -24 } } },
        { "Input -12, Output +12, unlinked", { { autoGain, 0 }, { input, -12 }, { output, 12 } } },
        { "Input +6 alone, linked", { { autoGain, 1 }, { input, 6 }, { output, 0 } } },
        { "Mono, left and right opposite", { { mono, 1 } }, true },
        { "Blend 0 %", { { mix, 0 }, { input, 6 } } },
        { "Blend 50 %", { { mix, 50 }, { red, 30 } } },
        { "Calibration -14", { { calibration, -14 }, { red, 20 } } },
        { "Red 30", { { redOn, 1 }, { red, 30 }, { blueOn, 0 } } },
        { "Blue 30", { { redOn, 0 }, { blueOn, 1 }, { blue, 30 } } },
        { "Colours off, Crystal Drive, Drive 30", { { redOn, 0 }, { blueOn, 0 }, { zener, 1 }, { harmonics, 30 } } },
        { "Depth, Red 15", { { redOn, 1 }, { red, 15 }, { depth, 1 } } },
        { "Bias Memory, Blue 30", { { blueOn, 1 }, { blue, 30 }, { biasMemory, 1 } } },
        { "Tolerance, Red and Blue", with (colours, { { tolerance, 1 } }) },
        { "Oversampling 2x", with (colours, { { oversample, 0 } }) },
        { "Oversampling 8x", with (colours, { { oversample, 2 } }) },
        { "Bypass", with (colours, { { input, 6 } }), false, true },
        { "Everything", with (colours, { { autoGain, 0 }, { input, 8 }, { output, 5 }, { mix, 70 }, { calibration, -18 }, { depth, 1 }, { biasMemory, 1 }, { tolerance, 1 }, { loudMatch, 1 }, { oversample, 2 } }) },
    };
    // What the plugin is prepared with instead: its defaults, or nearly everything different.
    const Values busy { { autoGain, 0 }, { input, -6 }, { output, -9 }, { mix, 35 }, { mono, 1 }, { calibration, -24 }, { redOn, 1 }, { blueOn, 1 },
                        { red, 8 }, { blue, 6 }, { harmonics, 12 }, { zener, 1 }, { depth, 1 }, { biasMemory, 1 }, { tolerance, 1 }, { loudMatch, 1 }, { oversample, 0 } };
    int rate = 48000, block = 256;
    int n = (report ? 3 : 1) * rate / block * block;
    auto sample = [&rate] (int c, int i, bool opposite)   // at its loudest from the first sample on: a knock, bass, mids and highs
    {
        const double w = juce::MathConstants<double>::twoPi * i / rate;
        const double x = (c == 0 || opposite ? 0.35 : 0.22) * std::cos (55 * w) + 0.15 * std::cos ((c == 0 || opposite ? 700 : 1900) * w)
                       + 0.06 * std::cos (6100 * w) + (i < 24 ? 0.3 : 0.0);
        return (float) (opposite && c == 1 ? -x : x);
    };
    auto defaults = [] (EburklangTXAudioProcessor& p) { Values v; for (auto* q : p.getParameters()) if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (q)) v.push_back ({ nullptr, r->convertFrom0to1 (r->getDefaultValue()) }); return v; };
    auto setAll = [&] (EburklangTXAudioProcessor& p, const Values& values)   // the defaults, then these. Auto Gain last, as it links the trims.
    {
        set (p, autoGain, 0);
        const auto standard = defaults (p);
        size_t k = 0;
        for (auto* q : p.getParameters()) if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (q)) { const float v = standard[k++].second; if (r->paramID != autoGain) r->setValueNotifyingHost (r->convertTo0to1 (v)); }
        float linked = 1;
        for (auto& v : values) if (juce::String (v.first) == autoGain) linked = v.second; else set (p, v.first, v.second);
        set (p, autoGain, linked);
    };
    using Sound = std::array<std::vector<float>, 2>;
    auto play = [&] (EburklangTXAudioProcessor& p, const Case& c, int length)
    {
        Sound out; juce::AudioBuffer<float> b (2, block); juce::MidiBuffer midi;
        for (int i = 0; i < length; i += block)
        {
            for (int ch = 0; ch < 2; ++ch) for (int k = 0; k < block; ++k) b.setSample (ch, k, sample (ch, i + k, c.opposite));
            if (c.bypassed) p.processBlockBypassed (b, midi); else p.processBlock (b, midi);
            for (int ch = 0; ch < 2; ++ch) out[(size_t) ch].insert (out[(size_t) ch].end(), b.getReadPointer (ch), b.getReadPointer (ch) + block);
        }
        return out;
    };
    auto prepare = [&] (EburklangTXAudioProcessor& p) { p.setPlayConfigDetails (2, 2, rate, block); p.prepareToPlay (rate, block); };
    const std::pair<Start, const char*> ways[] { { Start::state, "state loaded" }, { Start::controls, "controls set" }, { Start::emptyBlocks, "empty blocks around it" }, { Start::afterReset, "after a reset" } };
    std::printf ("Settings that arrive between preparing and the first audio\n");
    if (report) std::printf ("  Largest difference in dBFS in the first 20, 50, 200, 500 ms and 3 s after the latency, and RMS re the sound (3 s)\n");
    for (auto& c : cases)
    {
        juce::MemoryBlock state; Sound reference; int latency = 0;
        {
            EburklangTXAudioProcessor p; setAll (p, c.values); p.getStateInformation (state);
            EburklangTXAudioProcessor q; q.setStateInformation (state.getData(), (int) state.getSize());
            prepare (q); latency = q.getLatencySamples(); reference = play (q, c, n);
        }
        juce::String wrong;
        for (const auto& [way, name] : ways)
            for (bool fromBusy : { false, true })
            {
                EburklangTXAudioProcessor p; juce::AudioBuffer<float> nothing (2, 0); juce::MidiBuffer midi;
                setAll (p, fromBusy ? busy : Values {}); prepare (p);
                if (way == Start::afterReset) { play (p, { "", {} }, rate / 2 / block * block); p.reset(); }
                if (way == Start::emptyBlocks) p.processBlock (nothing, midi);
                if (way == Start::controls) setAll (p, c.values); else p.setStateInformation (state.getData(), (int) state.getSize());
                if (way == Start::emptyBlocks) p.processBlock (nothing, midi);
                const auto late = play (p, c, n);
                double peak[5] {}, error = 0, sound = 0;
                const int ends[] { 20, 50, 200, 500, 3000 };
                for (size_t ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < n; ++i)
                    {
                        const double d = std::abs ((double) late[ch][(size_t) i] - reference[ch][(size_t) i]);
                        for (int k = 0; k < 5; ++k) if (i < latency + ends[k] * 48) peak[k] = juce::jmax (peak[k], d);
                        error += d * d; sound += (double) reference[ch][(size_t) i] * reference[ch][(size_t) i];
                    }
                if (error > 0) wrong << (wrong.isEmpty() ? "" : "; ") << name << (fromBusy ? " (from other settings)" : " (from the defaults)");
                if (! report) continue;
                auto db = [] (double x) { return 20.0 * std::log10 (x + 1.0e-10); };
                std::printf ("  %-38s %-24s %-9s", c.name, name, fromBusy ? "other" : "defaults");
                if (error == 0) { std::printf (" identical\n"); continue; }
                for (double x : peak) std::printf (" %6.1f", db (x));
                std::printf ("  RMS %6.1f\n", 10.0 * std::log10 (error / sound));
            }
        if (! report) check (wrong.isEmpty(), juce::String (c.name) + (wrong.isEmpty() ? "" : ": differs, " + wrong));
    }
    if (report) return;

    // Other sample rates and block sizes, a saved Output that Auto Gain still had to move, and older projects
    auto same = [&] (const juce::MemoryBlock& state, const juce::String& what)
    {
        EburklangTXAudioProcessor early, late;
        early.setStateInformation (state.getData(), (int) state.getSize()); prepare (early);
        setAll (late, busy); prepare (late); late.setStateInformation (state.getData(), (int) state.getSize());
        check (play (early, { "", {} }, n) == play (late, { "", {} }, n), what);
    };
    juce::MemoryBlock everything, owed;
    { EburklangTXAudioProcessor p; setAll (p, cases.back().values); p.getStateInformation (everything); }
    for (auto [r, b] : { std::pair { 44100, 37 }, { 48000, 1 }, { 88200, 441 }, { 96000, 1024 }, { 176400, 64 }, { 192000, 2048 } })
    {
        rate = r; block = b; n = juce::jmax (1, r / 2 / b) * b;
        same (everything, "Everything, " + juce::String (r) + " Hz, blocks of " + juce::String (b));
    }
    rate = 48000; block = 256; n = rate / block * block;
    {   // saved before the timer told the host where Auto Gain put Output, Auto Gain off by then
        EburklangTXAudioProcessor p; setAll (p, { { autoGain, 1 } });
        set (p, input, 9); set (p, autoGain, 0); p.getStateInformation (owed);
        const auto xml = juce::AudioProcessor::getXmlFromBinary (owed.getData(), (int) owed.getSize());
        check (xml != nullptr && xml->hasAttribute ("pendingOutput"), "a state with a pending Output");
        same (owed, "Pending Output");
    }
    for (const auto& file : juce::File (legacyStates).findChildFiles (juce::File::findFiles, false))
    {
        juce::MemoryBlock state;
        if (const auto xml = juce::parseXML (file)) juce::AudioProcessor::copyXmlToBinary (*xml, state);
        if (EburklangTXAudioProcessor p; p.restoreState (state.getData(), (int) state.getSize()))
        { same (state, "Older project " + file.getFileName()); ++olderProjects; }
    }
    check (olderProjects > 0, juce::String (olderProjects) + " older projects read");
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    if (argc > 1)   // "start <folder with older states>" or "startReport"
    {
        legacyStates = argc > 2 ? juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]).getFullPathName() : juce::String();
        firstBlock (juce::String (argv[1]) == "startReport");
        std::printf ("%s\n", fails ? "FAIL" : "PASS");
        return fails != 0;
    }
    repeatedMoves();
    trimMoves();
    trimOrder();
    blendTop();
    std::printf ("Output reported to the host\n");
    reportOnce (true);
    reportOnce (false);
    meterPieces();
    matchRestored();
    std::printf ("Harmonics drawer: both curves show the mid signal\n");
    scopeIsMid();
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
        EburklangTXAudioProcessor source;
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
                EburklangTXAudioProcessor p;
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
