#pragma once

#include <memory>

namespace Cloudseed { class ReverbController; }

/**
 * CloudReverb - the "Drift" reverb: Ghost Note Audio's CloudSeedCore (MIT, third_party/cloudseed), set up
 * from its "Dark Plate" program and driven by the synth's shared reverb controls.
 *
 * Runs at 48 kHz only (its buffers are sized for that). About 18 MB, all allocated by the
 * constructor. setControls() costs a little (CloudSeed recomputes its lines, with a few small
 * allocations), so it only passes on values that changed.
 */
class CloudReverb {
public:
    struct Controls { float size = 0.7f, decay = 0.7f, tone = 0.5f, mod = 0.4f; }; // all 0..1

    CloudReverb();
    ~CloudReverb();

    void reset() noexcept;
    void setControls (const Controls& c) noexcept;

    // Wet only. n may be any length.
    void process (const float* inL, const float* inR, float* outL, float* outR, int n) noexcept;

private:
    void set (int id, double value) noexcept;

    std::unique_ptr<Cloudseed::ReverbController> reverb;
    Controls last { -1.0f, -1.0f, -1.0f, -1.0f };
};
