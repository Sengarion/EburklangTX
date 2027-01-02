// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2027 Holtackers
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

// Integrated loudness (LUFS, ITU-R BS.1770 with its two gates) and true peak (dBTP) of one or two channels.
//
// This is not Match (PluginProcessor): Match compares two ungated 3 s averages to set a gain. This only
// measures and changes no sound.
//
//   Loudness: K-weighting, blocks of 400 ms, a new one every 100 ms. Blocks at or below -70 LUFS don't count, and of the
//   rest those more than 10 LU below their mean don't either. The blocks are sorted into bins of 0.01 LU that hold their
//   exact power, so any length fits into fixed memory and only the relative gate is rounded, to 0.01 LU.
//   True peak: the signal at 352.8 to 384 kHz (8x, 4x or 2x), interpolated with 48 points.
//
// process(), clear() and the other changes belong to the audio thread and don't allocate; read() works from any thread.
// Counting goes by samples, so the host's block size changes nothing.
namespace eburklangtx
{
class LoudnessMeter
{
public:
    static constexpr float kNone = -std::numeric_limits<float>::infinity();
    struct Reading
    {
        float integrated = kNone, truePeak = kNone;   // LUFS, dBTP; kNone: nothing to show yet
        float peakToLoudness() const noexcept { return std::isfinite (integrated) && std::isfinite (truePeak) ? truePeak - integrated : kNone; }
    };

    void prepare (double rate, int numChannels)
    {
        channels = std::clamp (numChannels, 1, 2);
        hop = std::max (1, (int) std::lround (rate / 10.0));
        const double pi = 3.14159265358979323846;
        {   // BS.1770's two filters, worked out for this rate
            const double k = std::tan (pi * 1681.974450955533 / rate), q = k / 0.7071752369554196;
            const double top = std::pow (10.0, 3.999843853973347 / 20.0), middle = std::pow (top, 0.4996667741545416);
            shelf.set (top + middle * q + k * k, 2 * (k * k - top), top - middle * q + k * k, 1 + q + k * k, 2 * (k * k - 1), 1 - q + k * k);
            // The standard gives the second one for 48 kHz only, with the numerator 1, -2, 1, which is 0.04 dB above unity
            // in the highs. Every rate gets that same level.
            auto level = [&] (double r) { const double v = 2 * pi * 38.13547087602444 / r; return (1 + std::cos (v)) / 2 / (1 + std::sin (v) / (2 * 0.5003270373238773)); };
            const double w = 2 * pi * 38.13547087602444 / rate, c = std::cos (w), al = std::sin (w) / (2 * 0.5003270373238773);
            const double b = (1 + al) * level (rate) / level (48000.0);
            highPass.set (b, -2 * b, b, 1 + al, -2 * c, 1 - al);
        }
        factor = rate <= 50000.0 ? 8 : rate <= 100000.0 ? 4 : 2;
        auto bessel = [] (double x) { double s = 1, t = 1; for (int k = 1; k < 40; ++k) { t *= x / (2 * k) * (x / (2 * k)); s += t; } return s; };
        constexpr double beta = 6.5;
        double most = 1;
        for (int p = 0; p < factor; ++p)
        {
            double sum = 0, size = 0, h[kTaps];
            for (int t = 0; t < kTaps; ++t)   // oldest sample first; the point lies p / factor after sample kTaps / 2 - 1
            {
                const double d = t - (kTaps / 2 - 1) - (double) p / factor, u = d / (kTaps / 2);
                h[t] = (std::abs (d) < 1.0e-9 ? 1.0 : std::sin (pi * d) / (pi * d)) * (std::abs (u) < 1 ? bessel (beta * std::sqrt (1 - u * u)) / bessel (beta) : 0.0);
                sum += h[t];
            }
            for (int t = 0; t < kTaps; ++t) { taps[(size_t) t][(size_t) p] = (float) (h[t] / sum); size += std::abs (h[t] / sum); }
            most = std::max (most, size);
        }
        safe = (float) (0.999 / most);
        bins.assign (kBins, {});
        restart();
    }

    void process (const float* const* x, int n) noexcept
    {
        if (bins.empty()) return;
        if (waiting)
        {
            bool sound = false;
            for (int c = 0; c < channels && ! sound; ++c) for (int i = 0; i < n && ! sound; ++i) sound = x[c][i] != 0.0f;
            if (sound) { waiting = false; integrated = kNone; truePeak = kNone; }
        }
        float top = peak;
        for (int c = 0; c < channels; ++c)
            top = factor == 8 ? peaks<8> (c, x[c], n, top) : factor == 4 ? peaks<4> (c, x[c], n, top) : peaks<2> (c, x[c], n, top);
        historyPos = (historyPos + n) % kTaps;
        oldPoints = std::max (0, oldPoints - n);
        if (top > peak)
        {
            peak = top;
            if (! waiting) truePeak = 20.0f * std::log10 (peak);
        }
        for (int i = 0; i < n;)
        {
            const int k = std::min (n - i, hop - hopDone);
            for (int c = 0; c < channels; ++c)
            {
                auto& s = state[(size_t) c];
                double sum = s.power;
                for (int j = i; j < i + k; ++j) { const double v = highPass.process (s.high, shelf.process (s.shelf, x[c][j])); sum += v * v; }
                s.power = sum;
            }
            i += k; hopDone += k;
            if (hopDone == hop) finishHop();
        }
    }

    void clear() noexcept   // a new measurement; the reading is empty at once
    {
        forget();
        waiting = false;
        oldPoints = kTaps / 2;
        integrated = kNone; truePeak = kNone;
    }

    void restart() noexcept   // a new measurement, but the old reading stays until there is sound
    {
        forget();
        interrupt();
        waiting = true;
    }

    void interrupt() noexcept   // the sound was cut off (the host cleared the plugin): what was measured stays
    {
        for (auto& s : state) s = {};
        for (auto& h : history) h.fill (0.0f);
        historyPos = hopDone = hops = oldPoints = 0;
        loudFor.fill (0);
        last.fill (0.0);
    }

    Reading read() const noexcept { return { integrated.load(), truePeak.load() }; }

private:
    static constexpr int kTaps = 48, kMaxFactor = 8, kBins = 10000;
    static constexpr double kLowest = -70.0;   // LUFS, the absolute gate; bins of 0.01 LU from there up to +30
    struct Memory { double z1 = 0, z2 = 0; };
    struct Filter
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        void set (double n0, double n1, double n2, double d0, double d1, double d2) { b0 = n0 / d0; b1 = n1 / d0; b2 = n2 / d0; a1 = d1 / d0; a2 = d2 / d0; }
        double process (Memory& m, double x) const noexcept
        {
            const double y = b0 * x + m.z1;
            m.z1 = b1 * x - a1 * y + m.z2;
            m.z2 = b2 * x - a2 * y;
            return y;
        }
    } shelf, highPass;
    struct Channel { Memory shelf, high; double power = 0; };
    struct Bin { double power = 0; std::uint32_t count = 0; };

    template <int Factor> float peaks (int c, const float* x, int n, float top) noexcept
    {
        auto& h = history[(size_t) c];   // every sample is there twice, kTaps apart, so the last kTaps always lie in one piece
        int pos = historyPos, loud = loudFor[(size_t) c];
        for (int i = 0; i < n; ++i)
        {
            h[(size_t) pos] = h[(size_t) (pos + kTaps)] = x[i];
            if (++pos == kTaps) pos = 0;
            const float size = std::abs (x[i]);
            top = std::max (top, size);
            if (size > safe * peak) loud = kTaps;
            if (loud == 0) continue;   // all points in reach are too small: whatever the shape, nothing between them gets past the peak
            --loud;
            const float* from = h.data() + pos;
            float part[4][Factor] {}, y[Factor];   // four sums side by side: in one, each step would wait for the last
            for (int t = 0; t < kTaps; t += 4)
                for (int k = 0; k < 4; ++k)
                    for (int p = 0; p < Factor; ++p) part[k][p] += taps[(size_t) (t + k)][(size_t) p] * from[t + k];
            for (int p = 0; p < Factor; ++p) y[p] = (part[0][p] + part[1][p]) + (part[2][p] + part[3][p]);
            if (i < oldPoints) continue;   // these lie before the last clear()
            for (int p = 1; p < Factor; ++p) top = std::max (top, std::abs (y[p]));
        }
        loudFor[(size_t) c] = loud;
        return top;
    }

    void finishHop() noexcept
    {
        double power = 0;
        for (auto& s : state) { power += s.power / hop; s.power = 0; }
        hopDone = 0;
        last[(size_t) (hops % 4)] = power;
        if (++hops < 4) return;
        if (hops == 8) hops = 4;   // only its remainder matters from here on
        const double block = (last[0] + last[1] + last[2] + last[3]) / 4, loudness = toLufs (block);
        if (! (loudness > kLowest)) return;
        auto& bin = bins[(size_t) std::clamp ((int) ((loudness - kLowest) * 100.0), 0, kBins - 1)];
        bin.power += block; ++bin.count;
        total += block; ++blocks;
        const double gate = total / (double) blocks / 10.0;   // 10 LU below the mean
        double sum = 0; std::int64_t count = 0;
        for (size_t i = (size_t) std::clamp ((int) ((toLufs (gate) - kLowest) * 100.0), 0, kBins - 1); i < bins.size(); ++i)
            if (bins[i].count > 0 && bins[i].power / bins[i].count > gate) { sum += bins[i].power; count += bins[i].count; }
        if (count > 0 && ! waiting) integrated = (float) toLufs (sum / (double) count);
    }

    static double toLufs (double power) noexcept { return power > 0 ? -0.691 + 10.0 * std::log10 (power) : -1000.0; }

    void forget() noexcept
    {
        std::fill (bins.begin(), bins.end(), Bin{});
        total = 0; blocks = 0; peak = 0;
        loudFor.fill (kTaps);
        for (auto& s : state) s.power = 0;
        hopDone = hops = 0;
    }

    int channels = 2, hop = 4800, factor = 8;
    std::array<Channel, 2> state;
    std::array<std::array<float, kMaxFactor>, kTaps> taps {};
    std::array<std::array<float, 2 * kTaps>, 2> history {};
    int historyPos = 0, hopDone = 0, hops = 0, oldPoints = 0;
    std::array<double, 4> last {};   // power of the last four 100 ms
    std::vector<Bin> bins;
    double total = 0; std::int64_t blocks = 0;
    float peak = 0, safe = 0;             // safe: no interpolated point is larger than the largest sample in reach / safe
    std::array<int, 2> loudFor {};        // samples for which one above safe * peak is still in reach
    bool waiting = true;
    std::atomic<float> integrated { kNone }, truePeak { kNone };
};
} // namespace eburklangtx
