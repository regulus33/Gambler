#include "CloudReverb.h"

#include <cmath>   // CloudSeed's headers expect it already included
#include <cstring>
#include <DSP/ReverbController.h>

#include <algorithm>

using namespace Cloudseed;

namespace {
    bool changed (float a, float b) noexcept { return a < b || a > b; }
}

CloudReverb::CloudReverb() : reverb (std::make_unique<ReverbController> (48000)) {
    // CloudSeedCore's "Dark Plate" program (Programs.h, MIT, Ghost Note Audio), with its dry
    // and early outputs muted (our chain does dry/wet) and its own low cut off (ours runs before
    // the pre-delay). Size, decay, tone and modulation come from setControls().
    struct Value { int id; double v; };
    const Value program[] = {
        { Parameter::Interpolation, 1.0 },
        { Parameter::LowCutEnabled, 0.0 },
        { Parameter::HighCutEnabled, 1.0 },
        { Parameter::InputMix, 0.2347 },
        { Parameter::DryOut, 0.0 },
        { Parameter::EarlyOut, 0.0 },
        { Parameter::LateOut, 1.0 },
        { Parameter::TapEnabled, 0.0 },
        { Parameter::TapCount, 0.196 },
        { Parameter::TapDecay, 1.0 },
        { Parameter::TapPredelay, 0.0 },
        { Parameter::TapLength, 0.9867 },
        { Parameter::EarlyDiffuseEnabled, 0.0 },
        { Parameter::EarlyDiffuseCount, 0.296 },
        { Parameter::EarlyDiffuseDelay, 0.3067 },
        { Parameter::EarlyDiffuseModAmount, 0.1439 },
        { Parameter::EarlyDiffuseFeedback, 0.7707 },
        { Parameter::EarlyDiffuseModRate, 0.2467 },
        { Parameter::LateMode, 1.0 },
        { Parameter::LateLineCount, 1.0 },
        { Parameter::LateDiffuseEnabled, 1.0 },
        { Parameter::LateDiffuseCount, 0.488 },
        { Parameter::LateDiffuseDelay, 0.24 },
        { Parameter::LateDiffuseFeedback, 0.8507 },
        { Parameter::LateLineModRate, 0.2293 },
        { Parameter::LateDiffuseModRate, 0.1667 },
        { Parameter::EqLowShelfEnabled, 0.0 },
        { Parameter::EqHighShelfEnabled, 1.0 },
        { Parameter::EqLowFreq, 0.388 },
        { Parameter::EqHighFreq, 0.5134 },
        { Parameter::EqLowGain, 0.556 },
        { Parameter::EqHighGain, 0.768 },
        { Parameter::EqCrossSeed, 0.0 },
        { Parameter::SeedTap, 0.334 },
        { Parameter::SeedDiffusion, 0.185 },
        { Parameter::SeedDelay, 0.2181 },
        { Parameter::SeedPostDiffusion, 0.3653 },
    };
    for (const auto& p : program) set (p.id, p.v);
    setControls ({});
    reverb->ClearBuffers();
}

CloudReverb::~CloudReverb() = default;

void CloudReverb::set (int id, double value) noexcept { reverb->SetParameter (id, value); }

void CloudReverb::reset() noexcept { reverb->ClearBuffers(); }

void CloudReverb::setControls (const Controls& c) noexcept {
    if (changed (c.size, last.size)) set (Parameter::LateLineSize, c.size);         // 20 ms .. 1 s lines
    if (changed (c.decay, last.decay)) set (Parameter::LateLineDecay, c.decay);     // 50 ms .. 60 s
    if (changed (c.tone, last.tone)) {
        set (Parameter::HighCut, c.tone);                                   // input: 400 Hz .. 20 kHz
        set (Parameter::EqLowpassEnabled, 1.0);
        set (Parameter::EqCutoff, 0.4 + 0.6 * c.tone);                      // damping inside the tail
    }
    if (changed (c.mod, last.mod)) {
        set (Parameter::LateLineModAmount, 0.6 * c.mod);
        set (Parameter::LateDiffuseModAmount, 0.3 * c.mod);
    }
    last = c;
}

void CloudReverb::process (const float* inL, const float* inR, float* outL, float* outR, int n) noexcept {
    // CloudSeed's API takes non-const input pointers but doesn't write to them.
    reverb->Process (const_cast<float*> (inL), const_cast<float*> (inR), outL, outR, n);
}
