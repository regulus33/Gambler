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
 * Reverb A is CloudSeed, B is Galactic; both stay allocated while they're being compared, and
 * only the selected one runs (it's cleared when you switch to it, so no stale tail plays).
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

    // n <= kMaxBlock.
    void process (const SynthParams::SynthSettings& s, const float* mono, float* outL, float* outR, int n) noexcept;

    // Matches the two reverbs' loudness so the A/B is fair (set by measuring them; see the tests).
    static constexpr float kCloudGain = 0.75f;
    static constexpr float kGalacticGain = 3.0f;

private:
    TempoDelay delay;
    Widener widener;
    SynthFxUtil::DelayLine predelayL, predelayR;
    SynthFxUtil::OnePoleHighPass lowCutL, lowCutR;
    SynthFxUtil::Smoother predelayTime;
    std::unique_ptr<CloudReverb> cloud;
    std::unique_ptr<GalacticReverb> galactic;
    SynthParams::ReverbType activeReverb = SynthParams::ReverbType::A;
};
