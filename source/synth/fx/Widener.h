#pragma once

#include "FxUtil.h"
#include "../SynthParams.h"

/**
 * Widener - delays one side by up to 200 ms. A negative offset delays the left channel, a
 * positive one the right. Short offsets widen the image (the Haas effect); long ones give a
 * slap-back from one side. Mix blends the delayed copy into that side. Each side glides to its own
 * target, so sweeping through the centre doesn't click.
 */
class Widener {
public:
    static constexpr float kMaxMs = 200.0f;

    void prepare (double rate) {
        sampleRate = (float) rate;
        const int max = (int) std::ceil (kMaxMs * 0.001f * sampleRate) + 2;
        left.prepare (max);
        right.prepare (max);
        timeL.setTime (0.05f, sampleRate);
        timeR.setTime (0.05f, sampleRate);
        reset();
    }

    void reset() noexcept { left.reset(); right.reset(); timeL.reset(); timeR.reset(); }

    void process (const SynthParams::SynthSettings::Fx& s, float* l, float* r, int n) noexcept {
        const float ms = std::clamp (s.widenMs, -kMaxMs, kMaxMs);
        const float targetL = ms < 0.0f ? -ms * 0.001f * sampleRate : 0.0f;
        const float targetR = ms > 0.0f ? ms * 0.001f * sampleRate : 0.0f;
        const float mix = std::clamp (s.widenMix, 0.0f, 1.0f);
        for (int i = 0; i < n; ++i) {
            left.push (l[i]);
            right.push (r[i]);
            l[i] += mix * (left.read (timeL.next (targetL)) - l[i]);
            r[i] += mix * (right.read (timeR.next (targetR)) - r[i]);
        }
    }

private:
    float sampleRate = 48000.0f;
    SynthFxUtil::DelayLine left, right;
    SynthFxUtil::Smoother timeL, timeR;
};
