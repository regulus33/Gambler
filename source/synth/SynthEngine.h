#pragma once

#include "SynthMod.h"
#include "SynthParams.h"
#include "SynthVoice.h"
#include "fx/SynthFx.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <vector>

/**
 * SynthEngine - the built-in synth (standalone only): plays the notes Gambler sends out.
 *
 * Everything runs at 48 kHz (Plaits' native rate) in 12-sample blocks: the voices (mono), then the
 * effects (SynthFx: delay -> widener -> reverb, which make it stereo). The result is resampled to
 * the device rate on the way out, or copied straight through when the device runs at 48 kHz.
 *
 * Voice modes (SynthParams::Mode):
 *  - Mono: one voice; every note restarts the envelopes. A note-off only counts for the note
 *    that's sounding, so a long note's late note-off can't cut the next one short.
 *  - Legato: one voice; a note that arrives while another is held only changes the pitch.
 *  - Overlap: up to kMaxVoices notes ring at once (the oldest is reused when they're all busy).
 *
 * Threading: construct and prepare() off the audio thread; process() is real-time safe (no
 * allocation, no locks).
 */
class SynthEngine {
public:
    static constexpr int kMaxVoices = 4;
    static constexpr double kInternalRate = PlaitsOscillator::kSampleRate;
    static constexpr int kBlockSize = SynthVoice::kBlockSize;

    SynthEngine();

    void prepare (double deviceSampleRate, int maxBlockSize);
    void reset();

    /**
     * Renders one device block and adds it to `buffer`: left to channel 0, right to channel 1
     * (further channels repeat the pair; a mono buffer gets the average). Plays the note-ons and
     * note-offs in `midi` at their positions. When `settings.on` is false it adds nothing, and
     * turning it off clears every voice and effect tail.
     */
    void process (const SynthParams::SynthSettings& settings, juce::AudioBuffer<float>& buffer,
                  const juce::MidiBuffer& midi) noexcept {
        process (settings, nullptr, buffer, midi);
    }

    // With the scene slider: `a` is scene A, `b` scene B (null when B is the same as A), mixed
    // at a.scene (and wherever an LFO on the slider moves it).
    void process (const SynthParams::SynthSettings& a, const SynthParams::SynthSettings* b,
                  juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi) noexcept;

    // The lock lanes' values for this block (see SynthMod::setLocks).
    void setLocks (const std::array<float, 64>& normalised) noexcept { modulation.setLocks (normalised); }

    // Exposed for tests.
    const SynthParams::SynthSettings& lastModulatedSettings() const noexcept { return modulated; }
    void noteOn (int note) noexcept;
    void noteOff (int note) noexcept;
    void allNotesOff() noexcept;
    int activeVoices() const noexcept;

private:
    // Renders one 12-sample block into fifoL/fifoR at `offset`.
    void renderInternal (int offset) noexcept;
    void addToOutput (juce::AudioBuffer<float>& buffer, int start, const float* l, const float* r, int count) noexcept;
    void handle (const juce::MidiMessage& m) noexcept;
    SynthVoice* voiceForNewNote() noexcept;

    std::array<SynthVoice, kMaxVoices> voices;
    std::unique_ptr<SynthFx> fx;
    SynthMod modulation;
    SynthParams::SynthSettings modulated; // this engine block's settings, after the LFOs
    SynthParams::SynthSettings base;      // this device block's scenes mixed at the slider
    const SynthParams::SynthSettings* sceneA = nullptr; // during process() only
    const SynthParams::SynthSettings* sceneB = nullptr;
    bool wasOn = false;
    SynthParams::Mode mode = SynthParams::Mode::Mono;
    juce::uint32 noteCounter = 0;

    double deviceRate = kInternalRate;
    double ratio = 1.0;  // internal samples per device sample
    bool resampling = false;

    // Rendered 48 kHz stereo samples waiting for the resampler (or, at 48 kHz, for the output).
    std::vector<float> fifoL, fifoR;
    int fifoCount = 0;
    juce::WindowedSincInterpolator interpolatorL, interpolatorR;
    std::vector<float> resampledL, resampledR;
};
