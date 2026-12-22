#include "InternalState.h"
#include <unordered_map>

const std::array<InternalState::SlotInfo, InternalState::kNumSlots>& InternalState::slots() {
    static const auto table = [] {
        std::array<SlotInfo, kNumSlots> t;
        const auto put = [&t](int slot, SlotInfo info) { t[static_cast<size_t>(slot)] = std::move(info); };
        for (int i = 0; i < kSteps; ++i) {
            for (int n = 0; n < kSubs; ++n) {
                put(kNote + i * kSubs + n, { IDs::stepNote(i, n), ParamConstants::DEFAULT_NOTE });
                put(kNoteB + i * kSubs + n, { IDs::sceneB(IDs::stepNote(i, n)), sameAsA, false, true });
            }
            for (int m = 0; m < kMods; ++m) {
                put(kModType + i * kMods + m, { IDs::stepMod(i, m, "type"), 0 });
                put(kModCC + i * kMods + m, { IDs::stepMod(i, m, "cc"), 1 });
                put(kModValue + i * kMods + m, { IDs::stepMod(i, m, "value"), 64 });
                put(kModSelected + i * kMods + m, { IDs::stepMod(i, m, "selected"), 0, true });
            }
            put(kNotesLength + i, { IDs::stepNotesLength(i), 1 });
            put(kCycleIndex + i, { IDs::stepNotesCurrentIndex(i), -1 });
            put(kSelectedSub + i, { IDs::selectedSubstepIndex(i), 0, false, true });
            put(kChance + i, { IDs::stepChance(i), 100 }); // every step plays every pass
            put(kChanceB + i, { IDs::sceneB(IDs::stepChance(i)), sameAsA, false, true });
            put(kLegacyGrid + i, { IDs::playProbability(i), 1, true });
        }
        for (int i = 0; i < 12; ++i) put(kColour + i, { IDs::noteColour(i), defaultNoteColours[i] });
        put(kCurrentIndex, { IDs::SEQ_CURRENT_INDEX, -1 });
        put(kLastProbIndex, { IDs::SEQ_LAST_PROB_INDEX, -1 });
        put(kViewWindowStart, { IDs::SEQ_VIEW_WINDOW_START, 0 });
        put(kRollPercent, { IDs::ROLL_PERCENT, 100 }); // Roll fills every rolled step
        put(kRollPercentB, { IDs::sceneB(IDs::ROLL_PERCENT), sameAsA, false, true });
        put(kLegacyGridLevel, { IDs::PROB_DIVISION_LEVEL, 0 });
        return t;
    }();
    return table;
}

InternalState::InternalState() : extras(IDs::ROOT_TYPE) {
    initializeDefaults();
}

void InternalState::set(int slot, int value) {
    if (values[static_cast<size_t>(slot)].exchange(value, std::memory_order_relaxed) == value) return;
    if (slot == kCurrentIndex || (slot >= kCycleIndex && slot < kCycleIndex + kSteps))
        listeners.call([](Listener& l) { l.playheadMoved(); });
    else
        notifyListeners();
}

// ========================================
// LISTENER MANAGEMENT
// ========================================

void InternalState::addListener(Listener* listener) {
    listeners.add(listener);
}

void InternalState::removeListener(Listener* listener) {
    listeners.remove(listener);
}

void InternalState::notifyListeners() {
    listeners.call([](Listener& l) { l.internalStateChanged(); });
}

void InternalState::setProperty(const juce::Identifier& id, const juce::var& value) {
    if (extras.hasProperty(id) && extras.getProperty(id) == value) return;
    extras.setProperty(id, value, nullptr);
    notifyListeners();
}

void InternalState::removeProperty(const juce::Identifier& id) {
    if (! extras.hasProperty(id)) return;
    extras.removeProperty(id, nullptr);
    notifyListeners();
}

// ========================================
// STEP NOTES
// ========================================

int InternalState::getStepNote(int stepIndex, int substepIndex) const {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return ParamConstants::DEFAULT_NOTE;
    if (substepIndex < 0 || substepIndex >= ParamConstants::MAX_SUBSTEPS) return ParamConstants::DEFAULT_NOTE;
    return get(kNote + stepIndex * kSubs + substepIndex);
}

void InternalState::setStepNote(int stepIndex, int substepIndex, int noteNumber) {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return;
    if (substepIndex < 0 || substepIndex >= ParamConstants::MAX_SUBSTEPS) return;
    set(kNote + stepIndex * kSubs + substepIndex, juce::jlimit(-1, 127, noteNumber));
}

int InternalState::getStepNotesLength(int stepIndex) const {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return 1;
    // Clamp on read too: setState() swallows whole trees from preset XML,
    // and a 0 here reaches (x + 1) % count on the audio thread.
    return juce::jlimit(1, ParamConstants::MAX_SUBSTEPS, get(kNotesLength + stepIndex));
}

void InternalState::setStepNotesLength(int stepIndex, int length) {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return;
    set(kNotesLength + stepIndex, juce::jlimit(1, ParamConstants::MAX_SUBSTEPS, length));
}

int InternalState::getStepNotesCurrentIndex(int stepIndex) const {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return -1;
    return get(kCycleIndex + stepIndex);
}

void InternalState::setStepNotesCurrentIndex(int stepIndex, int index) {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return;
    set(kCycleIndex + stepIndex, juce::jlimit(-1, ParamConstants::MAX_SUBSTEPS - 1, index));
}

int InternalState::getSelectedSubstepIndex(int stepIndex) const {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return 0;
    return get(kSelectedSub + stepIndex);
}

void InternalState::setSelectedSubstepIndex(int stepIndex, int index) {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return;
    set(kSelectedSub + stepIndex, juce::jlimit(0, ParamConstants::MAX_SUBSTEPS - 1, index));
}

// ========================================
// STEP MODULATIONS
// ========================================

int InternalState::getStepModType(int stepIndex, int modIndex) const {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return 0;
    if (modIndex < 0 || modIndex >= ParamConstants::NUM_MODULATIONS) return 0;
    return get(kModType + stepIndex * kMods + modIndex);
}

void InternalState::setStepModType(int stepIndex, int modIndex, int type) {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return;
    if (modIndex < 0 || modIndex >= ParamConstants::NUM_MODULATIONS) return;
    set(kModType + stepIndex * kMods + modIndex, type);
}

int InternalState::getStepModCC(int stepIndex, int modIndex) const {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return 1;
    if (modIndex < 0 || modIndex >= ParamConstants::NUM_MODULATIONS) return 1;
    return get(kModCC + stepIndex * kMods + modIndex);
}

void InternalState::setStepModCC(int stepIndex, int modIndex, int cc) {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return;
    if (modIndex < 0 || modIndex >= ParamConstants::NUM_MODULATIONS) return;
    set(kModCC + stepIndex * kMods + modIndex, juce::jlimit(0, 127, cc));
}

int InternalState::getStepModValue(int stepIndex, int modIndex) const {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return 64;
    if (modIndex < 0 || modIndex >= ParamConstants::NUM_MODULATIONS) return 64;
    return get(kModValue + stepIndex * kMods + modIndex);
}

void InternalState::setStepModValue(int stepIndex, int modIndex, int value) {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return;
    if (modIndex < 0 || modIndex >= ParamConstants::NUM_MODULATIONS) return;
    set(kModValue + stepIndex * kMods + modIndex, juce::jlimit(0, 127, value));
}

bool InternalState::getStepModSelected(int stepIndex, int modIndex) const {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return false;
    if (modIndex < 0 || modIndex >= ParamConstants::NUM_MODULATIONS) return false;
    return get(kModSelected + stepIndex * kMods + modIndex) != 0;
}

void InternalState::setStepModSelected(int stepIndex, int modIndex, bool selected) {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return;
    if (modIndex < 0 || modIndex >= ParamConstants::NUM_MODULATIONS) return;
    set(kModSelected + stepIndex * kMods + modIndex, selected ? 1 : 0);
}

// ========================================
// SEQUENCE METADATA
// ========================================

int InternalState::getCurrentIndex() const {
    return get(kCurrentIndex);
}

void InternalState::setCurrentIndex(int index) {
    set(kCurrentIndex, index);
}

int InternalState::getLastProbabilityIndex() const {
    return get(kLastProbIndex);
}

void InternalState::setLastProbabilityIndex(int index) {
    set(kLastProbIndex, index);
}

int InternalState::getViewWindowStart() const {
    return get(kViewWindowStart);
}

void InternalState::setViewWindowStart(int start) {
    set(kViewWindowStart, juce::jlimit(0, 56, start));
}

// ========================================
// CHANCE
// ========================================

int InternalState::getStepChance(int stepIndex) const {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return 100;
    return juce::jlimit(0, 100, get(kChance + stepIndex));
}

void InternalState::setStepChance(int stepIndex, int chance) {
    if (stepIndex < 0 || stepIndex >= ParamConstants::MAX_STEPS) return;
    set(kChance + stepIndex, juce::jlimit(0, 100, chance));
}

int InternalState::getRollPercent() const {
    return juce::jlimit(0, 100, get(kRollPercent));
}

void InternalState::setRollPercent(int percent) {
    set(kRollPercent, juce::jlimit(0, 100, percent));
}

// ========================================
// SCENE B
// ========================================

namespace {
    bool validStep(int stepIndex) { return stepIndex >= 0 && stepIndex < ParamConstants::MAX_STEPS; }
    bool validStepSub(int stepIndex, int substepIndex) {
        return validStep(stepIndex) && substepIndex >= 0 && substepIndex < ParamConstants::MAX_SUBSTEPS;
    }
}

int InternalState::rawStepNoteB(int stepIndex, int substepIndex) const {
    return validStepSub(stepIndex, substepIndex) ? get(kNoteB + stepIndex * kSubs + substepIndex) : sameAsA;
}

void InternalState::setRawStepNoteB(int stepIndex, int substepIndex, int noteOrSame) {
    if (! validStepSub(stepIndex, substepIndex)) return;
    set(kNoteB + stepIndex * kSubs + substepIndex, noteOrSame == sameAsA ? sameAsA : juce::jlimit(-1, 127, noteOrSame));
}

int InternalState::getStepNoteB(int stepIndex, int substepIndex) const {
    const int b = rawStepNoteB(stepIndex, substepIndex);
    return b != sameAsA ? b : getStepNote(stepIndex, substepIndex);
}

bool InternalState::hasStepNoteB(int stepIndex, int substepIndex) const {
    return rawStepNoteB(stepIndex, substepIndex) != sameAsA;
}

void InternalState::setStepNoteB(int stepIndex, int substepIndex, int noteNumber) {
    noteNumber = juce::jlimit(-1, 127, noteNumber);
    setRawStepNoteB(stepIndex, substepIndex, noteNumber == getStepNote(stepIndex, substepIndex) ? sameAsA : noteNumber);
}

int InternalState::rawStepChanceB(int stepIndex) const {
    const int b = validStep(stepIndex) ? get(kChanceB + stepIndex) : sameAsA;
    return b == sameAsA ? b : juce::jlimit(0, 100, b);
}

void InternalState::setRawStepChanceB(int stepIndex, int chanceOrSame) {
    if (! validStep(stepIndex)) return;
    set(kChanceB + stepIndex, chanceOrSame == sameAsA ? sameAsA : juce::jlimit(0, 100, chanceOrSame));
}

int InternalState::getStepChanceB(int stepIndex) const {
    const int b = rawStepChanceB(stepIndex);
    return b != sameAsA ? b : getStepChance(stepIndex);
}

bool InternalState::hasStepChanceB(int stepIndex) const {
    return rawStepChanceB(stepIndex) != sameAsA;
}

void InternalState::setStepChanceB(int stepIndex, int chance) {
    chance = juce::jlimit(0, 100, chance);
    setRawStepChanceB(stepIndex, chance == getStepChance(stepIndex) ? sameAsA : chance);
}

int InternalState::getRollPercentB() const {
    const int b = get(kRollPercentB);
    return b != sameAsA ? juce::jlimit(0, 100, b) : getRollPercent();
}

bool InternalState::hasRollPercentB() const {
    return get(kRollPercentB) != sameAsA;
}

void InternalState::setRollPercentB(int percent) {
    percent = juce::jlimit(0, 100, percent);
    set(kRollPercentB, percent == getRollPercent() ? sameAsA : percent);
}

int InternalState::sceneBChanges() const {
    int count = 0;
    for (int slot = kNoteB; slot <= kRollPercentB; ++slot) // B's notes, chances and Roll odds
        if (get(slot) != sameAsA) ++count;
    return count;
}

void InternalState::clearSceneB() {
    for (int slot = kNoteB; slot <= kRollPercentB; ++slot) set(slot, sameAsA);
}

// ========================================
// LEGACY CHANCE GRID
// ========================================

bool InternalState::getPlayProbability(int index) const {
    if (index < 0 || index >= ParamConstants::MAX_STEPS) return true;
    return get(kLegacyGrid + index) != 0;
}

void InternalState::setPlayProbability(int index, bool enabled) {
    if (index < 0 || index >= ParamConstants::MAX_STEPS) return;
    set(kLegacyGrid + index, enabled ? 1 : 0);
}

int InternalState::getProbabilityDivisionLevel() const {
    return get(kLegacyGridLevel);
}

void InternalState::setProbabilityDivisionLevel(int level) {
    set(kLegacyGridLevel, juce::jlimit(0, 2, level));
}

// ========================================
// NOTE COLOURS
// ========================================

juce::Colour InternalState::getNoteColour(int chromaticNote) const {
    int index = chromaticNote % 12;
    if (index < 0) index += 12;
    int argb = get(kColour + index);
    return juce::Colour(static_cast<juce::uint32>(argb));
}

void InternalState::setNoteColour(int chromaticNote, juce::Colour colour) {
    int index = chromaticNote % 12;
    if (index < 0) index += 12;
    set(kColour + index, static_cast<int>(colour.getARGB()));
}

void InternalState::resetNoteColours() {
    for (int i = 0; i < 12; ++i)
        set(kColour + i, defaultNoteColours[i]);
}

// ========================================
// SERIALIZATION
// ========================================

juce::ValueTree InternalState::getState() const {
    auto state = extras.createCopy();
    for (int i = 0; i < kNumSlots; ++i) {
        const auto& slot = slots()[static_cast<size_t>(i)];
        const int value = get(i);
        if (slot.optional && value == slot.fallback) continue;
        state.setProperty(slot.name, slot.isBool ? juce::var(value != 0) : juce::var(value), nullptr);
    }
    return state;
}

void InternalState::setState(const juce::ValueTree& state) {
    if (! state.hasType(IDs::ROOT_TYPE)) return;

    // Identifiers are pooled, so equal names have the same address
    static const auto slotByName = [] {
        std::unordered_map<const void*, int> map;
        for (int i = 0; i < kNumSlots; ++i)
            map[slots()[static_cast<size_t>(i)].name.getCharPointer().getAddress()] = i;
        return map;
    }();

    // Work everything out first, so the audio thread sees each value change once, straight to its
    // new one. What the state doesn't have goes back to its fallback.
    std::array<int, kNumSlots> loaded;
    for (int i = 0; i < kNumSlots; ++i) loaded[static_cast<size_t>(i)] = slots()[static_cast<size_t>(i)].fallback;
    juce::ValueTree plain(IDs::ROOT_TYPE);
    for (int p = 0; p < state.getNumProperties(); ++p) {
        const auto name = state.getPropertyName(p);
        const auto& value = state.getProperty(name);
        const auto found = slotByName.find(name.getCharPointer().getAddress());
        if (found == slotByName.end()) {
            plain.setProperty(name, value, nullptr);
            continue;
        }
        const auto i = static_cast<size_t>(found->second);
        loaded[i] = slots()[i].isBool ? (static_cast<bool>(value) ? 1 : 0) : static_cast<int>(value);
    }

    // Saved before per-step chance existed. The old chance grid only mattered while Roll was
    // held, so every step keeps playing every pass and the grid's share of "on" cells becomes
    // the Roll odds: old sessions sound the same, rolling or not.
    if (! state.hasProperty(IDs::ROLL_PERCENT))
        loaded[kRollPercent] = legacyGridPercent(loaded.data() + kLegacyGrid, loaded[kLegacyGridLevel]);

    for (size_t i = 0; i < loaded.size(); ++i) values[i].store(loaded[i], std::memory_order_relaxed);
    extras.copyPropertiesFrom(plain, nullptr);
    notifyListeners();
}

int InternalState::legacyGridPercent(const int* grid, int gridLevel) {
    // Grid levels 0/1/2 are 8x8 / 4x4 / 2x2; each display cell is read from the top-left
    // step of its block, the same way the grid was played.
    const int level = juce::jlimit(0, 2, gridLevel);
    const int dim = level == 1 ? 4 : level == 2 ? 2 : 8;
    const int block = 8 / dim;
    int on = 0;
    for (int cell = 0; cell < dim * dim; ++cell)
        if (grid[(cell / dim) * block * 8 + (cell % dim) * block] != 0) ++on;
    return juce::roundToInt(100.0 * on / (dim * dim));
}

// ========================================
// INITIALIZATION
// ========================================

void InternalState::initializeDefaults() {
    for (int i = 0; i < kNumSlots; ++i) set(i, slots()[static_cast<size_t>(i)].fallback);
}
