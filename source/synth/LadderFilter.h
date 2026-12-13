#pragma once

#include <cmath>

/**
 * LadderFilter - a 4-pole (24 dB/oct) transistor-ladder low-pass with drive, built as a
 * zero-delay-feedback (topology-preserving transform) model after Zavalishin, "The Art of VA
 * Filter Design". The cutoff can change every sample with no smoothing, so envelopes stay snappy.
 *
 *  - Resonance 0..1 maps to feedback 0..4 (self-oscillation at the top).
 *  - Drive pushes the input into a tanh saturator ahead of the ladder (where the feedback is
 *    summed), the classic place a ladder distorts. The output is scaled back so drive adds
 *    grit rather than just volume.
 *  - Some of the bass a ladder loses as resonance goes up is put back.
 *
 * Mono, one sample at a time; real-time safe.
 */
class LadderFilter {
public:
    void setSampleRate (double rate) noexcept { sampleRate = rate > 0.0 ? rate : 48000.0; }
    void reset() noexcept { s1 = s2 = s3 = s4 = 0.0f; }

    // Per block (cheap): resonance 0..1, drive >= 1.
    void setResonance (float r) noexcept { k = 4.0f * std::fmin (std::fmax (r, 0.0f), 1.0f); }
    void setDrive (float d) noexcept { drive = std::fmax (d, 1.0f); outGain = 1.0f / std::sqrt (drive); }

    // Per sample: process one sample at `cutoffHz`.
    float process (float x, float cutoffHz) noexcept {
        const float fc = std::fmin (std::fmax (cutoffHz, 10.0f), 0.45f * (float) sampleRate);
        const float g = std::tan (kPi * fc / (float) sampleRate);
        const float G = g / (1.0f + g);
        const float b = 1.0f / (1.0f + g); // how much of each stage's state reaches its output

        // Linear estimate of the ladder output given the current states (the zero-delay solve),
        // then saturate the input-minus-feedback sum.
        const float G2 = G * G, G3 = G2 * G, G4 = G2 * G2;
        const float S = G3 * b * s1 + G2 * b * s2 + G * b * s3 + b * s4;
        const float in = x * drive * (1.0f + kBassComp * k);
        const float y4 = (G4 * in + S) / (1.0f + k * G4);
        const float u = std::tanh (in - k * y4);

        const float y1 = stage (u, G, s1);
        const float y2 = stage (y1, G, s2);
        const float y3 = stage (y2, G, s3);
        const float out = stage (y3, G, s4);
        return out * outGain;
    }

private:
    static constexpr float kPi = 3.14159265358979f;
    static constexpr float kBassComp = 0.35f;

    // One TPT one-pole low-pass stage.
    static float stage (float in, float G, float& s) noexcept {
        const float v = (in - s) * G;
        const float y = v + s;
        s = y + v;
        return y;
    }

    double sampleRate = 48000.0;
    float k = 0.0f, drive = 1.0f, outGain = 1.0f;
    float s1 = 0.0f, s2 = 0.0f, s3 = 0.0f, s4 = 0.0f;
};
