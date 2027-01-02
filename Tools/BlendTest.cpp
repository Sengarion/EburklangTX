// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2027 Holtackers
// Blend's two laws (ctest blend.laws). Usage: EburklangBlendTest <folder with saved states, Tools/legacy>
// First the mixing alone, with the same signal on both sides, where the sum is known exactly. Then the whole
// processor, where dry and wet differ: ends, middle, automation, bypass, oversampling switches, saved states.
#include "../Source/PluginProcessor.h"
#include <cstdio>
#include <functional>

using Values = std::vector<std::pair<const char*, float>>;
static constexpr float kBalanced = 0.0f, kLinear = 1.0f;
static int fails = 0;
static void check (bool ok, const juce::String& what)
{
    std::printf ("  %-96s %s\n", what.toRawUTF8(), ok ? "ok" : "FAIL");
    fails += ! ok;
}
static void set (EburklangTXAudioProcessor& p, const char* id, float v)
{
    auto* q = p.apvts.getParameter (id);
    q->setValueNotifyingHost (q->convertTo0to1 (v));
}
static double db (double a) { return 20.0 * std::log10 (std::abs (a) + 1.0e-30); }

// ---- the mixing alone ----
static void identicalInputs()
{
    std::printf ("The same signal on both sides (no engine)\n");
    juce::Random random (7);
    std::vector<float> x (96000);
    for (auto& v : x) v = random.nextFloat() * 2.0f - 1.0f;
    for (float mix : { 0.0f, 0.001f, 0.25f, 0.5f, 0.75f, 0.999f, 1.0f })
    {
        eburklangtx::Blend b;
        b.prepare (48000.0);
        b.set (mix, true, true);
        bool exact = true;
        for (float v : x) { b.advance(); exact &= b.mix (v, v) == v; }
        check (exact, "linear, " + juce::String (100.0f * mix, 1) + " %: comes out unchanged, bit for bit");
        b.set (mix, false, true);
        const double expected = 2.0 * std::min (0.5, 1.0 - (double) mix) + 2.0 * std::min (0.5, (double) mix);
        double worst = 0;
        for (float v : x) { b.advance(); worst = std::max (worst, std::abs (b.mix (v, v) - expected * v)); }
        check (worst < 3.0e-7, "balanced, " + juce::String (100.0f * mix, 1) + " %: " + juce::String (db (expected), 2) + " dB, as before");
    }
    {   // automation: a new target every 64 samples, also while a glide is under way
        eburklangtx::Blend b;
        b.prepare (48000.0);
        b.set (1.0f, true, true);
        bool exact = true;
        for (size_t i = 0; i < x.size(); ++i)
        {
            if (i % 64 == 0) b.set (random.nextFloat(), true, false);
            b.advance(); exact &= b.mix (x[i], x[i]) == x[i];
        }
        check (exact, "linear, Blend moved every 64 samples: still unchanged, bit for bit");
    }
    {   // one side only: the gains themselves, and no step larger than the ramp's
        eburklangtx::Blend b;
        b.prepare (48000.0);
        b.set (0.0f, true, true);
        b.set (1.0f, true, false);
        double last = 0, step = 0; int arrived = 0;
        for (int i = 1; i <= 4800; ++i)
        {
            b.advance();
            const double wet = b.mix (0.0f, 1.0f), dry = b.mix (1.0f, 0.0f);
            if (std::abs (wet + dry - 1.0) > 2.0e-7) step = 1;
            step = std::max (step, std::abs (wet - last)); last = wet;
            if (arrived == 0 && wet == 1.0) arrived = i;
        }
        check (step < 1.01 / 2400 && arrived == 2400, "linear, 0 to 100 %: an even 50 ms glide, arrives after " + juce::String (arrived) + " samples");
        b.set (0.5f, false, true); b.advance();
        const float before = b.mix (1.0f, 1.0f);
        b.set (0.5f, true, false);
        last = before; step = 0;
        for (int i = 0; i < 4800; ++i) { b.advance(); const double v = b.mix (1.0f, 1.0f); step = std::max (step, std::abs (v - last)); last = v; }
        check (before == 2.0f && last == 1.0 && step < 1.01 / 2400, "from balanced to linear at 50 %: glides from +6.02 to 0 dB without a jump");
    }
}

// ---- the whole processor ----
struct Event { int at; const char* id; float value; };
static std::vector<float> render (const std::vector<float>& in, const Values& values, double rate = 48000.0, int block = 256,
                                  const std::vector<Event>& events = {}, int* latency = nullptr, const std::function<bool (int)>& bypassed = {})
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
        for (; next < events.size() && events[next].at <= i; ++next) set (p, events[next].id, events[next].value);
        const int n = juce::jmin (block, (int) in.size() - i);
        juce::AudioBuffer<float> part (b.getArrayOfWritePointers(), 2, n);
        for (int c = 0; c < 2; ++c) std::copy_n (in.data() + i, n, part.getWritePointer (c));
        bypassed && bypassed (i) ? p.processBlockBypassed (part, midi) : p.processBlock (part, midi);
        std::copy_n (part.getReadPointer (0), n, out.data() + i);
    }
    return out;
}
static std::vector<float> sine (int n, double hz, float peak, double rate = 48000.0)
{
    std::vector<float> x ((size_t) n);
    for (int i = 0; i < n; ++i) x[(size_t) i] = peak * (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / rate);
    return x;
}
static std::vector<float> noise (int n, float peak)
{
    juce::Random random (11);
    std::vector<float> x ((size_t) n);
    float low = 0;
    for (auto& v : x) { low += 0.2f * (random.nextFloat() * 2.0f - 1.0f - low); v = peak * low; }
    return x;
}
static double rms (const std::vector<float>& x, int from, int n)
{
    double s = 0;
    for (int i = from; i < from + n; ++i) s += (double) x[(size_t) i] * x[(size_t) i];
    return std::sqrt (s / n);
}
static double difference (const std::vector<float>& a, const std::vector<float>& b, int from = 0)
{
    double w = a.size() == b.size() ? 0.0 : 1.0;
    for (size_t i = (size_t) from; i < std::min (a.size(), b.size()); ++i) w = std::max (w, (double) std::abs (a[i] - b[i]));
    return w;
}

static void wholeProcessor()
{
    std::printf ("The real dry and wet path\n");
    const auto music = noise (72000, 1.0f);
    for (double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        const auto at = juce::String (rate / 1000.0, 1) + " kHz: ";
        auto at_ = [&] (float mix, float law) { return render (music, { { ParamIDs::mix, mix }, { ParamIDs::blendLaw, law } }, rate); };
        int latency = 0;
        const auto dry = render (music, { { ParamIDs::mix, 0.0f }, { ParamIDs::blendLaw, kLinear } }, rate, 256, {}, &latency), wet = at_ (100, kLinear);
        check (difference (dry, at_ (0, kBalanced)) == 0 && difference (wet, at_ (100, kBalanced)) == 0, at + "0 and 100 % are the same in both laws, bit for bit");
        for (float mix : { 25.0f, 50.0f, 80.0f })
        {
            const auto y = at_ (mix, kLinear);
            double worst = 0;
            for (size_t i = 0; i < y.size(); ++i) worst = std::max (worst, std::abs (y[i] - ((1.0 - mix / 100.0) * dry[i] + mix / 100.0 * wet[i])));
            check (worst < 2.0e-7, at + juce::String (mix, 0) + " % is that share of the 0 % and the 100 % render (off by " + juce::String (db (worst), 0) + " dBFS)");
        }
    }
    for (double hz : { 50.0, 1000.0 })
    {
        const auto x = sine (72000, hz, 0.05f);
        auto level = [&] (float mix, float law) { return db (rms (render (x, { { ParamIDs::mix, mix }, { ParamIDs::blendLaw, law }, { ParamIDs::redOn, 0.0f }, { ParamIDs::tolerance, 0.0f } }), 48000, 19200) / (0.05 * std::sqrt (0.5))); };
        const double l = level (50, kLinear), b = level (50, kBalanced);
        check (std::abs (l) < 0.02 && std::abs (b - 6.02) < 0.02, juce::String (hz, 0) + " Hz, colours off, 50 %: linear " + juce::String (l, 3) + " dB, balanced " + juce::String (b, 3) + " dB");
    }

    std::printf ("While playing\n");
    const auto tone = sine (96000, 1000.0, 0.1f);
    const Values half { { ParamIDs::mix, 50.0f }, { ParamIDs::blendLaw, kLinear } };
    {   // no clicks: the largest second difference stays what it is for the steady tone
        auto edge = [] (const std::vector<float>& y, int from, int to) { double w = 0; for (int i = from; i < to; ++i) w = std::max (w, (double) std::abs (y[(size_t) i] - 2 * y[(size_t) i - 1] + y[(size_t) i - 2])); return w; };
        std::vector<Event> moves;
        for (int k = 0; k < 90; ++k) moves.push_back ({ 24000 + k * 512, ParamIDs::mix, (float) ((k * 37) % 101) });
        for (auto& c : { std::pair<const char*, std::vector<Event>> { "Blend automation", moves },
                         { "oversampling 4x, 8x, 2x", { { 30000, ParamIDs::oversample, 2.0f }, { 50000, ParamIDs::oversample, 0.0f } } },
                         { "balanced and back", { { 30000, ParamIDs::blendLaw, kBalanced }, { 50000, ParamIDs::blendLaw, kLinear } } } })
        {
            const auto y = render (tone, half, 48000.0, 256, c.second);
            const bool law = c.second[0].id == std::string (ParamIDs::blendLaw);
            const double steady = edge (y, 15000, 24000), worst = edge (y, 24000, 96000);
            check (worst < steady * (law ? 2.1 : 1.05), juce::String (c.first) + ": no click (" + juce::String (worst / steady, 3) + " of the tone's own curvature)");
            double low = 1e9, high = -1e9;
            for (int i = 24000; i + 48 <= 96000; i += 48) { const double d = db (rms (y, i, 48) / rms (y, 19200, 4800)); low = std::min (low, d); high = std::max (high, d); }
            if (! law) check (low > -0.05 && high < 0.05, juce::String (c.first) + ": level stays within " + juce::String (low, 3) + " .. " + juce::String (high, 3) + " dB");
        }
    }
    {
        int latency = 0;
        const auto y = render (tone, half, 48000.0, 256, {}, &latency, [] (int i) { return i >= 30000 && i < 60000; });
        double off = 0;
        for (int i = 32000; i < 60000; ++i) off = std::max (off, (double) std::abs (y[(size_t) i] - tone[(size_t) (i - latency)]));
        double low = 1e9, high = -1e9;
        for (int i = 24000; i + 48 <= 96000; i += 48) { const double d = db (rms (y, i, 48) / (0.1 * std::sqrt (0.5))); low = std::min (low, d); high = std::max (high, d); }
        check (off == 0 && low > -0.05 && high < 0.05, "bypass at 50 %: the delayed input exactly, and no level step going in or out (" + juce::String (low, 3) + " .. " + juce::String (high, 3) + " dB)");
    }
}

static void savedStates (const juce::File& folder)
{
    std::printf ("Saved states\n");
    EburklangTXAudioProcessor fresh;
    auto law = [] (EburklangTXAudioProcessor& p) { return p.apvts.getRawParameterValue (ParamIDs::blendLaw)->load(); };
    check (law (fresh) == kLinear, "a new instance is linear");
    check (fresh.getParameters().getLast() == fresh.apvts.getParameter (ParamIDs::blendLaw) && ! fresh.apvts.getParameter (ParamIDs::blendLaw)->isAutomatable(),
           "the parameter is the last one and not automatable, so no automation lane changes its meaning");
    for (float value : { kBalanced, kLinear })
    {
        set (fresh, ParamIDs::blendLaw, value);
        juce::MemoryBlock m;
        fresh.getStateInformation (m);
        EburklangTXAudioProcessor p;
        set (p, ParamIDs::blendLaw, 1.0f - value);
        check (p.restoreState (m.getData(), (int) m.getSize()) && law (p) == value, juce::String (value == kLinear ? "linear" : "balanced") + " is saved and comes back");
    }
    const auto files = folder.findChildFiles (juce::File::findFiles, false, "*.xml");
    check (files.size() == 5, "five states from 3.4.1");
    for (auto& file : files)
        for (int version : { 5, 4, 3, 2, 1 })
        {
            auto xml = juce::parseXML (file);
            if (version < 2) xml->removeAttribute ("stateVersion"); else xml->setAttribute ("stateVersion", version);
            juce::MemoryBlock m;
            juce::AudioProcessor::copyXmlToBinary (*xml, m);
            EburklangTXAudioProcessor p;
            check (p.restoreState (m.getData(), (int) m.getSize()) && law (p) == kBalanced, file.getFileName() + " as state version " + juce::String (version) + ": balanced, as it was saved");
        }
}

int main (int argc, char** argv)
{
    const juce::ScopedJuceInitialiser_GUI init;
    if (argc < 2) return 2;
    identicalInputs();
    wholeProcessor();
    savedStates (juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[1])));
    std::printf (fails ? "FAIL (%d)\n" : "PASS\n", fails);
    return fails ? 1 : 0;
}
