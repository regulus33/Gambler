#pragma once

#include "SynthParams.h"

#include <array>
#include <cmath>
#include <cstdint>

/**
 * SynthMod - the built-in synth's LFOs and mod matrix (standalone only).
 *
 * Three LFOs and eight matrix rows, each row "LFO n -> target, amount". Targets are the synth's
 * continuous parameters (SynthParams::modTargets()), moved in their 0..1 normalised range, so a
 * row at 50% swings cutoff by the same share of its knob whatever the knob's skew. Several rows on
 * one target add up, and the result stays inside the parameter's range.
 *
 * Runs on the audio thread once per 12-sample engine block (about 4 kHz), which is fine enough
 * for a 20 Hz LFO. Each LFO's output is slewed over about 2 ms so square and sample & hold steps
 * don't click.
 */
class SynthMod {
public:
    static constexpr double kControlRate = 48000.0 / 12.0;

    SynthMod() noexcept { reset(); }

    /**
     * The lock lanes' values, normalised, per modTargets() index (-1: not locked). A lock replaces
     * the knob (and scene) value; the LFO rows then move the locked value. Changes glide over ~3 ms.
     */
    void setLocks (const std::array<float, 64>& normalised) noexcept { locks = normalised; }

    // A new note started (not a legato glide): LFOs set to "Note" restart.
    void noteStarted() noexcept { retrigger = true; }

    // Clears every LFO (the synth was switched on, or tests).
    void reset() noexcept {
        for (size_t i = 0; i < lfos.size(); ++i) {
            lfos[i] = {};
            lfos[i].seed = 0x9e3779b9u + 0x85ebca6bu * (std::uint32_t) i; // each random LFO its own
        }
        wasPlaying = false;
        retrigger = false;
        locks.fill (-1.0f);
        lockOut.fill (-1.0f);
    }

    // Once per engine block, without scenes: advances the LFOs and writes the modulated settings into `out`.
    void process (const SynthParams::SynthSettings& in, SynthParams::SynthSettings& out) noexcept {
        process (in, nullptr, in, out);
    }

    /**
     * With scenes: `a` and `b` are scene A and B (b null when B is A), `base` is them mixed at the
     * slider's position. The LFOs and rows run from `base`; a row on the slider moves it and
     * the mix is redone at the moved position; the other rows then move what that gives.
     */
    void process (const SynthParams::SynthSettings& a, const SynthParams::SynthSettings* b,
                  const SynthParams::SynthSettings& base, SynthParams::SynthSettings& out) noexcept {
        const auto& in = base;
        const bool startedPlaying = in.playing && !wasPlaying;
        wasPlaying = in.playing;

        std::array<bool, SynthParams::kNumLfos> used {};
        for (const auto& row : in.mod)
            if (row.source > 0 && row.target > 0 && row.amount != 0.0f) used[(size_t) row.source - 1] = true;

        std::array<float, SynthParams::kNumLfos> value {};
        for (size_t i = 0; i < lfos.size(); ++i) {
            const auto& p = in.lfo[i];
            auto& l = lfos[i];
            if ((retrigger && p.retrigger) || (startedPlaying && p.synced)) restart (l);
            l.phase += rateHz (p, in.bpm) / kControlRate;
            if (l.phase >= 1.0) {
                l.phase -= std::floor (l.phase);
                l.previous = l.next;
                l.next = random (l);
            }
            const float target = shape (p.shape, l, std::fmod (l.phase + (double) p.phase, 1.0));
            l.out += (target - l.out) * kSlew;
            value[i] = used[i] ? l.out : 0.0f;
        }
        retrigger = false;

        std::array<float, 64> offset {};
        const auto& targets = SynthParams::modTargets();
        for (const auto& row : in.mod) {
            if (row.source <= 0 || row.target <= 0 || row.target > (int) targets.size()) continue;
            offset[(size_t) row.target - 1] += value[(size_t) row.source - 1] * row.amount;
        }

        const size_t scene = sceneTarget();
        const float pos = juce::jlimit (0.0f, 1.0f, in.scene + offset[scene]);
        if (b != nullptr && offset[scene] != 0.0f) SynthParams::morph (a, *b, pos, out);
        else out = in;
        out.scene = pos;

        for (size_t t = 0; t < targets.size() && t < locks.size(); ++t) {
            float& o = lockOut[t];
            if (locks[t] < 0.0f || t == scene) { o = -1.0f; continue; }
            o = o < 0.0f ? locks[t] : o + (locks[t] - o) * kLockSlew;
            targets[t].set (out, targets[t].range.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, o)));
        }

        for (size_t t = 0; t < targets.size(); ++t) {
            if (offset[t] == 0.0f || t == scene) continue;
            const auto& target = targets[t];
            const float norm = target.range.convertTo0to1 (juce::jlimit (target.range.start, target.range.end, target.get (out)));
            target.set (out, target.range.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, norm + offset[t])));
        }
    }

    // The LFO's current output, -1..1 (for tests and the UI).
    float lfoValue (int index) const noexcept { return lfos[(size_t) index].out; }

    // Hz for a given LFO's settings: its note value at the tempo, or its free rate.
    static double rateHz (const SynthParams::LfoSettings& p, double bpm) noexcept {
        if (!p.synced) return (double) p.hz;
        const double beats = SynthParams::kLfoDivisionBeats[(size_t) juce::jlimit (0, (int) std::size (SynthParams::kLfoDivisionBeats) - 1, p.division)];
        return juce::jmax (1.0, bpm) / 60.0 / beats;
    }

private:
    static size_t sceneTarget() noexcept {
        static const size_t index = [] {
            const auto& t = SynthParams::modTargets();
            for (size_t i = 0; i < t.size(); ++i)
                if (t[i].id == SynthParams::ID::SCENE) return i;
            return t.size();
        }();
        return index;
    }

    struct Lfo {
        double phase = 0.0;
        float out = 0.0f;
        float previous = 0.0f, next = 0.0f; // sample & hold and smooth random
        std::uint32_t seed = 0x9e3779b9u;
    };

    static constexpr float kSlew = 0.1175f; // 1 - exp(-0.25 ms / 2 ms)
    static constexpr float kLockSlew = 0.08f; // 1 - exp(-0.25 ms / 3 ms)

    static void restart (Lfo& l) noexcept {
        l.phase = 0.0;
        l.previous = l.next;
        l.next = random (l);
    }

    static float random (Lfo& l) noexcept {
        l.seed ^= l.seed << 13;
        l.seed ^= l.seed >> 17;
        l.seed ^= l.seed << 5;
        return (float) (l.seed >> 8) / (float) (1u << 23) - 1.0f; // -1..1
    }

    static float shape (SynthParams::LfoShape s, const Lfo& l, double p) noexcept {
        using S = SynthParams::LfoShape;
        const float x = (float) p;
        switch (s) {
            case S::Sine: return std::sin (juce::MathConstants<float>::twoPi * x);
            case S::Triangle: return x < 0.25f ? 4.0f * x : (x < 0.75f ? 2.0f - 4.0f * x : 4.0f * x - 4.0f);
            case S::SawUp: return 2.0f * x - 1.0f;
            case S::SawDown: return 1.0f - 2.0f * x;
            case S::Square: return x < 0.5f ? 1.0f : -1.0f;
            case S::SampleHold: return l.next;
            case S::Random: {
                const float t = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::pi * (float) l.phase);
                return l.previous + (l.next - l.previous) * t;
            }
        }
        return 0.0f;
    }

    std::array<Lfo, SynthParams::kNumLfos> lfos {};
    bool wasPlaying = false;
    bool retrigger = false;
    std::array<float, 64> locks {}, lockOut {};
};
