#pragma once

#include "AnalogEnvelope.h"
#include "LadderFilter.h"
#include "PlaitsOscillator.h"
#include "SynthParams.h"

#include <juce_core/juce_core.h>

/**
 * SynthVoice - two complex oscillators into a driven low-pass ladder with its own envelope, then
 * an amp envelope. Runs at PlaitsOscillator::kSampleRate in blocks of kBlockSize samples. The
 * filter envelope moves the cutoff every sample.
 */
class SynthVoice {
public:
    static constexpr int kBlockSize = PlaitsOscillator::kBlockSize;

    SynthVoice();

    void prepare();
    void reset();

    // Envelope times come from the settings; call once per host block before rendering.
    void setEnvelopes (const SynthParams::SynthSettings& s);

    // New note with both envelopes and the oscillator triggers restarted (from where they are, so
    // a retrigger doesn't click).
    void start (int note) noexcept;
    // Legato: change the pitch only.
    void glideTo (int note) noexcept { currentNote = note; }
    void release() noexcept;
    void kill() noexcept { reset(); }

    // Adds kBlockSize samples to `out`. Does nothing when silent.
    void render (const SynthParams::SynthSettings& s, float* out) noexcept;

    bool isActive() const noexcept { return ampEnv.isActive(); }
    bool isHeld() const noexcept { return held; }
    int note() const noexcept { return currentNote; }
    juce::uint32 startedAt() const noexcept { return startOrder; }
    void setStartOrder (juce::uint32 order) noexcept { startOrder = order; }

private:
    std::array<PlaitsOscillator, SynthParams::kNumOscillators> osc;
    LadderFilter filter;
    AnalogEnvelope filterEnv, ampEnv;

    int currentNote = 60;
    bool held = false;
    juce::uint32 startOrder = 0;

    float oscBuffer[kBlockSize] {};
    float mixBuffer[kBlockSize] {};
};
