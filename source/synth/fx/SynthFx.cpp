#include "SynthFx.h"

SynthFx::SynthFx() : cloud (std::make_unique<CloudReverb>()), galactic (std::make_unique<GalacticReverb>()) {
    delay.prepare (kSampleRate);
    widener.prepare (kSampleRate);
    const int maxPredelay = (int) std::ceil (kMaxPredelayMs * 0.001 * kSampleRate) + 2;
    predelayL.prepare (maxPredelay);
    predelayR.prepare (maxPredelay);
    predelayTime.setTime (0.05f, (float) kSampleRate);
    reset();
}

SynthFx::~SynthFx() = default;

void SynthFx::reset() noexcept {
    delay.reset();
    widener.reset();
    predelayL.reset();
    predelayR.reset();
    predelayTime.reset();
    lowCutL.reset();
    lowCutR.reset();
    cloud->reset();
    galactic->reset();
    quietSamples = 0;
}

void SynthFx::process (const SynthParams::SynthSettings& s, const float* mono, float* outL, float* outR, int n) noexcept {
    const auto& f = s.fx;
    float peak = 0.0f;
    for (int i = 0; i < n; ++i) peak = std::max (peak, std::abs (mono[i]));
    if (peak < kQuiet && isAsleep()) {
        std::fill (outL, outL + n, 0.0f);
        std::fill (outR, outR + n, 0.0f);
        return;
    }
    std::copy (mono, mono + n, outL);
    std::copy (mono, mono + n, outR);

    delay.process (f, s.bpm, outL, outR, n);
    widener.process (f, outL, outR, n);

    // Reverb: low cut -> pre-delay -> the selected reverb, mixed back in.
    if (f.reverbType != activeReverb) {
        activeReverb = f.reverbType;
        if (activeReverb == SynthParams::ReverbType::Drift) cloud->reset();
        else galactic->reset();
    }
    lowCutL.setCutoff (f.reverbLowCut, (float) kSampleRate);
    lowCutR.setCutoff (f.reverbLowCut, (float) kSampleRate);
    const float predelayTarget = std::clamp (f.reverbPredelayMs, 0.0f, kMaxPredelayMs) * 0.001f * (float) kSampleRate;

    float sendL[kMaxBlock], sendR[kMaxBlock], wetL[kMaxBlock], wetR[kMaxBlock];
    for (int i = 0; i < n; ++i) {
        predelayL.push (lowCutL.process (outL[i]));
        predelayR.push (lowCutR.process (outR[i]));
        const float d = predelayTime.next (predelayTarget);
        sendL[i] = predelayL.read (d);
        sendR[i] = predelayR.read (d);
    }

    float gain;
    if (activeReverb == SynthParams::ReverbType::Drift) {
        cloud->setControls ({ f.reverbSize, f.reverbDecay, f.reverbTone, f.reverbMod });
        cloud->process (sendL, sendR, wetL, wetR, n);
        gain = kCloudGain;
    } else {
        // Replace is Galactic's inverse of decay: full decay is its "infinite" setting.
        galactic->process ({ 1.0f - f.reverbDecay, f.reverbTone, f.reverbMod, f.reverbSize },
                           sendL, sendR, wetL, wetR, n);
        gain = kGalacticGain;
    }

    peak = std::max (peak, delay.echoPeak());
    for (int i = 0; i < n; ++i) peak = std::max ({ peak, std::abs (wetL[i]), std::abs (wetR[i]) });
    quietSamples = peak < kQuiet ? std::min (quietSamples + n, kSleepAfterSamples) : 0;

    const float dry = SynthFxUtil::dryGain (f.reverbMix), wet = SynthFxUtil::wetGain (f.reverbMix) * gain;
    for (int i = 0; i < n; ++i) {
        outL[i] = dry * outL[i] + wet * wetL[i];
        outR[i] = dry * outR[i] + wet * wetR[i];
    }
}
