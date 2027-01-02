// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2027 Holtackers
// The loudness and true-peak meters (ctest loudness.meters).
//   EburklangLoudnessTest                                     all checks
//   EburklangLoudnessTest measure in.f32 rate [channels]      prints what the meter reads (interleaved 32-bit floats)
// Reference signals: ITU-R BS.1770 (997 Hz) and EBU Tech 3341, cases 1 to 5 and 15 to 19, made here at every rate.
#include "../Source/PluginProcessor.h"
#include <cstdio>
#include <fstream>
#include <functional>
#include <future>
#include <new>

static int fails = 0;
static void check (bool ok, const juce::String& what)
{
    std::printf ("  %-104s %s\n", what.toRawUTF8(), ok ? "ok" : "FAIL");
    fails += ! ok;
}

// counts allocations on this thread while 'counting' is on
static thread_local bool counting = false;
static thread_local int allocations = 0;
void* operator new (std::size_t n) { if (counting) ++allocations; if (void* p = std::malloc (n ? n : 1)) return p; throw std::bad_alloc(); }
void operator delete (void* p) noexcept { if (counting) ++allocations; std::free (p); }
void operator delete (void* p, std::size_t) noexcept { if (counting) ++allocations; std::free (p); }

using Signal = std::vector<std::vector<float>>;   // channel, sample
using eburklangtx::LoudnessMeter;
static constexpr double kRates[] { 44100, 48000, 88200, 96000, 192000 };
static constexpr double kPi = 3.14159265358979323846;

struct Part { double seconds, db; };
static Signal tone (double rate, const std::vector<Part>& parts, double hz = 1000.0, double phase = 0.0, int channels = 2)
{
    Signal s ((size_t) channels);
    long long k = 0;
    for (auto& p : parts)
        for (long long i = 0, n = std::llround (p.seconds * rate); i < n; ++i, ++k)
        {
            const double turns = std::fmod (hz * (double) k / rate, 1.0);
            const auto v = (float) (std::pow (10.0, p.db / 20.0) * std::sin (2 * kPi * turns + phase));
            for (auto& c : s) c.push_back (v);
        }
    return s;
}

static void feed (LoudnessMeter& m, const Signal& s, const std::function<int()>& blockSize = [] { return 512; })
{
    for (size_t i = 0; i < s[0].size();)
    {
        const int n = (int) std::min (s[0].size() - i, (size_t) blockSize());
        const float* p[2] { s[0].data() + i, s[s.size() > 1 ? 1 : 0].data() + i };
        m.process (p, n);
        i += (size_t) n;
    }
}
static LoudnessMeter::Reading measure (double rate, const Signal& s, const std::function<int()>& blockSize = [] { return 512; })
{
    LoudnessMeter m;
    m.prepare (rate, (int) s.size());
    feed (m, s, blockSize);
    return m.read();
}
// one value per rate, worked out at the same time
static std::vector<double> atEveryRate (const std::function<double (double)>& f)
{
    std::vector<std::future<double>> jobs; std::vector<double> r;
    for (double rate : kRates) jobs.push_back (std::async (std::launch::async, f, rate));
    for (auto& j : jobs) r.push_back (j.get());
    return r;
}
static juce::String num (double v, int places = 3) { return std::isfinite (v) ? juce::String (v, places) : juce::String ("none"); }

static void standards()
{
    std::printf ("Integrated loudness: reference signals, at every rate\n");
    struct Case { const char* name; std::vector<Part> parts; double expected; };
    for (auto& c : { Case { "3341 case 1, -23 dBFS", { { 20, -23 } }, -23 },
                     Case { "3341 case 2, -33 dBFS", { { 20, -33 } }, -33 },
                     Case { "3341 case 3, quiet, loud, quiet", { { 10, -36 }, { 60, -23 }, { 10, -36 } }, -23 },
                     Case { "3341 case 4, with parts below the absolute gate", { { 10, -72 }, { 10, -36 }, { 60, -23 }, { 10, -36 }, { 10, -72 } }, -23 },
                     Case { "3341 case 5, -26, -20, -26", { { 20, -26 }, { 20.1, -20 }, { 20, -26 } }, -23 } })
    {
        juce::String seen; double worst = 0;
        for (double v : atEveryRate ([&] (double rate) { return (double) measure (rate, tone (rate, c.parts)).integrated; })) { seen << " " << num (v); worst = std::max (worst, std::abs (v - c.expected)); }
        check (worst < 0.05, juce::String (c.name) + ":" + seen + ", expected " + juce::String (c.expected, 1));
    }
    {
        juce::String seen; double worst = 0;
        for (double v : atEveryRate ([&] (double rate) { return (double) measure (rate, tone (rate, { { 10, 0 } }, 997.0, 0.0, 1)).integrated; })) { seen << " " << num (v); worst = std::max (worst, std::abs (v + 3.01)); }
        check (worst < 0.02, "BS.1770, 997 Hz at 0 dBFS in one channel:" + seen + ", expected -3.01");
    }
    std::printf ("True peak: EBU Tech 3341 cases 15 to 19 (allowed: +0.2, -0.4 dB), at every rate\n");
    struct Peak { int number; double divisor, degrees, amplitude, expected; };
    for (auto& c : { Peak { 15, 4, 0, 0.5, -6.02 }, Peak { 16, 4, 45, 0.5, -6.02 }, Peak { 17, 6, 60, 0.5, -6.02 }, Peak { 18, 8, 67.5, 0.5, -6.02 }, Peak { 19, 4, 45, 1.41, 2.98 } })
    {
        juce::String seen; double low = 0, high = 0;
        for (double rate : kRates)
        {
            auto s = tone (rate, { { 1.0, 20 * std::log10 (c.amplitude) } }, rate / c.divisor, c.degrees * kPi / 180.0);
            for (size_t i = 0, n = s[0].size(); i < n; ++i)   // 20 ms fades: the sudden start of a tone has overshoots of its own
                for (auto& ch : s) ch[i] *= (float) std::min ({ 1.0, (double) i / (0.02 * rate), (double) (n - 1 - i) / (0.02 * rate) });
            const double v = measure (rate, s).truePeak;
            seen << " " << num (v); low = std::min (low, v - c.expected); high = std::max (high, v - c.expected);
        }
        check (high < 0.1 && low > -0.1, "case " + juce::String (c.number) + ":" + seen + ", expected " + juce::String (c.expected, 2));
    }
}

// Sums of sines with known phases: the true curve can be worked out at any point between the samples.
static void betweenSamples()
{
    std::printf ("True peak: peaks between the samples, against the curve itself (64 points per sample)\n");
    for (double rate : kRates)
    {
        juce::Random random (5);
        double low = 1e9, high = -1e9, sampleLow = 0;
        for (int trial = 0; trial < 40; ++trial)
        {
            struct Sine { double w, a, p; };
            std::vector<Sine> sines;
            for (int k = 0; k < 6; ++k) sines.push_back ({ 2 * kPi * (500.0 + random.nextDouble() * 19500.0) / rate, 0.3 * random.nextDouble(), 2 * kPi * random.nextDouble() });
            const int n = 1200;
            auto at = [&] (double t) { double s = 0; for (auto& v : sines) s += v.a * std::sin (v.w * t + v.p); const double f = std::min ({ 1.0, t / 200.0, (n - t) / 200.0 }); return s * (f <= 0 ? 0.0 : 0.5 - 0.5 * std::cos (kPi * f)); };
            Signal s (2, std::vector<float> ((size_t) n + 64));
            double top = 0, sample = 0;
            for (int i = 0; i < n; ++i)
            {
                s[0][(size_t) i] = (float) at (i); sample = std::max (sample, std::abs (at (i)));
                for (int j = 0; j < 64; ++j) top = std::max (top, std::abs (at (i + j / 64.0)));
            }
            const double d = measure (rate, s).truePeak - 20 * std::log10 (top);
            low = std::min (low, d); high = std::max (high, d); sampleLow = std::min (sampleLow, 20 * std::log10 (sample / top));
        }
        check (low > -0.2 && high < 0.05, juce::String (rate, 0) + " Hz, 40 signals up to 20 kHz: " + juce::String (low, 3) + " to " + juce::String (high, 3) + " dB off (highest sample alone: down to " + juce::String (sampleLow, 2) + ")");
    }
    const double rate = 48000;   // an over that no sample shows
    auto s = tone (rate, { { 1.0, 20 * std::log10 (1.2) } }, rate / 4, kPi / 4);
    const auto r = measure (rate, s);
    float top = 0; for (float v : s[0]) top = std::max (top, std::abs (v));
    check (top < 0.86f && r.truePeak > 1.5, "an over between samples: samples reach " + num (20 * std::log10 (top), 2) + " dBFS, the meter shows " + num (r.truePeak, 2) + " dBTP");
}

static void gates()
{
    std::printf ("Gates\n");
    for (double rate : { 44100.0, 48000.0, 192000.0 })
    {
        const auto at = juce::String (rate, 0) + " Hz: ";
        check (! std::isfinite (measure (rate, tone (rate, { { 5, -70.3 } })).integrated) && std::isfinite (measure (rate, tone (rate, { { 5, -69.7 } })).integrated), at + "absolute gate: -70.3 LUFS doesn't count, -69.7 does");
        // 30 s at -20 and 30 s at the second level. First mean, 10 below it: the gate. (Overlapping blocks at the border count too.)
        for (double second : { -33.2, -32.6 })
        {
            const double a = std::pow (10, -2.0), b = std::pow (10, second / 10), gate = 10 * std::log10 ((a + b) / 2) - 10;
            const bool counts = second > gate;
            const double expected = counts ? 10 * std::log10 ((a + b) / 2) : -20.0;
            const double v = measure (rate, tone (rate, { { 30, -20 }, { 30, second } })).integrated;
            check (std::abs (v - expected) < 0.06, at + "relative gate at " + juce::String (gate, 2) + ": " + juce::String (second, 1) + (counts ? " counts, " : " doesn't count, ") + num (v) + ", expected about " + num (expected));
        }
    }
    const auto r = measure (48000, Signal (2, std::vector<float> (480000, 0.0f)));
    check (! std::isfinite (r.integrated) && ! std::isfinite (r.truePeak) && ! std::isfinite (r.peakToLoudness()), "silence: no reading at all, no invalid number shown as one");
    check (! std::isfinite (measure (48000, tone (48000, { { 0.39, -20 } })).integrated) && std::isfinite (measure (48000, tone (48000, { { 0.41, -20 } })).integrated), "the first loudness comes after 400 ms, not before");
}

static void blocksAndReset()
{
    std::printf ("Block sizes, reset, allocations\n");
    juce::Random random (3);
    Signal s (2);
    for (int i = 0; i < 48000 * 12; ++i) { const float e = 0.2f + 0.19f * (float) std::sin (i / 30000.0); for (auto& c : s) c.push_back (e * (random.nextFloat() * 2 - 1)); }
    const auto one = measure (48000, s);
    for (int size : { 1, 7, 64, 441, 4800, 100000, 0 })
    {
        const auto r = measure (48000, s, [&] { return size > 0 ? size : 1 + random.nextInt (3000); });
        check (r.integrated == one.integrated && r.truePeak == one.truePeak, (size > 0 ? "blocks of " + juce::String (size) : juce::String ("random blocks")) + ": the same reading, bit for bit");
    }
    LoudnessMeter m;
    m.prepare (48000, 2);
    feed (m, s);
    counting = true; allocations = 0;
    m.clear();
    const auto empty = m.read();
    feed (m, s); m.interrupt(); feed (m, s);
    counting = false;
    check (allocations <= 2, "measuring, clearing and reading don't allocate (" + juce::String (allocations) + ", from the test's own callback)");
    check (! std::isfinite (empty.integrated) && ! std::isfinite (empty.truePeak), "a reset empties the reading at once");
    LoudnessMeter again;
    again.prepare (48000, 2); feed (again, tone (48000, { { 3, -3 } })); again.clear(); feed (again, s);
    check (std::abs (again.read().integrated - one.integrated) < 1.0e-4 && again.read().truePeak == one.truePeak, "after a reset nothing is left of what came before");
    again.restart(); feed (again, Signal (2, std::vector<float> (48000, 0.0f)));
    check (again.read().truePeak == one.truePeak, "after a new start the last reading stays as long as there is silence");
    feed (again, tone (48000, { { 3, -23 } }));
    LoudnessMeter fresh;
    fresh.prepare (48000, 2); feed (fresh, Signal (2, std::vector<float> (48000, 0.0f))); feed (fresh, tone (48000, { { 3, -23 } }));
    check (again.read().integrated == fresh.read().integrated && again.read().truePeak == fresh.read().truePeak, "and the first sound begins a new one: " + num (again.read().integrated) + " LUFS");
}

// ---- inside the plugin ----
using Values = std::vector<std::pair<const char*, float>>;
static void set (EburklangTXAudioProcessor& p, const char* id, float v) { auto* q = p.apvts.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); }
struct Plugin
{
    EburklangTXAudioProcessor p;
    Signal out { 2 };
    juce::MidiBuffer midi;
    double rate;
    Plugin (double r, const Values& values, int block) : rate (r)
    {
        for (auto& v : values) set (p, v.first, v.second);
        p.setPlayConfigDetails (2, 2, rate, block); p.prepareToPlay (rate, block);
    }
    void play (const Signal& s, int block, bool bypassed = false)
    {
        juce::AudioBuffer<float> b (2, block);
        for (size_t i = 0; i < s[0].size(); i += (size_t) block)
        {
            const int n = (int) std::min ((size_t) block, s[0].size() - i);
            juce::AudioBuffer<float> part (b.getArrayOfWritePointers(), 2, n);
            for (int c = 0; c < 2; ++c) part.copyFrom (c, 0, s[(size_t) c].data() + i, n);
            bypassed ? p.processBlockBypassed (part, midi) : p.processBlock (part, midi);
            for (int c = 0; c < 2; ++c) out[(size_t) c].insert (out[(size_t) c].end(), part.getReadPointer (c), part.getReadPointer (c) + n);
        }
    }
    void tail (int block, bool bypassed = false) { play (Signal (2, std::vector<float> ((size_t) p.getLatencySamples() + (size_t) rate / 2, 0.0f)), block, bypassed); }
};
static Signal from (const Signal& s, int start) { Signal r; for (auto& c : s) r.emplace_back (c.begin() + start, c.end()); return r; }
static Signal padded (Signal s, size_t n) { for (auto& c : s) c.resize (n, 0.0f); return s; }

static Signal programme (double rate, double seconds = 8)
{
    juce::Random random (21);
    Signal s (2);
    for (int i = 0; i < (int) (seconds * rate); ++i)
    {
        const double t = i / rate, hit = std::exp (-std::fmod (t, 0.5) * 12);
        const double common = 0.3 * hit * std::sin (2 * kPi * 70 * t) + 0.12 * std::sin (2 * kPi * 440 * t) + 0.1 * hit * (random.nextDouble() * 2 - 1);
        s[0].push_back ((float) (common + 0.05 * std::sin (2 * kPi * 3000 * t))); s[1].push_back ((float) (0.8 * common));
    }
    return s;
}

static void insidePlugin()
{
    std::printf ("Inside the plugin: the input as the host gives it, the output as the host gets it\n");
    const Values hot { { ParamIDs::redOn, 1 }, { ParamIDs::blueOn, 1 }, { ParamIDs::autoGain, 0 }, { ParamIDs::input, 5 }, { ParamIDs::output, -2.5f }, { ParamIDs::mix, 60 }, { ParamIDs::loudMatch, 1 } };
    for (double rate : kRates)
    {
        const auto s = programme (rate, rate > 100000 ? 4 : 8);
        Plugin x (rate, hot, 512);
        x.play (s, 512); x.tail (512);
        const auto r = x.p.loudness();
        const auto out = from (x.out, x.p.getLatencySamples());
        const auto in = measure (rate, padded (s, out[0].size())), direct = measure (rate, out);
        check (r.in.integrated == in.integrated && r.in.truePeak == in.truePeak && r.out.integrated == direct.integrated && r.out.truePeak == direct.truePeak,
               juce::String (rate, 0) + " Hz: both sides read what the same meter reads on the aligned files, exactly (" + num (r.in.integrated, 2) + " -> " + num (r.out.integrated, 2) + " LUFS, " + num (r.in.truePeak, 2) + " -> " + num (r.out.truePeak, 2) + " dBTP)");
    }
    const auto s = programme (48000);
    {
        Plugin a (48000, hot, 512), b (48000, hot, 512);
        a.play (s, 512); b.play (s, 2048);
        check (std::abs (a.p.loudness().out.integrated - b.p.loudness().out.integrated) < 1.0e-4 && a.p.loudness().in.integrated == b.p.loudness().in.integrated, "host blocks of 512 and, above the announced size, 2048 read the same");
    }
    {
        Plugin x (48000, hot, 512);
        x.play (s, 512, true); x.tail (512, true);
        const auto r = x.p.loudness();
        check (r.in.integrated == r.out.integrated && r.in.truePeak == r.out.truePeak, "bypassed: input and output read exactly the same (" + num (r.out.integrated, 2) + " LUFS)");
    }
    {   // Auto Gain, colours off: the trims cancel, so the change must be 0; the input reading must not follow the trim
        Plugin x (48000, { { ParamIDs::redOn, 0 }, { ParamIDs::tolerance, 0 }, { ParamIDs::input, 6 } }, 512);
        const auto low = tone (48000, { { 3, -20 }, { 3, -12 } }, 440);
        x.play (low, 512); x.tail (512);
        const auto r = x.p.loudness();
        check (std::abs (r.out.integrated - r.in.integrated) < 0.02, "Input +6, Output -6, colours off: change " + num (r.out.integrated - r.in.integrated) + " LU");
    }
    {
        Plugin x (48000, {}, 512);
        x.play (tone (48000, { { 2, -6 } }), 512);
        x.p.resetLoudness();
        const auto r = x.p.loudness();
        check (! std::isfinite (r.in.truePeak) && ! std::isfinite (r.out.integrated), "one reset empties both sides at once, before the next block");
        x.play (tone (48000, { { 3, -30 } }), 512);
        const auto q = x.p.loudness();
        check (std::abs (q.in.integrated - q.out.integrated) < 0.3, "and both begin again (" + num (q.in.integrated, 2) + ", " + num (q.out.integrated, 2) + " LUFS)");
        check (q.in.truePeak < -29 + 23.1 && std::abs (q.in.truePeak - q.out.truePeak) < 0.5, "both sides leave out the same sound after it (the old sound still in the delay shows on both: " + num (q.in.truePeak, 2) + ", " + num (q.out.truePeak, 2) + " dBTP)");
    }
    {   // stop and start: the host clears the plugin and goes on
        Plugin x (48000, {}, 512);
        x.play (s, 512);
        const auto before = x.p.loudness();
        x.p.reset();
        const auto stopped = x.p.loudness();
        check (stopped.out.integrated == before.out.integrated && stopped.in.truePeak == before.in.truePeak, "the host's own reset (stop) keeps the reading");
        x.play (Signal (2, std::vector<float> (96000, 0.0f)), 512);
        check (std::abs (x.p.loudness().out.integrated - before.out.integrated) < 1.0e-6, "silence after it changes nothing");
        x.p.prepareToPlay (48000, 512);
        x.play (Signal (2, std::vector<float> (96000, 0.0f)), 512);
        check (std::abs (x.p.loudness().out.integrated - before.out.integrated) < 1.0e-6, "prepared again (e.g. after a bounce): the reading stays until there is sound");
        Plugin y (48000, {}, 512);
        y.play (Signal (2, std::vector<float> (96000, 0.0f)), 512); y.play (s, 512);
        x.play (s, 512);
        check (std::abs (x.p.loudness().out.integrated - y.p.loudness().out.integrated) < 1.0e-4, "then a new measurement begins, like in a new instance");
    }
    {
        auto bad = s; bad[0][1000] = std::numeric_limits<float>::quiet_NaN(); bad[1][2000] = std::numeric_limits<float>::infinity();
        Plugin x (48000, {}, 512);
        x.play (bad, 512);
        const auto r = x.p.loudness();
        check (std::isfinite (r.in.integrated) && std::isfinite (r.out.truePeak) && r.in.truePeak < 3, "invalid numbers from the host don't spoil the reading");
    }
    {   // the whole audio callback
        Plugin x (48000, hot, 512);
        juce::AudioBuffer<float> b (2, 512);
        int worst = 0;
        for (int k = 0; k < 300; ++k)
        {
            for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, s[(size_t) c].data() + k * 512, 512);
            if (k == 150) x.p.resetLoudness();
            counting = k > 0; allocations = 0;
            x.p.processBlock (b, x.midi);
            counting = false; worst = std::max (worst, allocations);
        }
        check (worst == 0, "the audio callback doesn't allocate");
    }
}

int main (int argc, char** argv)
{
    const juce::ScopedJuceInitialiser_GUI init;
    if (argc > 3 && juce::String (argv[1]) == "measure")
    {
        const int ch = argc > 4 ? std::atoi (argv[4]) : 2;
        std::ifstream f (argv[2], std::ios::binary | std::ios::ate);
        if (! f || ch < 1 || ch > 2) return 2;
        std::vector<float> x ((size_t) f.tellg() / 4); f.seekg (0); f.read ((char*) x.data(), (std::streamsize) x.size() * 4);
        Signal s ((size_t) ch);
        for (size_t i = 0; i + (size_t) ch <= x.size(); i += (size_t) ch) for (size_t c = 0; c < (size_t) ch; ++c) s[c].push_back (x[i + c]);
        const auto r = measure (std::atof (argv[3]), s);
        std::printf ("%.4f %.4f %.4f\n", r.integrated, r.truePeak, r.peakToLoudness());
        return 0;
    }
    standards(); betweenSamples(); gates(); blocksAndReset(); insidePlugin();
    std::printf (fails ? "FAIL (%d)\n" : "PASS\n", fails);
    return fails ? 1 : 0;
}
