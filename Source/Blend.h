// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2027 Holtackers
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

namespace eburklangtx
{
// Blend: mixes the dry and the wet signal by one of two laws.
//   linear     dry = 1 - mix, wet = mix. They always add up to 1, so what both have in common keeps its level.
//              New instances use it.
//   balanced   dry = 2 min (1/2, 1 - mix), wet = 2 min (1/2, mix): both in full in the middle, where equal signals
//              come out 6.02 dB louder. Every project saved before 3.5.0 uses it.
// Both are the same at 0 and at 100 %. A change of Blend or of the law glides over 50 ms.
class Blend
{
public:
    void prepare (double rate)
    {
        for (auto* v : { &dryVol, &wetVol }) v->reset (rate, 0.05);
        for (auto* v : { &share, &law }) v->reset (rate, 0.05);
    }

    void set (float mix, bool linear, bool atOnce) noexcept
    {
        auto to = [atOnce] (auto& value, auto target) { if (atOnce) value.setCurrentAndTargetValue (target); else value.setTargetValue (target); };
        to (dryVol, 2.0f * juce::jmin (0.5f, 1.0f - mix));
        to (wetVol, 2.0f * juce::jmin (0.5f, mix));
        to (share, (double) mix);
        to (law, linear ? 1.0 : 0.0);
    }

    void advance() noexcept   // once per sample, before mix() for each channel
    {
        wv = wetVol.getNextValue();
        dv = dryVol.getNextValue();
        s = share.getNextValue();
        l = law.getNextValue();
    }

    float mix (float dry, float wet) const noexcept
    {
        if (l <= 0.0) return wet * wv + dry * dv;
        // one gain for the difference instead of two gains: equal signals then stay exactly as they are
        const double even = s <= 0.0 ? (double) dry : s >= 1.0 ? (double) wet : dry + s * ((double) wet - dry);
        if (l >= 1.0) return (float) even;
        const double balanced = (double) wet * wv + (double) dry * dv;
        return (float) (balanced + l * (even - balanced));
    }

private:
    juce::SmoothedValue<float> dryVol, wetVol;   // balanced, in 32 bit as it has always been
    juce::SmoothedValue<double> share, law;
    float dv = 0.0f, wv = 1.0f;
    double s = 1.0, l = 0.0;
};
} // namespace eburklangtx
