#pragma once

#include "SynthParams.h"

#include <memory>

namespace plaits { class Voice; }

/**
 * PlaitsOscillator - one complex oscillator: a Plaits voice (third_party/mutable) with its
 * trigger, low-pass gate and level set up for use inside our own subtractive voice.
 *
 * Runs at Plaits' native 48 kHz in blocks of kBlockSize samples. The caller (SynthEngine) works at
 * that rate and converts to the device rate at the very end.
 *
 * Setup:
 *  - trigger patched: a note-on sends a short trigger, so the plucked, struck and spoken models
 *    start their sound on the note. A legato note change doesn't retrigger.
 *  - level patched at full with the brightest gate colour: Plaits' low-pass gate stays fully open
 *    and our own envelopes shape the sound.
 *  - its internal decay envelope only reaches note, timbre and morph through modulation amounts,
 *    which we keep at zero.
 */
class PlaitsOscillator {
public:
    static constexpr double kSampleRate = 48000.0;
    static constexpr int kBlockSize = 12;

    PlaitsOscillator();
    ~PlaitsOscillator();

    // Starts the trigger pulse for the plucked/struck models (next few blocks).
    void trigger() noexcept { triggerBlocks = kTriggerBlocks; }

    // Renders kBlockSize samples at `note` (MIDI note number, fractional) into `out`.
    void render (const SynthParams::Oscillator& settings, float note, float* out) noexcept;

private:
    static constexpr int kTriggerBlocks = 3;   // ~0.75 ms high; Plaits detects edges, not length
    static constexpr size_t kRamSize = 16384;  // the shared engine RAM the hardware module has

    std::unique_ptr<plaits::Voice> voice;
    std::unique_ptr<char[]> ram;
    int triggerBlocks = 0;
};
