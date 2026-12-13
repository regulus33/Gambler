#pragma once

#include <cmath>

/**
 * AnalogEnvelope - an ADSR with the curves of an analogue RC envelope (like a Neutron or most
 * hardware synths), rather than straight lines.
 *
 *  - Attack charges towards a target above full scale and stops at 1, so it rises fast and
 *    reaches the top in the attack time. A retrigger starts from wherever the level is.
 *  - Decay and release fall exponentially: quick at first, then a long tail. The time is how long
 *    it takes to get 99% of the way (the level is at -40 dB of where it started).
 *  - Settings can change at any moment (every block) without disturbing the current stage.
 *
 * Runs one sample at a time; real-time safe.
 */
class AnalogEnvelope {
public:
    struct Settings { float attack = 0.005f, decay = 0.3f, sustain = 0.7f, release = 0.4f; }; // s, 0..1

    void setSampleRate (double rate) noexcept { sampleRate = rate > 0.0 ? rate : 48000.0; update(); }

    void setSettings (const Settings& s) noexcept {
        if (s.attack == settings.attack && s.decay == settings.decay && s.sustain == settings.sustain
            && s.release == settings.release)
            return;
        settings = s;
        update();
    }

    void noteOn() noexcept { stage = Stage::Attack; }
    void noteOff() noexcept { if (stage != Stage::Idle) stage = Stage::Release; }
    void reset() noexcept { stage = Stage::Idle; level = 0.0f; }

    bool isActive() const noexcept { return stage != Stage::Idle; }
    float current() const noexcept { return level; }

    float next() noexcept {
        switch (stage) {
            case Stage::Idle: return 0.0f;
            case Stage::Attack:
                level += (kAttackTarget - level) * attackCoef;
                if (level >= 1.0f) { level = 1.0f; stage = Stage::Decay; }
                break;
            case Stage::Decay:
                level = sustain + (level - sustain) * decayMul;
                break;
            case Stage::Release:
                level *= releaseMul;
                if (level < kSilence) reset();
                break;
        }
        return level;
    }

private:
    enum class Stage { Idle, Attack, Decay, Release };

    static constexpr float kAttackTarget = 1.3f;   // overshoot the charge target, as an RC attack does
    static constexpr float kSilence = 1.0e-4f;     // -80 dB: the voice is done
    static constexpr double kTimeConstants = 4.605; // ln(100): 99% of the way in the stage time

    void update() noexcept {
        auto perSample = [this] (float seconds, double constants) {
            const double samples = std::fmax (1.0, (double) seconds * sampleRate);
            return (float) std::exp (-constants / samples);
        };
        // attack: from 0, charging towards kAttackTarget, reach 1.0 in the attack time
        const double attackConstants = -std::log (1.0 - 1.0 / kAttackTarget);
        attackCoef = 1.0f - perSample (settings.attack, attackConstants);
        decayMul = perSample (settings.decay, kTimeConstants);
        releaseMul = perSample (settings.release, kTimeConstants);
        sustain = settings.sustain;
    }

    Settings settings { -1.0f, -1.0f, -1.0f, -1.0f }; // forces the first update
    double sampleRate = 48000.0;
    float attackCoef = 1.0f, decayMul = 0.0f, releaseMul = 0.0f, sustain = 0.0f;
    Stage stage = Stage::Idle;
    float level = 0.0f;
};
