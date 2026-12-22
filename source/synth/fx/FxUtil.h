#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

/**
 * Small building blocks shared by the synth's effects: a stereo delay line with fractional reads,
 * one-pole filters, a smoother for delay times, and the dry/wet law every effect uses.
 */
namespace SynthFxUtil {

    constexpr float kPi = 3.14159265358979f;

    // One-pole low-pass: y += a (x - y).
    struct OnePoleLowPass {
        float a = 1.0f, y = 0.0f;
        void setCutoff (float hz, float sampleRate) noexcept {
            a = 1.0f - std::exp (-2.0f * kPi * std::min (hz, 0.45f * sampleRate) / sampleRate);
        }
        float process (float x) noexcept { return y += a * (x - y); }
        void reset() noexcept { y = 0.0f; }
    };

    // One-pole high-pass: the input minus its low-pass.
    struct OnePoleHighPass {
        OnePoleLowPass lp;
        void setCutoff (float hz, float sampleRate) noexcept { lp.setCutoff (hz, sampleRate); }
        float process (float x) noexcept { return x - lp.process (x); }
        void reset() noexcept { lp.reset(); }
    };

    // A delay line read at fractional positions (linear interpolation).
    class DelayLine {
    public:
        void prepare (int maxDelaySamples) {
            buffer.assign ((size_t) maxDelaySamples + 4, 0.0f);
            write = 0;
        }
        void reset() noexcept { std::fill (buffer.begin(), buffer.end(), 0.0f); write = 0; }
        int maxDelay() const noexcept { return (int) buffer.size() - 4; }

        // The sample written `delay` samples ago (delay >= 1 reads before this sample's write).
        float read (float delay) const noexcept {
            const int size = (int) buffer.size();
            const float clamped = std::clamp (delay, 0.0f, (float) maxDelay());
            const int whole = (int) clamped;
            const float frac = clamped - (float) whole;
            int a = write - whole;
            if (a < 0) a += size;
            int b = a - 1;
            if (b < 0) b += size;
            return buffer[(size_t) a] + frac * (buffer[(size_t) b] - buffer[(size_t) a]);
        }
        void push (float x) noexcept {
            if (++write >= (int) buffer.size()) write = 0;
            buffer[(size_t) write] = x;
        }

    private:
        std::vector<float> buffer;
        int write = 0;
    };

    // Glides a delay time to its target so changes sound like a tape speeding up, not a click.
    struct Smoother {
        float value = -1.0f, coef = 0.001f;
        void setTime (float seconds, float sampleRate) noexcept { coef = 1.0f - std::exp (-1.0f / (seconds * sampleRate)); }
        float next (float target) noexcept {
            if (value < 0.0f) value = target; // first sample after a reset: jump straight there
            return value += coef * (target - value);
        }
        void reset() noexcept { value = -1.0f; }
    };

    // Dry stays at full level up to 50%, then fades; wet reaches full level at 50%. So 50% is
    // "all of both" and 100% is the effect alone.
    inline float dryGain (float mix) noexcept { return std::min (1.0f, 2.0f * (1.0f - mix)); }
    inline float wetGain (float mix) noexcept { return std::min (1.0f, 2.0f * mix); }
}
