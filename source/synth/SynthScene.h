#pragma once

#include "SynthParams.h"

#include <atomic>
#include <cmath>
#include <limits>
#include <vector>

/**
 * SynthScene - scene B of the built-in synth's A/B scene slider.
 *
 * Scene A is the parameters themselves (the APVTS). Scene B is stored as differences: one value
 * per SynthParams::uiLayout() entry, in the parameter's real units, kSame where B is the same as A.
 * (kSame is the largest float rather than NaN: Release builds use -Ofast, which may drop NaN checks.)
 * So a scene only changes what you changed in it, and a new knob added in a later version follows
 * A in old scenes.
 *
 * Threading: the message thread writes (UI, patches, session); the audio thread reads through
 * SynthParams::Reader::readB(). Every value is its own atomic, so a reader may see a scene that's
 * half way through being replaced for one block, which is harmless.
 */
class SynthScene {
public:
    static constexpr float kSame = std::numeric_limits<float>::max();
    static constexpr bool isSame (float v) noexcept { return v >= kSame; }

    SynthScene() : values (SynthParams::uiLayout().size()) { clear(); }

    size_t size() const noexcept { return values.size(); }

    // B's value (real units) for uiLayout()[index], or kSame when B follows A.
    float get (size_t index) const noexcept {
        return index < values.size() ? values[index].load (std::memory_order_relaxed) : kSame;
    }
    bool has (size_t index) const noexcept { return !isSame (get (index)); }

    void set (size_t index, float value) noexcept {
        if (index < values.size()) values[index].store (value, std::memory_order_relaxed);
        updateCount();
    }
    void reset (size_t index) noexcept { set (index, kSame); }

    void clear() noexcept {
        for (auto& v : values) v.store (kSame, std::memory_order_relaxed);
        count.store (0);
    }

    // How many settings B changes (0: B is A, and the engine skips the scene work).
    int changes() const noexcept { return count.load(); }

    static int indexOf (const juce::String& id) {
        const auto& layout = SynthParams::uiLayout();
        for (size_t i = 0; i < layout.size(); ++i)
            if (layout[i].id == id) return (int) i;
        return -1;
    }

    // <tag><Param id=".." value=".."/>...</tag>, only the settings B changes.
    std::unique_ptr<juce::XmlElement> toXml (const juce::String& tag) const {
        auto xml = std::make_unique<juce::XmlElement> (tag);
        const auto& layout = SynthParams::uiLayout();
        for (size_t i = 0; i < values.size(); ++i) {
            if (!has (i)) continue;
            auto* p = xml->createNewChildElement ("Param");
            p->setAttribute ("id", layout[i].id);
            p->setAttribute ("value", (double) get (i));
        }
        return xml;
    }

    // Replaces B with what `xml` holds (unknown IDs are skipped).
    void fromXml (const juce::XmlElement& xml) {
        clear();
        for (auto* p : xml.getChildWithTagNameIterator ("Param")) {
            const int index = indexOf (p->getStringAttribute ("id"));
            if (index >= 0) values[(size_t) index].store ((float) p->getDoubleAttribute ("value"), std::memory_order_relaxed);
        }
        updateCount();
    }

private:
    void updateCount() noexcept {
        int n = 0;
        for (size_t i = 0; i < values.size(); ++i) n += has (i) ? 1 : 0;
        count.store (n);
    }

    std::vector<std::atomic<float>> values;
    std::atomic<int> count { 0 };
};
