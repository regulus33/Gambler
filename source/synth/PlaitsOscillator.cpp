#include "PlaitsOscillator.h"

#include "plaits/dsp/voice.h"

#include <cmath>

namespace {
    // Plaits tunes against its hardware DAC clock (47872.34 Hz). We really run at 48 kHz, so pull
    // the pitch down by that ratio to land on A = 440 Hz.
    const float kTuningOffset = 12.0f * std::log2 (plaits::kCorrectedSampleRate / plaits::kSampleRate);

    static_assert (PlaitsOscillator::kBlockSize == (int) plaits::kBlockSize);
}

PlaitsOscillator::PlaitsOscillator()
    : voice (std::make_unique<plaits::Voice>()),
      ram (std::make_unique<char[]> (kRamSize)) {
    stmlib::BufferAllocator allocator (ram.get(), kRamSize);
    voice->Init (&allocator);
}

PlaitsOscillator::~PlaitsOscillator() = default;

void PlaitsOscillator::render (const SynthParams::Oscillator& s, float note, float* out) noexcept {
    plaits::Patch patch {};
    patch.note = note + kTuningOffset;
    patch.harmonics = s.harmonics;
    patch.timbre = s.timbre;
    patch.morph = s.morph;
    patch.engine = s.model;
    patch.decay = s.decay;
    patch.lpg_colour = 1.0f;
    // modulation amounts stay 0: Plaits' internal envelope doesn't touch pitch, timbre or morph

    plaits::Modulations mods {};
    mods.trigger = triggerBlocks > 0 ? 1.0f : 0.0f;
    mods.trigger_patched = true;
    mods.level = 1.0f;
    mods.level_patched = true;
    if (triggerBlocks > 0) --triggerBlocks;

    plaits::Voice::Frame frames[kBlockSize];
    voice->Render (patch, mods, frames, kBlockSize);

    // Plaits writes inverted 16-bit samples (its DAC stage inverts again)
    constexpr float scale = -1.0f / 32768.0f;
    for (int i = 0; i < kBlockSize; ++i)
        out[i] = frames[i].out * scale;
}
