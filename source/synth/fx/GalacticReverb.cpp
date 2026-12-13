// Galactic by Chris Johnson (airwindows), MIT licensed. Copyright (c) 2016 airwindows.
// Ported for Gambler: see GalacticReverb.h for what changed.

#include "GalacticReverb.h"

#include <cmath>

namespace {
    constexpr double kPi = 3.141592653589793238;
    constexpr double kSampleRate = 48000.0;
    // The original scales for sample rates above 44.1 kHz; the synth's effects always run at 48.
    constexpr double kOverallScale = kSampleRate / 44100.0;
}

void GalacticReverb::reset() noexcept {
    lineI.reset(); lineJ.reset(); lineK.reset(); lineL.reset();
    lineA.reset(); lineB.reset(); lineC.reset(); lineD.reset();
    lineE.reset(); lineF.reset(); lineG.reset(); lineH.reset();
    aML.fill (0.0); aMR.fill (0.0);
    iirAL = iirBL = iirAR = iirBR = 0.0;
    feedbackAL = feedbackBL = feedbackCL = feedbackDL = 0.0;
    feedbackAR = feedbackBR = feedbackCR = feedbackDR = 0.0;
    countM = 1;
    vibM = 3.0;
    oldfpd = 429496.7295;
}

void GalacticReverb::process (const Params& p, const float* inL, const float* inR, float* outL, float* outR,
                              int n) noexcept {
    const double A = p.replace, B = p.brightness, C = p.detune, D = p.bigness;

    const double regen = 0.0625 + ((1.0 - A) * 0.0625);
    const double attenuate = (1.0 - (regen / 0.125)) * 1.333;
    const double lowpass = std::pow (1.00001 - (1.0 - B), 2.0) / std::sqrt (kOverallScale);
    const double drift = std::pow (C, 3) * 0.001;
    const double size = (D * 1.77) + 0.1;
    constexpr int delayM = 256;

    // The original's line lengths (whole samples, as it had them).
    const double targetI = (int) (3407.0 * size), targetJ = (int) (1823.0 * size);
    const double targetK = (int) (859.0 * size), targetL = (int) (331.0 * size);
    const double targetA = (int) (4801.0 * size), targetB = (int) (2909.0 * size);
    const double targetC = (int) (1153.0 * size), targetD = (int) (461.0 * size);
    const double targetE = (int) (7607.0 * size), targetF = (int) (4217.0 * size);
    const double targetG = (int) (2269.0 * size), targetH = (int) (1597.0 * size);
    static const double glide = 1.0 - std::exp (-1.0 / (kSizeGlideSeconds * kSampleRate));

    for (int i = 0; i < n; ++i) {
        lineI.follow (targetI, glide); lineJ.follow (targetJ, glide); lineK.follow (targetK, glide); lineL.follow (targetL, glide);
        lineA.follow (targetA, glide); lineB.follow (targetB, glide); lineC.follow (targetC, glide); lineD.follow (targetD, glide);
        lineE.follow (targetE, glide); lineF.follow (targetF, glide); lineG.follow (targetG, glide); lineH.follow (targetH, glide);

        double inputSampleL = inL[i];
        double inputSampleR = inR[i];

        vibM += (oldfpd * drift);
        if (vibM > kPi * 2.0) {
            vibM = 0.0;
            oldfpd = 0.4294967295 + (fpdL * 0.0000000000618);
        }

        aML[(size_t) countM] = inputSampleL * attenuate;
        aMR[(size_t) countM] = inputSampleR * attenuate;
        countM++;
        if (countM < 0 || countM > delayM) countM = 0;

        const double offsetML = (std::sin (vibM) + 1.0) * 127;
        const double offsetMR = (std::sin (vibM + (kPi / 2.0)) + 1.0) * 127;
        const int workingML = countM + (int) offsetML;
        const int workingMR = countM + (int) offsetMR;
        const double fracL = offsetML - std::floor (offsetML), fracR = offsetMR - std::floor (offsetMR);
        double interpolML = aML[(size_t) (workingML - ((workingML > delayM) ? delayM + 1 : 0))] * (1 - fracL);
        interpolML += aML[(size_t) (workingML + 1 - ((workingML + 1 > delayM) ? delayM + 1 : 0))] * fracL;
        double interpolMR = aMR[(size_t) (workingMR - ((workingMR > delayM) ? delayM + 1 : 0))] * (1 - fracR);
        interpolMR += aMR[(size_t) (workingMR + 1 - ((workingMR + 1 > delayM) ? delayM + 1 : 0))] * fracR;
        inputSampleL = interpolML;
        inputSampleR = interpolMR;
        // predelay that applies vibrato

        iirAL = (iirAL * (1.0 - lowpass)) + (inputSampleL * lowpass); inputSampleL = iirAL;
        iirAR = (iirAR * (1.0 - lowpass)) + (inputSampleR * lowpass); inputSampleR = iirAR;
        // initial filter

        lineI.push (inputSampleL + (feedbackAR * regen), inputSampleR + (feedbackAL * regen));
        lineJ.push (inputSampleL + (feedbackBR * regen), inputSampleR + (feedbackBL * regen));
        lineK.push (inputSampleL + (feedbackCR * regen), inputSampleR + (feedbackCL * regen));
        lineL.push (inputSampleL + (feedbackDR * regen), inputSampleR + (feedbackDL * regen));

        double outIL, outJL, outKL, outLL, outIR, outJR, outKR, outLR;
        lineI.read (outIL, outIR); lineJ.read (outJL, outJR); lineK.read (outKL, outKR); lineL.read (outLL, outLR);
        // first block: now we have four outputs

        lineA.push (outIL - (outJL + outKL + outLL), outIR - (outJR + outKR + outLR));
        lineB.push (outJL - (outIL + outKL + outLL), outJR - (outIR + outKR + outLR));
        lineC.push (outKL - (outIL + outJL + outLL), outKR - (outIR + outJR + outLR));
        lineD.push (outLL - (outIL + outJL + outKL), outLR - (outIR + outJR + outKR));

        double outAL, outBL, outCL, outDL, outAR, outBR, outCR, outDR;
        lineA.read (outAL, outAR); lineB.read (outBL, outBR); lineC.read (outCL, outCR); lineD.read (outDL, outDR);
        // second block: four more outputs

        lineE.push (outAL - (outBL + outCL + outDL), outAR - (outBR + outCR + outDR));
        lineF.push (outBL - (outAL + outCL + outDL), outBR - (outAR + outCR + outDR));
        lineG.push (outCL - (outAL + outBL + outDL), outCR - (outAR + outBR + outDR));
        lineH.push (outDL - (outAL + outBL + outCL), outDR - (outAR + outBR + outCR));

        double outEL, outFL, outGL, outHL, outER, outFR, outGR, outHR;
        lineE.read (outEL, outER); lineF.read (outFL, outFR); lineG.read (outGL, outGR); lineH.read (outHL, outHR);
        // third block: final outputs

        feedbackAL = (outEL - (outFL + outGL + outHL));
        feedbackBL = (outFL - (outEL + outGL + outHL));
        feedbackCL = (outGL - (outEL + outFL + outHL));
        feedbackDL = (outHL - (outEL + outFL + outGL));
        feedbackAR = (outER - (outFR + outGR + outHR));
        feedbackBR = (outFR - (outER + outGR + outHR));
        feedbackCR = (outGR - (outER + outFR + outHR));
        feedbackDR = (outHR - (outER + outFR + outGR));
        // which we need to feed back into the input again, a bit

        inputSampleL = (outEL + outFL + outGL + outHL) / 8.0;
        inputSampleR = (outER + outFR + outGR + outHR) / 8.0;
        // and take the final combined sum of outputs

        iirBL = (iirBL * (1.0 - lowpass)) + (inputSampleL * lowpass); inputSampleL = iirBL;
        iirBR = (iirBR * (1.0 - lowpass)) + (inputSampleR * lowpass); inputSampleR = iirBR;
        // end filter

        // the original's dither noise; it also drives the vibrato's drift above
        fpdL ^= fpdL << 13; fpdL ^= fpdL >> 17; fpdL ^= fpdL << 5;
        fpdR ^= fpdR << 13; fpdR ^= fpdR >> 17; fpdR ^= fpdR << 5;

        outL[i] = (float) inputSampleL;
        outR[i] = (float) inputSampleR;
    }
}
