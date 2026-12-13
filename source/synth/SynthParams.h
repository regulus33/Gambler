#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <vector>

/**
 * SynthParams - the built-in synth's parameters (standalone only, see docs/ARCHITECTURE.md).
 *
 * They live in the APVTS like every other small automatable value, but only the standalone adds
 * them: the plugin formats are MIDI effects and have no synth. SynthSettings is a plain copy the
 * audio thread takes once per block, so the voices never read atomics sample by sample.
 */
namespace SynthParams {

    namespace ID {
        inline const juce::String ON = "synth_on";
        inline const juce::String MODE = "synth_mode";
        inline const juce::String VOLUME = "synth_volume";

        inline juce::String osc (int index, const char* name) { return "osc" + juce::String (index + 1) + "_" + name; }

        inline const juce::String CUTOFF = "flt_cutoff";
        inline const juce::String RESONANCE = "flt_res";
        inline const juce::String DRIVE = "flt_drive";
        inline const juce::String ENV_AMOUNT = "flt_env";

        // Envelope stages: fenv_a/d/s/r (filter) and aenv_a/d/s/r (amp).
        inline const char* const FILTER_ENV[4] = { "fenv_a", "fenv_d", "fenv_s", "fenv_r" };
        inline const char* const AMP_ENV[4] = { "aenv_a", "aenv_d", "aenv_s", "aenv_r" };
    }

    constexpr int kNumOscillators = 2;

    enum class Mode { Mono = 0, Legato = 1, Overlap = 2 };

    // The oscillator models in the order the Plaits voice registers its engines. Our own names:
    // nothing here carries the original module's branding.
    inline const juce::StringArray& modelNames() {
        static const juce::StringArray names {
            "Filtered analog", "Phase distortion", "6-op FM 1", "6-op FM 2", "6-op FM 3", "Wave terrain",
            "String machine", "Chiptune", "Virtual analog", "Waveshaper", "2-op FM", "Formant",
            "Harmonic", "Wavetable", "Chords", "Speech", "Swarm", "Filtered noise",
            "Particles", "String", "Modal", "Bass drum", "Snare drum", "Hi-hat" };
        return names;
    }
    constexpr int kDefaultModel = 8; // Virtual analog

    struct Adsr {
        float attack = 0.005f, decay = 0.3f, sustain = 0.7f, release = 0.4f; // seconds, sustain 0..1
    };

    struct Oscillator {
        int model = kDefaultModel;
        float harmonics = 0.5f, timbre = 0.5f, morph = 0.5f, decay = 0.5f; // 0..1
        float level = 0.8f;                                                 // 0..1
        int octave = 0;                                                     // -2..+2
        float fine = 0.0f;                                                  // cents
    };

    struct SynthSettings {
        bool on = false;
        Mode mode = Mode::Mono;
        float volume = 0.5f; // linear gain
        std::array<Oscillator, kNumOscillators> osc {};
        float cutoff = 1200.0f, resonance = 0.2f, drive = 1.5f, envAmount = 0.4f; // Hz, 0..1, 1..10, -1..1
        Adsr filterEnv { 0.005f, 0.4f, 0.3f, 0.4f };
        Adsr ampEnv {};
    };

    // Adds the synth's parameters to a layout (the standalone's only).
    inline void addTo (juce::AudioProcessorValueTreeState::ParameterLayout& layout) {
        using namespace juce;
        constexpr int v = 1;
        const SynthSettings d;

        auto skewed = [] (float min, float max, float centre) {
            NormalisableRange<float> r (min, max);
            r.setSkewForCentre (centre);
            return r;
        };
        auto addFloat = [&] (const String& id, const String& name, NormalisableRange<float> range, float def) {
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { id, v }, name, range, def));
        };
        auto addEnv = [&] (const String& prefix, const char* const* ids, const Adsr& e) {
            const auto time = skewed (0.001f, 10.0f, 0.5f);
            addFloat (ids[0], prefix + " attack", time, e.attack);
            addFloat (ids[1], prefix + " decay", time, e.decay);
            addFloat (ids[2], prefix + " sustain", { 0.0f, 1.0f }, e.sustain);
            addFloat (ids[3], prefix + " release", time, e.release);
        };

        layout.add (std::make_unique<AudioParameterBool> (ParameterID { ID::ON, v }, "Synth on", d.on));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ID::MODE, v }, "Voice mode",
                                                            StringArray { "Mono", "Legato", "Overlap" }, 0));
        addFloat (ID::VOLUME, "Synth volume", { -60.0f, 6.0f, 0.1f }, -6.0f);

        for (int i = 0; i < kNumOscillators; ++i) {
            const auto n = "Osc " + String (i + 1) + " ";
            const Oscillator o;
            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ID::osc (i, "model"), v }, n + "model",
                                                                modelNames(), o.model));
            addFloat (ID::osc (i, "harmonics"), n + "harmonics", { 0.0f, 1.0f }, o.harmonics);
            addFloat (ID::osc (i, "timbre"), n + "timbre", { 0.0f, 1.0f }, o.timbre);
            addFloat (ID::osc (i, "morph"), n + "morph", { 0.0f, 1.0f }, o.morph);
            addFloat (ID::osc (i, "decay"), n + "decay", { 0.0f, 1.0f }, o.decay);
            addFloat (ID::osc (i, "level"), n + "level", { 0.0f, 1.0f }, i == 0 ? o.level : 0.0f);
            layout.add (std::make_unique<AudioParameterInt> (ParameterID { ID::osc (i, "octave"), v }, n + "octave", -2, 2, 0));
            addFloat (ID::osc (i, "fine"), n + "fine", { -100.0f, 100.0f }, 0.0f);
        }

        addFloat (ID::CUTOFF, "Filter cutoff", skewed (20.0f, 20000.0f, 1000.0f), d.cutoff);
        addFloat (ID::RESONANCE, "Filter resonance", { 0.0f, 1.0f }, d.resonance);
        addFloat (ID::DRIVE, "Filter drive", { 1.0f, 10.0f }, d.drive);
        addFloat (ID::ENV_AMOUNT, "Filter envelope", { -1.0f, 1.0f }, d.envAmount);

        addEnv ("Filter env", ID::FILTER_ENV, d.filterEnv);
        addEnv ("Amp env", ID::AMP_ENV, d.ampEnv);
    }

    // How the UI lists the parameters: group, parameter ID, short label and display unit.
    // Units: "choice", "db", "pct" (0..1 shown as %), "int", "cents", "hz", "x" (drive), "s" (time),
    // "bipolar" (-1..1 shown as ±%).
    struct UiEntry { juce::String group, id, label, unit; };
    inline const std::vector<UiEntry>& uiLayout() {
        static const std::vector<UiEntry> entries = [] {
            std::vector<UiEntry> e {
                { "Voice", ID::MODE, "Mode", "choice" },
                { "Voice", ID::VOLUME, "Volume", "db" },
            };
            for (int i = 0; i < kNumOscillators; ++i) {
                const auto g = "Oscillator " + juce::String (i + 1);
                e.push_back ({ g, ID::osc (i, "model"), "Model", "choice" });
                e.push_back ({ g, ID::osc (i, "harmonics"), "Harmonics", "pct" });
                e.push_back ({ g, ID::osc (i, "timbre"), "Timbre", "pct" });
                e.push_back ({ g, ID::osc (i, "morph"), "Morph", "pct" });
                e.push_back ({ g, ID::osc (i, "decay"), "Decay", "pct" });
                e.push_back ({ g, ID::osc (i, "level"), "Level", "pct" });
                e.push_back ({ g, ID::osc (i, "octave"), "Octave", "int" });
                e.push_back ({ g, ID::osc (i, "fine"), "Fine", "cents" });
            }
            e.push_back ({ "Filter", ID::CUTOFF, "Cutoff", "hz" });
            e.push_back ({ "Filter", ID::RESONANCE, "Resonance", "pct" });
            e.push_back ({ "Filter", ID::DRIVE, "Drive", "x" });
            e.push_back ({ "Filter", ID::ENV_AMOUNT, "Env amount", "bipolar" });
            const char* stages[4] = { "Attack", "Decay", "Sustain", "Release" };
            for (int k = 0; k < 4; ++k)
                e.push_back ({ "Filter envelope", ID::FILTER_ENV[k], stages[k], k == 2 ? "pct" : "s" });
            for (int k = 0; k < 4; ++k)
                e.push_back ({ "Amp envelope", ID::AMP_ENV[k], stages[k], k == 2 ? "pct" : "s" });
            return e;
        }();
        return entries;
    }

    inline juce::String formatValue (const juce::String& unit, float v) {
        using juce::String;
        if (unit == "db") return v <= -59.9f ? String ("-inf dB") : String (v, 1) + " dB";
        if (unit == "pct") return String (juce::roundToInt (v * 100.0f)) + "%";
        if (unit == "bipolar") return (v > 0.0f ? "+" : "") + String (juce::roundToInt (v * 100.0f)) + "%";
        if (unit == "int") return (v > 0.0f ? "+" : "") + String (juce::roundToInt (v));
        if (unit == "cents") return (v > 0.0f ? "+" : "") + String (juce::roundToInt (v)) + " ct";
        if (unit == "hz") return v >= 1000.0f ? String (v / 1000.0f, 2) + " kHz" : String (juce::roundToInt (v)) + " Hz";
        if (unit == "x") return String (v, 1) + "x";
        if (unit == "s") return v < 1.0f ? String (juce::roundToInt (v * 1000.0f)) + " ms" : String (v, 2) + " s";
        return String (v);
    }

    /**
     * Reads the synth's parameters out of the APVTS. Holds the raw atomics, so read() is cheap and
     * safe on the audio thread. valid() is false when the layout has no synth (plugin formats).
     */
    class Reader {
    public:
        explicit Reader (juce::AudioProcessorValueTreeState& apvts) {
            auto p = [&] (const juce::String& id) { return apvts.getRawParameterValue (id); };
            on = p (ID::ON);
            if (on == nullptr) return;
            mode = p (ID::MODE);
            volume = p (ID::VOLUME);
            for (int i = 0; i < kNumOscillators; ++i) {
                auto& o = osc[(size_t) i];
                o = { p (ID::osc (i, "model")), p (ID::osc (i, "harmonics")), p (ID::osc (i, "timbre")),
                      p (ID::osc (i, "morph")), p (ID::osc (i, "decay")), p (ID::osc (i, "level")),
                      p (ID::osc (i, "octave")), p (ID::osc (i, "fine")) };
            }
            cutoff = p (ID::CUTOFF);
            resonance = p (ID::RESONANCE);
            drive = p (ID::DRIVE);
            envAmount = p (ID::ENV_AMOUNT);
            auto env = [&] (const char* const* ids) { return EnvPtrs { p (ids[0]), p (ids[1]), p (ids[2]), p (ids[3]) }; };
            fenv = env (ID::FILTER_ENV);
            aenv = env (ID::AMP_ENV);
        }

        bool valid() const noexcept { return on != nullptr; }

        void read (SynthSettings& s) const noexcept {
            if (!valid()) { s.on = false; return; }
            s.on = on->load() > 0.5f;
            s.mode = static_cast<Mode> (juce::jlimit (0, 2, (int) std::lround (mode->load())));
            s.volume = juce::Decibels::decibelsToGain (volume->load(), -60.0f);
            for (size_t i = 0; i < osc.size(); ++i) {
                const auto& a = osc[i];
                auto& o = s.osc[i];
                o.model = juce::jlimit (0, modelNames().size() - 1, (int) std::lround (a.model->load()));
                o.harmonics = a.harmonics->load();
                o.timbre = a.timbre->load();
                o.morph = a.morph->load();
                o.decay = a.decay->load();
                o.level = a.level->load();
                o.octave = (int) std::lround (a.octave->load());
                o.fine = a.fine->load();
            }
            s.cutoff = cutoff->load();
            s.resonance = resonance->load();
            s.drive = drive->load();
            s.envAmount = envAmount->load();
            s.filterEnv = fenv.read();
            s.ampEnv = aenv.read();
        }

    private:
        using P = std::atomic<float>*;
        struct OscPtrs { P model, harmonics, timbre, morph, decay, level, octave, fine; };
        struct EnvPtrs {
            P a, d, s, r;
            Adsr read() const noexcept { return { a->load(), d->load(), s->load(), r->load() }; }
        };
        P on = nullptr, mode = nullptr, volume = nullptr, cutoff = nullptr, resonance = nullptr, drive = nullptr, envAmount = nullptr;
        std::array<OscPtrs, kNumOscillators> osc {};
        EnvPtrs fenv {}, aenv {};
    };
}
