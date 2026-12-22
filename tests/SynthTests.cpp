#include "helpers/test_helpers.h"
#include <PluginProcessor.h>
#include <bridge/UiBridge.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/catch_approx.hpp>

#include "synth/SynthEngine.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <cmath>
#include <vector>

namespace {
    using SynthParams::Mode;
    using SynthParams::SynthSettings;

    // Open filter, flat envelopes, one oscillator playing a plain sine (2-op FM with no
    // modulation): what comes out is the oscillator, easy to measure.
    SynthSettings plainSettings() {
        SynthSettings s;
        s.on = true;
        s.volume = 1.0f;
        s.osc[0].model = 10; // 2-op FM
        s.osc[0].harmonics = 0.5f;
        s.osc[0].timbre = 0.0f; // no modulation: a sine
        s.osc[0].morph = 0.5f;  // no feedback
        s.osc[0].level = 1.0f;
        s.osc[1].level = 0.0f;
        s.cutoff = 20000.0f;
        s.resonance = 0.0f;
        s.drive = 1.0f;
        s.envAmount = 0.0f;
        s.ampEnv = { 0.001f, 0.01f, 1.0f, 0.02f };
        s.filterEnv = { 0.001f, 0.01f, 1.0f, 0.02f };
        s.fx.delayMix = 0.0f; // effects out of the way: the voice tests measure the voice
        s.fx.widenMs = 0.0f;
        s.fx.reverbMix = 0.0f;
        return s;
    }

    // Runs the effects over a mono signal in the engine's 12-sample blocks.
    struct FxRun { std::vector<float> l, r; };
    FxRun runFx (SynthFx& fx, const SynthSettings& s, const std::vector<float>& mono) {
        FxRun out { std::vector<float> (mono.size()), std::vector<float> (mono.size()) };
        for (size_t i = 0; i < mono.size(); i += 12) {
            const int n = (int) std::min<size_t> (12, mono.size() - i);
            fx.process (s, mono.data() + i, out.l.data() + i, out.r.data() + i, n);
        }
        return out;
    }

    std::vector<float> impulse (double seconds) {
        std::vector<float> x ((size_t) (seconds * 48000.0), 0.0f);
        x[0] = 1.0f;
        return x;
    }

    size_t peakIndex (const std::vector<float>& x, size_t from = 0) {
        size_t best = from;
        for (size_t i = from; i < x.size(); ++i)
            if (std::abs (x[i]) > std::abs (x[best])) best = i;
        return best;
    }

    float peak (const std::vector<float>& x) {
        float m = 0.0f;
        for (float v : x) m = std::max (m, std::abs (v));
        return m;
    }

    // Drives an engine block by block; notes go in at the start of the next block.
    struct Rig {
        explicit Rig (double rate = 48000.0, int block = 256) : sampleRate (rate), blockSize (block) {
            engine.prepare (rate, block);
        }

        std::vector<float> render (const SynthSettings& s, double seconds) {
            std::vector<float> out;
            const int total = (int) (seconds * sampleRate);
            juce::AudioBuffer<float> buffer (2, blockSize);
            while ((int) out.size() < total) {
                buffer.clear();
                engine.process (s, buffer, pending);
                pending.clear();
                out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + blockSize);
            }
            out.resize ((size_t) total);
            return out;
        }

        void noteOn (int note) { pending.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0); }
        void noteOff (int note) { pending.addEvent (juce::MidiMessage::noteOff (1, note), 0); }

        double sampleRate;
        int blockSize;
        SynthEngine engine;
        juce::MidiBuffer pending;
    };

    float rms (const std::vector<float>& x, size_t from = 0, size_t to = SIZE_MAX) {
        to = std::min (to, x.size());
        double sum = 0.0;
        for (size_t i = from; i < to; ++i) sum += (double) x[i] * x[i];
        return to > from ? (float) std::sqrt (sum / (double) (to - from)) : 0.0f;
    }

    // Pitch from the spacing of rising zero crossings (interpolated), over the steady middle half.
    // Needs a waveform with one rising crossing per period, like the sine used here.
    double estimateFrequency (const std::vector<float>& x, double sampleRate, double expectedHz) {
        juce::ignoreUnused (expectedHz);
        const size_t start = x.size() / 4, end = x.size() * 3 / 4;
        double first = -1.0, last = -1.0;
        int crossings = 0;
        bool armed = false;
        for (size_t i = start + 1; i < end; ++i) {
            if (x[i] < -0.1f) armed = true; // hysteresis: ignore ripple around zero
            if (armed && x[i - 1] < 0.0f && x[i] >= 0.0f) {
                const double t = (double) (i - 1) + x[i - 1] / (x[i - 1] - x[i]);
                if (first < 0.0) first = t;
                last = t;
                ++crossings;
                armed = false;
            }
        }
        return crossings > 1 ? sampleRate * (crossings - 1) / (last - first) : 0.0;
    }

    double cents (double hz, double reference) { return 1200.0 * std::log2 (hz / reference); }

    // Makes processors as the standalone would (with the synth) for the scope of one test.
    struct AsStandalone {
        GamblerTestInitialiser juceInit; // the standalone looks for MIDI outputs, which needs JUCE's message loop
        AsStandalone() {
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Standalone;
            juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Standalone);
        }
        ~AsStandalone() {
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Undefined;
            juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Undefined);
        }
    };
}

TEST_CASE ("The synth is silent when it's off and plays notes when it's on", "[synth]") {
    Rig rig;
    auto s = plainSettings();

    SECTION ("off: a note makes no sound") {
        s.on = false;
        rig.noteOn (60);
        REQUIRE (rms (rig.render (s, 0.2)) == 0.0f);
    }

    SECTION ("on: a note sounds, and fades out after its note-off") {
        rig.noteOn (60);
        const auto held = rig.render (s, 0.2);
        REQUIRE (rms (held, held.size() / 2) > 0.05f);

        rig.noteOff (60);
        const auto released = rig.render (s, 0.3); // release is 20 ms
        REQUIRE (rms (released, released.size() / 2) < 1.0e-4f);
        REQUIRE (rig.engine.activeVoices() == 0);
    }

    SECTION ("switching it off mid-note silences it at once") {
        rig.noteOn (60);
        rig.render (s, 0.1);
        s.on = false;
        REQUIRE (rms (rig.render (s, 0.05)) == 0.0f);
        REQUIRE (rig.engine.activeVoices() == 0);
    }
}

TEST_CASE ("The synth plays in tune at every device sample rate", "[synth]") {
    for (double rate : { 44100.0, 48000.0, 96000.0 }) {
        for (int note : { 45, 57, 69 }) {
            DYNAMIC_SECTION (rate << " Hz, note " << note) {
                Rig rig (rate, 512);
                rig.noteOn (note);
                const auto out = rig.render (plainSettings(), 0.5);
                const double expected = 440.0 * std::pow (2.0, (note - 69) / 12.0);
                const double measured = estimateFrequency (out, rate, expected);
                INFO ("expected " << expected << " Hz, measured " << measured << " Hz");
                REQUIRE (std::abs (cents (measured, expected)) < 5.0);
            }
        }
    }
}

TEST_CASE ("The second oscillator follows its octave setting", "[synth]") {
    Rig rig;
    auto s = plainSettings();
    s.osc[0].level = 0.0f;
    s.osc[1] = s.osc[0];
    s.osc[1].level = 1.0f;
    s.osc[1].octave = -1;
    rig.noteOn (69);
    const auto out = rig.render (s, 0.5);
    REQUIRE (std::abs (cents (estimateFrequency (out, 48000.0, 220.0), 220.0)) < 5.0);
}

TEST_CASE ("Voice modes: mono, legato and overlap", "[synth]") {
    Rig rig;
    auto s = plainSettings();
    // Quick fall to a low sustain, so a restarted envelope is easy to hear.
    s.ampEnv = { 0.002f, 0.02f, 0.1f, 0.05f };

    SECTION ("mono: a late note-off for the previous note doesn't cut the new one") {
        s.mode = Mode::Mono;
        rig.noteOn (60);
        rig.render (s, 0.1);
        rig.noteOn (64);
        rig.noteOff (60); // the long first note ends after the second has started
        const auto out = rig.render (s, 0.2);
        REQUIRE (rms (out, out.size() / 2) > 0.005f);
        REQUIRE (rig.engine.activeVoices() == 1);

        rig.noteOff (64);
        rig.render (s, 0.3);
        REQUIRE (rig.engine.activeVoices() == 0);
    }

    SECTION ("mono restarts the envelope; legato keeps it going") {
        auto loudnessAfterSecondNote = [&] (Mode mode) {
            Rig r;
            auto settings = s;
            settings.mode = mode;
            r.noteOn (60);
            r.render (settings, 0.2); // settled on the low sustain
            r.noteOn (64);
            const auto out = r.render (settings, 0.01);
            return rms (out);
        };
        const float mono = loudnessAfterSecondNote (Mode::Mono);
        const float legato = loudnessAfterSecondNote (Mode::Legato);
        INFO ("mono " << mono << ", legato " << legato);
        REQUIRE (mono > legato * 2.0f);
    }

    SECTION ("overlap: notes ring together, up to four") {
        s.mode = Mode::Overlap;
        for (int note : { 60, 64, 67 }) rig.noteOn (note);
        rig.render (s, 0.05);
        REQUIRE (rig.engine.activeVoices() == 3);

        for (int note : { 71, 74 }) rig.noteOn (note);
        rig.render (s, 0.05);
        REQUIRE (rig.engine.activeVoices() == SynthEngine::kMaxVoices);

        for (int note : { 60, 64, 67, 71, 74 }) rig.noteOff (note);
        rig.render (s, 0.5);
        REQUIRE (rig.engine.activeVoices() == 0);
    }
}

TEST_CASE ("Every oscillator model renders finite audio", "[synth]") {
    Rig rig;
    auto s = plainSettings();
    for (int model = 0; model < SynthParams::modelNames().size(); ++model) {
        s.osc[0].model = model;
        rig.noteOn (48 + model);
        const auto out = rig.render (s, 0.05);
        rig.noteOff (48 + model);
        rig.render (s, 0.05);
        for (float v : out) {
            INFO ("model " << model << " (" << SynthParams::modelNames()[model] << ")");
            REQUIRE (std::isfinite (v));
            REQUIRE (std::abs (v) < 4.0f);
        }
    }
}

TEST_CASE ("Only the standalone has the synth and an audio output", "[synth]") {
    SECTION ("plugin formats stay MIDI effects with no audio buses or synth parameters") {
        PluginProcessor plugin;
        REQUIRE_FALSE (plugin.hasSynth());
        REQUIRE (plugin.isMidiEffect());
        REQUIRE (plugin.getTotalNumOutputChannels() == 0);
        REQUIRE (plugin.getTotalNumInputChannels() == 0);
        REQUIRE (plugin.getAPVTS().getParameter (SynthParams::ID::ON) == nullptr);
    }

    SECTION ("the standalone has a stereo output and the synth starts switched off") {
        AsStandalone standalone;
        PluginProcessor app;
        REQUIRE (app.hasSynth());
        REQUIRE (app.getTotalNumOutputChannels() == 2);
        REQUIRE (app.getAPVTS().getRawParameterValue (SynthParams::ID::ON)->load() == 0.0f);
    }
}

TEST_CASE ("The standalone's synth plays the sequence once it's switched on", "[synth]") {
    AsStandalone standalone;
    PluginProcessor app;
    app.prepareToPlay (48000.0, 512);

    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;
    auto loudness = [&] (double seconds) {
        double sum = 0.0;
        int count = 0;
        for (int b = 0; b < (int) (seconds * 48000.0 / 512.0); ++b) {
            buffer.clear();
            midi.clear();
            app.processBlock (buffer, midi);
            for (int i = 0; i < 512; ++i) sum += (double) buffer.getSample (0, i) * buffer.getSample (0, i);
            count += 512;
        }
        return std::sqrt (sum / count);
    };

    REQUIRE (loudness (1.0) == 0.0);

    app.getAPVTS().getParameter (SynthParams::ID::ON)->setValueNotifyingHost (1.0f);
    REQUIRE (loudness (1.0) > 0.001);
}

TEST_CASE ("Loading a sequence preset leaves the synth alone", "[synth]") {
    // The synth's sound lives in synth patches, and on/off is an app setting: neither changes
    // when a sequence preset loads.
    AsStandalone standalone;
    PluginProcessor app;
    auto& apvts = app.getAPVTS();
    auto set = [&] (const char* id, float value) {
        auto* p = dynamic_cast<juce::RangedAudioParameter*> (apvts.getParameter (id));
        p->setValueNotifyingHost (p->convertTo0to1 (value));
    };

    set ("seq_length", 4.0f);
    auto preset = app.getStateAsXml(); // synth off, default sound, length 4
    set (SynthParams::ID::ON.toRawUTF8(), 1.0f);
    set ("osc1_model", 19.0f);
    set ("flt_cutoff", 300.0f);
    set ("rev_type", 1.0f);
    set ("seq_length", 9.0f);
    app.loadStateFromXml (*preset);

    REQUIRE (apvts.getRawParameterValue ("seq_length")->load() == 4.0f); // the sequence did load
    REQUIRE (apvts.getRawParameterValue (SynthParams::ID::ON)->load() == 1.0f);
    REQUIRE (apvts.getRawParameterValue ("osc1_model")->load() == 19.0f);
    REQUIRE (std::abs (apvts.getRawParameterValue ("flt_cutoff")->load() - 300.0f) < 0.5f);
    REQUIRE (apvts.getRawParameterValue ("rev_type")->load() == 1.0f);
}

TEST_CASE ("Synth patches save, load, cycle and delete the sound on its own", "[synth][bridge]") {
    AsStandalone standalone;
    PluginProcessor app;
    const juce::TemporaryFile folder;
    app.getSynthPatches()->setDirectory (folder.getFile());
    auto& apvts = app.getAPVTS();
    auto& bridge = app.getUiBridge();
    auto obj = [] (std::initializer_list<std::pair<const char*, juce::var>> fields) {
        auto* o = new juce::DynamicObject();
        for (const auto& [k, v] : fields) o->setProperty (k, v);
        return juce::var (o);
    };
    auto value = [&] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    auto setParam = [&] (const char* id, double v) { bridge.handleAction ("setSynthParam", obj ({ { "id", id }, { "value", v } })); };

    setParam ("osc1_model", 10);
    setParam ("flt_cutoff", 500.0);
    setParam ("dly_style", 1);
    bridge.handleAction ("saveSynthPatch", obj ({ { "name", "Butter bass" } }));
    setParam ("osc1_model", 3);
    setParam ("flt_cutoff", 8000.0);
    bridge.handleAction ("saveSynthPatch", obj ({ { "name", "Airy" } }));

    auto synth = bridge.buildSnapshot()["synth"];
    REQUIRE (synth["patches"].size() == 2);
    REQUIRE (synth["patch"] == "Airy");

    setParam ("synth_on", 1);
    bridge.handleAction ("loadSynthPatch", obj ({ { "name", "Butter bass" } }));
    REQUIRE (value ("osc1_model") == 10.0f);
    REQUIRE (std::abs (value ("flt_cutoff") - 500.0f) < 0.5f);
    REQUIRE (value ("dly_style") == 1.0f);
    REQUIRE (value (SynthParams::ID::ON.toRawUTF8()) == 1.0f); // on/off isn't part of a patch
    REQUIRE (bridge.buildSnapshot()["synth"]["patch"] == "Butter bass");

    bridge.handleAction ("cycleSynthPatch", obj ({ { "dir", 1 } })); // alphabetical: Airy, Butter bass
    REQUIRE (bridge.buildSnapshot()["synth"]["patch"] == "Airy");
    REQUIRE (value ("osc1_model") == 3.0f);

    bridge.handleAction ("deleteSynthPatch", obj ({ { "name", "Airy" } }));
    synth = bridge.buildSnapshot()["synth"];
    REQUIRE (synth["patches"].size() == 1);
    REQUIRE (synth["patch"] == "");

    // every parameter tells the UI its default, for double-tap reset
    for (const auto& p : *synth["params"].getArray())
        REQUIRE ((double) p["def"] >= 0.0);
}

TEST_CASE ("The UI sees and sets the synth only where there is one", "[synth][bridge]") {
    GamblerTestInitialiser juceInit;
    auto obj = [] (std::initializer_list<std::pair<const char*, juce::var>> fields) {
        auto* o = new juce::DynamicObject();
        for (const auto& [k, v] : fields) o->setProperty (k, v);
        return juce::var (o);
    };

    SECTION ("the plugin formats send no synth") {
        PluginProcessor plugin;
        REQUIRE (plugin.getUiBridge().buildSnapshot()["synth"].isVoid());
    }

    SECTION ("the standalone lists every synth parameter and takes changes") {
        AsStandalone standalone;
        PluginProcessor app;
        auto& bridge = app.getUiBridge();
        auto synth = bridge.buildSnapshot()["synth"];
        REQUIRE_FALSE (static_cast<bool> (synth["on"]));
        REQUIRE (synth["params"].size() == (int) SynthParams::uiLayout().size());

        bridge.handleAction ("setSynthParam", obj ({ { "id", "synth_on" }, { "value", 1 } }));
        bridge.handleAction ("setSynthParam", obj ({ { "id", "osc1_model" }, { "value", 19 } }));   // String
        bridge.handleAction ("setSynthParam", obj ({ { "id", "osc2_octave" }, { "value", -1 } }));
        bridge.handleAction ("setSynthParam", obj ({ { "id", "flt_res" }, { "norm", 0.75 } }));
        bridge.handleAction ("setSynthParam", obj ({ { "id", "seq_length" }, { "value", 3 } }));    // not a synth parameter

        auto& apvts = app.getAPVTS();
        REQUIRE (apvts.getRawParameterValue ("synth_on")->load() == 1.0f);
        REQUIRE (apvts.getRawParameterValue ("osc1_model")->load() == 19.0f);
        REQUIRE (apvts.getRawParameterValue ("osc2_octave")->load() == -1.0f);
        REQUIRE (apvts.getRawParameterValue ("flt_res")->load() == 0.75f);
        REQUIRE (apvts.getRawParameterValue ("seq_length")->load() != 3.0f);

        synth = bridge.buildSnapshot()["synth"];
        REQUIRE (static_cast<bool> (synth["on"]));
        for (const auto& p : *synth["params"].getArray())
            if (p["id"] == "osc1_model") REQUIRE (p["text"] == "String");
    }
}

TEST_CASE ("Envelopes have analogue curves and keep their release with sustain at 0", "[synth]") {
    constexpr double rate = 48000.0;
    auto ms = [] (double t) { return (int) (t * rate / 1000.0); };
    AnalogEnvelope env;
    env.setSampleRate (rate);

    SECTION ("a 1 ms attack reaches the top in about 1 ms") {
        env.setSettings ({ 0.001f, 0.2f, 0.0f, 1.0f });
        env.noteOn();
        float peak = 0.0f;
        for (int i = 0; i < ms (1.2); ++i) peak = std::max (peak, env.next());
        REQUIRE (peak == 1.0f);
    }

    SECTION ("decay drops fast at first, then tails off") {
        env.setSettings ({ 0.0005f, 0.187f, 0.0f, 1.0f });
        env.noteOn();
        for (int i = 0; i < ms (1); ++i) env.next();
        float at40 = 0.0f, at187 = 0.0f;
        for (int i = 0; i < ms (187); ++i) {
            const float v = env.next();
            if (i == ms (40)) at40 = v;
            at187 = v;
        }
        REQUIRE (at40 < 0.45f);  // a straight line would still be at ~0.8
        REQUIRE (at187 < 0.012f); // 99% of the way in the decay time
    }

    SECTION ("with sustain at 0 the release still rings out, even when settings are set every block") {
        const AnalogEnvelope::Settings s { 0.001f, 10.0f, 0.0f, 10.0f };
        env.setSettings (s);
        env.noteOn();
        for (int i = 0; i < ms (12); ++i) env.next();
        env.noteOff();
        float level = 0.0f;
        for (int block = 0; block < 40; ++block) { // ~100 ms of 128-sample blocks
            env.setSettings (s);
            for (int i = 0; i < 128; ++i) level = env.next();
        }
        REQUIRE (env.isActive());
        REQUIRE (level > 0.8f);
    }
}

TEST_CASE ("The ladder filter follows a fast cutoff change at once", "[synth]") {
    constexpr double rate = 48000.0;
    LadderFilter filter;
    filter.setSampleRate (rate);
    filter.setResonance (0.0f);
    filter.setDrive (1.0f);

    auto level = [&] (float hz, float cutoff, int samples) {
        double phase = 0.0, sum = 0.0;
        for (int i = 0; i < samples; ++i) {
            const float y = filter.process (0.5f * (float) std::sin (phase), cutoff);
            phase += 2.0 * juce::MathConstants<double>::pi * hz / rate;
            if (i >= samples / 2) sum += (double) y * y;
        }
        return std::sqrt (sum / (samples / 2)) / (0.5 / std::sqrt (2.0));
    };

    SECTION ("24 dB per octave: an 8 kHz tone through a 1 kHz cutoff is far down, 100 Hz passes") {
        REQUIRE (level (8000.0f, 1000.0f, 9600) < 0.01);
        filter.reset();
        REQUIRE (level (100.0f, 1000.0f, 9600) > 0.85);
    }

    SECTION ("opening the cutoff lets the tone through within 2 ms") {
        level (4000.0f, 100.0f, 4800);                     // closed
        REQUIRE (level (4000.0f, 18000.0f, 192) > 0.8);   // the 2nd millisecond after opening
    }

    SECTION ("full resonance stays bounded") {
        filter.setResonance (1.0f);
        filter.setDrive (4.0f);
        double peak = 0.0;
        for (int i = 0; i < 48000; ++i) peak = std::max (peak, (double) std::abs (filter.process (i < 10 ? 1.0f : 0.0f, 800.0f)));
        REQUIRE (std::isfinite (peak));
        REQUIRE (peak < 4.0);
    }
}

TEST_CASE ("A short note with sustain at 0 rings out through its release", "[synth]") {
    Rig rig;
    auto s = plainSettings();
    s.ampEnv = { 0.001f, 10.0f, 0.0f, 10.0f };
    rig.noteOn (57);
    const auto held = rig.render (s, 512.0 / 48000.0); // two blocks, then the note ends
    rig.noteOff (57);
    rig.render (s, 0.1);
    const auto later = rig.render (s, 0.05);
    // a 10 s release has barely started 100 ms later (it used to stop dead)
    REQUIRE (rms (later) > 0.7f * rms (held, 256));
}

namespace {
    // A stand-in audio device: just enough for AudioProcessorPlayer, which is what the standalone
    // app really runs the processor through.
    struct FakeDevice : juce::AudioIODevice {
        explicit FakeDevice (int outs) : AudioIODevice ("Fake", "Fake"), outputs (outs) {}
        juce::StringArray getOutputChannelNames() override { return { "L", "R" }; }
        juce::StringArray getInputChannelNames() override { return {}; }
        juce::Array<double> getAvailableSampleRates() override { return { 48000.0 }; }
        juce::Array<int> getAvailableBufferSizes() override { return { 512 }; }
        int getDefaultBufferSize() override { return 512; }
        juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
        void close() override {}
        bool isOpen() override { return true; }
        void start (juce::AudioIODeviceCallback*) override {}
        void stop() override {}
        bool isPlaying() override { return true; }
        juce::String getLastError() override { return {}; }
        int getCurrentBufferSizeSamples() override { return 512; }
        double getCurrentSampleRate() override { return 48000.0; }
        int getCurrentBitDepth() override { return 32; }
        juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger b; b.setRange (0, outputs, true); return b; }
        juce::BigInteger getActiveInputChannels() const override { return {}; }
        int getOutputLatencyInSamples() override { return 0; }
        int getInputLatencyInSamples() override { return 0; }
        int outputs;
    };
}

TEST_CASE ("The standalone plays the synth through JUCE's audio player", "[synth]") {
    // The standalone app runs the processor through AudioProcessorPlayer, which treats a MIDI
    // effect as having no audio channels. Run it the same way, with a stereo and a mono device.
    for (int outs : { 2, 1 }) {
        DYNAMIC_SECTION (outs << " output channel(s)") {
            AsStandalone standalone;
            PluginProcessor app;
            REQUIRE_FALSE (app.isMidiEffect());
            app.getAPVTS().getParameter (SynthParams::ID::ON)->setValueNotifyingHost (1.0f);

            FakeDevice device (outs);
            juce::AudioProcessorPlayer player;
            player.audioDeviceAboutToStart (&device);
            player.setProcessor (&app);

            std::vector<std::vector<float>> out ((size_t) outs, std::vector<float> (512));
            std::vector<float*> outPtrs;
            for (auto& ch : out) outPtrs.push_back (ch.data());

            double sum = 0.0;
            for (int block = 0; block < 100; ++block) { // about a second: several steps play
                player.audioDeviceIOCallbackWithContext (nullptr, 0, outPtrs.data(), outs, 512, {});
                for (float v : out[0]) sum += (double) v * v;
            }
            player.setProcessor (nullptr);
            player.audioDeviceStopped();
            REQUIRE (sum > 0.0);
        }
    }
}

// CPU use, worst case: four voices held, both oscillators on. Run with a Release build:
//   ./Tests "[.synth-cpu]"
TEST_CASE ("The delay's echoes land exactly on the beat", "[synth][fx]") {
    auto s = plainSettings();
    s.fx.delayMix = 1.0f; // echoes only
    s.fx.delayFeedback = 0.0f;
    s.fx.delayTone = 1.0f;

    struct Case { double bpm; int division; };
    for (const auto c : { Case { 120.0, 5 }, Case { 90.0, 8 }, Case { 137.0, 6 }, Case { 60.0, 4 } }) {
        CAPTURE (c.bpm, SynthParams::delayDivisionNames()[c.division]);
        SynthFx fx;
        s.bpm = c.bpm;
        s.fx.delayDivision = c.division;
        const auto out = runFx (fx, s, impulse (2.5));
        const double expected = SynthParams::kDelayDivisionBeats[c.division] * 60.0 / c.bpm * 48000.0;
        REQUIRE (std::abs ((double) peakIndex (out.l) - expected) <= 1.0);
        REQUIRE (std::abs ((double) peakIndex (out.r) - expected) <= 1.0);
    }
}

TEST_CASE ("The effects sleep once every tail is gone, and wake without missing anything", "[synth][fx]") {
    auto s = plainSettings();
    s.fx.delayMix = 1.0f;
    s.fx.delayFeedback = 0.0f;
    s.fx.delayTone = 1.0f;
    s.fx.delayDivision = 5; // 1/8 at 120: 12000 samples
    s.bpm = 120.0;
    s.fx.reverbDecay = 0.1f;
    for (auto type : { SynthParams::ReverbType::Drift, SynthParams::ReverbType::Abyss }) {
        CAPTURE ((int) type);
        s.fx.reverbType = type;
        SynthFx fx;
        runFx (fx, s, impulse (1.0));
        REQUIRE_FALSE (fx.isAsleep());
        runFx (fx, s, std::vector<float> (48000 * 30, 0.0f));
        REQUIRE (fx.isAsleep());

        const auto woken = runFx (fx, s, impulse (1.0));
        REQUIRE (std::abs ((int) peakIndex (woken.l) - 12000) <= 1);
        SynthFx fresh;
        const auto expected = runFx (fresh, s, impulse (1.0));
        REQUIRE (std::abs (woken.l[12000] - expected.l[12000]) < 1.0e-3f);
    }
}

TEST_CASE ("Ping-pong echoes alternate left and right", "[synth][fx]") {
    auto s = plainSettings();
    s.fx.delayMix = 1.0f;
    s.fx.delayFeedback = 0.8f;
    s.fx.delayTone = 1.0f;
    s.fx.delayStyle = SynthParams::DelayStyle::PingPong;
    s.fx.delayDivision = 5; // 1/8 at 120: 12000 samples
    s.bpm = 120.0;
    SynthFx fx;
    const auto out = runFx (fx, s, impulse (1.0));
    REQUIRE (peakIndex (out.l) == 12000);
    REQUIRE (std::abs (out.r[12000]) < 1.0e-6f);
    REQUIRE (peakIndex (out.r) == 24000);
    REQUIRE (std::abs (out.l[24000]) < 0.05f * std::abs (out.r[24000]));
    REQUIRE (std::abs (out.l[36000]) > 0.5f * std::abs (out.r[24000])); // and back to the left
}

TEST_CASE ("The widener delays the side it's turned towards", "[synth][fx]") {
    auto s = plainSettings();
    SynthFx fx;
    s.fx.widenMix = 1.0f;

    SECTION ("right") {
        s.fx.widenMs = 10.0f;
        const auto out = runFx (fx, s, impulse (0.5));
        REQUIRE (peakIndex (out.l) == 0);
        REQUIRE (peakIndex (out.r) == 480);
    }
    SECTION ("left, the full 200 ms") {
        s.fx.widenMs = -200.0f;
        const auto out = runFx (fx, s, impulse (0.5));
        REQUIRE (peakIndex (out.l) == 9600);
        REQUIRE (peakIndex (out.r) == 0);
    }
    SECTION ("centre: no change") {
        s.fx.widenMs = 0.0f;
        const auto out = runFx (fx, s, impulse (0.5));
        REQUIRE (out.l == out.r);
        REQUIRE (out.l[0] == 1.0f);
    }
}

TEST_CASE ("Both reverbs ring out wide, stay bounded at their maximum and keep silence silent", "[synth][fx]") {
    for (auto type : { SynthParams::ReverbType::Drift, SynthParams::ReverbType::Abyss }) {
        CAPTURE ((int) type);
        auto s = plainSettings();
        s.fx.reverbType = type;
        s.fx.reverbMix = 1.0f; // reverb only

        SECTION ("silence in, silence out") {
            SynthFx fx;
            const auto out = runFx (fx, s, std::vector<float> (48000, 0.0f));
            REQUIRE (peak (out.l) == 0.0f);
            REQUIRE (peak (out.r) == 0.0f);
        }

        SECTION ("a tail that keeps going, and different on each side") {
            SynthFx fx;
            const auto out = runFx (fx, s, impulse (3.0));
            const size_t second = 48000;
            REQUIRE (rms (out.l, second, 2 * second) > 1.0e-4f);
            REQUIRE (rms (out.r, second, 2 * second) > 1.0e-4f);
            double diff = 0.0;
            for (size_t i = second; i < 2 * second; ++i) diff += std::abs (out.l[i] - out.r[i]);
            REQUIRE (diff / (double) second > 1.0e-5);
        }

        SECTION ("everything at maximum with loud noise going in stays finite and bounded") {
            s.fx.reverbSize = s.fx.reverbDecay = s.fx.reverbTone = s.fx.reverbMod = 1.0f;
            s.fx.delayMix = 0.5f;
            s.fx.delayFeedback = 0.95f;
            s.fx.delayTone = 1.0f;
            s.fx.widenMs = 30.0f;
            SynthFx fx;
            juce::Random random (1);
            std::vector<float> in (48000 * 20, 0.0f);
            for (size_t i = 0; i < 48000 * 5; ++i) in[i] = random.nextFloat() * 2.0f - 1.0f;
            const auto out = runFx (fx, s, in);
            for (size_t i = 0; i < in.size(); ++i) REQUIRE ((std::isfinite (out.l[i]) && std::isfinite (out.r[i])));
            CHECK (peak (out.l) < 8.0f);
            CHECK (peak (out.r) < 8.0f);
        }
    }
}

TEST_CASE ("Turning reverb Size while it rings glides without clicks", "[synth][fx]") {
    // A click is a burst of high frequencies. Ring each reverb with a low sine (a smooth, dark
    // tail), move Size in big steps (the worst a knob can do), and compare the peak of a steep
    // high-pass (the 4th difference, +24 dB/octave) with the steady tail's. Size changes glide,
    // which bends the tail's pitch for a moment; that raises the high-pass a little, a click
    // raises it a lot.
    for (auto type : { SynthParams::ReverbType::Drift, SynthParams::ReverbType::Abyss }) {
        CAPTURE ((int) type);
        auto s = plainSettings();
        s.fx.reverbType = type;
        s.fx.reverbMix = 1.0f;
        s.fx.reverbDecay = 0.85f;
        s.fx.reverbSize = 0.3f;
        SynthFx fx;

        std::vector<float> in (48000 * 2, 0.0f);
        for (size_t i = 0; i < in.size(); ++i) in[i] = 0.5f * std::sin (2.0f * 3.14159265f * 110.0f * (float) i / 48000.0f);
        s.fx.reverbTone = 0.3f;
        runFx (fx, s, in);

        auto maxJump = [] (const FxRun& r) {
            float m = 0.0f;
            auto hp = [] (const std::vector<float>& x, size_t i) {
                return std::abs (x[i] - 4.0f * x[i - 1] + 6.0f * x[i - 2] - 4.0f * x[i - 3] + x[i - 4]);
            };
            for (size_t i = 4; i < r.l.size(); ++i)
                m = std::max ({ m, hp (r.l, i), hp (r.r, i) });
            return m;
        };
        const std::vector<float> silence (4800, 0.0f);
        const float steady = maxJump (runFx (fx, s, silence));
        REQUIRE (steady > 0.0f);

        float moving = 0.0f;
        for (float size : { 0.9f, 0.5f, 1.0f, 0.2f, 0.7f }) {
            s.fx.reverbSize = size;
            moving = std::max (moving, maxJump (runFx (fx, s, silence)));
        }
        CAPTURE (steady, moving);
        CHECK (moving < 4.0f * steady);
    }
}

TEST_CASE ("The synth comes out in stereo, and switching it off clears the effect tails", "[synth][fx]") {
    Rig rig;
    auto s = plainSettings();
    s.fx.reverbMix = 0.5f;
    s.fx.widenMs = 15.0f;

    rig.noteOn (60);
    juce::AudioBuffer<float> buffer (2, 256);
    double diff = 0.0;
    for (int b = 0; b < 40; ++b) {
        buffer.clear();
        rig.engine.process (s, buffer, rig.pending);
        rig.pending.clear();
        for (int i = 0; i < 256; ++i) diff += std::abs (buffer.getSample (0, i) - buffer.getSample (1, i));
    }
    REQUIRE (diff > 1.0);

    rig.noteOff (60);
    rig.render (s, 0.05);
    REQUIRE (rms (rig.render (s, 0.2)) > 1.0e-4f); // the reverb is still ringing

    s.on = false;
    rig.render (s, 0.01);
    s.on = true;
    REQUIRE (rms (rig.render (s, 0.5)) == 0.0f); // nothing left over
}

TEST_CASE ("Reverb levels, to match the two types", "[.synth-reverb-level]") {
    // Pink-ish noise bursts through each reverb at default settings; prints the wet level so the
    // two can be matched (SynthFx::kCloudGain / kGalacticGain).
    for (auto type : { SynthParams::ReverbType::Drift, SynthParams::ReverbType::Abyss }) {
        auto s = plainSettings();
        s.fx.reverbType = type;
        s.fx.reverbMix = 1.0f;
        SynthFx fx;
        juce::Random random (7);
        std::vector<float> in (48000 * 6, 0.0f);
        float lp = 0.0f;
        for (size_t i = 0; i < in.size(); ++i) {
            lp += 0.05f * ((random.nextFloat() * 2.0f - 1.0f) - lp);
            in[i] = (i / 24000) % 2 == 0 ? lp * 3.0f : 0.0f; // half-second bursts
        }
        const auto out = runFx (fx, s, in);
        printf ("reverb %s: in %.4f, out L %.4f R %.4f\n", type == SynthParams::ReverbType::Drift ? "Drift" : "Abyss",
                rms (in, 48000), rms (out.l, 48000), rms (out.r, 48000));
    }
}

TEST_CASE ("Synth CPU use", "[.synth-cpu]") {
    for (int model = 0; model < SynthParams::modelNames().size(); ++model) {
        Rig rig (48000.0, 256);
        auto s = plainSettings();
        s.mode = Mode::Overlap;
        s.osc[0].model = s.osc[1].model = model;
        s.osc[1].level = 1.0f;
        s.osc[1].octave = -1;
        for (int note : { 48, 55, 60, 64 }) rig.noteOn (note);
        rig.render (s, 0.1);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        rig.render (s, 10.0);
        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        printf ("%-18s %5.1f%% of one core\n", SynthParams::modelNames()[model].toRawUTF8(), ms / 10000.0 * 100.0);
    }
    // The effects on top of the default oscillator, with each reverb.
    for (auto type : { SynthParams::ReverbType::Drift, SynthParams::ReverbType::Abyss }) {
        Rig rig (48000.0, 256);
        auto s = plainSettings();
        s.osc[0].model = SynthParams::kDefaultModel;
        s.fx.delayMix = 0.3f;
        s.fx.widenMs = 15.0f;
        s.fx.reverbMix = 0.4f;
        s.fx.reverbType = type;
        rig.noteOn (48);
        rig.render (s, 0.1);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        rig.render (s, 10.0);
        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        printf ("1 voice + fx, reverb %s %5.1f%% of one core\n", type == SynthParams::ReverbType::Drift ? "Drift" : "Abyss",
                ms / 10000.0 * 100.0);
    }
}

//==============================================================================
// LFOs and mod matrix

namespace {
    // Runs the mod matrix for `seconds` and records one target's modulated value per engine block.
    std::vector<float> modTrace (SynthMod& mod, const SynthSettings& s, const juce::String& id, double seconds) {
        const auto& targets = SynthParams::modTargets();
        const auto t = std::find_if (targets.begin(), targets.end(), [&] (const auto& x) { return x.id == id; });
        REQUIRE (t != targets.end());
        std::vector<float> trace;
        SynthSettings out;
        for (int i = 0; i < (int) (seconds * SynthMod::kControlRate); ++i) {
            mod.process (s, out);
            trace.push_back (t->get (out));
        }
        return trace;
    }

    int targetIndex (const juce::String& id) {
        const auto& targets = SynthParams::modTargets();
        for (size_t i = 0; i < targets.size(); ++i)
            if (targets[i].id == id) return (int) i + 1;
        return 0;
    }

    // Upward crossings of `level`, as times in seconds.
    std::vector<double> crossings (const std::vector<float>& x, float level) {
        std::vector<double> t;
        for (size_t i = 1; i < x.size(); ++i)
            if (x[i - 1] < level && x[i] >= level) t.push_back ((double) i / SynthMod::kControlRate);
        return t;
    }
}

TEST_CASE ("Mod targets have the same ranges as their parameters", "[synth][mod]") {
    AsStandalone standalone;
    PluginProcessor app;
    for (const auto& target : SynthParams::modTargets()) {
        INFO (target.id);
        auto* param = dynamic_cast<juce::RangedAudioParameter*> (app.getAPVTS().getParameter (target.id));
        REQUIRE (param != nullptr);
        const auto& range = param->getNormalisableRange();
        for (float x : { 0.0f, 0.2f, 0.5f, 0.8f, 1.0f })
            REQUIRE (std::abs (range.convertFrom0to1 (x) - target.range.convertFrom0to1 (x)) <= 1.0e-3f * (range.end - range.start));
        // and each one reads and writes its own field
        SynthSettings s;
        const float v = target.range.convertFrom0to1 (0.37f);
        target.set (s, v);
        REQUIRE (std::abs (target.get (s) - v) <= 1.0e-3f * (range.end - range.start));
    }
    REQUIRE (SynthParams::modTargetNames().size() == (int) SynthParams::modTargets().size() + 1);
}

TEST_CASE ("With no mod rows the settings pass through untouched", "[synth][mod]") {
    SynthMod mod;
    auto s = plainSettings();
    s.cutoff = 700.0f;
    SynthSettings out;
    for (int i = 0; i < 1000; ++i) mod.process (s, out);
    REQUIRE (out.cutoff == 700.0f);
    REQUIRE (out.osc[0].timbre == s.osc[0].timbre);
}

TEST_CASE ("A synced LFO moves its target at the tempo's note value", "[synth][mod]") {
    SynthMod mod;
    auto s = plainSettings();
    s.bpm = 120.0;
    s.osc[0].timbre = 0.5f;
    s.lfo[0].synced = true;
    s.lfo[0].division = 8; // 1/4: two cycles a second at 120 BPM
    s.mod[0] = { 1, targetIndex ("osc1_timbre"), 0.4f };

    const auto trace = modTrace (mod, s, "osc1_timbre", 3.0);
    const auto up = crossings (trace, 0.5f);
    REQUIRE (up.size() >= 5);
    for (size_t i = 2; i < up.size(); ++i) REQUIRE (std::abs ((up[i] - up[i - 1]) - 0.5) < 0.005);
    // a sine at 40%: timbre swings 0.1..0.9
    REQUIRE (*std::max_element (trace.begin(), trace.end()) == Catch::Approx (0.9f).margin (0.01f));
    REQUIRE (*std::min_element (trace.begin(), trace.end()) == Catch::Approx (0.1f).margin (0.01f));

    SECTION ("and follows the tempo") {
        s.bpm = 60.0;
        SynthMod slow;
        const auto t = crossings (modTrace (slow, s, "osc1_timbre", 4.0), 0.5f);
        REQUIRE (std::abs ((t.back() - t[t.size() - 2]) - 1.0) < 0.005);
    }
    SECTION ("a free LFO ignores the tempo") {
        s.lfo[0].synced = false;
        s.lfo[0].hz = 5.0f;
        SynthMod free;
        const auto t = crossings (modTrace (free, s, "osc1_timbre", 2.0), 0.5f);
        REQUIRE (std::abs ((t.back() - t[t.size() - 2]) - 0.2) < 0.005);
    }
}

TEST_CASE ("Mod rows add up and stay inside the target's range", "[synth][mod]") {
    SynthMod mod;
    auto s = plainSettings();
    s.cutoff = 15000.0f;
    s.lfo[0].shape = SynthParams::LfoShape::Square;
    s.lfo[0].synced = false;
    s.lfo[0].hz = 1.0f;
    s.mod[0] = { 1, targetIndex ("flt_cutoff"), 1.0f };
    s.mod[1] = { 1, targetIndex ("flt_cutoff"), 1.0f };
    const auto trace = modTrace (mod, s, "flt_cutoff", 1.0);
    REQUIRE (*std::max_element (trace.begin(), trace.end()) <= 20000.0f);
    REQUIRE (*std::max_element (trace.begin(), trace.end()) > 19900.0f);
    REQUIRE (*std::min_element (trace.begin(), trace.end()) == Catch::Approx (20.0f).margin (0.5f)); // two rows: -200% of the knob
}

TEST_CASE ("Negative amounts move the other way, and each LFO is its own", "[synth][mod]") {
    SynthMod mod;
    auto s = plainSettings();
    s.osc[0].timbre = 0.5f;
    s.osc[0].morph = 0.5f;
    s.lfo[0].shape = SynthParams::LfoShape::SawUp;
    s.lfo[0].synced = false;
    s.lfo[0].hz = 1.0f;
    s.mod[0] = { 1, targetIndex ("osc1_timbre"), 0.3f };
    s.mod[1] = { 1, targetIndex ("osc1_morph"), -0.3f };
    s.mod[2] = { 2, targetIndex ("osc1_harmonics"), 0.3f }; // LFO 2 at its defaults
    SynthSettings out;
    for (int i = 0; i < (int) (0.8 * SynthMod::kControlRate); ++i) mod.process (s, out); // the saw at +0.6
    REQUIRE (out.osc[0].timbre > 0.5f);
    REQUIRE (out.osc[0].morph < 0.5f);
    REQUIRE (out.osc[0].timbre - 0.5f == Catch::Approx (0.5f - out.osc[0].morph).margin (1.0e-4f));
}

TEST_CASE ("Note-retriggered LFOs restart on each new note, free ones don't", "[synth][mod]") {
    auto s = plainSettings();
    s.osc[0].timbre = 0.5f;
    s.lfo[0].shape = SynthParams::LfoShape::SawUp;
    s.lfo[0].synced = false;
    s.lfo[0].hz = 1.0f;
    s.mod[0] = { 1, targetIndex ("osc1_timbre"), 0.5f };
    auto runFor = [&] (SynthMod& m, double seconds) {
        SynthSettings out;
        for (int i = 0; i < (int) (seconds * SynthMod::kControlRate); ++i) m.process (s, out);
        return out.osc[0].timbre;
    };

    s.lfo[0].retrigger = true;
    SynthMod retrig;
    runFor (retrig, 0.6);
    retrig.noteStarted();
    REQUIRE (runFor (retrig, 0.1) < 0.5f); // back near the start of the saw (-1 .. rising)

    s.lfo[0].retrigger = false;
    SynthMod free;
    runFor (free, 0.6);
    free.noteStarted();
    REQUIRE (runFor (free, 0.1) > 0.5f); // carries on from 0.7 of the cycle
}

TEST_CASE ("Synced LFOs restart when the sequencer starts", "[synth][mod]") {
    auto s = plainSettings();
    s.osc[0].timbre = 0.5f;
    s.lfo[0].shape = SynthParams::LfoShape::SawUp;
    s.lfo[0].division = 8; // 1/4 at 120: 0.5 s
    s.mod[0] = { 1, targetIndex ("osc1_timbre"), 0.5f };
    SynthMod mod;
    SynthSettings out;
    s.playing = false;
    for (int i = 0; i < (int) (0.35 * SynthMod::kControlRate); ++i) mod.process (s, out);
    REQUIRE (out.osc[0].timbre > 0.5f);
    s.playing = true;
    for (int i = 0; i < 40; ++i) mod.process (s, out); // 10 ms in
    REQUIRE (out.osc[0].timbre < 0.5f);
}

TEST_CASE ("Square and S&H LFOs step without clicks", "[synth][mod]") {
    auto s = plainSettings();
    s.osc[0].timbre = 0.5f;
    s.lfo[0].shape = SynthParams::LfoShape::Square;
    s.lfo[0].synced = false;
    s.lfo[0].hz = 4.0f;
    s.mod[0] = { 1, targetIndex ("osc1_timbre"), 0.5f };
    for (auto shape : { SynthParams::LfoShape::Square, SynthParams::LfoShape::SampleHold }) {
        s.lfo[0].shape = shape;
        SynthMod mod;
        const auto trace = modTrace (mod, s, "osc1_timbre", 2.0);
        float biggest = 0.0f;
        for (size_t i = 1; i < trace.size(); ++i) biggest = std::max (biggest, std::abs (trace[i] - trace[i - 1]));
        REQUIRE (biggest < 0.15f); // a full 0.5 -> -0.5 jump spread over a couple of ms
        REQUIRE (*std::max_element (trace.begin(), trace.end()) - *std::min_element (trace.begin(), trace.end()) > 0.3f);
    }
}

TEST_CASE ("An LFO on level makes the synth pulse", "[synth][mod]") {
    SynthEngine engine;
    engine.prepare (48000.0, 480);
    auto s = plainSettings();
    s.osc[0].level = 0.5f;
    s.lfo[0].shape = SynthParams::LfoShape::Square;
    s.lfo[0].synced = false;
    s.lfo[0].hz = 2.0f;
    s.mod[0] = { 1, targetIndex ("osc1_level"), 0.5f };
    engine.noteOn (60);
    juce::AudioBuffer<float> buffer (2, 480);
    std::vector<float> rms;
    for (int b = 0; b < 100; ++b) { // 1 s in 10 ms blocks
        buffer.clear();
        engine.process (s, buffer, {});
        rms.push_back (buffer.getRMSLevel (0, 0, 480));
    }
    const auto [lo, hi] = std::minmax_element (rms.begin() + 5, rms.end());
    REQUIRE (*hi > 0.1f);
    REQUIRE (*lo < 0.1f * *hi); // level swings between 0 and 1
}

TEST_CASE ("Synth patches keep their mod targets when targets are added", "[synth][mod]") {
    AsStandalone standalone;
    PluginProcessor app;
    auto& apvts = app.getAPVTS();
    auto* target = dynamic_cast<juce::RangedAudioParameter*> (apvts.getParameter (SynthParams::ID::mod (0, "target")));
    const int cutoff = targetIndex ("flt_cutoff");
    target->setValueNotifyingHost (target->convertTo0to1 ((float) cutoff));

    auto patch = app.getSynthPatchXml();
    auto* saved = patch->getChildByAttribute ("id", SynthParams::ID::mod (0, "target"));
    REQUIRE (saved->getStringAttribute ("targetId") == "flt_cutoff");

    // as if a later version had put another target in front: the stored position is now wrong
    saved->setAttribute ("value", cutoff + 3);
    target->setValueNotifyingHost (0.0f);
    app.applySynthPatch (*patch);
    REQUIRE (apvts.getRawParameterValue (SynthParams::ID::mod (0, "target"))->load() == (float) cutoff);
}

//==============================================================================
// A/B scene slider

TEST_CASE ("Scenes glide continuous settings and switch the rest halfway", "[synth][scene]") {
    auto a = plainSettings();
    auto b = a;
    a.cutoff = 200.0f;
    b.cutoff = 5000.0f;
    a.osc[0].timbre = 0.2f;
    b.osc[0].timbre = 0.6f;
    b.osc[0].model = 3;
    b.fx.reverbType = SynthParams::ReverbType::Abyss;
    b.mod[0].amount = -0.5f;
    a.scene = 0.25f; // only A's slider counts

    SynthSettings out;
    SynthParams::morph (a, b, 0.0f, out);
    REQUIRE (out.cutoff == 200.0f);
    REQUIRE (out.osc[0].model == a.osc[0].model);

    SynthParams::morph (a, b, 0.25f, out);
    REQUIRE (out.osc[0].timbre == Catch::Approx (0.3f));
    REQUIRE (out.cutoff > 200.0f);
    REQUIRE (out.cutoff < 5000.0f);
    REQUIRE (out.osc[0].model == a.osc[0].model);
    REQUIRE (out.fx.reverbType == SynthParams::ReverbType::Drift);
    REQUIRE (out.mod[0].amount == Catch::Approx (0.5f - 0.25f * 1.0f)); // 0.5 -> -0.5, a quarter of the way
    REQUIRE (out.scene == 0.25f);

    SynthParams::morph (a, b, 0.5f, out);
    REQUIRE (out.osc[0].model == 3);
    REQUIRE (out.fx.reverbType == SynthParams::ReverbType::Abyss);

    SynthParams::morph (a, b, 1.0f, out);
    REQUIRE (out.cutoff == Catch::Approx (5000.0f).margin (0.5f));
    REQUIRE (out.osc[0].timbre == Catch::Approx (0.6f));
}

TEST_CASE ("The engine plays the scenes mixed at the slider, and an LFO can move the slider", "[synth][scene]") {
    SynthEngine engine;
    engine.prepare (48000.0, 480);
    auto a = plainSettings();
    auto b = a;
    a.cutoff = 300.0f;
    b.cutoff = 3000.0f;
    juce::AudioBuffer<float> buffer (2, 480);
    auto run = [&] (const SynthSettings& sa, const SynthSettings* sb) { buffer.clear(); engine.process (sa, sb, buffer, {}); };

    a.scene = 0.0f;
    run (a, &b);
    REQUIRE (engine.lastModulatedSettings().cutoff == Catch::Approx (300.0f).margin (0.5f));
    a.scene = 1.0f;
    run (a, &b);
    REQUIRE (engine.lastModulatedSettings().cutoff == Catch::Approx (3000.0f).margin (0.5f));
    run (a, nullptr); // no scene B: A as it is
    REQUIRE (engine.lastModulatedSettings().cutoff == Catch::Approx (300.0f).margin (0.5f));

    SECTION ("an LFO on the slider sweeps between the scenes") {
        a.scene = 0.5f;
        a.lfo[0].synced = false;
        a.lfo[0].hz = 1.0f;
        a.mod[0] = { 1, targetIndex ("scene_pos"), 0.5f };
        b.lfo = a.lfo;
        b.mod = a.mod;
        float lo = 1.0e9f, hi = 0.0f;
        for (int i = 0; i < 100; ++i) { // 1 s
            run (a, &b);
            lo = std::min (lo, engine.lastModulatedSettings().cutoff);
            hi = std::max (hi, engine.lastModulatedSettings().cutoff);
        }
        REQUIRE (lo < 400.0f);
        REQUIRE (hi > 2500.0f);
    }
}

TEST_CASE ("Synth settings change scene B when the slider is nearer B", "[synth][scene][bridge]") {
    AsStandalone standalone;
    PluginProcessor app;
    auto& apvts = app.getAPVTS();
    auto& bridge = app.getUiBridge();
    auto obj = [] (std::initializer_list<std::pair<const char*, juce::var>> fields) {
        auto* o = new juce::DynamicObject();
        for (const auto& [k, v] : fields) o->setProperty (k, v);
        return juce::var (o);
    };
    auto setParam = [&] (const char* id, double v) { bridge.handleAction ("setSynthParam", obj ({ { "id", id }, { "value", v } })); };
    auto param = [&] (const juce::var& synth, const juce::String& id) {
        for (const auto& p : *synth["params"].getArray())
            if (p["id"] == id) return p;
        return juce::var();
    };
    auto& scene = *app.getSynthScene();
    const auto cutoffIndex = (size_t) SynthScene::indexOf ("flt_cutoff");

    auto edit = [&] (const char* which) { bridge.handleAction ("editScene", obj ({ { "scene", which } })); };

    setParam ("flt_cutoff", 400.0);          // editing A: changes A
    REQUIRE (std::abs (apvts.getRawParameterValue ("flt_cutoff")->load() - 400.0f) < 0.5f);
    REQUIRE (scene.changes() == 0);

    bridge.handleAction ("setScenePos", obj ({ { "pos", 1.0 } }));             // the slider alone doesn't pick the scene the knobs edit
    setParam ("flt_cutoff", 450.0);
    REQUIRE (std::abs (apvts.getRawParameterValue ("flt_cutoff")->load() - 450.0f) < 0.5f);
    REQUIRE (scene.changes() == 0);
    setParam ("flt_cutoff", 400.0);

    bridge.handleAction ("setScenePos", obj ({ { "pos", 0.2 } }));             // editing B with the slider anywhere
    edit ("B");
    setParam ("flt_cutoff", 6000.0);
    setParam ("osc1_model", 15);
    REQUIRE (std::abs (apvts.getRawParameterValue ("flt_cutoff")->load() - 400.0f) < 0.5f); // A untouched
    REQUIRE (scene.changes() == 2);
    REQUIRE (std::abs (scene.get (cutoffIndex) - 6000.0f) < 1.0f);

    auto synth = bridge.buildSnapshot()["synth"];
    REQUIRE (bridge.buildSnapshot()["scene"]["editing"] == "B");
    REQUIRE ((int) bridge.buildSnapshot()["scene"]["changes"] == 2);
    auto cutoff = param (synth, "flt_cutoff");
    REQUIRE (std::abs ((float) (double) cutoff["value"] - 6000.0f) < 1.0f); // the knob shows B
    REQUIRE ((double) cutoff["a"] < (double) cutoff["b"]);
    REQUIRE (param (synth, "osc1_model")["text"] == "Speech");
    REQUIRE_FALSE (param (synth, "flt_res").getDynamicObject()->hasProperty ("b")); // unchanged in B

    setParam ("osc1_model", (double) apvts.getRawParameterValue ("osc1_model")->load()); // back to A's value
    REQUIRE (scene.changes() == 1);
    setParam ("flt_res", 0.9);
    REQUIRE (scene.changes() == 2);
    bridge.handleAction ("clearSynthSceneValue", obj ({ { "id", "flt_res" } })); // a double tap while capturing
    REQUIRE (scene.changes() == 1);
    REQUIRE_FALSE (scene.has ((size_t) SynthScene::indexOf ("flt_res")));

    REQUIRE ((double) bridge.buildSnapshot()["scene"]["pos"] == Catch::Approx (0.2));

    bridge.handleAction ("setScenePos", obj ({ { "pos", 0.3 } }));
    edit ("A");                              // the knobs show A again
    synth = bridge.buildSnapshot()["synth"];
    REQUIRE (bridge.buildSnapshot()["scene"]["editing"] == "A");
    REQUIRE (std::abs ((float) (double) param (synth, "flt_cutoff")["value"] - 400.0f) < 0.5f);

    SECTION ("synth patches keep scene B; older patches clear it") {
        const juce::TemporaryFile folder;
        app.getSynthPatches()->setDirectory (folder.getFile());
        bridge.handleAction ("saveSynthPatch", obj ({ { "name", "Morph" } }));
        bridge.handleAction ("clearSynthSceneB", {});
        REQUIRE (scene.changes() == 0);
        bridge.handleAction ("loadSynthPatch", obj ({ { "name", "Morph" } }));
        REQUIRE (scene.changes() == 1);
        REQUIRE (std::abs (scene.get (cutoffIndex) - 6000.0f) < 1.0f);

        auto old = app.getSynthPatchXml();
        old->deleteAllChildElementsWithTagName ("SceneB");
        app.applySynthPatch (*old);
        REQUIRE (scene.changes() == 0);
    }

    SECTION ("the session keeps scene B and the slider") {
        juce::MemoryBlock saved;
        app.getStateInformation (saved);
        PluginProcessor reopened;
        reopened.setStateInformation (saved.getData(), (int) saved.getSize());
        REQUIRE (reopened.getSynthScene()->changes() == 1);
        REQUIRE (std::abs (reopened.getSynthScene()->get (cutoffIndex) - 6000.0f) < 1.0f);
        REQUIRE (reopened.getAPVTS().getRawParameterValue ("scene_pos")->load() == Catch::Approx (0.3f));
    }

    SECTION ("a sequence preset leaves the slider and scene B alone") {
        auto preset = app.getStateAsXml();
        bridge.handleAction ("setScenePos", obj ({ { "pos", 0.9 } }));
        app.loadStateFromXml (*preset);
        REQUIRE (apvts.getRawParameterValue ("scene_pos")->load() == Catch::Approx (0.9f));
        REQUIRE (scene.changes() == 1);
    }
}
