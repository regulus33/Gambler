#pragma once

#include "Step/Step.h"
#include "ScaleQuantizer.h"
#include "InternalState.h"
#include "../algorithms/probability/EdenGrowthPattern.h"
#include "../data/Params.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <random>
#include <vector>

/**
 * Sequence - The sequencer's playback and mutation engine.
 *
 * Owns tick (advance + play), nudge, randomize, reset, and the
 * pending-note-write buffer for audio→message thread handoff.
 * Reads length/isRandom from APVTS, step data from InternalState,
 * and quantization from ScaleQuantizer.
 *
 * Usage:
 *   Sequence seq(apvts, internal, scaleQ);
 *   int note = seq.tick();           // advance playhead, return quantized note
 *   seq.step(3).setNote(0, 72);      // direct step access
 *   seq.nudgeLeft();                  // rotate steps
 */
class Sequence {
public:
    using APVTS = juce::AudioProcessorValueTreeState;

    Sequence(APVTS& apvts, InternalState& internal, ScaleQuantizer& scaleQ)
        : apvts(apvts), internal(internal), scaleQ(scaleQ)
    {
        probabilityPattern.setGridDim(dimForLevel(internal.getProbabilityDivisionLevel()));
    }

    // ========================================
    // STEP ACCESS
    // ========================================

    Step step(int i) { return Step(internal, i); }
    const Step step(int i) const { return Step(const_cast<InternalState&>(internal), i); }

    Step operator[](int i) { return step(i); }

    // ========================================
    // SCENES (the A/B slider's sequence half)
    // ========================================

    /** The slider: 0 = A, 1 = B. Notes switch at halfway; chance and the Roll odds glide. */
    float scenePos() const {
        if (auto* p = apvts.getRawParameterValue(Params::Keys::ID::SCENE_POS))
            return juce::jlimit(0.0f, 1.0f, p->load());
        return 0.0f;
    }
    bool hearingB() const { return scenePos() >= 0.5f; }

    /** While capturing scene B, note and chance edits (and Randomize, Clear) go to B. */
    void setEditingSceneB(bool b) { editingB.store(b, std::memory_order_relaxed); }
    bool isEditingSceneB() const { return editingB.load(std::memory_order_relaxed); }

    /** The step as it's heard; and as it's edited: scene B while capturing it, else as heard
        (so a note edit changes the note you see and hear). */
    Step::View heardView() const { return hearingB() ? Step::View::Heard : Step::View::A; }
    Step::View editView() const { return isEditingSceneB() ? Step::View::B : heardView(); }
    Step editStep(int i) { return Step(internal, i, editView()); }
    const Step editStep(int i) const { return Step(const_cast<InternalState&>(internal), i, editView()); }
    Step soundingStep(int i) { return Step(internal, i, heardView()); }
    const Step soundingStep(int i) const { return Step(const_cast<InternalState&>(internal), i, heardView()); }

    /** A step's chance where the slider is: A's, gliding to B's. */
    int playingChance(int i) const {
        return mix(internal.getStepChance(i), internal.getStepChanceB(i));
    }

    /** The Roll odds where the slider is. */
    int playingRollPercent() const {
        return mix(internal.getRollPercent(), internal.getRollPercentB());
    }

    // ========================================
    // LENGTH
    // ========================================

    int length() const {
        return getInt(Params::Keys::ID::SEQ_LENGTH);
    }

    void setLength(int len) {
        setInt(Params::Keys::ID::SEQ_LENGTH,
            juce::jlimit(1, ParamConstants::MAX_STEPS, len));
    }

    void increaseLength() {
        if (length() < ParamConstants::MAX_STEPS)
            setLength(length() + 1);
    }

    void decreaseLength() {
        int len = length();
        if (len > 1) {
            setLength(len - 1);
            if (currentIndex() >= len - 1)
                setCurrentIndex(len - 2);
        }
    }

    // ========================================
    // PLAYBACK INDEX
    // ========================================

    int currentIndex() const {
        return internal.getCurrentIndex();
    }

    void setCurrentIndex(int index) {
        internal.setCurrentIndex(juce::jlimit(-1, length() - 1, index));
    }

    // ========================================
    // CHANCE AND ROLL ODDS
    // ========================================

    /** While Roll is held: % of rolled steps that get a note rather than a rest. */
    int rollPercent() const {
        return internal.getRollPercent();
    }

    void setRollPercent(int percent) {
        internal.setRollPercent(percent);
    }

    /** The note the last tick actually sent, or -1 (a rest, or a step whose chance missed). */
    int lastPlayedNote() const {
        return lastPlayed.load(std::memory_order_relaxed);
    }

    /** Make the chance and Roll dice repeatable (tests). */
    void seedRandom(unsigned int seed) {
        dice.seed(seed);
    }

    // ========================================
    // LEGACY CHANCE GRID (legacy JUCE editor only; playback ignores it)
    // ========================================

    int lastProbabilityIndex() const {
        return internal.getLastProbabilityIndex();
    }

    void setLastProbabilityIndex(int index) {
        internal.setLastProbabilityIndex(index);
    }

    bool playProbability(int index) const {
        return internal.getPlayProbability(index);
    }

    void setPlayProbability(int index, bool shouldPlay) {
        internal.setPlayProbability(index, shouldPlay);
    }

    // The legacy editor's slider: sets the Roll odds and redraws the legacy grid.
    void setProbabilityPercentage(int percentage) {
        currentProbabilityPercentage = juce::jlimit(0, 100, percentage);
        setRollPercent(currentProbabilityPercentage);

        const int dim = probabilityPattern.gridDim();
        const int gridCells = dim * dim;
        const int numToPlay = roundToNearest(currentProbabilityPercentage, gridCells);

        probabilityPattern.setActiveCount(numToPlay);
        writePatternToProbabilitySteps(probabilityPattern.cells());
    }

    // Re-roll the Eden cluster at the current percentage from a fresh seed.
    void reseedProbabilityPattern() {
        thread_local std::random_device rd;
        probabilityPattern.reseed(rd());
        setProbabilityPercentage(currentProbabilityPercentage);
    }

    // Switch the probability gauge between 8x8, 4x4, and 2x2.
    // Preserves percentage by re-applying it on the new grid.
    void setProbabilityDivisionLevel(int level) {
        level = juce::jlimit(0, 2, level);
        internal.setProbabilityDivisionLevel(level);
        probabilityPattern.setGridDim(dimForLevel(level));
        setProbabilityPercentage(currentProbabilityPercentage);
    }

    /** Rebuild the in-memory pattern from saved state (grid size and cells) after a state load. */
    void syncProbabilityFromState() {
        const int dim = dimForLevel(internal.getProbabilityDivisionLevel());
        probabilityPattern.setGridDim(dim);
        algorithms::probability::EdenGrowthPattern::Cells active{};
        int count = 0;
        for (int cell = 0; cell < dim * dim; ++cell) {
            const bool on = playProbability(tickToUnderlyingIndex(cell));
            active[static_cast<std::size_t>(cell)] = on;
            if (on) ++count;
        }
        probabilityPattern.adopt(active);
        currentProbabilityPercentage = juce::roundToInt(100.0 * count / (dim * dim));
    }

    int probabilityDivisionLevel() const {
        return internal.getProbabilityDivisionLevel();
    }

    int probabilityGridDim() const {
        return probabilityPattern.gridDim();
    }

    // Uniform random scatter at the current percentage and division.
    // Bypasses Eden — useful when the user wants a less clumped pattern.
    void randomizeProbabilityUniform() {
        const int dim = probabilityPattern.gridDim();
        const int gridCells = dim * dim;
        const int numToPlay = roundToNearest(currentProbabilityPercentage, gridCells);

        std::array<bool, algorithms::probability::Grid::maxCellCount> picks{};

        std::vector<int> indices;
        indices.reserve(static_cast<std::size_t>(gridCells));
        for (int i = 0; i < gridCells; ++i) indices.push_back(i);

        thread_local std::random_device rd;
        thread_local std::mt19937 gen(rd());
        std::shuffle(indices.begin(), indices.end(), gen);

        for (int i = 0; i < numToPlay; ++i)
            picks[static_cast<std::size_t>(indices[i])] = true;

        writePatternToProbabilitySteps(picks);
    }

    // ========================================
    // RANDOM MODE
    // ========================================

    bool isRandom() const {
        return getBool(Params::Keys::ID::SEQ_IS_RANDOM);
    }

    // ========================================
    // TICK (main playback advance)
    // ========================================

    /**
     * Advance the sequencer to the next step and return the note to play.
     * Called from processBlock.
     *
     * While Roll is held the step's note is rewritten first: a random note with the Roll odds,
     * otherwise a rest. Then the step's own chance is rolled; a miss stays silent this pass
     * but leaves the stored note alone.
     * @return quantized MIDI note, or -1 for rest
     */
    int tick() {
        ticks.fetch_add(1, std::memory_order_relaxed);
        int len = length();
        if (len <= 0) return -1;
        int idx = (currentIndex() + 1) % len;
        setCurrentIndex(idx);

        int note;
        if (isRandom()) {
            int substepIdx = step(idx).advanceSubstep();
            // Rolled notes replace the note being heard: B's where the slider is at B and B has one
            const bool toB = hearingB() && internal.hasStepNoteB(idx, substepIdx);
            if (rolls(playingRollPercent())) {
                int stored = scaleQ.bake(generateRandomNoteUnquantized());
                queueNoteWrite(idx, substepIdx, stored, toB);
                // Play the stored note the same way every later pass will (tickStep)
                note = scaleQ.quantize(stored);
            } else {
                queueNoteWrite(idx, substepIdx, -1, toB);
                note = -1;
            }
        } else {
            note = tickStep(idx);
        }

        if (note >= 0 && ! rolls(playingChance(idx)))
            note = -1;
        lastPlayed.store(note, std::memory_order_relaxed);
        return note;
    }

    /** Tick a single step: advance its substep and return the quantized note. */
    int tickStep(int stepIndex) {
        Step s = soundingStep(stepIndex);
        int substepIndex = s.advanceSubstep();
        int note = s.note(substepIndex);
        if (note < 0) return note;
        return scaleQ.quantize(note);
    }

    // ========================================
    // NUDGE (rotate steps)
    // ========================================

    void nudgeLeft() {
        int len = length();
        if (len <= 1) return;
        const auto first = step(0).save();
        for (int i = 0; i < len - 1; i++)
            step(i).copyNotesFrom(step(i + 1));
        step(len - 1).load(first);
    }

    void nudgeRight() {
        int len = length();
        if (len <= 1) return;
        const auto last = step(len - 1).save();
        for (int i = len - 1; i > 0; i--)
            step(i).copyNotesFrom(step(i - 1));
        step(0).load(last);
    }

    // ========================================
    // RANDOMIZE
    // ========================================

    int generateRandomNoteUnquantized() const {
        thread_local std::random_device rd;
        thread_local std::mt19937 gen(rd());

        // Uniform over every note that sits inside any range.
        const auto pool = scaleQ.rangeFilter().allowed;
        const int count = static_cast<int>(pool.count());
        if (count == 0) return scaleQ.rangeMin();
        std::uniform_int_distribution<> dis(0, count - 1);
        int pick = dis(gen);
        for (int n = 0; n <= 127; ++n)
            if (pool.test(static_cast<size_t>(n)) && pick-- == 0) return n;
        return scaleQ.rangeMin();
    }

    void randomizeStepNote(int stepIndex) {
        Step s = editStep(stepIndex);
        int len = s.substepCount();
        if (len <= 0) len = 1;
        for (int sub = 0; sub < len; ++sub) {
            int randomNote = scaleQ.bake(generateRandomNoteUnquantized());
            s.setNote(sub, randomNote);
        }
    }

    /** Bake all existing notes through the current scale/range. */
    void bakeAllExistingNotes() {
        for (int i = 0; i < ParamConstants::MAX_STEPS; ++i) {
            Step s = step(i);
            for (int sub = 0; sub < ParamConstants::MAX_SUBSTEPS; ++sub) {
                int note = s.note(sub);
                int baked = scaleQ.bake(note);
                if (baked != note)
                    s.setNote(sub, baked);
                const int noteB = internal.rawStepNoteB(i, sub);
                if (noteB >= 0 && scaleQ.bake(noteB) != noteB)
                    internal.setRawStepNoteB(i, sub, scaleQ.bake(noteB));
            }
        }
    }

    // ========================================
    // RESET
    // ========================================

    /** Steps played since the sequencer (re)started: the lock lanes count their own loops from it. */
    long long tickCount() const { return ticks.load(std::memory_order_relaxed); }

    void reset() {
        ticks.store(0, std::memory_order_relaxed);
        setCurrentIndex(-1);
        for (int i = 0; i < ParamConstants::MAX_STEPS; i++)
            step(i).setCurrentSubstep(-1);
    }

    // ========================================
    // PENDING NOTE WRITES (audio → message thread)
    // ========================================

    void applyPendingNoteWrites() {
        int readIdx = pendingNoteReadIndex.load(std::memory_order_acquire);
        int writeIdx = pendingNoteWriteIndex.load(std::memory_order_acquire);

        while (readIdx != writeIdx) {
            auto& entry = pendingNoteBuffer[readIdx % PENDING_NOTE_BUFFER_SIZE];
            if (entry.sceneB) internal.setRawStepNoteB(entry.stepIndex, entry.substepIndex, entry.noteValue);
            else internal.setStepNote(entry.stepIndex, entry.substepIndex, entry.noteValue);
            readIdx++;
            pendingNoteReadIndex.store(readIdx, std::memory_order_release);
        }
    }

private:
    APVTS& apvts;
    InternalState& internal;
    ScaleQuantizer& scaleQ;

    algorithms::probability::EdenGrowthPattern probabilityPattern;
    int currentProbabilityPercentage { 100 };

    // Dice for chance and Roll odds. Only the audio thread rolls them (tick).
    std::minstd_rand dice { std::random_device{}() };
    std::atomic<int> lastPlayed { -1 };
    std::atomic<bool> editingB { false };
    std::atomic<long long> ticks { 0 };

    int mix(int a, int b) const {
        return a == b ? a : juce::roundToInt(static_cast<float>(a) + static_cast<float>(b - a) * scenePos());
    }

    bool rolls(int percent) {
        if (percent >= 100) return true;
        if (percent <= 0) return false;
        return static_cast<int>(dice() % 100u) < percent;
    }

    static int dimForLevel(int level) noexcept {
        // Levels 0/1/2 → grids 8x8 / 4x4 / 2x2.
        switch (level) {
            case 1: return 4;
            case 2: return 2;
            default: return 8;
        }
    }

    static int roundToNearest(int percent, int totalCells) noexcept {
        return (percent * totalCells + 50) / 100;
    }

    // Map a 0..(D*D - 1) tick counter to the top-left underlying step of the
    // corresponding display block, walking display cells in row-major order.
    // One tick advances the highlight by exactly one display cell.
    int tickToUnderlyingIndex(int tickN) const {
        const int D = probabilityPattern.gridDim();
        const int B = 8 / D;
        const int dRow = tickN / D;
        const int dCol = tickN % D;
        return (dRow * B) * 8 + (dCol * B);
    }

    // Tile the pattern's DxD output across the 64-step probability array so
    // each pattern cell controls an (8/D)x(8/D) block of underlying steps.
    void writePatternToProbabilitySteps(
        const algorithms::probability::EdenGrowthPattern::Cells& patternCells)
    {
        const int dim = probabilityPattern.gridDim();
        const int blockSize = 8 / dim;

        for (int patternRow = 0; patternRow < dim; ++patternRow) {
            for (int patternCol = 0; patternCol < dim; ++patternCol) {
                const bool on = patternCells[
                    static_cast<std::size_t>(patternRow) * static_cast<std::size_t>(dim)
                    + static_cast<std::size_t>(patternCol)];
                for (int dr = 0; dr < blockSize; ++dr) {
                    for (int dc = 0; dc < blockSize; ++dc) {
                        const int row = patternRow * blockSize + dr;
                        const int col = patternCol * blockSize + dc;
                        setPlayProbability(row * 8 + col, on);
                    }
                }
            }
        }
    }

    // Lock-free SPSC ring buffer
    struct PendingNoteWrite {
        int stepIndex;
        int substepIndex;
        int noteValue;
        bool sceneB;
    };
    static constexpr int PENDING_NOTE_BUFFER_SIZE = 64;
    std::array<PendingNoteWrite, PENDING_NOTE_BUFFER_SIZE> pendingNoteBuffer {};
    std::atomic<int> pendingNoteWriteIndex { 0 };
    std::atomic<int> pendingNoteReadIndex { 0 };

    void queueNoteWrite(int stepIndex, int substepIndex, int noteValue, bool sceneB = false) {
        int wIdx = pendingNoteWriteIndex.load(std::memory_order_relaxed);
        int rIdx = pendingNoteReadIndex.load(std::memory_order_acquire);
        if (wIdx - rIdx >= PENDING_NOTE_BUFFER_SIZE) return;
        auto& entry = pendingNoteBuffer[wIdx % PENDING_NOTE_BUFFER_SIZE];
        entry.stepIndex = stepIndex;
        entry.substepIndex = substepIndex;
        entry.noteValue = noteValue;
        entry.sceneB = sceneB;
        pendingNoteWriteIndex.store(wIdx + 1, std::memory_order_release);
    }

    int getInt(const juce::String& id) const {
        if (auto* p = apvts.getRawParameterValue(id))
            return static_cast<int>(p->load());
        return 0;
    }

    void setInt(const juce::String& id, int value) {
        if (auto* p = apvts.getParameter(id))
            p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(value)));
    }

    bool getBool(const juce::String& id) const {
        if (auto* p = apvts.getRawParameterValue(id))
            return p->load() >= 0.5f;
        return false;
    }
};
