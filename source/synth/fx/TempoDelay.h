#pragma once

#include "FxUtil.h"
#include "../SynthParams.h"

/**
 * TempoDelay - the synth's tempo-synced echo.
 *
 * Time is a note value at Gambler's tempo (capped at kMaxSeconds). Each pass through the loop goes
 * through the Tone low-pass and a fixed 60 Hz high-pass, so the repeats get darker and never build
 * up mud. Stereo keeps each side echoing on its own; Ping-pong feeds the left side with the input
 * and swaps sides on every repeat. Changing the time glides to the new one.
 */
class TempoDelay {
public:
    static constexpr float kMaxSeconds = 4.0f;

    void prepare (double rate) {
        sampleRate = (float) rate;
        left.prepare ((int) std::ceil (kMaxSeconds * sampleRate));
        right.prepare ((int) std::ceil (kMaxSeconds * sampleRate));
        time.setTime (0.08f, sampleRate);
        hpL.setCutoff (60.0f, sampleRate);
        hpR.setCutoff (60.0f, sampleRate);
        reset();
    }

    void reset() noexcept {
        left.reset(); right.reset();
        lpL.reset(); lpR.reset(); hpL.reset(); hpR.reset();
        time.reset();
    }

    static float delaySeconds (int division, double bpm) noexcept {
        const auto beats = SynthParams::kDelayDivisionBeats[std::clamp (division, 0, 11)];
        return std::min (kMaxSeconds, beats * 60.0f / (float) std::max (bpm, 1.0));
    }

    // The loudest echo in the last process(), whatever the mix.
    float echoPeak() const noexcept { return peak; }

    // In place on a stereo pair.
    void process (const SynthParams::SynthSettings::Fx& s, double bpm, float* l, float* r, int n) noexcept {
        const float target = std::max (1.0f, delaySeconds (s.delayDivision, bpm) * sampleRate);
        const float toneHz = 600.0f * std::pow (30.0f, s.delayTone); // 600 Hz .. 18 kHz
        lpL.setCutoff (toneHz, sampleRate);
        lpR.setCutoff (toneHz, sampleRate);
        const float fb = std::clamp (s.delayFeedback, 0.0f, 0.95f);
        const float dry = SynthFxUtil::dryGain (s.delayMix), wet = SynthFxUtil::wetGain (s.delayMix);
        peak = 0.0f;
        const bool pingPong = s.delayStyle == SynthParams::DelayStyle::PingPong;

        for (int i = 0; i < n; ++i) {
            const float d = time.next (target);
            const float echoL = left.read (d - 1.0f), echoR = right.read (d - 1.0f);
            peak = std::max ({ peak, std::abs (echoL), std::abs (echoR) });
            float inL, inR;
            if (pingPong) {
                inL = 0.5f * (l[i] + r[i]) + fb * echoR;
                inR = fb * echoL;
            } else {
                inL = l[i] + fb * echoL;
                inR = r[i] + fb * echoR;
            }
            left.push (hpL.process (lpL.process (inL)));
            right.push (hpR.process (lpR.process (inR)));
            l[i] = dry * l[i] + wet * echoL;
            r[i] = dry * r[i] + wet * echoR;
        }
    }

private:
    float sampleRate = 48000.0f;
    float peak = 0.0f;
    SynthFxUtil::DelayLine left, right;
    SynthFxUtil::OnePoleLowPass lpL, lpR;
    SynthFxUtil::OnePoleHighPass hpL, hpR;
    SynthFxUtil::Smoother time;
};
