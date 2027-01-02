// Loads the built plugin binaries the way a DAW does and exercises them.
//   EburklangHostTest vst3 "<path to Eburklang TX.vst3>"
//   EburklangHostTest clap "<path to Eburklang TX.clap>"
//   EburklangHostTest match "<path to Eburklang TX.clap>" [rate]    only: Loudness Match at any block size
// Checks: loads, reports I/O and latency, processes audio (finite output, level sane),
// parameters enumerate, state save -> change -> restore round-trips.
#include <juce_audio_processors/juce_audio_processors.h>
#include <clap/clap.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <pluginterfaces/vst/ivstparameterchanges.h>
#include <pluginterfaces/vst/ivstprocesscontext.h>
#include <array>
#include <functional>
#include <utility>
#include <thread>
#include <cstdio>
#include <vector>
#include <cmath>

// Optional cross-version fixture. Run installed and candidate bundles in
// separate host processes so their matching IDs cannot affect discovery.
static juce::File fixture;
static bool capture = false;
static int matchRate = 0;   // only the Match tests, at this rate
static bool startOnly = false;     // only what happens at the very start
static bool matchSwitch = false;   // those that switch it on and off, and its level over time
static int fails = 0;
#define CHECK(c, msg) do { if (c) std::printf ("  ok    %s\n", msg); else { std::printf ("  FAIL  %s\n", msg); ++fails; } } while (0)

struct LatencyCase { int rate, normal; };
static constexpr LatencyCase latencyCases[] {
#if EBURKLANGTX_FEEDBACK_MODE == 4
    { 44100, 3355 }, { 48000, 3653 }, { 96000, 7236 }, { 192000, 14398 }
#else
    { 44100, 363 }, { 48000, 389 }, { 96000, 708 }, { 192000, 1342 }
#endif
};

static bool isDelayedImpulse (const float* samples, int delay)
{
    for (int i = 0; i < 2048; ++i)
    {
        const float expected = i == delay ? 0.25f : 0.0f;
        if (! std::isfinite (samples[i]) || std::abs (samples[i] - expected) > 1.0e-6f) return false;
    }
    return true;
}

// A host automating both trims hands over both changes with the same block, in an order of its own choice.
// Either way the Output Trim must end up where the host put it, with Auto Gain on (the default). The change
// arrives on an audio thread, as in a host. `block` processes one block of a tone, with the two changes
// (in dB) in the given order if there are any, and returns the output level re the tone in dB.
using TrimChange = std::vector<std::pair<bool, double>>;   // is it the Input Trim, value
static void trimOrder (const char* format, const std::function<double (const TrimChange&)>& block, const std::function<double (bool)>& readout)
{
    for (double in : { 6.0, -6.0 })
        for (bool outputFirst : { false, true })
        {
            double level = 0;
            auto play = [&] (const TrimChange& change) { std::thread ([&] { block (change); for (int i = 0; i < 12; ++i) level = block ({}); }).join(); };
            play ({ { true, 0.0 } }); play ({ { false, 0.0 } });
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            const double before = level;
            if (outputFirst) play ({ { false, -in }, { true, in } });
            else             play ({ { true, in }, { false, -in } });
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);   // the Output Trim's readout follows on a timer
            const auto text = juce::String (format) + " Input " + juce::String (in, 0) + " and Output " + juce::String (-in, 0) + " in one block, "
                + (outputFirst ? "Output" : "Input") + " first: level " + juce::String (level - before, 2) + " dB, readouts " + juce::String (readout (true), 1) + " / " + juce::String (readout (false), 1);
            CHECK (std::abs (level - before) < 0.1 && std::abs (readout (true) - in) < 0.05 && std::abs (readout (false) + in) < 0.05, text.toRawUTF8());
        }
}

static void fillTone (float* x, int n) { for (int i = 0; i < n; ++i) x[i] = 0.01f * (float) std::sin (juce::MathConstants<double>::twoPi * i / 32.0); }
static double toneLevel (const float* x, int n)
{
    double sum = 0;
    for (int i = 0; i < n; ++i) sum += (double) x[i] * x[i];
    return 10.0 * std::log10 (sum / n / 5.0e-5 + 1.0e-30);
}

// The parameter changes of one VST3 process call, in the given order, or those the plugin reports back
struct Vst3Changes final : Steinberg::Vst::IParameterChanges
{
    struct Queue final : Steinberg::Vst::IParamValueQueue
    {
        Steinberg::Vst::ParamID id = 0; double value = 0;
        Steinberg::tresult PLUGIN_API queryInterface (const Steinberg::TUID, void** o) override { *o = nullptr; return Steinberg::kNoInterface; }
        Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
        Steinberg::uint32 PLUGIN_API release() override { return 1; }
        Steinberg::Vst::ParamID PLUGIN_API getParameterId() override { return id; }
        Steinberg::int32 PLUGIN_API getPointCount() override { return 1; }
        Steinberg::tresult PLUGIN_API getPoint (Steinberg::int32, Steinberg::int32& offset, Steinberg::Vst::ParamValue& v) override { offset = 0; v = value; return Steinberg::kResultTrue; }
        Steinberg::tresult PLUGIN_API addPoint (Steinberg::int32, Steinberg::Vst::ParamValue v, Steinberg::int32& i) override { i = 0; value = v; return Steinberg::kResultTrue; }
    };
    std::vector<Queue> queues;
    Steinberg::tresult PLUGIN_API queryInterface (const Steinberg::TUID, void** o) override { *o = nullptr; return Steinberg::kNoInterface; }
    Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
    Steinberg::uint32 PLUGIN_API release() override { return 1; }
    Steinberg::int32 PLUGIN_API getParameterCount() override { return (Steinberg::int32) queues.size(); }
    Steinberg::Vst::IParamValueQueue* PLUGIN_API getParameterData (Steinberg::int32 i) override { return &queues[(size_t) i]; }
    Steinberg::Vst::IParamValueQueue* PLUGIN_API addParameterData (const Steinberg::Vst::ParamID& id, Steinberg::int32& i) override
    {
        i = (Steinberg::int32) queues.size();
        queues.emplace_back(); queues.back().id = id;
        return &queues.back();
    }
};

// JUCE's own VST3 host sorts the changes by parameter, so this talks to the plugin directly.
static void trimOrderVst3 (juce::AudioPluginInstance& p)
{
    using namespace Steinberg;
    auto* client = p.getVST3Client();
    auto* component = client ? client->getIComponentPtr() : nullptr;
    Vst::IAudioProcessor* audio = nullptr;
    CHECK (component && component->queryInterface (Vst::IAudioProcessor::iid, (void**) &audio) == kResultOk && audio, "VST3 audio interface");
    if (! audio) return;
    std::array<juce::HostedAudioProcessorParameter*, 2> trim {};   // Output, Input
    for (int i = 0; i < p.getParameters().size(); ++i)
        for (int k = 0; k < 2; ++k)
            if (p.getParameters()[i]->getName (64) == (k ? "Input Trim" : "Output Trim")) trim[(size_t) k] = p.getHostedParameter (i);
    CHECK (trim[0] && trim[1], "VST3 trims found");
    if (trim[0] && trim[1])
    {
        constexpr int n = 512;
        p.prepareToPlay (48000, n);
        juce::AudioBuffer<float> in (2, n), out (2, n);
        for (int c = 0; c < 2; ++c) fillTone (in.getWritePointer (c), n);
        Vst3Changes reported;   // by the plugin, with the last block
        auto block = [&] (const TrimChange& change)
        {
            Vst3Changes changes;
            reported.queues.clear();
            for (auto& c : change)
            {
                changes.queues.emplace_back();
                changes.queues.back().id = (Vst::ParamID) trim[c.first ? 1 : 0]->getParameterID().getLargeIntValue();
                changes.queues.back().value = c.first ? (c.second + 12.0) / 36.0 : (c.second + 24.0) / 36.0;
            }
            Vst::AudioBusBuffers ib, ob;
            ib.numChannels = ob.numChannels = 2;
            ib.channelBuffers32 = const_cast<float**> (in.getArrayOfWritePointers());
            ob.channelBuffers32 = const_cast<float**> (out.getArrayOfWritePointers());
            Vst::ProcessContext context {};
            context.state = Vst::ProcessContext::kPlaying; context.sampleRate = 48000; context.tempo = 120;
            Vst::ProcessData data;
            data.processMode = Vst::kRealtime; data.symbolicSampleSize = Vst::kSample32; data.numSamples = n;
            data.numInputs = data.numOutputs = 1; data.inputs = &ib; data.outputs = &ob;
            data.inputParameterChanges = &changes; data.outputParameterChanges = &reported; data.processContext = &context;
            audio->process (data);
            return toneLevel (out.getReadPointer (0), n);
        };
        trimOrder ("VST3", block, [&] (bool input)   // from the plugin's own saved state: what a project would store
        {
            juce::MemoryBlock host, state;
            p.getStateInformation (host);
            double value = -999;
            if (auto xml = juce::AudioProcessor::getXmlFromBinary (host.getData(), (int) host.getSize()))
                if (auto* e = xml->getChildByName ("IComponent"))
                    if (state.fromBase64Encoding (e->getAllSubText()))
                        if (auto own = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize()))
                            for (auto* c : own->getChildIterator())
                                if (c->getStringAttribute ("id") == (input ? "input" : "output")) value = c->getDoubleAttribute ("value");
            return value;
        });

        // Only Input is automated. The plugin moves Output and has to say so with the same block: a bounce runs
        // faster than any timer. A host with a flat Output lane then sends its own value again, and that one counts.
        // Nothing here runs the message loop, so a report that waits for a timer never arrives.
        for (bool flatLane : { true, false })
            for (float in : { 6.0f, -6.0f })
            {
                double before = 0, after = 0, told = -999;
                std::thread ([&]
                {
                    block ({ { true, 0.0 } }); block ({ { false, 0.0 } });   // two calls: JUCE passes on no unchanged value
                    for (int i = 0; i < 20; ++i) before = block ({});
                    TrimChange next { { true, in } };
                    for (int i = 0; i < 20; ++i)
                    {
                        after = block (next); next.clear();
                        for (auto& q : reported.queues)
                            if (q.id == (Vst::ParamID) trim[0]->getParameterID().getLargeIntValue())
                            {
                                if (i == 0) told = 36.0 * q.value - 24.0;
                                if (flatLane) next.push_back ({ false, 0.0 });
                            }
                    }
                }).join();
                juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
                const double want = flatLane ? in : 0.0f;
                CHECK (std::abs (told + in) < 0.01 && std::abs (after - before - want) < 0.1,
                       ("VST3 only Input to " + juce::String (in, 0) + (flatLane ? ", flat Output lane" : ", no Output lane") + ": Output reported with the block "
                        + (told < -900 ? juce::String ("never") : juce::String (told, 1)) + ", level " + juce::String (after - before, 2) + " dB, expected " + juce::String (want, 0)).toRawUTF8());
            }
        p.releaseResources();
    }
    audio->release();
}

static int testVst3 (const juce::String& path)
{
    juce::ScopedJuceInitialiser_GUI init;
    juce::VST3PluginFormat fmt;
    juce::OwnedArray<juce::PluginDescription> descs;
    fmt.findAllTypesForFile (descs, path);
    CHECK (descs.size() == 1, "VST3 bundle exposes one plugin");
    if (descs.isEmpty()) return 1;
    std::printf ("  name '%s', vendor '%s', version %s, %d in / %d out\n", descs[0]->name.toRawUTF8(),
                 descs[0]->manufacturerName.toRawUTF8(), descs[0]->version.toRawUTF8(),
                 descs[0]->numInputChannels, descs[0]->numOutputChannels);
    CHECK (descs[0]->version == (capture ? "2.3.3" : EBURKLANGTX_VERSION), "VST3 version matches build");
    juce::String err;
    auto p = fmt.createInstanceFromDescription (*descs[0], 48000.0, 2048, err);
    CHECK (p != nullptr, "instantiates");
    if (! p) { std::printf ("  error: %s\n", err.toRawUTF8()); return 1; }

    for (const auto& test : latencyCases)
    {
        const double sr = test.rate;
        p->setPlayConfigDetails (2, 2, sr, 2048);
        p->prepareToPlay (sr, 2048);
        juce::AudioBuffer<float> buf (2, 2048); juce::MidiBuffer midi;
        double maxAbs = 0; bool finite = true;
        for (int b = 0; b < 200; ++b)
        {
            for (int i = 0; i < 2048; ++i)
            {
                const float s = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 100.0 * (b * 2048 + i) / sr);
                buf.setSample (0, i, s); buf.setSample (1, i, s);
            }
            p->processBlock (buf, midi);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 2048; ++i)
            {
                const float v = buf.getSample (c, i);
                finite &= std::isfinite (v); maxAbs = std::max (maxAbs, (double) std::abs (v));
            }
        }
        CHECK (p->getLatencySamples() == test.normal, "VST3 reported delay matches sample rate");
        p->releaseResources();
        std::printf ("  %.0f Hz: latency %d samples, output peak %.2f dBFS\n", sr, p->getLatencySamples(),
                     juce::Decibels::gainToDecibels ((float) maxAbs));
        CHECK (finite && maxAbs > 0.1 && maxAbs < 2.0, "processes audio (finite, sane level)");
    }

    auto params = p->getParameters();
    std::printf ("  %d parameters\n", params.size());
    constexpr int expected = 19;
    CHECK (params.size() == expected || params.size() == expected + 1, "expected parameters plus optional host bypass");
    juce::MemoryBlock state; p->getStateInformation (state);
    const float orig = params[0]->getValue();
    params[0]->setValueNotifyingHost (orig > 0.5f ? 0.1f : 0.9f);
    p->setStateInformation (state.getData(), (int) state.getSize());
    CHECK (std::abs (params[0]->getValue() - orig) < 1e-4f, "state save/restore round-trips");
    CHECK (p->hasEditor(), "has editor");
    auto set = [&] (const juce::String& name, float value)
    {
        for (auto* param : params)
            if (param->getName (64) == name)
            {
                param->setValueNotifyingHost (value);
                return true;
            }
        return false;
    };
    {
        // Deliver parameter queues before restarting with the requested setup.
        p->prepareToPlay (48000, 2048);
        if (fixture != juce::File{})
        {
            if (capture)
            {
                CHECK (set ("Red", 0.8f) && set ("Blue", 0.4f) && set ("Blue On", 1.0f)
                       && set ("Drive", 0.6f) && set ("Crystal Drive", 1.0f), "set legacy VST3 parameters");
                juce::AudioBuffer<float> silent (2, 2048);
                silent.clear();
                juce::MidiBuffer events;
                p->processBlock (silent, events);
                juce::MemoryBlock saved;
                p->getStateInformation (saved);
                CHECK (saved.getSize() && fixture.replaceWithData (saved.getData(), saved.getSize()), "save v2 VST3 fixture");
            }
            else
            {
                juce::MemoryBlock legacy;
                if (!fixture.loadFileAsData (legacy) || !legacy.getSize()) return 1;
                p->setStateInformation (legacy.getData(), (int) legacy.getSize());
            }
            for (const auto& item : std::initializer_list<std::pair<const char*,float>> {
                {"Red",0.8f},{"Blue",0.4f},{"Blue On",1.f},{"Drive",0.6f},{"Crystal Drive",1.f}})
            {
                bool match = false;
                for (auto* param : params)
                    if (param->getName (64) == item.first)
                        match = std::abs (param->getValue() - item.second) < 0.0001f;
                CHECK (match, item.first);
            }
            if (! capture)   // saved before the Blend Law existed
                for (auto* param : params)
                    if (param->getName (64) == "Blend Law") CHECK (param->getValue() == 0.0f, "VST3: an older state keeps the balanced Blend");
        }
        CHECK (set ("Blend", 0), "set VST3 dry path");
        CHECK (! set ("Low Latency", 1.0f), "no Low Latency parameter (removed in 2.1.0)");
        juce::AudioBuffer<float> audio (2, 2048);
        juce::MidiBuffer midi;
        audio.clear();
        p->processBlock (audio, midi);
        p->releaseResources();
        for (const auto& test : latencyCases)
        {
            p->prepareToPlay (test.rate, 2048);
            audio.clear();
            for (int c = 0; c < 2; ++c) audio.setSample (c, 0, 0.25f);
            const int delay = test.normal;
            for (int j = 0; j <= delay; j += 2048)
            {
                if (j) audio.clear();
                p->processBlock (audio, midi);
                if (j + 2048 <= delay) CHECK (audio.getMagnitude (0, 2048) < 1e-6f, "no early VST3 impulse");
            }
            std::printf ("  VST3 %d Hz, expected %d, reported %d samples\n", test.rate, delay, p->getLatencySamples());
            CHECK (p->getLatencySamples() == delay && isDelayedImpulse (audio.getReadPointer (0), delay % 2048)
                   && isDelayedImpulse (audio.getReadPointer (1), delay % 2048), "first VST3 dry impulse on both channels");
            p->releaseResources();
        }
    }
    trimOrderVst3 (*p);
    return 0;
}

// CLAP events carry the sample they belong to. A change must be heard from that sample on: not earlier, not at
// the start of the block, and at the same place whatever block size the host uses.
struct TimedChange { const char* name; double value; int at; };   // value 0 to 1 of the range, sample from the start
using Stereo = std::array<std::vector<float>, 2>;
struct ClapDriver
{
    const clap_plugin_t* pl; const clap_plugin_params_t* prm;
    int latency = 0;
    bool active = true, processing = true;   // as testClap hands the plugin over
    bool program = false;                    // bass, mids and highs that change in level, left and right apart, instead of a steady tone
    std::vector<clap_event_param_value_t> list {};
    std::vector<float> right {};             // the right channel of the last render
    int resetAt = -1;                        // play() resets the plugin before this sample (the start of a block)
    // How the settings reach the plugin: before it is activated, or afterwards, when it was activated with `other`:
    // as a loaded state, flushed, as events at sample 0 of the first block, or in a process call without audio
    enum class Arrive { early, state, flush, sample0, emptyCall } arrive = Arrive::early;
    std::vector<TimedChange> other {};
    juce::MemoryBlock saved {};

    clap_param_info_t find (const char* name) const
    {
        clap_param_info_t info {};
        for (uint32_t i = 0; i < prm->count (pl); ++i)
            if (prm->get_info (pl, i, &info) && std::strcmp (info.name, name) == 0) return info;
        CHECK (false, name);
        return {};
    }
    void add (const TimedChange& c, int start)
    {
        const auto info = find (c.name);
        clap_event_param_value_t e {};
        e.header.size = sizeof (e); e.header.type = CLAP_EVENT_PARAM_VALUE; e.header.time = (uint32_t) (c.at - start);
        e.param_id = info.id; e.cookie = info.cookie; e.note_id = e.port_index = e.channel = e.key = -1;
        e.value = info.min_value + c.value * (info.max_value - info.min_value);
        list.push_back (e);
    }
    // Stops only what was started.
    void stop()
    {
        if (processing) pl->stop_processing (pl);
        if (active) pl->deactivate (pl);
        processing = active = false;
    }
    std::vector<float> render (const std::vector<TimedChange>& settings, const std::vector<TimedChange>& changes, int n, int block) { return render (settings, changes, n, std::vector<int> { block }); }
    // Starts the plugin afresh at `rate`, sets `settings` and plays `in` into `out`: in blocks of 512 up to `warm`, then in
    // blocks of the given sizes (repeated in turn), with the changes (sorted by time). If the plugin doesn't start,
    // reports an error or gives invalid numbers, that is a failed check, and the result is zeros.
    void play (double rate, const std::vector<TimedChange>& settings, const std::vector<TimedChange>& changes, const Stereo& in, Stereo& out, int warm, const std::vector<int>& blocks)
    {
        const int total = (int) in[0].size();
        for (auto& c : out) c.assign ((size_t) total, 0.0f);
        auto failed = [&] (const char* why) { stop(); CHECK (false, why); for (auto& c : out) std::fill (c.begin(), c.end(), 0.0f); };
        stop();
        list.clear(); for (auto& c : arrive == Arrive::early ? settings : other) add (c, 0);
        clap_input_events_t events {}; events.ctx = &list;
        events.size = [] (const clap_input_events_t* l) { return (uint32_t) static_cast<const std::vector<clap_event_param_value_t>*> (l->ctx)->size(); };
        events.get = [] (const clap_input_events_t* l, uint32_t i) { return &(*static_cast<const std::vector<clap_event_param_value_t>*> (l->ctx))[i].header; };
        clap_output_events_t oe {}; oe.try_push = [] (const clap_output_events_t*, const clap_event_header_t*) { return true; };
        prm->flush (pl, &events, &oe);
        active = pl->activate (pl, rate, 1, 2048);
        if (! active) return failed ("CLAP render: the plugin activates");
        if (auto* l = (const clap_plugin_latency_t*) pl->get_extension (pl, CLAP_EXT_LATENCY)) latency = (int) l->get (pl);
        if (arrive == Arrive::state) load();
        bool ok = true;
        std::thread ([&]   // as in a host: an audio thread of its own
        {
            ok = processing = pl->start_processing (pl);
            size_t turn = 0, next = 0;
            if (ok && (arrive == Arrive::flush || arrive == Arrive::emptyCall))
            {
                list.clear(); for (auto& c : settings) add (c, 0);
                clap_process_t none {}; none.in_events = &events; none.out_events = &oe; none.steady_time = -1;
                if (arrive == Arrive::flush) prm->flush (pl, &events, &oe);
                else ok = pl->process (pl, &none) != CLAP_PROCESS_ERROR;
            }
            for (int at = 0; ok && at < total;)
            {
                const int k = at < warm ? std::min (512, warm - at) : std::min (blocks[turn++ % blocks.size()], total - at);
                if (at == resetAt) pl->reset (pl);
                list.clear(); if (at == 0 && arrive == Arrive::sample0) for (auto& c : settings) add (c, 0);
                for (; next < changes.size() && changes[next].at < at + k; ++next) add (changes[next], at);
                float* i[2] { const_cast<float*> (in[0].data()) + at, const_cast<float*> (in[1].data()) + at }; float* o[2] { out[0].data() + at, out[1].data() + at };
                clap_audio_buffer_t ib {}, ob {}; ib.data32 = i; ob.data32 = o; ib.channel_count = ob.channel_count = 2;
                clap_process_t pr {}; pr.frames_count = (uint32_t) k; pr.audio_inputs = &ib; pr.audio_outputs = &ob;
                pr.audio_inputs_count = pr.audio_outputs_count = 1; pr.in_events = &events; pr.out_events = &oe; pr.steady_time = -1;
                ok = pl->process (pl, &pr) != CLAP_PROCESS_ERROR;
                at += k;
            }
            if (processing) pl->stop_processing (pl);
        }).join();
        const bool started = std::exchange (processing, false);
        if (! started) return failed ("CLAP render: processing starts");
        if (! ok) return failed ("CLAP render: every block is processed");
        for (auto& c : out) for (float x : c) if (! std::isfinite (x)) return failed ("CLAP render: every sample is a number, left and right");
    }
    // Sets `settings`, lets the plugin settle, then renders n samples in blocks of the given sizes, with the changes on the way.
    std::vector<float> render (const std::vector<TimedChange>& settings, std::vector<TimedChange> changes, int n, const std::vector<int>& blocks)
    {
        const int warm = 32 * 512, total = warm + n;
        for (auto& c : changes) c.at += warm;
        Stereo in, out;
        for (size_t c = 0; c < 2; ++c)
        {
            in[c].resize ((size_t) total);
            for (int i = 0; i < total; ++i)
                in[c][(size_t) i] = program ? (float) ((i / 3000 % 3 == 1 ? 0.15 : 0.6) * music (i / 48000.0, c))
                                            : 0.1f * (float) std::cos (juce::MathConstants<double>::twoPi * (double) (i % 32) / 32.0 + 0.1);
        }
        play (48000.0, settings, changes, in, out, warm, blocks);
        right.assign (out[1].begin() + warm, out[1].end());
        return { out[0].begin() + warm, out[0].end() };
    }
    const clap_plugin_state_t* stateOf() const { return (const clap_plugin_state_t*) pl->get_extension (pl, CLAP_EXT_STATE); }
    void save()
    {
        saved.reset();
        clap_ostream_t out { &saved, [] (const clap_ostream_t* o, const void* data, uint64_t n) -> int64_t { static_cast<juce::MemoryBlock*> (o->ctx)->append (data, (size_t) n); return (int64_t) n; } };
        CHECK (stateOf()->save (pl, &out) && ! saved.isEmpty(), "CLAP saves its state");
    }
    void load()
    {
        juce::MemoryInputStream from (saved, false);
        clap_istream_t in { &from, [] (const clap_istream_t* i, void* data, uint64_t n) -> int64_t { return static_cast<juce::MemoryInputStream*> (i->ctx)->read (data, (int) std::min<uint64_t> (n, 8192)); } };
        if (! stateOf()->load (pl, &in)) CHECK (false, "CLAP loads its state");
    }
    static double music (double seconds, size_t channel)
    {
        auto wave = [&] (double hz) { return std::sin (juce::MathConstants<double>::twoPi * hz * seconds + 0.4 * (double) channel); };
        return 0.5 * wave (70) + 0.25 * wave (1700) + 0.15 * wave (6100);
    }
};

// Largest difference between two renders, left and right, in dBFS
static double apart (const std::vector<float>& l, const std::vector<float>& r, const std::vector<float>& l2, const std::vector<float>& r2)
{
    double worst = 0;
    for (size_t i = 0; i < l.size(); ++i) worst = std::max ({ worst, (double) std::abs (l[i] - l2[i]), (double) std::abs (r[i] - r2[i]) });
    return juce::Decibels::gainToDecibels (worst, -200.0);
}

static void eventTiming (ClapDriver& host)
{
    const std::vector<TimedChange> dry { { "Blend", 0, 0 }, { "Auto Gain", 0, 0 }, { "Input Trim", 1.0 / 3, 0 }, { "Output Trim", 2.0 / 3, 0 } };   // 0 dB
    constexpr int n = 8192;
    const auto still = host.render (dry, {}, n, 512);
    auto firstChange = [&] (const std::vector<float>& x) { for (int i = 0; i < (int) x.size(); ++i) if (std::abs (x[(size_t) i] - still[(size_t) i]) > 1.0e-6f) return i; return -1; };
    for (int block : { 512, 2048 })
        for (int at : { 0, 1, 16, 32, 129, 256, 385, 511 })
        {
            const int out = firstChange (host.render (dry, { { "Output Trim", 1.0, at } }, n, block));
            const int in = firstChange (host.render (dry, { { "Input Trim", 1.0, at } }, n, block)) - host.latency;
            const auto text = "CLAP event at sample " + juce::String (at) + " of " + juce::String (block) + ": Output heard from " + juce::String (out) + ", Input from " + juce::String (in) + " (+ latency)";
            CHECK (out >= at && out <= at + 1 && in >= at && in <= at + 1, text.toRawUTF8());
        }

    // Two values for the same sample: the last one counts.
    for (int at : { 0, 17, 511 })
        for (double last : { 0.9, 0.4 })
        {
            const auto both = host.render (dry, { { "Output Trim", 1.3 - last, at }, { "Output Trim", last, at } }, n, 512); const auto r = host.right;
            const auto alone = host.render (dry, { { "Output Trim", last, at } }, n, 512);
            const double d = apart (both, r, alone, host.right);
            const auto text = "CLAP, two Output values at sample " + juce::String (at) + ": as the last one (" + juce::String (last, 1) + ") alone, difference " + juce::String (d, 1) + " dBFS";
            CHECK (d <= -200.0 && firstChange (alone) >= at, text.toRawUTF8());
        }

    // The block size must not matter, for each control alone and for several lanes with times of their own, some of
    // them equal. With music-like sound and everything on that has a memory; Match has a test of its own (matchBlocks).
    auto wet = dry; wet[0].value = 1;
    for (auto& c : std::vector<TimedChange> { { "Red On", 1, 0 }, { "Blue On", 1, 0 }, { "Crystal Drive", 1, 0 }, { "Red", 0.5, 0 }, { "Blue", 0.5, 0 }, { "Drive", 0.3, 0 }, { "Calibration", 0.5, 0 },
                                             { "Bias Memory", 1, 0 }, { "Channel Tolerance", 1, 0 }, { "Depth", 1, 0 }, { "Oversampling", 0.5, 0 } }) wet.push_back (c);
    std::vector<TimedChange> dense; for (int i = 0; i < 2000; ++i) dense.push_back ({ "Red", (i % 2 ? 26 : 27) / 30.0, 130 + i });   // Red moves in 30 steps
    const struct { const char* name; std::vector<TimedChange> changes; } lanes[] {
        { "nothing", {} },
        { "Red", { { "Red", 0.9, 130 }, { "Red", 0.2, 1025 }, { "Red", 0.7, 1033 } } },
        { "Red, a change on every sample,", dense },
        { "Blue", { { "Blue", 0.9, 130 }, { "Blue", 0.2, 1025 } } },
        { "Drive", { { "Drive", 0.8, 131 }, { "Drive", 0.1, 1023 } } },
        { "Depth", { { "Depth", 0, 777 }, { "Depth", 1, 3001 } } },
        { "Bias Memory", { { "Bias Memory", 0, 777 } } },
        { "Channel Tolerance", { { "Channel Tolerance", 0, 777 } } },
        { "Oversampling", { { "Oversampling", 0, 777 }, { "Red", 0.9, 1500 } } },
        { "several", { { "Output Trim", 0.5, 3 }, { "Input Trim", 0.45, 3 }, { "Red", 0.9, 130 }, { "Output Trim", 0.7, 131 }, { "Input Trim", 0.3, 777 }, { "Drive", 0.8, 1023 }, { "Blend", 0.7, 1024 },
                       { "Red", 0.2, 1025 }, { "Output Trim", 0.6, 2047 }, { "Input Trim", 0.4, 2049 }, { "Calibration", 0.7, 3001 } } } };
    const struct { const char* name; std::vector<int> sizes; } cuts[] { { "1000", { 1000 } }, { "512", { 512 } }, { "37", { 37 } }, { "irregular", { 1, 300, 7, 64, 511, 129, 2048, 93 } } };
    host.program = true;
    for (auto& lane : lanes)
    {
        const auto whole = host.render (wet, lane.changes, n, 2048); const auto r = host.right;
        for (auto& cut : cuts)
        {
            const auto other = host.render (wet, lane.changes, n, cut.sizes);
            const double d = apart (whole, r, other, host.right);
            const auto text = "CLAP, " + juce::String (lane.name) + " moving, blocks of " + cut.name + " as of 2048: largest difference " + juce::String (d, 1) + " dBFS";
            CHECK (d < -120.0, text.toRawUTF8());
        }
    }
    // Changes in quick succession must not make the glide faster: Red from 15 to 27, and to 26 and 27 in turn.
    {
        const auto start = host.render (wet, {}, n, 512); auto r = host.right;
        const auto once = host.render (wet, { { "Red", 0.9, 130 } }, n, 512); const auto r1 = host.right;
        const double change = apart (start, r, once, r1);
        const auto often = host.render (wet, dense, n, 512);
        auto early = [&] (const std::vector<float>& x) { return std::vector<float> (x.begin(), x.begin() + host.latency + 130 + 1500); };
        const double d = apart (early (once), early (r1), early (often), early (host.right));
        const auto text = "CLAP, Red changed on every sample glides as fast as with one change: difference " + juce::String (d - change, 1) + " dB re the change itself";
        CHECK (d - change < -12.0, text.toRawUTF8());
    }
    host.program = false;

    // Auto Gain on: both trims move in one host block at different samples. The Output Trim must end up where the
    // host put it, as when both arrive at the same sample. Dry, so opposite moves leave the level as it was.
    auto linked = dry; linked[1].value = 1;
    for (double in : { 6.0, -6.0 })
        for (bool outputFirst : { true, false })
        {
            const TimedChange i { "Input Trim", (in + 12) / 36, outputFirst ? 900 : 100 }, o { "Output Trim", (24 - in) / 36, outputFirst ? 100 : 900 };
            const auto x = host.render (linked, outputFirst ? std::vector<TimedChange> { o, i } : std::vector<TimedChange> { i, o }, 16384, 1024);
            auto level = [] (const float* y) { double e = 0; for (int k = 0; k < 2048; ++k) e += (double) y[k] * y[k]; return 10 * std::log10 (e / 2048 / 0.005 + 1e-30); };
            double v = 0; const auto info = host.find ("Output Trim");
            const auto end = level (x.data() + 14336);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            host.prm->get_value (host.pl, info.id, &v); v = 36 * (v - info.min_value) / (info.max_value - info.min_value) - 24;
            const auto text = "CLAP Auto Gain, Input " + juce::String (in, 0) + " at " + juce::String (i.at) + " and Output " + juce::String (-in, 0) + " at " + juce::String (o.at) + " of one block: level "
                + juce::String (end, 2) + " dB, Output reads " + juce::String (v, 1);
            CHECK (std::abs (end) < 0.05 && std::abs (v + in) < 0.05, text.toRawUTF8());
        }
}

// Loudness Match must not depend on the block size: the same sound with the same changes at the same samples,
// played from the start in blocks of any size. Peak difference, and the RMS of the difference re the sound.
static void matchBlocks (ClapDriver& host, int rate)
{
    auto at = [rate] (double seconds) { return (int) (seconds * rate) + 130; };
    // Everything on that has a memory, and Match with work to do: it has to undo the trims
    const std::vector<TimedChange> settings { { "Red On", 1, 0 }, { "Blue On", 1, 0 }, { "Crystal Drive", 1, 0 }, { "Red", 0.5, 0 }, { "Blue", 0.5, 0 }, { "Drive", 0.3, 0 }, { "Calibration", 0.5, 0 }, { "Blend", 1, 0 },
        { "Bias Memory", 1, 0 }, { "Channel Tolerance", 1, 0 }, { "Depth", 1, 0 }, { "Oversampling", 0.5, 0 }, { "Auto Gain", 0, 0 }, { "Input Trim", 0.45, 0 }, { "Output Trim", 0.6, 0 } };
    auto several = [&] (double start)
    {
        const int s = at (start);
        return std::vector<TimedChange> { { "Output Trim", 0.5, s }, { "Input Trim", 0.45, s }, { "Red", 0.9, s + 130 }, { "Output Trim", 0.7, s + 131 }, { "Input Trim", 0.3, s + 777 }, { "Drive", 0.8, s + 1023 },
            { "Blend", 0.7, s + 1024 }, { "Red", 0.2, s + 1025 }, { "Output Trim", 0.6, s + 2047 }, { "Input Trim", 0.4, s + 2049 }, { "Calibration", 0.7, s + 3001 } };
    };
    auto level = [] (double t) { return std::fmod (t, 0.1875) >= 0.0625 && std::fmod (t, 0.1875) < 0.125 ? 0.15 : 0.6; };
    const struct { const char* name; double seconds, from; std::vector<TimedChange> changes; std::function<double (double)> level; } cases[] {   // compared from `from` on
        { "from the start, nothing moving", 1.0, 0, {}, level },
        { "several controls after 0.35 s", 0.6, 0.35, several (0.35), level },
        { "several controls after 5 s", 5.3, 5.0, several (5.0), level },
        { "sudden level changes", 2.5, 0, {}, [] (double t) { return t < 0.7 ? 0.05 : t < 1.3 ? 0.9 : t < 1.9 ? 0.02 : 0.6; } },
        { "silence and back", 3.0, 0, {}, [] (double t) { return t < 0.5 ? 0.3 : t < 2.0 ? 0.0 : 0.6; } },
        { "Match switched on", 1.2, 0, { { "Loudness Match", 0, 0 }, { "Loudness Match", 1, at (0.5) } }, level } };
    const struct { const char* name; std::vector<int> sizes; } cuts[] { { "37", { 37 } }, { "512", { 512 } }, { "1000", { 1000 } }, { "irregular", { 1, 300, 7, 64, 511, 129, 2048, 93 } } };
    double worst[2][2] { { -200, -200 }, { -200, -200 } };
    for (bool match : { false, true })
        for (auto& c : cases)
        {
            if (! match && std::strcmp (c.name, "Match switched on") == 0) continue;
            auto set = settings; set.push_back ({ "Loudness Match", match ? 1.0 : 0.0, 0 });
            Stereo in, whole, cut;
            for (size_t ch = 0; ch < 2; ++ch)
                for (int i = 0; i < (int) (c.seconds * rate); ++i)
                    in[ch].push_back ((float) (c.level ((double) i / rate) * ClapDriver::music ((double) i / rate, ch)));
            host.play (rate, set, c.changes, in, whole, 0, { 2048 });
            for (auto& pattern : cuts)
            {
                host.play (rate, set, c.changes, in, cut, 0, pattern.sizes);
                double peak = 0, diff = 0, sound = 0;
                for (size_t ch = 0; ch < 2; ++ch)
                    for (size_t i = (size_t) (c.from * rate); i < in[0].size(); ++i)
                    {
                        const double d = (double) cut[ch][i] - whole[ch][i];
                        peak = std::max (peak, std::abs (d)); diff += d * d; sound += (double) whole[ch][i] * whole[ch][i];
                    }
                const double db = juce::Decibels::gainToDecibels (peak, -200.0), rms = 10 * std::log10 (diff / std::max (sound, 1.0e-30) + 1.0e-20);
                const auto text = "Match " + juce::String (match ? "on, " : "off, ") + juce::String (rate) + " Hz, " + c.name + ", blocks of " + pattern.name + " as of 2048: peak " + juce::String (db, 1) + " dBFS, RMS " + juce::String (rms, 1) + " dB re the sound";
                CHECK (sound > 0 && db < -120.0 && rms < -120.0, text.toRawUTF8());
                worst[match][0] = std::max (worst[match][0], db); worst[match][1] = std::max (worst[match][1], rms);
            }
        }
    std::printf ("  Worst at %d Hz, blocks: Match off %.1f dBFS peak, %.1f dB RMS; on %.1f, %.1f\n", rate, worst[0][0], worst[0][1], worst[1][0], worst[1][1]);
}

// Match switched on and off while it works. It is the last stage and goes on measuring while it is off, so switching
// must give off + fade * (on - off), sample by sample, with the sound of Match off and on throughout and a fade that is
// worked out here from the event times alone: 200 ms from wherever it is. So a jump, a fade that starts at the wrong
// sample or a history lost by switching shows up. And all of it must be the same in blocks of any size.
static void matchSwitching (ClapDriver& host, int rate)
{
    using Changes = std::vector<TimedChange>;
    auto at = [rate] (double seconds) { return (int) std::lround (seconds * rate); };
    const int step = juce::roundToInt (0.005 * rate);   // Match's own steps, counted from the start
    // As in matchBlocks, but with Input up by 9 dB, so that Match has a lot to take back
    const Changes settings { { "Red On", 1, 0 }, { "Blue On", 1, 0 }, { "Crystal Drive", 1, 0 }, { "Red", 0.5, 0 }, { "Blue", 0.5, 0 }, { "Drive", 0.3, 0 }, { "Calibration", 0.5, 0 }, { "Blend", 1, 0 },
        { "Bias Memory", 1, 0 }, { "Channel Tolerance", 1, 0 }, { "Depth", 1, 0 }, { "Oversampling", 0.5, 0 }, { "Auto Gain", 0, 0 }, { "Input Trim", 21.0 / 36, 0 }, { "Output Trim", 0.6, 0 } };
    // One passage of music with three gaps and everything that happens in it, part by part. At 14 s the averages are 99 % full.
    auto level = [] (double t) { return (t >= 2 && t < 4) || (t >= 5 && t < 6) || (t >= 7 && t < 8) ? 0.0 : std::fmod (t, 0.1875) >= 0.0625 && std::fmod (t, 0.1875) < 0.125 ? 0.15 : 0.6; };
    { Stereo none { std::vector<float> (64), std::vector<float> (64) }, out; host.play (rate, settings, {}, none, out, 0, { 64 }); }   // only to read the latency
    const int late = host.latency, bar = at (15.0) / 2048 * 2048, k = at (15.5) / step;
    struct Part { const char* name; int from; std::vector<int> times; Changes others {}; };   // every time switches Match over
    std::vector<int> edges; for (int i = 0; i < 6; ++i) edges.push_back ((k + 45 * i) * step + i % 3 - 1);   // both ways, 225 ms apart
    const std::vector<Part> parts {
        { "off while the correction moves, and on", 0, { at (0.304), at (0.7) }, { { "Output Trim", 0.3, at (0.3) } } },
        { "off and on in silence", at (2), { at (2.5), at (3.5) } },
        { "off and on as the sound returns", at (5), { at (6) + late - at (0.01), at (6) + late + 3 } },
        { "off, and on as the sound returns", at (7), { at (7.2), at (8) + late + 3 } },
        { "off after 14 s, and on", at (14), { at (14) + 77, at (14.3) + 5 } },
        { "over and back before the fade is done", at (14.6), { at (14.6) + 77, at (14.66) + 77, at (14.69) + 77, at (14.8) + 77 } },
        { "six times in one block of 2048", bar, { bar + 10, bar + 11, bar + 300, bar + 1037, bar + 1900, bar + 2040 } },
        { "a sample before the end of a step, at it and a sample after", edges[0], edges },
        { "with Input, Output and Drive at the same sample", at (17), { at (17) + 77, at (17.07) + 77 },
            { { "Input Trim", 0.3, at (17) + 77 }, { "Output Trim", 0.5, at (17) + 77 }, { "Drive", 0.9, at (17) + 77 }, { "Input Trim", 0.5, at (17.07) + 77 }, { "Output Trim", 0.4, at (17.07) + 77 }, { "Drive", 0.1, at (17.07) + 77 } } } };
    Changes others, changes; std::vector<int> times;
    for (auto& p : parts)
    {
        others.insert (others.end(), p.others.begin(), p.others.end());
        for (int t : p.times) { changes.push_back ({ "Loudness Match", times.size() % 2 ? 1.0 : 0.0, t }); times.push_back (t); }
    }
    changes.insert (changes.end(), others.begin(), others.end());
    std::stable_sort (changes.begin(), changes.end(), [] (auto& a, auto& b) { return a.at < b.at; });
    Stereo in, off, on, whole, cut;
    for (size_t ch = 0; ch < 2; ++ch)
        for (int i = 0; i < at (17.5); ++i)
            in[ch].push_back ((float) (level ((double) i / rate) * ClapDriver::music ((double) i / rate, ch)));
    auto with = [&] (bool match) { auto x = settings; x.push_back ({ "Loudness Match", match ? 1.0 : 0.0, 0 }); return x; };
    host.play (rate, with (false), others, in, off, 0, { 2048 });
    host.play (rate, with (true), others, in, on, 0, { 2048 });
    // What it must be. Match starts switched on.
    std::array<std::vector<double>, 2> ideal;
    const int length = (int) std::floor (0.2 * rate);
    double from = 1, to = 1; int done = length; size_t next = 0;
    for (size_t i = 0; i < in[0].size(); ++i)
    {
        if (next < times.size() && times[next] == (int) i) { from += (to - from) * done / length; to = 1 - to; done = 0; ++next; }
        if (done < length) ++done;
        for (size_t ch = 0; ch < 2; ++ch) ideal[ch].push_back (off[ch][i] + (from + (to - from) * done / length) * ((double) on[ch][i] - off[ch][i]));
    }
    CHECK (next == times.size() && std::is_sorted (times.begin(), times.end()), "Match switched at every time");
    auto db = [] (double x) { return juce::Decibels::gainToDecibels (x, -200.0); };
    const struct { const char* name; std::vector<int> sizes; } cuts[] { { "2048", { 2048 } }, { "37", { 37 } }, { "512", { 512 } }, { "1000", { 1000 } }, { "irregular", { 1, 300, 7, 64, 511, 129, 2048, 93 } } };
    double worstPeak = -200, worstRms = -200, worstFade = -200, worstJump = -200;
    for (auto& pattern : cuts)
    {
        host.play (rate, with (true), changes, in, cut, 0, pattern.sizes);
        if (&pattern == cuts) whole = cut;
        for (size_t p = 0; p < parts.size(); ++p)
        {
            const size_t start = (size_t) parts[p].from, end = p + 1 < parts.size() ? (size_t) parts[p + 1].from : in[0].size();
            double peak = 0, diff = 0, sound = 0, loudest = 0, fade = 0, jump = 0, correction = 0;
            for (size_t ch = 0; ch < 2; ++ch)
                for (size_t i = start; i < end; ++i)
                {
                    const double d = (double) cut[ch][i] - whole[ch][i], e = cut[ch][i] - ideal[ch][i];
                    peak = std::max (peak, std::abs (d)); diff += d * d; sound += (double) whole[ch][i] * whole[ch][i]; loudest = std::max (loudest, std::abs ((double) whole[ch][i]));
                    fade = std::max (fade, std::abs (e)); correction = std::max (correction, std::abs ((double) on[ch][i] - off[ch][i]));
                    if (i > start) jump = std::max (jump, std::abs (e - (cut[ch][i - 1] - ideal[ch][i - 1])));
                }
            const double rms = 10 * std::log10 (diff / std::max (sound, 1.0e-30) + 1.0e-20);
            worstPeak = std::max (worstPeak, db (peak)); worstRms = std::max (worstRms, rms); worstFade = std::max (worstFade, db (fade)); worstJump = std::max (worstJump, db (jump));
            const auto text = "Match switched " + juce::String (parts[p].name) + ", " + juce::String (rate) + " Hz, blocks of " + pattern.name + ": as of 2048 within " + juce::String (db (peak), 1) + " dBFS, RMS " + juce::String (rms, 1)
                + " dB re the sound; from the ideal fade " + juce::String (db (fade), 1) + " dBFS, largest jump " + juce::String (db (jump), 1) + " (sound up to " + juce::String (db (loudest), 1) + ")";
            CHECK (correction > 0.01 && db (peak) < -120.0 && rms < -120.0 && db (fade) < -120.0, text.toRawUTF8());
        }
    }
    std::printf ("  Worst at %d Hz, Match switched: blocks %.1f dBFS peak, %.1f dB RMS; ideal fade %.1f dBFS, jump %.1f\n", rate, worstPeak, worstRms, worstFade, worstJump);
}

// The size of the correction over time, at any rate: a steady tone, untouched but for the Output Trim, which Match has to take
// back. The gain must follow two averages with a time constant of 3 s, go to 12 dB at most and survive silence.
static void matchOverTime (ClapDriver& host, int rate)
{
    auto at = [rate] (double seconds) { return (int) std::lround (seconds * rate); };
    const std::vector<TimedChange> dry { { "Blend", 0, 0 }, { "Auto Gain", 0, 0 }, { "Mono", 0, 0 }, { "Red On", 0, 0 }, { "Blue On", 0, 0 }, { "Crystal Drive", 0, 0 }, { "Oversampling", 0, 0 },
        { "Input Trim", 1.0 / 3, 0 }, { "Output Trim", 2.0 / 3, 0 } };   // 0 dB
    const struct { double until, in, out; } parts[] { { 6, 0.5, 0 }, { 11, 0.5, 6 }, { 14, 0, 6 }, { 18, 0.25, 6 }, { 30, 0.25, -24 } };   // amplitude of the input, Output Trim in dB
    std::vector<TimedChange> moves; for (auto& p : parts) if (&p != parts) moves.push_back ({ "Output Trim", (p.out + 24) / 36, at ((&p)[-1].until) });
    Stereo in, off, on;
    for (auto& c : in) c.reserve ((size_t) at (30));
    for (int i = 0; i < at (30); ++i)
    {
        const double t = (double) i / rate; size_t p = 0; while (t >= parts[p].until) ++p;
        for (auto& c : in) c.push_back ((float) (parts[p].in * std::sin (juce::MathConstants<double>::twoPi * 1000 * t)));
    }
    auto with = [&] (double match) { auto x = dry; x.push_back ({ "Loudness Match", match, 0 }); return x; };
    host.play (rate, with (0), moves, in, off, 0, { 512 });
    host.play (rate, with (1), moves, in, on, 0, { 512 });
    // The averages, as formulas. The sound comes out later than the input by the latency, the Output Trim acts at once.
    const double late = (double) host.latency / rate;
    auto expected = [&] (double t)
    {
        double a = 0, b = 0;
        for (double x = 0; x < t; x += 0.001)
        {
            auto part = [&] (double y) { size_t p = 0; while (p < 4 && y >= parts[p].until) ++p; return p; };
            const size_t p = part (x);
            const double power = x < late ? 0.0 : std::pow (parts[part (x - late)].in, 2), share = 1 - std::exp (-0.001 / 3);
            const double out = p == 0 ? 0.0 : parts[p].out + (parts[p - 1].out - parts[p].out) * std::max (0.0, 1 - (x - parts[p - 1].until) / 0.03);   // it glides for 30 ms
            a += share * (power - a); b += share * (power * std::pow (10.0, out / 10) - b);
        }
        return juce::jlimit (-20 * std::log10 (4.0), 20 * std::log10 (4.0), 10 * std::log10 (a / b));
    };
    double worst = 0;
    for (double t : { 0.2, 1.0, 5.9, 6.1, 6.5, 8.0, 10.9, 14.2, 16.0, 17.9, 18.5, 20.0, 29.9 })
    {
        double x = 0, y = 0;
        for (int i = at (t); i < at (t) + at (0.02); ++i) { x += (double) off[0][(size_t) i] * off[0][(size_t) i]; y += (double) on[0][(size_t) i] * on[0][(size_t) i]; }
        const double gain = 10 * std::log10 (y / x), d = gain - expected (t + 0.0075);
        worst = std::max (worst, std::abs (d));
        const auto text = "Match over time, " + juce::String (rate) + " Hz, after " + juce::String (t, 1) + " s: " + juce::String (gain, 3) + " dB, " + juce::String (d, 3) + " from the formula";
        CHECK (std::abs (d) < 0.03, text.toRawUTF8());
    }
    std::printf ("  Worst at %d Hz, Match over time: %.4f dB from the formula\n", rate, worst);
}

// A reset in the middle of everything, and settings loaded from a saved state, must play like a fresh start.
static void matchAfresh (ClapDriver& host, int rate)
{
    const std::vector<TimedChange> settings { { "Red On", 1, 0 }, { "Blue On", 1, 0 }, { "Red", 0.5, 0 }, { "Blue", 0.5, 0 }, { "Drive", 0.3, 0 }, { "Crystal Drive", 1, 0 }, { "Blend", 1, 0 }, { "Bias Memory", 1, 0 },
        { "Depth", 1, 0 }, { "Oversampling", 0.5, 0 }, { "Auto Gain", 0, 0 }, { "Input Trim", 0.55, 0 }, { "Output Trim", 0.6, 0 }, { "Loudness Match", 1, 0 } };
    const int half = (int) (1.0 * rate) / 512 * 512;
    Stereo once, twice, fresh, again;
    for (size_t ch = 0; ch < 2; ++ch)
    {
        for (int i = 0; i < half; ++i) once[ch].push_back ((float) (0.6 * ClapDriver::music ((double) i / rate, ch)));
        twice[ch] = once[ch]; twice[ch].insert (twice[ch].end(), once[ch].begin(), once[ch].end());
    }
    host.play (rate, settings, {}, once, fresh, 0, { 512 });
    auto same = [&] (const Stereo& x, size_t from) { for (size_t ch = 0; ch < 2; ++ch) for (size_t i = 0; i < fresh[ch].size(); ++i) if (x[ch][from + i] != fresh[ch][i]) return false; return true; };
    host.resetAt = half;
    host.play (rate, settings, { { "Loudness Match", 0, half / 2 }, { "Loudness Match", 1, half - 1000 } }, twice, again, 0, { 512 });
    host.resetAt = -1;
    CHECK (same (again, (size_t) half), ("Match, " + juce::String (rate) + " Hz: after a reset in the middle of a fade as after a fresh start").toRawUTF8());

    auto* st = (const clap_plugin_state_t*) host.pl->get_extension (host.pl, CLAP_EXT_STATE);
    std::vector<uint8_t> blob; size_t pos = 0;
    clap_ostream_t os {}; os.ctx = &blob;
    os.write = [] (const clap_ostream_t* o, const void* x, uint64_t n) -> int64_t { auto* v = (std::vector<uint8_t>*) o->ctx; v->insert (v->end(), (const uint8_t*) x, (const uint8_t*) x + n); return (int64_t) n; };
    struct Reader { std::vector<uint8_t>& data; size_t& pos; } reader { blob, pos };
    clap_istream_t is {}; is.ctx = &reader;
    is.read = [] (const clap_istream_t* i, void* x, uint64_t n) -> int64_t { auto& r = *(Reader*) i->ctx; const size_t m = std::min<size_t> (n, r.data.size() - r.pos); std::memcpy (x, r.data.data() + r.pos, m); r.pos += m; return (int64_t) m; };
    const bool saved = st && st->save (host.pl, &os);
    auto other = settings; for (auto& c : other) c.value = c.value == 1 ? 0 : 0.8;
    host.play (rate, other, {}, once, again, 0, { 512 });
    const bool changed = ! same (again, 0);
    const bool loaded = saved && st->load (host.pl, &is);
    host.play (rate, {}, {}, once, again, 0, { 512 });
    CHECK (changed && loaded && same (again, 0), ("Match, " + juce::String (rate) + " Hz: settings from a saved state play as when they were saved").toRawUTF8());
}

// The names and values (0 to 1) of every control, far from each other, and what the host test's settings are replaced by
static std::vector<TimedChange> startSettings (bool wanted)
{
    const double w = wanted ? 1.0 : 0.0, o = 1.0 - w;
    return { { "Auto Gain", 0, 0 }, { "Input Trim", 0.55 * w + 0.2 * o, 0 }, { "Output Trim", 0.8 * w + 0.4 * o, 0 }, { "Blend", 0.7 * w + 0.35 * o, 0 }, { "Mono", o, 0 },
             { "Calibration", 0.6 * w + 0.3 * o, 0 }, { "Red On", 1, 0 }, { "Blue On", w, 0 }, { "Link Red/Blue", 0, 0 }, { "Red", 0.9 * w + 0.3 * o, 0 }, { "Blue", 0.8 * w + 0.2 * o, 0 },
             { "Drive", 0.7 * w + 0.4 * o, 0 }, { "Crystal Drive", w, 0 }, { "Depth", w, 0 }, { "Bias Memory", w, 0 }, { "Channel Tolerance", w, 0 }, { "Loudness Match", w, 0 }, { "Oversampling", 0.5 * w, 0 } };
}
// The first sample is as loud as the rest: a knock on top of bass, mids and highs, left and right apart.
static Stereo startSound (int rate)
{
    Stereo in;
    for (size_t c = 0; c < 2; ++c)
        for (int i = 0; i < rate / 2; ++i)
            in[c].push_back ((float) (0.5 * ClapDriver::music ((double) i / rate + 0.0031, c) + (i < rate / 2000 ? 0.3 : 0.0)));
    return in;
}

// Settings that arrive after activating, but before the first sample, count from the first sample. Later ones glide.
static void startClap (ClapDriver& host)
{
    using Arrive = ClapDriver::Arrive;
    const auto wanted = startSettings (true), other = startSettings (false);
    auto later = [&] (int at) { auto c = wanted; for (auto& x : c) x.at = at; return c; };
    for (int rate : { 48000, 44100, 96000, 192000 })
    {
        const auto in = startSound (rate);
        Stereo early, late;
        auto peak = [&] (const Stereo& a, const Stereo& b) { return apart (a[0], a[1], b[0], b[1]); };
        host.arrive = Arrive::early; host.other.clear();
        host.play (rate, wanted, {}, in, early, 0, { 512 });
        host.save();
        host.other = other;
        for (auto [way, name] : { std::pair { Arrive::state, "state loaded" }, { Arrive::flush, "flushed" }, { Arrive::sample0, "events at sample 0" }, { Arrive::emptyCall, "call without audio" } })
        {
            host.arrive = way;
            host.play (rate, wanted, {}, in, late, 0, { 512 });
            CHECK (late == early, (juce::String (rate) + " Hz, " + name + ": the same from the first sample (" + juce::String (peak (late, early), 1) + " dBFS)").toRawUTF8());
        }
        if (rate != 48000) continue;
        {   // of several values at sample 0, the last counts
            auto twice = other; twice.insert (twice.end(), wanted.begin(), wanted.end());
            host.arrive = Arrive::sample0;
            host.play (rate, twice, {}, in, late, 0, { 512 });
            CHECK (late == early, "two values at sample 0: the last counts, from the first sample");
        }
        host.arrive = Arrive::early;
        for (int at : { 1, 300, 5000 })
        {
            Stereo whole, pieces;
            host.play (rate, other, later (at), in, whole, 0, { 512 });
            host.play (rate, other, later (at), in, pieces, 0, { 37, 1, 2048 });
            const double blocks = peak (whole, pieces), jump = peak (whole, early);
            CHECK (blocks <= -120.0, (juce::String ("events at sample ") + juce::String (at) + ": the same in other blocks (" + juce::String (blocks, 1) + " dBFS)").toRawUTF8());
            CHECK (jump > -20.0, (juce::String ("events at sample ") + juce::String (at) + ": they glide, and nothing starts early (" + juce::String (jump, 1) + " dBFS from the start)").toRawUTF8());
        }
    }
}

// The same with the VST3, through JUCE's host: the state, or the controls, arrive after preparing.
static int startVst3 (const juce::String& path)
{
    juce::ScopedJuceInitialiser_GUI init;
    juce::VST3PluginFormat fmt;
    juce::OwnedArray<juce::PluginDescription> found;
    fmt.findAllTypesForFile (found, path);
    CHECK (found.size() == 1, "VST3 bundle exposes one plugin");
    if (found.isEmpty()) return 1;
    auto create = [&]
    {
        juce::String error;
        auto p = fmt.createInstanceFromDescription (*found[0], 48000.0, 512, error);
        if (p == nullptr) CHECK (false, "instantiates");
        return p;
    };
    auto set = [] (juce::AudioPluginInstance& p, const std::vector<TimedChange>& values)
    {
        for (auto& v : values)
            for (auto* q : p.getParameters())
                if (q->getName (64) == v.name) q->setValueNotifyingHost ((float) v.value);
    };
    const auto wanted = startSettings (true), other = startSettings (false);
    juce::MemoryBlock states[2];
    for (int i = 0; i < 2; ++i)
    {
        auto p = create(); if (! p) return 1;
        p->setPlayConfigDetails (2, 2, 48000, 512); p->prepareToPlay (48000, 512);
        set (*p, i == 0 ? wanted : other);
        juce::AudioBuffer<float> b (2, 512); b.clear(); juce::MidiBuffer midi; p->processBlock (b, midi);   // takes the values in
        p->getStateInformation (states[i]);
    }
    for (int rate : { 48000, 44100, 96000 })
    {
        const auto in = startSound (rate);
        auto play = [&] (juce::AudioPluginInstance& p)
        {
            Stereo out; juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer midi;
            for (int i = 0; i + 512 <= (int) in[0].size(); i += 512)
            {
                for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, in[(size_t) c].data() + i, 512);
                p.processBlock (b, midi);
                for (int c = 0; c < 2; ++c) out[(size_t) c].insert (out[(size_t) c].end(), b.getReadPointer (c), b.getReadPointer (c) + 512);
            }
            return out;
        };
        Stereo early;
        for (int way = 0; way < 4; ++way)   // before preparing; then after it: the state, the controls, the state after playing and a reset
        {
            auto p = create(); if (! p) return 1;
            const auto& first = states[way == 0 ? 0 : 1];
            p->setStateInformation (first.getData(), (int) first.getSize());
            p->setNonRealtime (way == 2);
            p->setPlayConfigDetails (2, 2, rate, 512); p->prepareToPlay (rate, 512);
            if (way == 3) { play (*p); p->reset(); }
            if (way == 2) set (*p, wanted); else if (way != 0) p->setStateInformation (states[0].getData(), (int) states[0].getSize());
            const auto out = play (*p);
            p->releaseResources();
            if (way == 0) { early = out; continue; }
            const char* names[] { "", "state loaded", "controls set, offline", "state loaded after a reset" };
            CHECK (out == early, (juce::String (rate) + " Hz, " + names[way] + ": the same from the first sample (" + juce::String (apart (out[0], out[1], early[0], early[1]), 1) + " dBFS)").toRawUTF8());
        }
    }
    return 0;
}

static int testClap (const char* path)
{
    static juce::DynamicLibrary lib;   // stays loaded until the end
    const bool loaded = lib.open (juce::String::fromUTF8 (path));
    CHECK (loaded, "CLAP binary loads");
    if (! loaded) return 1;
    auto* entry = (const clap_plugin_entry_t*) lib.getFunction ("clap_entry");
    CHECK (entry != nullptr, "exports clap_entry");
    if (! entry) return 1;
    std::printf ("  CLAP version %u.%u.%u\n", entry->clap_version.major, entry->clap_version.minor, entry->clap_version.revision);
    CHECK (entry->init (path), "entry init");
    auto* fac = (const clap_plugin_factory_t*) entry->get_factory (CLAP_PLUGIN_FACTORY_ID);
    CHECK (fac && fac->get_plugin_count (fac) == 1, "factory exposes one plugin");
    if (! fac) return 1;
    auto* d = fac->get_plugin_descriptor (fac, 0);
    std::printf ("  id '%s', name '%s', vendor '%s', version '%s'\n", d->id, d->name, d->vendor, d->version);
    CHECK (std::string (d->id) == EBURKLANGTX_PLUGIN_ID, "plugin id");
    CHECK (d->version && std::string (d->version) == (capture ? "2.3.3" : EBURKLANGTX_VERSION), "CLAP version matches build");

    struct Callbacks { int restarts = 0, changes = 0; bool pending = false; } callbacks;
    clap_host_t host {};
    host.host_data = &callbacks;
    host.clap_version = CLAP_VERSION; host.name = "EburklangHostTest"; host.vendor = "test"; host.url = ""; host.version = "1";
    host.get_extension = [] (const clap_host_t*, const char* id) -> const void*
    {
        static const clap_host_latency_t latency {
            [] (const clap_host_t* h) { ++static_cast<Callbacks*> (h->host_data)->changes; }
        };
        return std::strcmp (id, CLAP_EXT_LATENCY) == 0 ? &latency : nullptr;
    };
    host.request_restart = [] (const clap_host_t* h) { ++static_cast<Callbacks*> (h->host_data)->restarts; };
    host.request_process = [] (const clap_host_t*) {};
    host.request_callback = [] (const clap_host_t* h) { static_cast<Callbacks*> (h->host_data)->pending = true; };

    juce::ScopedJuceInitialiser_GUI init;   // the wrapper expects a message thread
    const clap_plugin_t* pl = fac->create_plugin (fac, &host, d->id);
    CHECK (pl != nullptr, "create_plugin");
    if (! pl) return 1;
    CHECK (pl->init (pl), "plugin init");
    CHECK (pl->activate (pl, 48000.0, 32, 2048), "activate @ 48 kHz");
    CHECK (pl->start_processing (pl), "start_processing");

    auto* lat = (const clap_plugin_latency_t*) pl->get_extension (pl, CLAP_EXT_LATENCY);
    if (lat) std::printf ("  latency %u samples\n", lat->get (pl));
    auto* prm = (const clap_plugin_params_t*) pl->get_extension (pl, CLAP_EXT_PARAMS);
    CHECK (prm && prm->count (pl) == 19, "expected CLAP parameter count");

    if (matchRate > 0 || startOnly)
    {
        ClapDriver driver { pl, prm };
        if (startOnly) startClap (driver); else
        if (matchSwitch) { matchSwitching (driver, matchRate); matchOverTime (driver, matchRate); matchAfresh (driver, matchRate); }
        else matchBlocks (driver, matchRate);
        driver.stop();
        pl->destroy (pl);
        entry->deinit();
        return 0;
    }

    std::vector<float> inL (2048), inR (2048), outL (2048), outR (2048);
    float* ins[2] { inL.data(), inR.data() }; float* outs[2] { outL.data(), outR.data() };
    clap_audio_buffer_t ib {}, ob {};
    ib.data32 = ins; ib.channel_count = 2; ob.data32 = outs; ob.channel_count = 2;
    clap_input_events_t ie {}; ie.size = [] (const clap_input_events_t*) -> uint32_t { return 0; };
    ie.get = [] (const clap_input_events_t*, uint32_t) -> const clap_event_header_t* { return nullptr; };
    clap_output_events_t oe {}; oe.try_push = [] (const clap_output_events_t*, const clap_event_header_t*) { return true; };
    clap_process_t pr {}; pr.frames_count = 2048; pr.audio_inputs = &ib; pr.audio_outputs = &ob;
    pr.audio_inputs_count = 1; pr.audio_outputs_count = 1; pr.in_events = &ie; pr.out_events = &oe; pr.steady_time = -1;
    double maxAbs = 0; bool finite = true;
    for (int b = 0; b < 200; ++b)
    {
        for (int i = 0; i < 2048; ++i) inL[i] = inR[i] = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 100.0 * (b * 2048 + i) / 48000.0);
        pl->process (pl, &pr);
        for (int i = 0; i < 2048; ++i) { finite &= std::isfinite (outL[i]); maxAbs = std::max (maxAbs, (double) std::abs (outL[i])); }
    }
    std::printf ("  output peak %.2f dBFS\n", 20 * std::log10 (std::max (maxAbs, 1e-9)));
    CHECK (finite && maxAbs > 0.1 && maxAbs < 2.0, "processes audio (finite, sane level)");

    auto* st = (const clap_plugin_state_t*) pl->get_extension (pl, CLAP_EXT_STATE);
    CHECK (st != nullptr, "state extension");
    if (st)
    {
        std::vector<uint8_t> blob;
        clap_ostream_t os {}; os.ctx = &blob;
        os.write = [] (const clap_ostream_t* s, const void* buf, uint64_t n) -> int64_t {
            auto* v = (std::vector<uint8_t>*) s->ctx; v->insert (v->end(), (const uint8_t*) buf, (const uint8_t*) buf + n); return (int64_t) n; };
        CHECK (st->save (pl, &os) && ! blob.empty(), "state save");
        struct R { std::vector<uint8_t>* v; size_t pos = 0; } rd { &blob };
        clap_istream_t is {}; is.ctx = &rd;
        is.read = [] (const clap_istream_t* s, void* buf, uint64_t n) -> int64_t {
            auto* r = (R*) s->ctx; const size_t k = std::min<size_t> (n, r->v->size() - r->pos);
            std::memcpy (buf, r->v->data() + r->pos, k); r->pos += k; return (int64_t) k; };
        CHECK (st->load (pl, &is), "state load");
        // A failed load must be visible to the host without mutating the
        // parameter tree. Compare the complete saved bytes after each failure.
        auto rejected = [&] (std::vector<uint8_t> invalid)
        {
            rd = { &invalid, 0 };
            const bool accepted = st->load (pl, &is);
            std::vector<uint8_t> after;
            os.ctx = &after;
            const bool unchanged = st->save (pl, &os) && after == blob;
            os.ctx = &blob;
            rd = { &blob, 0 };
            return ! accepted && unchanged;
        };
        CHECK (rejected ({}), "empty state rejected without changing settings");
        CHECK (rejected (std::vector<uint8_t> (8193, 0xa5)), "invalid binary rejected without changing settings");
        CHECK (rejected (std::vector<uint8_t> (blob.begin(), blob.begin() + blob.size() / 2)),
               "truncated state rejected without changing settings");
        for (const auto* tag : { "DifferentPlugin", "LustreTX" })
        {
            juce::XmlElement xml (tag);
            if (xml.hasTagName ("DifferentPlugin")) xml.createNewChildElement ("PARAM");
            juce::MemoryBlock bytes;
            juce::AudioProcessor::copyXmlToBinary (xml, bytes);
            auto* begin = static_cast<const uint8_t*> (bytes.getData());
            CHECK (rejected (std::vector<uint8_t> (begin, begin + bytes.getSize())),
                   "foreign or empty XML rejected without changing settings");
        }
        CHECK (st->load (pl, &is), "valid state loads again after rejected chunks");
    }
    CHECK (lat && lat->get (pl) == latencyCases[1].normal, "initial CLAP latency");
    if (prm && lat)
    {
        auto send = [&] (const char* name, double value)
        {
            clap_param_info_t info {};
            for (uint32_t i = 0; i < prm->count (pl); ++i)
            {
                if (! prm->get_info (pl, i, &info) || std::strcmp (info.name, name) != 0) continue;
                clap_event_param_value_t event {};
                event.header.size = sizeof (event);
                event.header.type = CLAP_EVENT_PARAM_VALUE;
                event.param_id = info.id;
                event.cookie = info.cookie;
                event.note_id = event.port_index = event.channel = event.key = -1;
                event.value = value;
                clap_input_events_t events {};
                events.ctx = &event;
                events.size = [] (const clap_input_events_t*) -> uint32_t { return 1; };
                events.get = [] (const clap_input_events_t* list, uint32_t) -> const clap_event_header_t*
                {
                    return &static_cast<const clap_event_param_value_t*> (list->ctx)->header;
                };
                prm->flush (pl, &events, &oe);
                return true;
            }
            return false;
        };
        if (fixture != juce::File{} && st)
        {
            if (capture)
            {
                for (const auto& item : std::initializer_list<std::pair<const char*,double>> {
                    {"Red",0.8},{"Blue",0.4},{"Blue On",1.0},{"Drive",0.6},{"Crystal Drive",1.0}})
                {
                    clap_param_info_t info {};
                    for (uint32_t i = 0; i < prm->count (pl); ++i)
                        if (prm->get_info (pl,i,&info) && !std::strcmp (info.name, item.first))
                            CHECK (send (info.name, info.min_value + item.second * (info.max_value-info.min_value)), "set legacy CLAP parameter");
                }
                juce::MemoryBlock saved;
                clap_ostream_t stream {};
                stream.ctx = &saved;
                stream.write = [] (const clap_ostream_t* o, const void* data, uint64_t n) -> int64_t
                { static_cast<juce::MemoryBlock*> (o->ctx)->append (data, n); return (int64_t)n; };
                CHECK (st->save (pl,&stream) && saved.getSize() && fixture.replaceWithData (saved.getData(),saved.getSize()), "save v2 CLAP fixture");
            }
            else
            {
                juce::FileInputStream file (fixture);
                if (!file.openedOk()) return 1;
                clap_istream_t stream {};
                stream.ctx = &file;
                stream.read = [] (const clap_istream_t* o, void* data, uint64_t n) -> int64_t
                { return static_cast<juce::FileInputStream*> (o->ctx)->read (data, (int) std::min<uint64_t> (n, 8192)); };
                CHECK (st->load (pl, &stream), "load v2 CLAP fixture");
            }
            for (const auto& item : std::initializer_list<std::pair<const char*,double>> {
                {"Red",0.8},{"Blue",0.4},{"Blue On",1.0},{"Drive",0.6},{"Crystal Drive",1.0}})
            {
                bool match = false;
                clap_param_info_t info {};
                for (uint32_t i = 0; i < prm->count (pl); ++i)
                    if (prm->get_info (pl,i,&info) && !std::strcmp (info.name, item.first))
                    {
                        double value = 0;
                        match = prm->get_value (pl,info.id,&value)
                             && std::abs ((value-info.min_value)/(info.max_value-info.min_value) - item.second) < 0.0001;
                    }
                CHECK (match, item.first);
            }
            clap_param_info_t info {};
            for (uint32_t i = 0; ! capture && i < prm->count (pl); ++i)   // saved before the Blend Law existed
                if (prm->get_info (pl, i, &info) && ! std::strcmp (info.name, "Blend Law"))
                {
                    double value = -1;
                    CHECK (prm->get_value (pl, info.id, &value) && value == 0.0, "CLAP: an older state keeps the balanced Blend");
                }
        }
        CHECK (send ("Blend", 0), "set CLAP dry path");
        {
            callbacks.changes = callbacks.restarts = 0;
            const auto oldDelay = lat->get (pl);
            CHECK (! send ("Low Latency", 1) && oldDelay == latencyCases[1].normal, "no Low Latency parameter");
            for (const auto& test : latencyCases)
            {
                pl->stop_processing (pl);
                pl->deactivate (pl);
                callbacks.changes = 0;
                if (! pl->activate (pl, test.rate, 32, 2048)) return 1;
                const int delay = test.normal;
                std::printf ("  CLAP %d Hz, expected %d, reported %u samples\n", test.rate, delay, lat->get (pl));
                CHECK (lat->get (pl) == (uint32_t) delay, "CLAP reported delay matches sample rate");
                if (! pl->start_processing (pl)) return 1;
                std::fill (inL.begin(), inL.end(), 0.0f);
                std::fill (inR.begin(), inR.end(), 0.0f);
                inL[0] = inR[0] = 0.25f;
                for (int j = 2048; j <= delay; j += 2048)
                {
                    CHECK (pl->process (pl, &pr) != CLAP_PROCESS_ERROR && isDelayedImpulse (outL.data(), -1)
                           && isDelayedImpulse (outR.data(), -1), "no early CLAP impulse");
                    inL[0] = inR[0] = 0;
                }
                CHECK (pl->process (pl, &pr) != CLAP_PROCESS_ERROR && isDelayedImpulse (outL.data(), delay % 2048)
                       && isDelayedImpulse (outR.data(), delay % 2048), "first CLAP dry impulse on both channels");
            }
        }
    }
    if (prm)
    {
        clap_param_info_t trim[2] {}, info {};   // Output, Input
        for (uint32_t i = 0; i < prm->count (pl); ++i)
            if (prm->get_info (pl, i, &info))
                for (int k = 0; k < 2; ++k)
                    if (std::strcmp (info.name, k ? "Input Trim" : "Output Trim") == 0) trim[k] = info;
        pl->stop_processing (pl);
        pl->deactivate (pl);
        CHECK (trim[0].cookie && trim[1].cookie && pl->activate (pl, 48000.0, 32, 2048) && pl->start_processing (pl), "CLAP trims found");
        fillTone (inL.data(), 2048); fillTone (inR.data(), 2048);
        trimOrder ("CLAP", [&] (const TrimChange& change)
        {
            std::vector<clap_event_param_value_t> list;
            for (auto& c : change)
            {
                const auto& t = trim[c.first ? 1 : 0];
                clap_event_param_value_t e {};
                e.header.size = sizeof (e); e.header.type = CLAP_EVENT_PARAM_VALUE;
                e.param_id = t.id; e.cookie = t.cookie; e.note_id = e.port_index = e.channel = e.key = -1;
                const double norm = c.first ? (c.second + 12.0) / 36.0 : (c.second + 24.0) / 36.0;
                e.value = t.min_value + norm * (t.max_value - t.min_value);
                list.push_back (e);
            }
            clap_input_events_t events {};
            events.ctx = &list;
            events.size = [] (const clap_input_events_t* l) { return (uint32_t) static_cast<const std::vector<clap_event_param_value_t>*> (l->ctx)->size(); };
            events.get = [] (const clap_input_events_t* l, uint32_t i) { return &(*static_cast<const std::vector<clap_event_param_value_t>*> (l->ctx))[i].header; };
            auto call = pr;
            call.in_events = &events;
            pl->process (pl, &call);
            return toneLevel (outL.data(), 2048);
        },
        [&] (bool input)
        {
            const auto& t = trim[input ? 1 : 0];
            double v = 0;
            prm->get_value (pl, t.id, &v);
            return 36.0 * (v - t.min_value) / (t.max_value - t.min_value) - (input ? 12.0 : 24.0);
        });
        ClapDriver driver { pl, prm, latencyCases[1].normal };
        eventTiming (driver);
        driver.stop();
    }
    pl->destroy (pl);
    entry->deinit();
    return 0;
}

int main (int argc, char** argv)
{
    if (argc < 3) { std::printf ("usage: EburklangHostTest vst3|clap <path>\n"); return 2; }
    if (argc == 5)
    {
        capture = std::string (argv[3]) == "capture";
        if (!capture && std::string (argv[3]) != "recall") return 2;
        fixture = juce::File::getCurrentWorkingDirectory().getChildFile (argv[4]);
    }
    std::string kind = argv[1];
    if (kind == "match" || kind == "matchSwitch")
    {
        matchSwitch = kind == "matchSwitch";
        matchRate = argc > 3 ? std::atoi (argv[3]) : 48000;
        kind = "clap";
    }
    if (kind == "start")
    {
        startOnly = true;
        kind = juce::String (argv[2]).contains (".vst3") ? "startVst3" : "clap";
    }
    std::printf ("== %s: %s\n", kind.c_str(), argv[2]);
    if (kind == "startVst3")
    {
        if (startVst3 (argv[2]) != 0 && fails == 0) ++fails;
        std::printf ("%s (%d failures)\n", fails == 0 ? "PASS" : "FAIL", fails);
        return fails == 0 ? 0 : 1;
    }
    if (kind != "vst3" && kind != "clap") return 2;
    const int result = kind == "vst3" ? testVst3 (argv[2]) : testClap (argv[2]);
    if (result != 0 && fails == 0) ++fails;
    std::printf ("%s (%d failures)\n", fails == 0 ? "PASS" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}
