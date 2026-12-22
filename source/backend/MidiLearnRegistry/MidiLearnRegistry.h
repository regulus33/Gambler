#pragma once

#include "MappableControlInfo.h"
#include "MidiMessageIdentifier.h"
#include "../MidiMapping/MidiMapping.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>
#include <optional>
#include <unordered_map>

/**
 * MidiLearnRegistry
 *
 * Central registry for MIDI learn mode and user-configurable MIDI mappings.
 * Lives in PluginProcessor and manages:
 * - MIDI learn state machine
 * - User-created mappings (separate from hardcoded defaults)
 * - Control bounds for overlay rendering
 * - Callbacks for UI updates
 *
 * Thread Safety:
 * - Called from both audio thread (MIDI input) and message thread (UI)
 * - The mappings are behind a lock held only for a lookup or a small change (a preset load builds
 *   the new ones first and swaps them in), and the learn state is atomic
 * - The control bounds (registerControl and friends) are for the message thread only
 */
class MidiLearnRegistry {
public:
    MidiLearnRegistry() = default;

    // ========== MIDI Learn Mode Management ==========

    void enterLearnMode() {
        isInLearnMode = true;
        currentLearningControlId = MidiControlId::COUNT;
        DBG("Entered MIDI learn mode");
    }

    void exitLearnMode() {
        isInLearnMode = false;
        currentLearningControlId = MidiControlId::COUNT;
        DBG("Exited MIDI learn mode");
    }

    bool isLearning() const { return isInLearnMode; }

    void setLearningControl(MidiControlId controlId) {
        currentLearningControlId = controlId;
        DBG("Waiting for MIDI input for control: " << getMidiControlName(controlId));
    }

    MidiControlId getLearningControl() const { return currentLearningControlId; }

    // ========== Control Registration ==========

    void registerControl(MidiControlId controlId,
                         const juce::Rectangle<int>& bounds,
                         const juce::String& displayName) {
        MappableControlInfo info;
        info.controlId = controlId;
        info.bounds = bounds;
        info.displayName = displayName;
        info.isActive = true;

        controls[controlId] = info;
    }

    void unregisterControl(MidiControlId controlId) {
        controls.erase(controlId);
    }

    void updateControlBounds(MidiControlId controlId, const juce::Rectangle<int>& bounds) {
        auto it = controls.find(controlId);
        if (it != controls.end())
            it->second.bounds = bounds;
    }

    const std::unordered_map<MidiControlId, MappableControlInfo>& getControls() const {
        return controls;
    }

    // ========== MIDI Learning ==========

    bool learnMidiMessage(MidiMessageType type, int channel, int number) {
        if (!isInLearnMode) return false;
        const auto controlId = currentLearningControlId.exchange(MidiControlId::COUNT);
        if (controlId == MidiControlId::COUNT) return false;

        MidiMessageIdentifier identifier;
        identifier.type = type;
        identifier.channel = channel;
        identifier.number = number;

        {
            const juce::ScopedLock sl(mappingLock);
            userMappings[identifier] = controlId;
            controlToMidi[controlId] = identifier;
        }

        DBG("Learned mapping: " << identifier.toString() << " → " <<
            getMidiControlName(controlId));
        return true;
    }

    MidiControlId findUserMapping(MidiMessageType type, int channel, int number) const {
        MidiMessageIdentifier identifier;
        identifier.type = type;
        identifier.channel = channel;
        identifier.number = number;

        const juce::ScopedLock sl(mappingLock);
        auto it = userMappings.find(identifier);
        if (it != userMappings.end())
            return it->second;
        return MidiControlId::COUNT;
    }

    std::optional<MidiMessageIdentifier> getMidiForControl(MidiControlId controlId) const {
        const juce::ScopedLock sl(mappingLock);
        auto it = controlToMidi.find(controlId);
        if (it != controlToMidi.end())
            return it->second;
        return std::nullopt;
    }

    void clearMapping(MidiControlId controlId) {
        const juce::ScopedLock sl(mappingLock);
        auto it = controlToMidi.find(controlId);
        if (it != controlToMidi.end()) {
            userMappings.erase(it->second);
            controlToMidi.erase(it);
            DBG("Cleared mapping for " << getMidiControlName(controlId));
        }
    }

    void clearAllMappings() {
        const juce::ScopedLock sl(mappingLock);
        userMappings.clear();
        controlToMidi.clear();
        DBG("Cleared all user MIDI mappings");
    }

    // ========== XML Serialization ==========

    std::unique_ptr<juce::XmlElement> toXml() const {
        auto xml = std::make_unique<juce::XmlElement>("MidiLearnMappings");

        const auto mappings = [this] {
            const juce::ScopedLock sl(mappingLock);
            return userMappings;
        }();
        for (const auto& [identifier, controlId] : mappings) {
            auto mappingXml = xml->createNewChildElement("Mapping");
            mappingXml->setAttribute("type", identifier.type == MidiMessageType::CC ? "CC" : "NOTE");
            mappingXml->setAttribute("channel", identifier.channel);
            mappingXml->setAttribute("number", identifier.number);
            mappingXml->setAttribute("controlId", static_cast<int>(controlId));
        }

        return xml;
    }

    void fromXml(const juce::XmlElement& xml) {
        decltype(userMappings) loaded;
        decltype(controlToMidi) loadedByControl;

        for (auto* mappingXml : xml.getChildIterator()) {
            if (mappingXml->hasTagName("Mapping")) {
                MidiMessageIdentifier identifier;
                identifier.type = mappingXml->getStringAttribute("type") == "CC" ?
                    MidiMessageType::CC : MidiMessageType::NOTE;
                identifier.channel = mappingXml->getIntAttribute("channel");
                identifier.number = mappingXml->getIntAttribute("number");

                auto controlId = static_cast<MidiControlId>(mappingXml->getIntAttribute("controlId"));

                loaded[identifier] = controlId;
                loadedByControl[controlId] = identifier;
            }
        }

        DBG("Loaded " << loaded.size() << " user MIDI mappings from XML");

        const juce::ScopedLock sl(mappingLock);
        userMappings.swap(loaded);
        controlToMidi.swap(loadedByControl);
    }

private:
    std::atomic<bool> isInLearnMode { false };
    std::atomic<MidiControlId> currentLearningControlId { MidiControlId::COUNT };

    std::unordered_map<MidiControlId, MappableControlInfo> controls;
    juce::CriticalSection mappingLock; // the two maps below
    std::unordered_map<MidiMessageIdentifier, MidiControlId, MidiMessageIdentifierHash> userMappings;
    std::unordered_map<MidiControlId, MidiMessageIdentifier> controlToMidi;
};
