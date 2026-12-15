#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <cmath>
#include <unordered_map>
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
        inline const juce::String SCENE = "scene_pos"; // the A/B scene slider: 0 = A, 1 = B

        inline juce::String osc (int index, const char* name) { return "osc" + juce::String (index + 1) + "_" + name; }

        inline const juce::String CUTOFF = "flt_cutoff";
        inline const juce::String RESONANCE = "flt_res";
        inline const juce::String DRIVE = "flt_drive";
        inline const juce::String ENV_AMOUNT = "flt_env";

        // Envelope stages: fenv_a/d/s/r (filter) and aenv_a/d/s/r (amp).
        inline const char* const FILTER_ENV[4] = { "fenv_a", "fenv_d", "fenv_s", "fenv_r" };
        inline const char* const AMP_ENV[4] = { "aenv_a", "aenv_d", "aenv_s", "aenv_r" };

        // Effects: delay -> widener -> reverb.
        inline const juce::String DELAY_TIME = "dly_time";
        inline const juce::String DELAY_FEEDBACK = "dly_feedback";
        inline const juce::String DELAY_TONE = "dly_tone";
        inline const juce::String DELAY_STYLE = "dly_style";
        inline const juce::String DELAY_MIX = "dly_mix";
        inline const juce::String WIDEN_OFFSET = "wide_offset";
        inline const juce::String WIDEN_MIX = "wide_mix";
        inline const juce::String REVERB_TYPE = "rev_type";
        inline const juce::String REVERB_SIZE = "rev_size";
        inline const juce::String REVERB_DECAY = "rev_decay";
        inline const juce::String REVERB_TONE = "rev_tone";
        inline const juce::String REVERB_MOD = "rev_mod";
        inline const juce::String REVERB_PREDELAY = "rev_predelay";
        inline const juce::String REVERB_LOWCUT = "rev_lowcut";
        inline const juce::String REVERB_MIX = "rev_mix";

        // LFOs (lfo1_shape ...) and mod matrix rows (mod1_source ...), counted from 1.
        inline juce::String lfo (int index, const char* name) { return "lfo" + juce::String (index + 1) + "_" + name; }
        inline juce::String mod (int index, const char* name) { return "mod" + juce::String (index + 1) + "_" + name; }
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

    // Delay times as note values, and their length in quarter notes.
    inline const juce::StringArray& delayDivisionNames() {
        static const juce::StringArray names { "1/32", "1/16T", "1/16", "1/16D", "1/8T", "1/8",
                                               "1/8D", "1/4T", "1/4", "1/4D", "1/2", "1/2D" };
        return names;
    }
    constexpr float kDelayDivisionBeats[] = { 0.125f, 1.0f / 6.0f, 0.25f, 0.375f, 1.0f / 3.0f, 0.5f,
                                              0.75f, 2.0f / 3.0f, 1.0f, 1.5f, 2.0f, 3.0f };
    constexpr int kDefaultDelayDivision = 6; // 1/8D

    enum class DelayStyle { Stereo = 0, PingPong = 1 };
    // Drift: smooth, slowly moving wash (CloudReverb). Abyss: dark, bottomless space that never
    // fades at full decay (GalacticReverb).
    enum class ReverbType { Drift = 0, Abyss = 1 };

    constexpr int kNumLfos = 3;
    constexpr int kNumModRows = 8;

    enum class LfoShape { Sine = 0, Triangle, SawUp, SawDown, Square, SampleHold, Random };
    inline const juce::StringArray& lfoShapeNames() {
        static const juce::StringArray names { "Sine", "Triangle", "Saw up", "Saw down", "Square", "S&H", "Random" };
        return names;
    }
    // LFO rates as note values (4/4 bars), and their length in quarter notes.
    inline const juce::StringArray& lfoDivisionNames() {
        static const juce::StringArray names { "1/32", "1/16T", "1/16", "1/16D", "1/8T", "1/8", "1/8D", "1/4T",
                                               "1/4", "1/4D", "1/2", "1/2D", "1 bar", "2 bars", "4 bars", "8 bars" };
        return names;
    }
    constexpr double kLfoDivisionBeats[] = { 0.125, 1.0 / 6.0, 0.25, 0.375, 1.0 / 3.0, 0.5, 0.75, 2.0 / 3.0,
                                             1.0, 1.5, 2.0, 3.0, 4.0, 8.0, 16.0, 32.0 };
    constexpr int kDefaultLfoDivision = 12; // 1 bar

    struct LfoSettings {
        LfoShape shape = LfoShape::Sine;
        bool synced = true;
        int division = kDefaultLfoDivision;
        float hz = 1.0f;       // free rate
        bool retrigger = false; // restart on each new note
        float phase = 0.0f;    // start point, 0..1 of a cycle
    };

    struct ModRow {
        int source = 0;      // 0 off, 1..kNumLfos
        int target = 0;      // 0 none, else 1 + index into modTargets()
        float amount = 0.5f; // -1..1 of the target's range
    };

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
        float scene = 0.0f; // the scene slider (0 = A, 1 = B); not part of a scene or a patch
        Mode mode = Mode::Mono;
        float volume = 0.5f; // linear gain
        std::array<Oscillator, kNumOscillators> osc {};
        float cutoff = 1200.0f, resonance = 0.2f, drive = 1.5f, envAmount = 0.4f; // Hz, 0..1, 1..10, -1..1
        Adsr filterEnv { 0.005f, 0.4f, 0.3f, 0.4f };
        Adsr ampEnv {};

        struct Fx {
            int delayDivision = kDefaultDelayDivision;
            float delayFeedback = 0.4f, delayTone = 0.6f, delayMix = 0.0f; // 0..0.95, 0..1, 0..1
            DelayStyle delayStyle = DelayStyle::Stereo;
            float widenMs = 0.0f, widenMix = 1.0f;                           // -200..200 (- = left), 0..1
            ReverbType reverbType = ReverbType::Drift;
            float reverbSize = 0.7f, reverbDecay = 0.7f, reverbTone = 0.5f, reverbMod = 0.4f; // 0..1
            float reverbPredelayMs = 20.0f, reverbLowCut = 120.0f, reverbMix = 0.3f;         // ms, Hz, 0..1
        } fx;

        std::array<LfoSettings, kNumLfos> lfo {};
        std::array<ModRow, kNumModRows> mod {};

        // Not parameters: the processor fills these in every block.
        double bpm = 120.0;
        bool playing = false; // the sequencer is running (synced LFOs restart when it starts)
    };

    /**
     * What the mod matrix can move: the synth's continuous parameters, read and written in their
     * real units on a SynthSettings. APPEND ONLY: a row's target is saved as its position here
     * (patches also store the ID, see PluginProcessor::applySynthPatch). Ranges must match addTo()
     * (a test checks).
     */
    struct ModTarget {
        juce::String id, label;
        juce::NormalisableRange<float> range;
        float (*get) (const SynthSettings&);
        void (*set) (SynthSettings&, float);
    };
    inline juce::NormalisableRange<float> skewedRange (float min, float max, float centre) {
        juce::NormalisableRange<float> r (min, max);
        r.setSkewForCentre (centre);
        return r;
    }
    inline const std::vector<ModTarget>& modTargets() {
        static const std::vector<ModTarget> targets = [] {
            using R = juce::NormalisableRange<float>;
            std::vector<ModTarget> t;
#define GAMBLER_TARGET(id, label, range, field) \
            t.push_back ({ id, label, range, [] (const SynthSettings& s) { return (float) (s.field); }, \
                           [] (SynthSettings& s, float v) { s.field = v; } })
            t.push_back ({ ID::VOLUME, "Volume", R (-60.0f, 6.0f, 0.1f),
                           [] (const SynthSettings& s) { return juce::Decibels::gainToDecibels (s.volume, -60.0f); },
                           [] (SynthSettings& s, float v) { s.volume = juce::Decibels::decibelsToGain (v, -60.0f); } });
#define GAMBLER_OSC_TARGETS(i) \
            GAMBLER_TARGET (ID::osc (i, "harmonics"), "Osc harmonics", R (0.0f, 1.0f), osc[i].harmonics); \
            GAMBLER_TARGET (ID::osc (i, "timbre"), "Osc timbre", R (0.0f, 1.0f), osc[i].timbre); \
            GAMBLER_TARGET (ID::osc (i, "morph"), "Osc morph", R (0.0f, 1.0f), osc[i].morph); \
            GAMBLER_TARGET (ID::osc (i, "decay"), "Osc decay", R (0.0f, 1.0f), osc[i].decay); \
            GAMBLER_TARGET (ID::osc (i, "level"), "Osc level", R (0.0f, 1.0f), osc[i].level); \
            GAMBLER_TARGET (ID::osc (i, "fine"), "Osc fine", R (-100.0f, 100.0f), osc[i].fine)
            GAMBLER_OSC_TARGETS (0);
            GAMBLER_OSC_TARGETS (1);
#undef GAMBLER_OSC_TARGETS
            GAMBLER_TARGET (ID::CUTOFF, "Cutoff", skewedRange (20.0f, 20000.0f, 1000.0f), cutoff);
            GAMBLER_TARGET (ID::RESONANCE, "Resonance", R (0.0f, 1.0f), resonance);
            GAMBLER_TARGET (ID::DRIVE, "Drive", R (1.0f, 10.0f), drive);
            GAMBLER_TARGET (ID::ENV_AMOUNT, "Filter env amount", R (-1.0f, 1.0f), envAmount);
            const auto time = skewedRange (0.001f, 10.0f, 0.5f);
            GAMBLER_TARGET (ID::FILTER_ENV[0], "Filter env attack", time, filterEnv.attack);
            GAMBLER_TARGET (ID::FILTER_ENV[1], "Filter env decay", time, filterEnv.decay);
            GAMBLER_TARGET (ID::FILTER_ENV[2], "Filter env sustain", R (0.0f, 1.0f), filterEnv.sustain);
            GAMBLER_TARGET (ID::FILTER_ENV[3], "Filter env release", time, filterEnv.release);
            GAMBLER_TARGET (ID::AMP_ENV[0], "Amp attack", time, ampEnv.attack);
            GAMBLER_TARGET (ID::AMP_ENV[1], "Amp decay", time, ampEnv.decay);
            GAMBLER_TARGET (ID::AMP_ENV[2], "Amp sustain", R (0.0f, 1.0f), ampEnv.sustain);
            GAMBLER_TARGET (ID::AMP_ENV[3], "Amp release", time, ampEnv.release);
            GAMBLER_TARGET (ID::DELAY_FEEDBACK, "Delay feedback", R (0.0f, 0.95f), fx.delayFeedback);
            GAMBLER_TARGET (ID::DELAY_TONE, "Delay tone", R (0.0f, 1.0f), fx.delayTone);
            GAMBLER_TARGET (ID::DELAY_MIX, "Delay mix", R (0.0f, 1.0f), fx.delayMix);
            GAMBLER_TARGET (ID::WIDEN_OFFSET, "Widener offset", R (-200.0f, 200.0f, 0.1f), fx.widenMs);
            GAMBLER_TARGET (ID::WIDEN_MIX, "Widener mix", R (0.0f, 1.0f), fx.widenMix);
            GAMBLER_TARGET (ID::REVERB_SIZE, "Reverb size", R (0.0f, 1.0f), fx.reverbSize);
            GAMBLER_TARGET (ID::REVERB_DECAY, "Reverb decay", R (0.0f, 1.0f), fx.reverbDecay);
            GAMBLER_TARGET (ID::REVERB_TONE, "Reverb tone", R (0.0f, 1.0f), fx.reverbTone);
            GAMBLER_TARGET (ID::REVERB_MOD, "Reverb modulation", R (0.0f, 1.0f), fx.reverbMod);
            GAMBLER_TARGET (ID::REVERB_PREDELAY, "Reverb pre-delay", skewedRange (0.0f, 500.0f, 80.0f), fx.reverbPredelayMs);
            GAMBLER_TARGET (ID::REVERB_LOWCUT, "Reverb low cut", skewedRange (20.0f, 1000.0f, 150.0f), fx.reverbLowCut);
            GAMBLER_TARGET (ID::REVERB_MIX, "Reverb mix", R (0.0f, 1.0f), fx.reverbMix);
            GAMBLER_TARGET (ID::SCENE, "Scene", R (0.0f, 1.0f), scene);
#undef GAMBLER_TARGET
            // the oscillator labels, with their numbers
            for (auto& target : t)
                for (int i = 0; i < kNumOscillators; ++i)
                    if (target.id.startsWith ("osc" + juce::String (i + 1) + "_"))
                        target.label = "Osc " + juce::String (i + 1) + " " + target.id.fromFirstOccurrenceOf ("_", false, false);
            return t;
        }();
        return targets;
    }
    inline juce::StringArray modTargetNames() {
        juce::StringArray names { "None" };
        for (const auto& t : modTargets()) names.add (t.label);
        return names;
    }

    /**
     * What glides between scene A and B: the mod targets (except the slider itself) plus the
     * LFOs' free rate and phase and the mod rows' amounts. Everything else switches halfway.
     */
    inline const std::vector<ModTarget>& sceneGliders() {
        static const std::vector<ModTarget> gliders = [] {
            std::vector<ModTarget> g;
            for (const auto& t : modTargets())
                if (t.id != ID::SCENE) g.push_back (t);
#define GAMBLER_GLIDER(id, range, field) \
            g.push_back ({ id, id, range, [] (const SynthSettings& s) { return (float) (s.field); }, \
                           [] (SynthSettings& s, float v) { s.field = v; } })
            GAMBLER_GLIDER (ID::lfo (0, "hz"), skewedRange (0.05f, 20.0f, 1.0f), lfo[0].hz);
            GAMBLER_GLIDER (ID::lfo (1, "hz"), skewedRange (0.05f, 20.0f, 1.0f), lfo[1].hz);
            GAMBLER_GLIDER (ID::lfo (2, "hz"), skewedRange (0.05f, 20.0f, 1.0f), lfo[2].hz);
            GAMBLER_GLIDER (ID::lfo (0, "phase"), juce::NormalisableRange<float> (0.0f, 1.0f), lfo[0].phase);
            GAMBLER_GLIDER (ID::lfo (1, "phase"), juce::NormalisableRange<float> (0.0f, 1.0f), lfo[1].phase);
            GAMBLER_GLIDER (ID::lfo (2, "phase"), juce::NormalisableRange<float> (0.0f, 1.0f), lfo[2].phase);
            for (int i = 0; i < kNumModRows; ++i) {
                // one per row: captureless lambdas need the index fixed, so spell them out via a table
                static const std::array<float (*) (const SynthSettings&), kNumModRows> getters {
                    [] (const SynthSettings& s) { return s.mod[0].amount; }, [] (const SynthSettings& s) { return s.mod[1].amount; },
                    [] (const SynthSettings& s) { return s.mod[2].amount; }, [] (const SynthSettings& s) { return s.mod[3].amount; },
                    [] (const SynthSettings& s) { return s.mod[4].amount; }, [] (const SynthSettings& s) { return s.mod[5].amount; },
                    [] (const SynthSettings& s) { return s.mod[6].amount; }, [] (const SynthSettings& s) { return s.mod[7].amount; } };
                static const std::array<void (*) (SynthSettings&, float), kNumModRows> setters {
                    [] (SynthSettings& s, float v) { s.mod[0].amount = v; }, [] (SynthSettings& s, float v) { s.mod[1].amount = v; },
                    [] (SynthSettings& s, float v) { s.mod[2].amount = v; }, [] (SynthSettings& s, float v) { s.mod[3].amount = v; },
                    [] (SynthSettings& s, float v) { s.mod[4].amount = v; }, [] (SynthSettings& s, float v) { s.mod[5].amount = v; },
                    [] (SynthSettings& s, float v) { s.mod[6].amount = v; }, [] (SynthSettings& s, float v) { s.mod[7].amount = v; } };
                g.push_back ({ ID::mod (i, "amount"), ID::mod (i, "amount"), juce::NormalisableRange<float> (-1.0f, 1.0f),
                               getters[(size_t) i], setters[(size_t) i] });
            }
#undef GAMBLER_GLIDER
            return g;
        }();
        return gliders;
    }

    /**
     * The settings between scene A and scene B at `pos` (0..1): gliding values move in their
     * normalised range, everything else is A's below halfway and B's from halfway. The fields that
     * aren't scene settings (on, the slider, tempo, transport) come from A.
     */
    inline void morph (const SynthSettings& a, const SynthSettings& b, float pos, SynthSettings& out) noexcept {
        out = pos < 0.5f ? a : b;
        out.on = a.on;
        out.scene = a.scene;
        out.bpm = a.bpm;
        out.playing = a.playing;
        if (pos <= 0.0f || pos >= 1.0f) return; // exactly A or B
        for (const auto& g : sceneGliders()) {
            const float va = g.get (a), vb = g.get (b);
            if (va == vb) continue;
            const float na = g.range.convertTo0to1 (juce::jlimit (g.range.start, g.range.end, va));
            const float nb = g.range.convertTo0to1 (juce::jlimit (g.range.start, g.range.end, vb));
            g.set (out, g.range.convertFrom0to1 (na + (nb - na) * pos));
        }
    }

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
        // ID::SCENE (the slider) is in the main layout (Params.h): the sequence has scenes too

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

        const auto& f = d.fx;
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ID::DELAY_TIME, v }, "Delay time",
                                                            delayDivisionNames(), f.delayDivision));
        addFloat (ID::DELAY_FEEDBACK, "Delay feedback", { 0.0f, 0.95f }, f.delayFeedback);
        addFloat (ID::DELAY_TONE, "Delay tone", { 0.0f, 1.0f }, f.delayTone);
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ID::DELAY_STYLE, v }, "Delay style",
                                                            StringArray { "Stereo", "Ping-pong" }, 0));
        addFloat (ID::DELAY_MIX, "Delay mix", { 0.0f, 1.0f }, f.delayMix);
        addFloat (ID::WIDEN_OFFSET, "Widener offset", { -200.0f, 200.0f, 0.1f }, f.widenMs);
        addFloat (ID::WIDEN_MIX, "Widener mix", { 0.0f, 1.0f }, f.widenMix);
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ID::REVERB_TYPE, v }, "Reverb type",
                                                            StringArray { "Drift", "Abyss" }, 0));
        addFloat (ID::REVERB_SIZE, "Reverb size", { 0.0f, 1.0f }, f.reverbSize);
        addFloat (ID::REVERB_DECAY, "Reverb decay", { 0.0f, 1.0f }, f.reverbDecay);
        addFloat (ID::REVERB_TONE, "Reverb tone", { 0.0f, 1.0f }, f.reverbTone);
        addFloat (ID::REVERB_MOD, "Reverb modulation", { 0.0f, 1.0f }, f.reverbMod);
        addFloat (ID::REVERB_PREDELAY, "Reverb pre-delay", skewed (0.0f, 500.0f, 80.0f), f.reverbPredelayMs);
        addFloat (ID::REVERB_LOWCUT, "Reverb low cut", skewed (20.0f, 1000.0f, 150.0f), f.reverbLowCut);
        addFloat (ID::REVERB_MIX, "Reverb mix", { 0.0f, 1.0f }, f.reverbMix);

        for (int i = 0; i < kNumLfos; ++i) {
            const auto n = "LFO " + String (i + 1) + " ";
            const LfoSettings l;
            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ID::lfo (i, "shape"), v }, n + "shape",
                                                                lfoShapeNames(), (int) l.shape));
            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ID::lfo (i, "sync"), v }, n + "rate mode",
                                                                StringArray { "Hz", "Sync" }, l.synced ? 1 : 0));
            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ID::lfo (i, "rate"), v }, n + "rate",
                                                                lfoDivisionNames(), l.division));
            addFloat (ID::lfo (i, "hz"), n + "free rate", skewed (0.05f, 20.0f, 1.0f), l.hz);
            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ID::lfo (i, "retrig"), v }, n + "retrigger",
                                                                StringArray { "Free", "Note" }, l.retrigger ? 1 : 0));
            addFloat (ID::lfo (i, "phase"), n + "phase", { 0.0f, 1.0f }, l.phase);
        }
        const auto sources = [] {
            StringArray s { "Off" };
            for (int i = 0; i < kNumLfos; ++i) s.add ("LFO " + String (i + 1));
            return s;
        }();
        for (int i = 0; i < kNumModRows; ++i) {
            const auto n = "Mod " + String (i + 1) + " ";
            const ModRow r;
            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ID::mod (i, "source"), v }, n + "source", sources, r.source));
            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ID::mod (i, "target"), v }, n + "target",
                                                                modTargetNames(), r.target));
            addFloat (ID::mod (i, "amount"), n + "amount", { -1.0f, 1.0f }, r.amount);
        }
    }

    // How the UI lists the parameters: group, parameter ID, short label and display unit.
    // Units: "choice", "db", "pct" (0..1 shown as %), "int", "cents", "hz", "x" (drive), "s" (time),
    // "bipolar" (-1..1 shown as ±%), "ms", "side" (-200..200 ms: left when negative, right when positive).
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
            e.push_back ({ "Delay", ID::DELAY_TIME, "Time", "choice" });
            e.push_back ({ "Delay", ID::DELAY_FEEDBACK, "Feedback", "pct" });
            e.push_back ({ "Delay", ID::DELAY_TONE, "Tone", "pct" });
            e.push_back ({ "Delay", ID::DELAY_STYLE, "Style", "choice" });
            e.push_back ({ "Delay", ID::DELAY_MIX, "Mix", "pct" });
            e.push_back ({ "Widener", ID::WIDEN_OFFSET, "Offset", "side" });
            e.push_back ({ "Widener", ID::WIDEN_MIX, "Mix", "pct" });
            e.push_back ({ "Reverb", ID::REVERB_TYPE, "Type", "choice" });
            e.push_back ({ "Reverb", ID::REVERB_SIZE, "Size", "pct" });
            e.push_back ({ "Reverb", ID::REVERB_DECAY, "Decay", "pct" });
            e.push_back ({ "Reverb", ID::REVERB_TONE, "Tone", "pct" });
            e.push_back ({ "Reverb", ID::REVERB_MOD, "Modulation", "pct" });
            e.push_back ({ "Reverb", ID::REVERB_PREDELAY, "Pre-delay", "ms" });
            e.push_back ({ "Reverb", ID::REVERB_LOWCUT, "Low cut", "hz" });
            e.push_back ({ "Reverb", ID::REVERB_MIX, "Mix", "pct" });
            for (int i = 0; i < kNumLfos; ++i) {
                const auto g = "LFO " + juce::String (i + 1);
                e.push_back ({ g, ID::lfo (i, "shape"), "Shape", "choice" });
                e.push_back ({ g, ID::lfo (i, "sync"), "Sync", "choice" });
                e.push_back ({ g, ID::lfo (i, "rate"), "Rate", "choice" });
                e.push_back ({ g, ID::lfo (i, "hz"), "Rate", "hzlfo" });
                e.push_back ({ g, ID::lfo (i, "retrig"), "Retrigger", "choice" });
                e.push_back ({ g, ID::lfo (i, "phase"), "Phase", "deg" });
            }
            for (int i = 0; i < kNumModRows; ++i) {
                const auto g = "Mod " + juce::String (i + 1);
                e.push_back ({ g, ID::mod (i, "source"), "Source", "choice" });
                e.push_back ({ g, ID::mod (i, "target"), "Target", "choice" });
                e.push_back ({ g, ID::mod (i, "amount"), "Amount", "bipolar" });
            }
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
        if (unit == "hzlfo") return v < 1.0f ? String (v, 2) + " Hz" : String (v, 1) + " Hz";
        if (unit == "deg") return String (juce::roundToInt (v * 360.0f)) + juce::String::fromUTF8 ("\u00b0");
        if (unit == "ms") return String (juce::roundToInt (v)) + " ms";
        if (unit == "side") {
            const int ms = juce::roundToInt (std::abs (v));
            return ms == 0 ? String ("Off") : (v < 0.0f ? "L " : "R ") + String (ms) + " ms";
        }
        if (unit == "s") return v < 1.0f ? String (juce::roundToInt (v * 1000.0f)) + " ms" : String (v, 2) + " s";
        return String (v);
    }

    /**
     * Reads the synth's parameters out of the APVTS. Holds the raw atomics, so read() is cheap and
     * safe on the audio thread. valid() is false when the layout has no synth (plugin formats).
     */
    class Reader {
        using P = std::atomic<float>*;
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
            fx = { p (ID::DELAY_TIME), p (ID::DELAY_FEEDBACK), p (ID::DELAY_TONE), p (ID::DELAY_STYLE),
                   p (ID::DELAY_MIX), p (ID::WIDEN_OFFSET), p (ID::WIDEN_MIX), p (ID::REVERB_TYPE),
                   p (ID::REVERB_SIZE), p (ID::REVERB_DECAY), p (ID::REVERB_TONE), p (ID::REVERB_MOD),
                   p (ID::REVERB_PREDELAY), p (ID::REVERB_LOWCUT), p (ID::REVERB_MIX) };
            for (int i = 0; i < kNumLfos; ++i)
                lfo[(size_t) i] = { p (ID::lfo (i, "shape")), p (ID::lfo (i, "sync")), p (ID::lfo (i, "rate")),
                                    p (ID::lfo (i, "hz")), p (ID::lfo (i, "retrig")), p (ID::lfo (i, "phase")) };
            for (int i = 0; i < kNumModRows; ++i)
                mod[(size_t) i] = { p (ID::mod (i, "source")), p (ID::mod (i, "target")), p (ID::mod (i, "amount")) };
            scene = p (ID::SCENE);
            const auto& layout = uiLayout();
            for (size_t i = 0; i < layout.size(); ++i)
                if (auto* ptr = p (layout[i].id)) layoutIndex[ptr] = i;
        }

        bool valid() const noexcept { return on != nullptr; }

        // Scene A: the parameters as they are.
        void read (SynthSettings& s) const noexcept {
            readWith (s, [] (P p) { return p->load(); });
        }

        // Scene B: `b` (a SynthScene) holds a value (real units) per uiLayout() entry, or a "same as A" mark.
        template <typename SceneValues>
        void readB (SynthSettings& s, const SceneValues& b) const noexcept {
            readWith (s, [&] (P p) {
                const auto it = layoutIndex.find (p);
                if (it != layoutIndex.end()) {
                    const float v = b.get (it->second);
                    if (!SceneValues::isSame (v)) return v;
                }
                return p->load();
            });
        }

    private:
        template <typename Load>
        void readWith (SynthSettings& s, Load&& L) const noexcept {
            if (!valid()) { s.on = false; return; }
            s.scene = scene != nullptr ? scene->load() : 0.0f;
            s.on = L (on) > 0.5f;
            s.mode = static_cast<Mode> (juce::jlimit (0, 2, (int) std::lround (L (mode))));
            s.volume = juce::Decibels::decibelsToGain (L (volume), -60.0f);
            for (size_t i = 0; i < osc.size(); ++i) {
                const auto& a = osc[i];
                auto& o = s.osc[i];
                o.model = juce::jlimit (0, modelNames().size() - 1, (int) std::lround (L (a.model)));
                o.harmonics = L (a.harmonics);
                o.timbre = L (a.timbre);
                o.morph = L (a.morph);
                o.decay = L (a.decay);
                o.level = L (a.level);
                o.octave = (int) std::lround (L (a.octave));
                o.fine = L (a.fine);
            }
            s.cutoff = L (cutoff);
            s.resonance = L (resonance);
            s.drive = L (drive);
            s.envAmount = L (envAmount);
            s.filterEnv = fenv.read (L);
            s.ampEnv = aenv.read (L);

            auto& f = s.fx;
            f.delayDivision = juce::jlimit (0, delayDivisionNames().size() - 1, (int) std::lround (L (fx.delayTime)));
            f.delayFeedback = L (fx.delayFeedback);
            f.delayTone = L (fx.delayTone);
            f.delayStyle = L (fx.delayStyle) > 0.5f ? DelayStyle::PingPong : DelayStyle::Stereo;
            f.delayMix = L (fx.delayMix);
            f.widenMs = L (fx.widenOffset);
            f.widenMix = L (fx.widenMix);
            f.reverbType = L (fx.reverbType) > 0.5f ? ReverbType::Abyss : ReverbType::Drift;
            f.reverbSize = L (fx.reverbSize);
            f.reverbDecay = L (fx.reverbDecay);
            f.reverbTone = L (fx.reverbTone);
            f.reverbMod = L (fx.reverbMod);
            f.reverbPredelayMs = L (fx.reverbPredelay);
            f.reverbLowCut = L (fx.reverbLowCut);
            f.reverbMix = L (fx.reverbMix);

            for (size_t i = 0; i < lfo.size(); ++i) {
                const auto& a = lfo[i];
                auto& l = s.lfo[i];
                l.shape = static_cast<LfoShape> (juce::jlimit (0, lfoShapeNames().size() - 1, (int) std::lround (L (a.shape))));
                l.synced = L (a.sync) > 0.5f;
                l.division = juce::jlimit (0, lfoDivisionNames().size() - 1, (int) std::lround (L (a.rate)));
                l.hz = L (a.hz);
                l.retrigger = L (a.retrig) > 0.5f;
                l.phase = L (a.phase);
            }
            const int numTargets = (int) modTargets().size();
            for (size_t i = 0; i < mod.size(); ++i) {
                auto& r = s.mod[i];
                r.source = juce::jlimit (0, kNumLfos, (int) std::lround (L (mod[i].source)));
                r.target = juce::jlimit (0, numTargets, (int) std::lround (L (mod[i].target)));
                r.amount = L (mod[i].amount);
            }
        }

        struct OscPtrs { P model, harmonics, timbre, morph, decay, level, octave, fine; };
        struct EnvPtrs {
            P a, d, s, r;
            template <typename Load> Adsr read (Load& L) const noexcept { return { L (a), L (d), L (s), L (r) }; }
        };
        P on = nullptr, mode = nullptr, volume = nullptr, cutoff = nullptr, resonance = nullptr, drive = nullptr, envAmount = nullptr;
        std::array<OscPtrs, kNumOscillators> osc {};
        EnvPtrs fenv {}, aenv {};
        struct FxPtrs {
            P delayTime, delayFeedback, delayTone, delayStyle, delayMix, widenOffset, widenMix, reverbType,
              reverbSize, reverbDecay, reverbTone, reverbMod, reverbPredelay, reverbLowCut, reverbMix;
        } fx {};
        struct LfoPtrs { P shape, sync, rate, hz, retrig, phase; };
        struct ModPtrs { P source, target, amount; };
        std::array<LfoPtrs, kNumLfos> lfo {};
        std::array<ModPtrs, kNumModRows> mod {};
        P scene = nullptr;
        std::unordered_map<const std::atomic<float>*, size_t> layoutIndex; // raw value -> uiLayout() index
    };
}
