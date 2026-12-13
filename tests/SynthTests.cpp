#include "helpers/test_helpers.h"
#include <PluginProcessor.h>
#include <bridge/UiBridge.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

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
        return s;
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

TEST_CASE ("Loading a preset leaves the synth switched on or off", "[synth]") {
    AsStandalone standalone;
    PluginProcessor app;
    auto* on = app.getAPVTS().getParameter (SynthParams::ID::ON);

    auto preset = app.getStateAsXml(); // saved with the synth off
    on->setValueNotifyingHost (1.0f);
    app.loadStateFromXml (*preset);
    REQUIRE (app.getAPVTS().getRawParameterValue (SynthParams::ID::ON)->load() == 1.0f);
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
}
