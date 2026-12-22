#pragma once

#include "../data/Params.h"
#include <juce_data_structures/juce_data_structures.h>
#include <juce_core/juce_core.h>
#include <array>
#include <atomic>

/**
 * InternalState - state for non-MIDI-mappable parameters, shared by the audio and message threads
 *
 * This class stores sequencer state that doesn't need DAW automation or MIDI mapping:
 * - Step note data (64 steps × 8 substeps)
 * - Step notes length per step (64 values)
 * - Step notes current index per step (64 values)
 * - Step modulation data (64 steps × 7 mods × 4 properties)
 * - Sequence metadata (current index, last prob index, view window start)
 * - Per-step chance (64 values, 0-100) and the Roll odds
 * - Legacy chance grid (64 bools + division level), kept for the legacy JUCE editor
 * - Note colours (12 values)
 *
 * Benefits over APVTS for internal state:
 * - No DAW parameter exposure (cleaner automation lanes)
 * - Still supports listener pattern for UI updates
 * - Can be serialized to XML for preset saving
 *
 * Threads: every value is an atomic int, so any thread may get or set one at any time, without
 * locks or allocation. The exceptions are the PLAIN PROPERTIES and SERIALIZATION sections, which are
 * for the message thread (they may run while the audio thread uses the values). Listeners are called
 * on the thread that made the change, so they should only set a flag. Each value is safe on its
 * own; an edit of several (nudging the steps) that meets a preset load can leave a mix of the two.
 *
 * Usage:
 *   InternalState state;
 *   state.setStepNote(0, 0, 72);
 *   int note = state.getStepNote(0, 0);
 *
 *   // Listen for changes
 *   state.addListener(myListener);
 */
class InternalState {
public:
    // Names in saved state
    struct IDs {
        // Only used to save and load (making an Identifier allocates and locks: not for the audio thread).
        static juce::Identifier perStep(int stepIndex, const juce::String& rest) {
            return juce::Identifier("step_" + juce::String(stepIndex) + rest);
        }
        // Step notes: step_X_note_Y
        static juce::Identifier stepNote(int stepIndex, int substepIndex) { return perStep(stepIndex, "_note_" + juce::String(substepIndex)); }
        // Step notes length: step_X_notes_len
        static juce::Identifier stepNotesLength(int stepIndex) { return perStep(stepIndex, "_notes_len"); }
        // Step notes current index: step_X_notes_idx
        static juce::Identifier stepNotesCurrentIndex(int stepIndex) { return perStep(stepIndex, "_notes_idx"); }
        // Selected substep index for editing: step_X_notes_sel
        static juce::Identifier selectedSubstepIndex(int stepIndex) { return perStep(stepIndex, "_notes_sel"); }
        // Step modulation: step_X_mod_Y_type, step_X_mod_Y_cc, step_X_mod_Y_value, step_X_mod_Y_selected
        static juce::Identifier stepMod(int stepIndex, int modIndex, const char* field) {
            return perStep(stepIndex, "_mod_" + juce::String(modIndex) + "_" + field);
        }

        // Sequence metadata
        static inline const juce::Identifier SEQ_CURRENT_INDEX {"seq_current_index"};
        static inline const juce::Identifier SEQ_LAST_PROB_INDEX {"seq_last_prob_index"};
        static inline const juce::Identifier SEQ_VIEW_WINDOW_START {"seq_view_window_start"};
        static inline const juce::Identifier PROB_DIVISION_LEVEL {"prob_division_level"};

        // Chance (0-100) that a step plays each time it comes round: step_X_chance
        static juce::Identifier stepChance(int stepIndex) { return perStep(stepIndex, "_chance"); }

        // While Roll is held: % of rolled steps that get a note rather than a rest
        static inline const juce::Identifier ROLL_PERCENT {"roll_percent"};

        // Legacy chance grid (legacy JUCE editor only; playback ignores it): prob_X
        static juce::Identifier playProbability(int index) {
            return juce::Identifier("prob_" + juce::String(index));
        }

        // Note colours: note_colour_X
        static juce::Identifier noteColour(int index) {
            return juce::Identifier("note_colour_" + juce::String(index));
        }

        // Scene B: where B differs from A, the same names with a "b_" in front (b_step_X_note_Y,
        // b_step_X_chance, b_roll_percent). No property: B is the same as A there.
        static juce::Identifier sceneB(const juce::Identifier& a) { return juce::Identifier("b_" + a.toString()); }

        // Root tree type
        static inline const juce::Identifier ROOT_TYPE {"InternalState"};
    };

    /**
     * Listener interface for state changes
     * Components can implement this to receive notifications when internal state changes
     */
    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void internalStateChanged() = 0;
        /** Only the playhead moved (the current step, or a step's current cycle note), as every tick does. */
        virtual void playheadMoved() { internalStateChanged(); }
    };

    InternalState();

    // ========================================
    // LISTENER MANAGEMENT
    // ========================================
    void addListener(Listener* listener);
    void removeListener(Listener* listener);

    // ========================================
    // STEP NOTES
    // ========================================
    int getStepNote(int stepIndex, int substepIndex) const;
    void setStepNote(int stepIndex, int substepIndex, int noteNumber);

    int getStepNotesLength(int stepIndex) const;
    void setStepNotesLength(int stepIndex, int length);

    int getStepNotesCurrentIndex(int stepIndex) const;
    void setStepNotesCurrentIndex(int stepIndex, int index);

    int getSelectedSubstepIndex(int stepIndex) const;
    void setSelectedSubstepIndex(int stepIndex, int index);

    // ========================================
    // STEP MODULATIONS
    // ========================================
    int getStepModType(int stepIndex, int modIndex) const;
    void setStepModType(int stepIndex, int modIndex, int type);

    int getStepModCC(int stepIndex, int modIndex) const;
    void setStepModCC(int stepIndex, int modIndex, int cc);

    int getStepModValue(int stepIndex, int modIndex) const;
    void setStepModValue(int stepIndex, int modIndex, int value);

    bool getStepModSelected(int stepIndex, int modIndex) const;
    void setStepModSelected(int stepIndex, int modIndex, bool selected);

    // ========================================
    // SEQUENCE METADATA
    // ========================================
    int getCurrentIndex() const;
    void setCurrentIndex(int index);

    int getLastProbabilityIndex() const;
    void setLastProbabilityIndex(int index);

    int getViewWindowStart() const;
    void setViewWindowStart(int start);

    // ========================================
    // CHANCE
    // ========================================
    int getStepChance(int stepIndex) const;
    void setStepChance(int stepIndex, int chance);

    int getRollPercent() const;
    void setRollPercent(int percent);

    // ========================================
    // SCENE B (the A/B scene slider's sequence half)
    // ========================================
    // B's value where B has one, else A's. Setting B to A's value takes it out of B.
    int getStepNoteB(int stepIndex, int substepIndex) const;
    void setStepNoteB(int stepIndex, int substepIndex, int noteNumber);
    bool hasStepNoteB(int stepIndex, int substepIndex) const;
    int getStepChanceB(int stepIndex) const;
    void setStepChanceB(int stepIndex, int chance);
    bool hasStepChanceB(int stepIndex) const;
    int getRollPercentB() const;
    void setRollPercentB(int percent);
    bool hasRollPercentB() const;

    // B's own value, or -2 for "the same as A" (for moving steps around with their B values)
    static constexpr int sameAsA = -2;
    int rawStepNoteB(int stepIndex, int substepIndex) const;
    void setRawStepNoteB(int stepIndex, int substepIndex, int noteOrSame);
    int rawStepChanceB(int stepIndex) const;
    void setRawStepChanceB(int stepIndex, int chanceOrSame);

    /** How many values scene B changes; and back to "B is the same as A". */
    int sceneBChanges() const;
    void clearSceneB();

    // ========================================
    // LEGACY CHANCE GRID (legacy JUCE editor only)
    // ========================================
    bool getPlayProbability(int index) const;
    void setPlayProbability(int index, bool enabled);

    int getProbabilityDivisionLevel() const;
    void setProbabilityDivisionLevel(int level);

    // ========================================
    // NOTE COLOURS
    // ========================================
    juce::Colour getNoteColour(int chromaticNote) const;
    void setNoteColour(int chromaticNote, juce::Colour colour);
    void resetNoteColours();

    // ========================================
    // PLAIN PROPERTIES, message thread only (the lock lanes: LockModel keeps its own `lock_` properties here)
    // ========================================
    juce::var getProperty(const juce::Identifier& id, const juce::var& fallback = {}) const { return extras.getProperty(id, fallback); }
    bool hasProperty(const juce::Identifier& id) const { return extras.hasProperty(id); }
    void setProperty(const juce::Identifier& id, const juce::var& value);
    void removeProperty(const juce::Identifier& id);

    // ========================================
    // SERIALIZATION
    // ========================================
    juce::ValueTree getState() const;
    void setState(const juce::ValueTree& state);

    // ========================================
    // INITIALIZATION
    // ========================================
    void initializeDefaults();

private:
    // Where each value lives in `values`. The order only matters to slots(), which names them.
    static constexpr int kSteps = ParamConstants::MAX_STEPS, kSubs = ParamConstants::MAX_SUBSTEPS,
                         kMods = ParamConstants::NUM_MODULATIONS;
    enum Slot : int {
        kNote = 0,
        kNotesLength = kNote + kSteps * kSubs,
        kCycleIndex = kNotesLength + kSteps,
        kSelectedSub = kCycleIndex + kSteps,
        kModType = kSelectedSub + kSteps,
        kModCC = kModType + kSteps * kMods,
        kModValue = kModCC + kSteps * kMods,
        kModSelected = kModValue + kSteps * kMods,
        kChance = kModSelected + kSteps * kMods,
        kNoteB = kChance + kSteps,
        kChanceB = kNoteB + kSteps * kSubs,
        kRollPercentB = kChanceB + kSteps,
        kLegacyGrid,
        kColour = kLegacyGrid + kSteps,
        kCurrentIndex = kColour + 12,
        kLastProbIndex,
        kViewWindowStart,
        kRollPercent,
        kLegacyGridLevel,
        kNumSlots
    };

    struct SlotInfo {
        juce::Identifier name;
        int fallback = 0;      // the value to start with, and when saved state doesn't have it
        bool isBool = false;
        bool optional = false; // not saved while it is at its fallback (scene B: "the same as A")
    };
    static const std::array<SlotInfo, kNumSlots>& slots();

    int get(int slot) const { return values[static_cast<size_t>(slot)].load(std::memory_order_relaxed); }
    void set(int slot, int value);
    void notifyListeners();

    /** Share of "on" cells in the legacy chance grid, in percent: what Roll used to fill. */
    static int legacyGridPercent(const int* grid, int gridLevel);

    std::array<std::atomic<int>, kNumSlots> values {};
    static_assert(std::atomic<int>::is_always_lock_free);
    juce::ValueTree extras; // the plain properties (message thread)
    // locked: the audio thread calls the listeners while editors come and go
    juce::ListenerList<Listener, juce::Array<Listener*, juce::CriticalSection>> listeners;

    // Default note colours (same as in Params.h)
    static constexpr int defaultNoteColours[12] = {
        static_cast<int>(0xFFFF6B6B),  // C  - Red
        static_cast<int>(0xFFFF8E53),  // C# - Orange-Red
        static_cast<int>(0xFFFFD93D),  // D  - Yellow
        static_cast<int>(0xFF6BCB77),  // D# - Green
        static_cast<int>(0xFF4ECDC4),  // E  - Teal
        static_cast<int>(0xFF45B7D1),  // F  - Cyan
        static_cast<int>(0xFF5C7AEA),  // F# - Blue
        static_cast<int>(0xFF9B59B6),  // G  - Purple
        static_cast<int>(0xFFE056FD),  // G# - Magenta
        static_cast<int>(0xFFFF6B9D),  // A  - Pink
        static_cast<int>(0xFFFF9F43),  // A# - Orange
        static_cast<int>(0xFFFECA57)   // B  - Gold
    };
};


