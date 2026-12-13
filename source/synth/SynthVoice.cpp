#include "SynthVoice.h"

namespace {
    constexpr float kEnvOctaves = 7.0f;     // filter envelope amount ±1 sweeps the cutoff ±7 octaves
    constexpr float kMinCutoff = 20.0f;
    constexpr float kMaxCutoff = 20000.0f;
    constexpr float kOscGain = 0.5f;        // two full oscillators sum to about full scale

    AnalogEnvelope::Settings toEnv (const SynthParams::Adsr& e) {
        return { e.attack, e.decay, e.sustain, e.release };
    }
}

SynthVoice::SynthVoice() { prepare(); }

void SynthVoice::prepare() {
    filter.setSampleRate (PlaitsOscillator::kSampleRate);
    filterEnv.setSampleRate (PlaitsOscillator::kSampleRate);
    ampEnv.setSampleRate (PlaitsOscillator::kSampleRate);
    reset();
}

void SynthVoice::reset() {
    filter.reset();
    filterEnv.reset();
    ampEnv.reset();
    held = false;
}

void SynthVoice::setEnvelopes (const SynthParams::SynthSettings& s) {
    filterEnv.setSettings (toEnv (s.filterEnv));
    ampEnv.setSettings (toEnv (s.ampEnv));
}

void SynthVoice::start (int note) noexcept {
    currentNote = note;
    held = true;
    filterEnv.noteOn();
    ampEnv.noteOn();
    for (auto& o : osc) o.trigger();
}

void SynthVoice::release() noexcept {
    held = false;
    filterEnv.noteOff();
    ampEnv.noteOff();
}

void SynthVoice::render (const SynthParams::SynthSettings& s, float* out) noexcept {
    if (!ampEnv.isActive()) return;

    std::fill (std::begin (mixBuffer), std::end (mixBuffer), 0.0f);
    for (size_t i = 0; i < osc.size(); ++i) {
        const auto& o = s.osc[i];
        if (o.level <= 0.0f) continue;
        const float note = (float) currentNote + 12.0f * (float) o.octave + o.fine * 0.01f;
        osc[i].render (o, note, oscBuffer);
        const float gain = o.level * kOscGain;
        for (int n = 0; n < kBlockSize; ++n) mixBuffer[n] += oscBuffer[n] * gain;
    }

    filter.setResonance (s.resonance);
    filter.setDrive (s.drive);
    const float octaves = s.envAmount * kEnvOctaves;
    for (int n = 0; n < kBlockSize; ++n) {
        const float cutoff = juce::jlimit (kMinCutoff, kMaxCutoff, s.cutoff * std::exp2 (octaves * filterEnv.next()));
        out[n] += filter.process (mixBuffer[n], cutoff) * ampEnv.next();
    }
}
