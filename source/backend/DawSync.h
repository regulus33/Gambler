#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "ClockMode.h"
#include <cmath>
#include <vector>

/**
 * DawSync - turns the host's transport into sequencer pulses.
 *
 * The position a host reports is where the block being rendered STARTS, so a block covers
 * [ppq, ppq + its length), and every pulse in there sounds in this block at its exact sample.
 *
 * Hosts may cut a buffer into blocks of any size (Bitwig does, at automation and loop points), so
 * whether playback is continuous is judged against where the previous block ended, never by
 * comparing one block's length with another's.
 *
 * It is kept apart from Clock because it depends on JUCE's AudioPlayHead.
 */
class DawSync {
public:
    /**
     * Default constructor
     */
    DawSync()
        : subdivision(Subdivision::SIXTEENTH) {
    }
    
    /**
     * Set the subdivision
     * 
     * @param newSubdivision The subdivision to use
     */
    void setSubdivision(Subdivision newSubdivision) {
        subdivision = newSubdivision;
    }
    
    /**
     * Get the current subdivision
     * 
     * @return Current subdivision
     */
    Subdivision getSubdivision() const {
        return subdivision;
    }
    
    /**
     * Result of a single processBlock-worth of DAW sync work.
     */
    struct UpdateResult {
        int currentPulseCount = 0;
        std::vector<int> newPulseOffsets;  // sub-block sample offsets for pulses that fired
    };

    /**
     * Called every processBlock() in DAW_SYNC mode. Returns the sub-block sample offset of every
     * pulse inside this block (including one right at its start), plus the pulse count.
     *
     * A jump (seek, loop, or pressing play) just carries on from the new position: a pulse the
     * playhead lands on sounds, the ones it skipped don't.
     *
     * @param position    Optional playhead position info.
     * @param sampleRate  Audio sample rate (required for sub-block math).
     * @param numSamples  Length of this audio block (samples).
     */
    UpdateResult update(const juce::Optional<juce::AudioPlayHead::PositionInfo>& position,
                        double sampleRate,
                        int numSamples) {
        UpdateResult result;

        if (!position.hasValue() || !position->getIsPlaying()) {
            if (isPlaying) reset();
            isPlaying = false;
            result.currentPulseCount = currentPulseCount;
            return result;
        }

        const auto ppqPos = position->getPpqPosition();
        if (!ppqPos.hasValue() || sampleRate <= 0.0 || numSamples <= 0) {
            result.currentPulseCount = currentPulseCount;
            return result;
        }

        const double start = *ppqPos;
        const double ppqPerSample = tempoFor(*position, start, sampleRate);

        // Continuous playback starts where the last block ended. Small differences are rounding or
        // a moving tempo; carrying on from our own end means no pulse is lost or played twice.
        const bool continuous = isPlaying && std::abs(start - blockEnd) <= continuityTolerance;
        double from = continuous ? blockEnd : start;
        double end = start + numSamples * ppqPerSample;
        double origin = start;      // the position heard at originOffset
        double originOffset = 0.0;  // samples into the block

        // A loop that wraps inside this block: play up to its end, then on from its start.
        const auto loop = position->getLoopPoints();
        if (position->getIsLooping() && loop.hasValue() && loop->ppqEnd - loop->ppqStart > minLoopLength
            && start < loop->ppqEnd) {
            while (end > loop->ppqEnd + boundaryTolerance) {
                addPulses(result.newPulseOffsets, from, loop->ppqEnd, origin, originOffset, ppqPerSample, numSamples);
                originOffset += (loop->ppqEnd - origin) / ppqPerSample;
                end = loop->ppqStart + (end - loop->ppqEnd);
                from = origin = loop->ppqStart;
            }
        }
        addPulses(result.newPulseOffsets, from, end, origin, originOffset, ppqPerSample, numSamples);

        isPlaying = true;
        lastPpqPosition = start;
        lastNumSamples = numSamples;
        blockEnd = end;
        currentPulseCount = calculatePulseCount(start);
        result.currentPulseCount = currentPulseCount;
        return result;
    }
    
    /**
     * Calculate pulse count from PPQ position
     * 
     * Formula:
     * Pulse count = PPQ position × pulses_per_quarter_note
     * 
     * @param ppqPosition Position in quarter notes
     * @return Pulse count
     */
    int calculatePulseCount(double ppqPosition) const {
        int pulsesPerQuarterNote = getPulsesPerQuarterNote(subdivision);
        return static_cast<int>(std::floor(ppqPosition * pulsesPerQuarterNote)); // floor: a count-in is negative
    }
    
    /**
     * Check if the DAW is playing
     * 
     * @return true if playing, false otherwise
     */
    bool getIsPlaying() const {
        return isPlaying;
    }
    
    /**
     * Get the current pulse count
     * 
     * @return Current pulse count
     */
    int getCurrentPulseCount() const {
        return currentPulseCount;
    }
    
    /**
     * Reset the DAW sync state
     */
    void reset() {
        lastPpqPosition = 0.0;
        blockEnd = 0.0;
        lastNumSamples = 0;
        currentPulseCount = 0;
    }
    
    /**
     * Get the last PPQ position (for testing)
     * 
     * @return Last PPQ position
     */
    double getLastPpqPosition() const {
        return lastPpqPosition;
    }
    
private:
    /** Quarter notes per sample. Hosts that don't report a tempo: measured from the last block, else 120 bpm. */
    double tempoFor(const juce::AudioPlayHead::PositionInfo& position, double start, double sampleRate) {
        const auto bpm = position.getBpm();
        if (bpm.hasValue() && *bpm > 0.0) return *bpm / 60.0 / sampleRate;

        if (isPlaying && lastNumSamples > 0) {
            const double measured = (start - lastPpqPosition) / lastNumSamples;
            if (measured > 0.0 && measured * sampleRate * 60.0 < 1000.0) measuredPpqPerSample = measured;
        }
        return measuredPpqPerSample > 0.0 ? measuredPpqPerSample : 2.0 / sampleRate;
    }

    /** Every pulse in [from, to), as samples into the block. */
    void addPulses(std::vector<int>& offsets, double from, double to, double origin, double originOffset,
                   double ppqPerSample, int numSamples) const {
        const double perQuarter = getPulsesPerQuarterNote(subdivision);
        const double tolerance = boundaryTolerance * perQuarter;
        for (double pulse = std::ceil(from * perQuarter - tolerance); pulse < to * perQuarter - tolerance; pulse += 1.0) {
            const double offset = originOffset + (pulse / perQuarter - origin) / ppqPerSample;
            offsets.push_back(juce::jlimit(0, numSamples - 1, static_cast<int>(std::lround(offset))));
        }
    }

    // A pulse this close (in quarter notes) to a block's edge is on it: rounding, not a miss.
    static constexpr double boundaryTolerance = 1.0e-6;
    // How far a block may start from where the last one ended and still be continuous playback.
    static constexpr double continuityTolerance = 0.02;
    static constexpr double minLoopLength = 1.0e-3;

    Subdivision subdivision;             // Note subdivision
    double lastPpqPosition = 0.0;        // where the last block started
    double blockEnd = 0.0;               // where the last block ended (after any loop wrap)
    int lastNumSamples = 0;
    double measuredPpqPerSample = 0.0;   // for hosts that don't report a tempo
    int currentPulseCount = 0;
    bool isPlaying = false;              // Whether DAW is playing
};
