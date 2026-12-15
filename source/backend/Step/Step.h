#pragma once

#include "StepModulationData.h"
#include "../InternalState.h"
#include "../ModulationType.h"
#include "../../data/Params.h"
#include <array>

/**
 * Step - A lightweight view into one step of the sequencer.
 *
 * Holds a reference to InternalState + a step index. No owned data,
 * no allocation — just an ergonomic OOP interface over the flat backing store.
 *
 * Usage:
 *   Step s(internalState, 3);
 *   int note = s.note(0);        // substep 0's raw note
 *   s.setNote(0, 72);            // set substep 0 to C5
 *   int cur = s.effectiveCurrentSubstep(); // which substep is active
 *   int played = s.tick();       // advance substep index, return raw note
 */
class Step {
public:
    // Which scene a Step reads and writes. Cycle length, playhead and CCs are shared.
    //  A:     the step as it is.
    //  B:     B's notes and chance where B has them, A's elsewhere; setting them writes B.
    //  Heard: the notes heard with the slider at B (B's where it has them, else A's); setting
    //         a note changes whichever that is. Chance is A's.
    enum class View { A, B, Heard };

    Step(InternalState& s, int stepIndex, View v = View::A)
        : state(s), index(stepIndex), view(v) {}

    int getIndex() const { return index; }

    // ========================================
    // SUBSTEP NOTES
    // ========================================

    int note(int substep) const {
        return view == View::A ? state.getStepNote(index, substep) : state.getStepNoteB(index, substep);
    }

    void setNote(int substep, int noteNumber) {
        if (view == View::B || (view == View::Heard && state.hasStepNoteB(index, substep)))
            state.setStepNoteB(index, substep, noteNumber);
        else
            state.setStepNote(index, substep, noteNumber);
    }

    /** Whether scene B gives this substep a note (or rest) of its own. */
    bool noteInB(int substep) const {
        return state.hasStepNoteB(index, substep);
    }

    int substepCount() const {
        return state.getStepNotesLength(index);
    }

    void setSubstepCount(int length) {
        state.setStepNotesLength(index, length);
    }

    int currentSubstep() const {
        return state.getStepNotesCurrentIndex(index);
    }

    void setCurrentSubstep(int idx) {
        state.setStepNotesCurrentIndex(index, idx);
    }

    int selectedSubstep() const {
        return state.getSelectedSubstepIndex(index);
    }

    void setSelectedSubstep(int idx) {
        state.setSelectedSubstepIndex(index, idx);
    }

    int effectiveCurrentSubstep() const {
        int cs = currentSubstep();
        return (cs < 0) ? 0 : cs;
    }

    int rawCurrentNote() const {
        return note(effectiveCurrentSubstep());
    }

    bool isRest() const {
        return rawCurrentNote() < 0;
    }

    // ========================================
    // CHANCE (0-100, rolled each time the step comes round)
    // ========================================

    int chance() const {
        return view == View::B ? state.getStepChanceB(index) : state.getStepChance(index);
    }

    void setChance(int percent) {
        if (view == View::B) state.setStepChanceB(index, percent);
        else state.setStepChance(index, percent);
    }

    bool chanceInB() const {
        return state.hasStepChanceB(index);
    }

    // ========================================
    // SUBSTEP ADVANCEMENT
    // ========================================

    int tick() {
        int len = substepCount();
        int idx = (currentSubstep() + 1) % len;
        setCurrentSubstep(idx);
        return note(idx);
    }

    int advanceSubstep() {
        int len = substepCount();
        int idx = (currentSubstep() + 1) % len;
        setCurrentSubstep(idx);
        return idx;
    }

    // ========================================
    // MODULATIONS
    // ========================================

    ModulationType modType(int modIndex) const {
        return static_cast<ModulationType>(state.getStepModType(index, modIndex));
    }

    void setModType(int modIndex, ModulationType type) {
        state.setStepModType(index, modIndex, static_cast<int>(type));
    }

    int modCCNumber(int modIndex) const {
        return state.getStepModCC(index, modIndex);
    }

    void setModCCNumber(int modIndex, int ccNum) {
        state.setStepModCC(index, modIndex, ccNum);
    }

    int modValue(int modIndex) const {
        return state.getStepModValue(index, modIndex);
    }

    void setModValue(int modIndex, int value) {
        state.setStepModValue(index, modIndex, value);
    }

    bool modSelected(int modIndex) const {
        return state.getStepModSelected(index, modIndex);
    }

    void setModSelected(int modIndex, bool selected) {
        state.setStepModSelected(index, modIndex, selected);
    }

    std::vector<StepModulationData> selectedModulations() const {
        std::vector<StepModulationData> result;
        for (int i = 0; i < ParamConstants::NUM_MODULATIONS; i++) {
            if (modSelected(i)) {
                StepModulationData mod;
                mod.type = modType(i);
                mod.ccNumber = modCCNumber(i);
                mod.value = modValue(i);
                mod.selected = true;
                result.push_back(mod);
            }
        }
        return result;
    }

    // ========================================
    // BULK NOTE OPERATIONS
    // ========================================

    /** Everything that moves with a step: notes, cycle length and chance, in both scenes. */
    struct Data {
        std::array<int, ParamConstants::MAX_SUBSTEPS> notes {}, notesB {};
        int count = 1, chance = 100, chanceB = InternalState::sameAsA;
    };

    Data save() const {
        Data d;
        for (int s = 0; s < ParamConstants::MAX_SUBSTEPS; s++) {
            d.notes[static_cast<size_t>(s)] = state.getStepNote(index, s);
            d.notesB[static_cast<size_t>(s)] = state.rawStepNoteB(index, s);
        }
        d.count = substepCount();
        d.chance = state.getStepChance(index);
        d.chanceB = state.rawStepChanceB(index);
        return d;
    }

    void load(const Data& d) {
        for (int s = 0; s < ParamConstants::MAX_SUBSTEPS; s++) {
            state.setStepNote(index, s, d.notes[static_cast<size_t>(s)]);
            state.setRawStepNoteB(index, s, d.notesB[static_cast<size_t>(s)]);
        }
        setSubstepCount(d.count);
        state.setStepChance(index, d.chance);
        state.setRawStepChanceB(index, d.chanceB);
    }

    void copyNotesFrom(const Step& other) {
        load(other.save());
    }

private:
    InternalState& state;
    int index;
    View view;
};
