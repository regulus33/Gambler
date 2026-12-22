#pragma once

#include "../SynthParams.h"
#include "CloudReverb.h"
#include "GalacticReverb.h"
#include "TempoDelay.h"
#include "Widener.h"

#include <memory>

/**
 * SynthFx - the synth's effects: delay -> widener -> reverb. Takes the voices' mono output and
 * makes it stereo. Runs at the synth's internal 48 kHz, before the output resampler.
 *
 * The reverb section adds its own pre-delay and low cut in front of whichever reverb is selected.
 * Drift is CloudSeed, Abyss is Galactic; both stay allocated and only the selected one runs
 * (it's cleared when you switch to it, so no stale tail plays).
 *
 * Threading: construct and prepare() off the audio thread; process() is real-time safe apart from
 * CloudReverb's small allocations when a reverb control changes (see CloudReverb.h).
 */
class SynthFx {
public:
    static constexpr double kSampleRate = 48000.0;
    static constexpr int kMaxBlock = 64;
    static constexpr float kMaxPredelayMs = 500.0f;

    SynthFx();
    ~SynthFx();

    void reset() noexcept;

    // True while nothing plays and every tail has died away: process() then only outputs silence.
    bool isAsleep() const noexcept { return quietSamples >= kSleepAfterSamples; }

    // n <= kMaxBlock.
    void process (const SynthParams::SynthSettings& s, const float* mono, float* outL, float* outR, int n) noexcept;

    // Matches the two reverbs' loudness, so switching type doesn't jump in level (set by measuring
    // them: the hidden [.synth-reverb-level] test).
    static constexpr float kCloudGain = 0.75f;
    static constexpr float kGalacticGain = 3.0f;

private:
    // Quiet is below -120 dB at the input, the echoes and the reverb (whatever their mix). An echo can
    // be waiting unheard in the delay, pre-delay and reverb lines, so it has to last longer than
    // all of them together before the effects stop.
    static constexpr float kQuiet = 1.0e-6f;
    static constexpr int kSleepAfterSamples = (int) (8.0 * kSampleRate);
    int quietSamples = 0;

    TempoDelay delay;
    Widener widener;
    SynthFxUtil::DelayLine predelayL, predelayR;
    SynthFxUtil::OnePoleHighPass lowCutL, lowCutR;
    SynthFxUtil::Smoother predelayTime;
    std::unique_ptr<CloudReverb> cloud;
    std::unique_ptr<GalacticReverb> galactic;
    SynthParams::ReverbType activeReverb = SynthParams::ReverbType::Drift;
};
