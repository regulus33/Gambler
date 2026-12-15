#include "SynthEngine.h"

SynthEngine::SynthEngine() : fx (std::make_unique<SynthFx>()) {
    prepare (kInternalRate, 512);
}

void SynthEngine::prepare (double deviceSampleRate, int maxBlockSize) {
    deviceRate = deviceSampleRate > 0.0 ? deviceSampleRate : kInternalRate;
    ratio = kInternalRate / deviceRate;
    resampling = std::abs (ratio - 1.0) > 1.0e-9;

    // Enough room for one device block's worth of internal samples plus a block of slack.
    const int maxInternal = (int) std::ceil ((double) juce::jmax (1, maxBlockSize) * ratio) + 4 * kBlockSize;
    fifoL.assign ((size_t) maxInternal + kBlockSize, 0.0f);
    fifoR.assign ((size_t) maxInternal + kBlockSize, 0.0f);
    resampledL.assign ((size_t) juce::jmax (1, maxBlockSize), 0.0f);
    resampledR.assign ((size_t) juce::jmax (1, maxBlockSize), 0.0f);
    for (auto& v : voices) v.prepare();
    reset();
}

void SynthEngine::reset() {
    for (auto& v : voices) v.reset();
    fx->reset();
    modulation.reset();
    interpolatorL.reset();
    interpolatorR.reset();
    fifoCount = 0;
}

void SynthEngine::noteOn (int note) noexcept {
    if (mode == SynthParams::Mode::Overlap) {
        auto* v = voiceForNewNote();
        v->start (note);
        v->setStartOrder (++noteCounter);
        modulation.noteStarted();
        return;
    }
    auto& v = voices[0];
    if (mode == SynthParams::Mode::Legato && v.isHeld()) {
        v.glideTo (note);
    } else {
        v.start (note);
        modulation.noteStarted();
    }
    v.setStartOrder (++noteCounter);
}

void SynthEngine::noteOff (int note) noexcept {
    if (mode != SynthParams::Mode::Overlap) {
        auto& v = voices[0];
        if (v.isHeld() && v.note() == note) v.release();
        return;
    }
    // the most recent held voice playing this note
    SynthVoice* match = nullptr;
    for (auto& v : voices)
        if (v.isHeld() && v.note() == note && (match == nullptr || v.startedAt() > match->startedAt()))
            match = &v;
    if (match != nullptr) match->release();
}

void SynthEngine::allNotesOff() noexcept {
    for (auto& v : voices)
        if (v.isHeld()) v.release();
}

int SynthEngine::activeVoices() const noexcept {
    int n = 0;
    for (const auto& v : voices) n += v.isActive() ? 1 : 0;
    return n;
}

SynthVoice* SynthEngine::voiceForNewNote() noexcept {
    SynthVoice* oldest = &voices[0];
    for (auto& v : voices) {
        if (!v.isActive()) return &v;
        if (v.startedAt() < oldest->startedAt()) oldest = &v;
    }
    return oldest;
}

void SynthEngine::handle (const juce::MidiMessage& m) noexcept {
    if (m.isNoteOn()) noteOn (m.getNoteNumber());
    else if (m.isNoteOff()) noteOff (m.getNoteNumber());
    else if (m.isAllNotesOff() || m.isAllSoundOff()) allNotesOff();
}

void SynthEngine::renderInternal (int offset) noexcept {
    modulation.process (*sceneA, sceneB, base, modulated);
    const auto& s = modulated;
    float mono[kBlockSize] {};
    for (auto& v : voices) {
        v.setEnvelopes (s);
        v.render (s, mono);
    }
    for (float& x : mono) x *= s.volume;
    fx->process (s, mono, fifoL.data() + offset, fifoR.data() + offset, kBlockSize);
}

void SynthEngine::addToOutput (juce::AudioBuffer<float>& buffer, int start, const float* l, const float* r,
                               int count) noexcept {
    const int channels = buffer.getNumChannels();
    if (channels == 1) {
        buffer.addFrom (0, start, l, count, 0.5f);
        buffer.addFrom (0, start, r, count, 0.5f);
        return;
    }
    for (int ch = 0; ch < channels; ++ch)
        buffer.addFrom (ch, start, ch % 2 == 0 ? l : r, count);
}

void SynthEngine::process (const SynthParams::SynthSettings& a, const SynthParams::SynthSettings* b,
                           juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi) noexcept {
    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0 || buffer.getNumChannels() == 0) return;
    if (b != nullptr) SynthParams::morph (a, *b, a.scene, base);
    else base = a;
    sceneA = &a;
    sceneB = b;
    const auto& s = base;
    juce::ScopedNoDenormals noDenormals; // filter, envelope and reverb tails decay into denormals otherwise

    if (s.mode != mode) {
        // a different mode: let the old notes go rather than leave a voice hanging
        allNotesOff();
        mode = s.mode;
    }
    if (!s.on) {
        // Off: silence, and nothing left over (voices, echoes, reverb) for when it's switched on.
        if (wasOn) reset();
        wasOn = false;
        return;
    }
    wasOn = true;

    auto events = midi.begin();
    const auto end = midi.end();

    if (!resampling) {
        // 48 kHz device: render straight into the output, events to the nearest 12-sample block.
        for (int pos = 0; pos < numSamples;) {
            for (; events != end && (*events).samplePosition < pos + kBlockSize; ++events)
                handle ((*events).getMessage());
            if (fifoCount == 0) {
                renderInternal (0);
                fifoCount = kBlockSize;
            }
            // the fifo holds what's left of the last rendered block (blocks don't align with devices)
            const int take = juce::jmin (fifoCount, numSamples - pos);
            const int offset = kBlockSize - fifoCount;
            addToOutput (buffer, pos, fifoL.data() + offset, fifoR.data() + offset, take);
            fifoCount -= take;
            pos += take;
        }
        for (; events != end; ++events) handle ((*events).getMessage());
        return;
    }

    // Other device rates: render enough 48 kHz blocks, then resample. Events land on the block
    // that renders their moment (the fifo already holds some audio, so this is at most a block
    // or so early or late: well under a millisecond).
    const int needed = (int) std::ceil ((double) numSamples * ratio) + 2;
    int rendered = 0;
    while (fifoCount < needed && fifoCount + kBlockSize <= (int) fifoL.size()) {
        const double devicePos = (double) rendered / ratio;
        for (; events != end && (*events).samplePosition <= devicePos; ++events)
            handle ((*events).getMessage());
        renderInternal (fifoCount);
        fifoCount += kBlockSize;
        rendered += kBlockSize;
    }
    for (; events != end; ++events) handle ((*events).getMessage());

    const int used = interpolatorL.process (ratio, fifoL.data(), resampledL.data(), numSamples);
    interpolatorR.process (ratio, fifoR.data(), resampledR.data(), numSamples);
    addToOutput (buffer, 0, resampledL.data(), resampledR.data(), numSamples);
    const int left = juce::jmax (0, fifoCount - used);
    std::copy (fifoL.data() + used, fifoL.data() + used + left, fifoL.data());
    std::copy (fifoR.data() + used, fifoR.data() + used + left, fifoR.data());
    fifoCount = left;
}
