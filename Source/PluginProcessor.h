#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include "CashmereEngine.h"
#include "Blend.h"
#include "LoudnessMeter.h"
#include "Voicings.h"

namespace ParamIDs
{
    inline constexpr const char* input      = "input";
    inline constexpr const char* autoGain   = "autogain";
    inline constexpr const char* redOn      = "redOn";
    inline constexpr const char* blueOn     = "blueOn";
    inline constexpr const char* link       = "link";
    inline constexpr const char* red        = "red";
    inline constexpr const char* blue       = "blue";
    inline constexpr const char* harmonics  = "harmonics";
    inline constexpr const char* zener      = "zener";
    inline constexpr const char* output     = "output";
    inline constexpr const char* mix        = "mix";
    inline constexpr const char* oversample = "oversampling";
    inline constexpr const char* mono       = "mono";
    inline constexpr const char* lowLatency = "lowLatency";   // retired in 2.1.0; only dropped from old state
    inline constexpr const char* tolerance  = "tolerance";
    inline constexpr const char* biasMemory = "biasMemory";
    inline constexpr const char* loudMatch  = "loudMatch";
    inline constexpr const char* calibration = "calibration";
    inline constexpr const char* depth      = "depth";
    inline constexpr const char* blendLaw   = "blendLaw";
}

class EburklangTXAudioProcessor : public juce::AudioProcessor, private juce::Timer, private juce::AudioProcessorValueTreeState::Listener
{
public:
    EburklangTXAudioProcessor();
    ~EburklangTXAudioProcessor() override;
    void reset() override;
    // Keeps the editors' decoded UI images (UiImages, PluginEditor.h) alive while an instance is
    // loaded, so reopening the window doesn't decode them again. Type-erased: the editor header isn't
    // included here. Nothing is decoded until an editor paints.
    std::shared_ptr<void> uiImagesKeepAlive;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override { process (b, false); }
    // Host bypass: the input delayed by the reported latency (so delay compensation still lines it up),
    // crossfaded over 20 ms. The engine keeps running underneath, so switching back is seamless.
    void processBlockBypassed (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override { process (b, true); }
    using AudioProcessor::processBlock;
    using AudioProcessor::processBlockBypassed;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return engine.protectSub ? 0.35 : 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }   // VST3 validator: a program needs a name
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // CLAP needs the result that JUCE's void setStateInformation cannot return.
    bool restoreState (const void* data, int sizeInBytes);

    // The CLAP wrapper cuts a block at every automation event, so that each is heard from its own sample on, and
    // says here which pieces belong together (cmake/EburklangClapState.cmake). Audio thread, before processBlock.
    void setPieceOfHostBlock (bool hasEarlier, bool hasLater) noexcept { earlierPiece = hasEarlier; laterPiece = hasLater; }

    juce::AudioProcessorValueTreeState apvts;
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    // Metering (written on the audio thread, read by the editor)
    std::atomic<float> inPeak[2]  { { 0.0f }, { 0.0f } };
    std::atomic<float> inPeakMax { 0.0f };   // input meter: highest peak (after the trim) since the editor last took it
    std::atomic<float> outPeak[2] { { 0.0f }, { 0.0f } };
    float getDriveLed (int ch) const { return led[juce::jlimit (0, 1, ch)].load(); }
    eburklangtx::Voicing currentVoicing() const;   // from the Cashmere controls (the input meter's onset marks use it)

    // Auto Gain links the trims: while it is on, a change of the Input Trim moves the Output Trim the
    // other way by the same amount (within its -24..+12 dB). Message thread only: called by the
    // processor's timer (50 Hz) and by the editor right as the Input knob turns. Until the Output
    // knob has caught up, the audio thread applies the difference itself, so an offline render or a
    // stopped message thread still sounds right.
    void followInputTrim();

    // Input calibration: the dBFS level that counts as 0 VU (+4 dBu). -20 dBFS is neutral (the level
    // the voicings are made for, 0 dBFS = +24 dBu); lower values drive the Cashmere harder. Applied as
    // a gain into the engine with the inverse after it, so levels, Blend and Auto Gain are untouched.
    static constexpr float kCalNeutral = -20.0f;
    float calibrationDb() const noexcept { return pCal->load(); }
    // how much hotter the engine is hit than the input meter shows (dB)
    float calibrationDriveDb() const noexcept { return kCalNeutral - pCal->load(); }

    // Loudness and true peak of the host's own input (before Mono, the trim and everything else) and of the finished
    // output (after Blend, trims, Match and bypass). The input is taken after the bypass delay, so both cover the same
    // stretch of sound, to the sample. The reset empties both. Any thread; always measuring, also with the window closed.
    struct Loudness { eburklangtx::LoudnessMeter::Reading in, out; };
    Loudness loudness() const noexcept
    {
        if (meterClears.load() != metersCleared.load()) return {};
        return { inMeter.read(), outMeter.read() };
    }
    void resetLoudness() noexcept { ++meterClears; }

    // Harmonics drawer. The editor sets analysisOpen while the drawer is open (kept while the plugin
    // is loaded, not saved). The audio thread then writes, as (L+R)/2, the engine's clean twin and what its
    // nonlinear stages added (both after the input trim, before Blend, output trim and
    // Match) into a ring; copyScope() gives the editor the latest n samples of both. Overrun frames are discarded.
    std::atomic<bool> analysisOpen { false };
    // Editor size (1 = 1100 x 420), saved with the session; new instances start at the last one used
    static std::atomic<float>& lastUiScale() noexcept { static std::atomic<float> s { 1.0f }; return s; }
    std::atomic<float> uiScale { lastUiScale().load() };
    static constexpr int kScopeSize = 1 << 16;
    int copyScope (float* clean, float* added, int n) const noexcept;

private:
    eburklangtx::CashmereEngine engine;
    int preparedBlock = 0;
    void process (juce::AudioBuffer<float>&, bool bypassed);
    void processChunk (juce::AudioBuffer<float>&, bool bypassed);
    void processActive (juce::AudioBuffer<float>&);   // the whole signal path (one block, at most preparedBlock)

    // Bypass: the input, delayed by the reported latency (whole samples), and the fade towards it
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> bypassDelay;
    juce::AudioBuffer<float> bypassBuf;
    juce::SmoothedValue<float> bypassAmount;   // 0 = processing, 1 = bypassed
    bool firstBlock = true;
    eburklangtx::LoudnessMeter inMeter, outMeter;
    std::atomic<juce::uint32> meterClears { 0 }, metersCleared { 0 };   // asked for, and done by the audio thread
    int meterSkip = 0;   // samples until the first input comes out of the emptied delay
    void measure (eburklangtx::LoudnessMeter&, const juce::AudioBuffer<float>&, int channels, int n) noexcept;
    std::atomic<float> led[2] {};
    bool updateOptions();
    void initialiseRamps();
    void startFromSettings();
    void timerCallback() override;

    // Blend's dry path: one delay per oversampling path, each matching that path's (fractional)
    // latency, so a factor change fades the dry taps together with the wet. Same Thiran delay as
    // the juce::dsp::DryWetMixer it replaces. How the two are mixed: Blend.h.
    std::array<juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Thiran>, eburklangtx::CashmereEngine::kNumPaths> dryLines;
    juce::AudioBuffer<float> dryBuf;   // path p, channel c at p * 2 + c
    eburklangtx::Blend blend;
    void setBlend (bool atOnce) noexcept;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> inGain, outGain;
    // The engine delays the sound by its latency. Whatever has to match a level from before it waits
    // here for as long: Auto Gain's input moves, the inverse calibration, and Match's input power.
    template <typename T> struct Wait
    {
        std::vector<T> data;
        size_t pos = 0;
        void fill (T v) { std::fill (data.begin(), data.end(), v); pos = 0; }
        T process (T v) noexcept
        {
            if (data.empty()) return v;
            std::swap (v, data[pos]);
            if (++pos == data.size()) pos = 0;
            return v;
        }
    };
    // Auto Gain answers an Input move with the Output Trim at once, but the sound still in the engine went
    // in before that move. It gets the difference in dB: the Input moves made with Auto Gain on, now minus
    // when the sample went in. Only that difference is ever turned into a gain. It is 0 when nothing moves
    // and stays within the Input Trim's range, whatever happens to the Output Trim in the meantime.
    juce::SmoothedValue<double> linkedInput;   // dB, the same 30 ms ramp as the input trim
    Wait<double> linkWait, powerWait;
    Wait<float> calWait;
    bool wasLinked = false;   // audio thread: Auto Gain in the previous block
    bool earlierPiece = false, laterPiece = false;   // audio thread: this block goes on from the last call, or into the next
    // The audio thread consumes one complete trim event. Mirroring Output to the host changes no sound.
    struct Trims { float input, output; };
    static_assert (std::atomic<Trims>::is_always_lock_free);
    std::atomic<Trims> trims { Trims{} };
    Trims seenTrims {};   // audio thread: the pair of the previous block
    // A host can change both trims with the same block, in either order. Then the Output value it sets counts.
    // It is the same call if the same thread set Output just before Input and has finished no block in between.
    // The time limit is for hosts that pass on separate moves without processing, while stopped.
    static constexpr double kSameCallMs = 100.0;
    std::atomic<juce::Thread::ThreadID> outputThread { nullptr };
    std::atomic<double> outputTime { 0.0 };
    // A move of the Input knob in the plugin's own window always takes Output along.
    struct InputGesture : juce::AudioProcessorParameter::Listener
    {
        std::atomic<bool> active { false };
        void parameterValueChanged (int, float) override {}
        void parameterGestureChanged (int, bool starting) override { active = starting; }
    } inputGesture;
    // VST3: when the host moves Input on the audio thread, the same block tells it where Output went. A host with
    // its own Output lane answers with the lane's value, and in a bounce, which runs faster than real time, a
    // report from the timer would come at a random moment or too late. The timer and the
    // window then stay out of it as long as blocks keep coming: their report is a knob gesture, and during one a
    // host can hold back its own lane. Not for CLAP: its hosts must not be asked for a flush on the audio thread.
    std::atomic<bool> outputOwed { false };
    std::atomic<bool> movedByAudio { false };   // VST3: the last trim change came from the audio thread
    std::atomic<juce::uint32> blocksRun { 0 };
    static constexpr int kTicksToWait = 25;     // 0.5 s with Output behind and no block
    juce::uint32 blocksSeen = 0; int ticksWaited = 0;   // timer only
    bool outputBehind() const;
    void setOutputToTrim();   // the Output parameter and the host, never the sound
    void reportOutput();      // the same as a knob gesture, message thread only
    std::atomic<bool> restoring { false };
    juce::CriticalSection stateLock; // state calls only, never the DSP or parameter callbacks
    bool following = false; // message thread only
    void parameterChanged (const juce::String&, float) override;
    juce::SmoothedValue<float> monoAmount;   // 0 = stereo, 1 = (L+R)/2 on both channels

    struct ScopeSample { float clean, added; };
    static_assert (std::atomic<ScopeSample>::is_always_lock_free);
    std::unique_ptr<std::atomic<ScopeSample>[]> scope { new std::atomic<ScopeSample>[kScopeSize] };
    std::atomic<uint64_t> scopeEnd { 0 }, scopeReserved { 0 }, scopeStart { 0 };

    std::atomic<float>* pInput {}; std::atomic<float>* pAuto {};
    std::atomic<float>* pRedOn {}; std::atomic<float>* pBlueOn {}; std::atomic<float>* pLink {};
    std::atomic<float>* pRed {}; std::atomic<float>* pBlue {}; std::atomic<float>* pHarm {};
    std::atomic<float>* pZener {}; std::atomic<float>* pOutput {}; std::atomic<float>* pMix {};
    std::atomic<float>* pOs {}; std::atomic<float>* pMono {};
    std::atomic<float>* pTol {}; std::atomic<float>* pMem {}; std::atomic<float>* pLoud {};
    std::atomic<float>* pCal {};
    std::atomic<float>* pDepth {}; std::atomic<float>* pBlendLaw {};
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> calGain;
    std::vector<float> calRamp;   // the calibration gains that belong to the engine's output, per sample (preparedBlock)

    // Loudness Match: K-weighted (BS.1770) power of the input (before the trim) and of the mixed
    // output (after the output trim), each averaged over about 3 s; the output is scaled by the
    // square root of their ratio (within +-12 dB, held while the input is near silence).
    struct KWeight { eburklangtx::Biquad shelf, hpf; float process (float x) noexcept { return (float) hpf.process (shelf.process (x)); } };
    std::array<KWeight, 2> kIn, kOut;
    std::vector<double> inPower;              // the input's power that belongs to the sound coming out, per sample (preparedBlock)
    double loudIn = 0.0, loudOut = 0.0;       // the averages
    double stepIn = 0.0, stepOut = 0.0;       // power so far in this step
    double loudFrom = 1.0, loudGain = 1.0;    // the gain glides from one to the other during a step
    double loudShare = 0.0;                   // what one step counts in the averages
    int loudStep = 1, stepDone = 0;           // samples
    void resetMatch();
    juce::SmoothedValue<double> loudAmount;   // 0..1, fades the correction in and out. In float, 200 ms of small steps add up to an error and end in a jump.

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EburklangTXAudioProcessor)
};
