#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

/**
 * GalacticReverb - the "Abyss" reverb: a port of Galactic by Chris Johnson (airwindows), MIT licensed.
 *
 *   Copyright (c) 2016 airwindows. Airwindows uses the MIT license:
 *   https://github.com/airwindows/airwindows/blob/master/LICENSE
 *
 * Three banks of four delay lines mixed through Householder matrices, with the two channels
 * cross-feeding, behind a slowly drifting vibrato that pitch-shifts left and right in quadrature,
 * which is where its width comes from. Ported from plugins/LinuxVST/src/Galactic at commit
 * 6d87013e5091dbc907af7d62ab9451c0afb44b6e. Changes:
 *  - it always runs at 48 kHz (the synth's effects rate), so the undersampling paths for 88.2 kHz
 *    and up are gone;
 *  - the plugin wrapper and the output dither are dropped, the random start-up seeds are fixed,
 *    and dry/wet is done by our effects chain;
 *  - the delay lines are circular buffers read at a fractional delay that glides (two smoothing
 *    stages) when Bigness changes. The original resized its rings at once, which clicked and
 *    replayed stale audio. At a steady size the reads land on whole samples, exactly as before.
 *
 * Big (about 1 MB): allocate it on the heap.
 */
class GalacticReverb {
public:
    // The original's controls, all 0..1. Replace: how much new sound replaces the space (low =
    // longer decay, 0 = infinite). Brightness: the low-pass in and out. Detune: the vibrato depth.
    // Bigness: the delay lengths.
    struct Params { float replace = 0.5f, brightness = 0.5f, detune = 0.5f, bigness = 1.0f; };

    GalacticReverb() { reset(); }
    void reset() noexcept;

    // Wet only. Safe in place.
    void process (const Params& p, const float* inL, const float* inR, float* outL, float* outR, int n) noexcept;

    // How fast a new size is reached: each of the two smoothing stages' time constant.
    static constexpr double kSizeGlideSeconds = 0.25;

private:
    // A stereo pair of delay lines sharing a write position and a gliding delay.
    template <int N> struct Line {
        std::array<double, N> l {}, r {};
        int write = 0;
        double glide1 = -1.0, delay = -1.0; // two one-pole stages: target -> glide1 -> delay

        void reset() noexcept { l.fill (0.0); r.fill (0.0); write = 0; glide1 = delay = -1.0; }
        void push (double xl, double xr) noexcept {
            if (++write >= N) write = 0;
            l[(size_t) write] = xl;
            r[(size_t) write] = xr;
        }
        void follow (double target, double coef) noexcept {
            if (delay < 0.0) { glide1 = delay = target; return; }
            glide1 += coef * (target - glide1);
            delay += coef * (glide1 - delay);
        }
        // What was pushed `delay` samples ago (0 = the latest push).
        void read (double& outL, double& outR) const noexcept {
            const double d = delay < 1.0 ? 1.0 : (delay > N - 2 ? N - 2 : delay);
            const int whole = (int) d;
            const double frac = d - whole;
            int a = write - whole;
            if (a < 0) a += N;
            int b = a - 1;
            if (b < 0) b += N;
            outL = l[(size_t) a] + frac * (l[(size_t) b] - l[(size_t) a]);
            outR = r[(size_t) a] + frac * (r[(size_t) b] - r[(size_t) a]);
        }
    };

    double iirAL = 0, iirBL = 0, iirAR = 0, iirBR = 0;
    Line<6480> lineI; Line<3660> lineJ; Line<1720> lineK; Line<680> lineL;
    Line<9700> lineA; Line<6000> lineB; Line<2320> lineC; Line<940> lineD;
    Line<15220> lineE; Line<8460> lineF; Line<4540> lineG; Line<3200> lineH;
    std::array<double, 3111> aML {}, aMR {};
    double vibM = 3.0, oldfpd = 429496.7295;
    double feedbackAL = 0, feedbackBL = 0, feedbackCL = 0, feedbackDL = 0;
    double feedbackAR = 0, feedbackBR = 0, feedbackCR = 0, feedbackDR = 0;
    int countM = 1;
    uint32_t fpdL = 2463534242u, fpdR = 3141592653u; // xorshift state (the original seeds these randomly)
};
