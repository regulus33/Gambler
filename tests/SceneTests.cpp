/**
 * SceneTests.cpp - the A/B scene slider's sequence half: step notes (cycle notes and rests
 * included), step chance and the Roll odds can differ in scene B. Notes switch at halfway;
 * chance and the Roll odds glide. Works without the built-in synth (the plugin formats).
 */

#include "helpers/test_helpers.h"
#include <bridge/UiBridge.h>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <vector>

namespace {
    juce::var obj (std::initializer_list<std::pair<const char*, juce::var>> fields) {
        auto* object = new juce::DynamicObject();
        for (const auto& [key, value] : fields) object->setProperty (key, value);
        return juce::var (object);
    }

    struct SceneFixture {
        GamblerTestInitialiser juceInit;
        PluginProcessor processor;
        UiBridge& bridge { processor.getUiBridge() };
        SequenceState& state { processor.getState() };

        SceneFixture() { processor.stopSequencer(); }
        void send (const juce::String& action, const juce::var& data = {}) { bridge.handleAction (action, data); }
        juce::var snapshot() const { return bridge.buildSnapshot(); }
        void slider (double pos) { send ("setScenePos", obj ({ { "pos", pos } })); }
        void capture (bool b) { send ("editScene", obj ({ { "scene", b ? "B" : "A" } })); }
        void noteB (int step, int sub, int note) { state.sceneStep (step, Step::View::B).setNote (sub, note); }
        int noteBOf (int step, int sub) const { return state.sceneStep (step, Step::View::B).note (sub); }
        bool inB (int step, int sub) const { return state.step (step).noteInB (sub); }
        void midi (const juce::MidiMessage& message) {
            juce::AudioBuffer<float> buffer (2, 64);
            juce::MidiBuffer midiBuffer;
            midiBuffer.addEvent (message, 0);
            processor.processBlock (buffer, midiBuffer);
        }
    };
}

TEST_CASE ("Scene B stores only what differs from A", "[scene][sequence]") {
    SceneFixture f;
    f.state.setStepNote (0, 0, 60);
    REQUIRE (f.state.sceneBChanges() == 0);
    REQUIRE (f.noteBOf (0, 0) == 60); // the same as A

    f.noteB (0, 0, 67);
    REQUIRE (f.inB (0, 0));
    REQUIRE (f.noteBOf (0, 0) == 67);
    REQUIRE (f.state.getStepNote (0, 0) == 60);
    REQUIRE (f.state.sceneBChanges() == 1);

    f.noteB (0, 0, 60); // back to A's note: out of B
    REQUIRE_FALSE (f.inB (0, 0));
    REQUIRE (f.state.sceneBChanges() == 0);

    f.noteB (1, 0, -1); // a rest in B
    f.state.sceneStep (2, Step::View::B).setChance (25);
    REQUIRE (f.state.sceneBChanges() == 2);
    f.state.clearSceneB();
    REQUIRE (f.state.sceneBChanges() == 0);
}

TEST_CASE ("The slider switches notes at halfway and glides chance and the Roll odds", "[scene][sequence]") {
    SceneFixture f;
    auto& state = f.state;
    state.sequence().seedRandom (7);
    state.setLength (2);
    state.setStepNote (0, 0, 60);
    state.setStepNote (1, 0, -1);
    f.noteB (0, 0, 67);
    f.noteB (1, 0, 72); // a rest in A becomes a note in B

    auto pass = [&] {
        std::vector<int> out;
        for (int i = 0; i < 2; ++i) out.push_back (state.tick());
        return out;
    };

    f.slider (0.0);
    REQUIRE (pass() == std::vector<int> { 60, -1 });
    f.slider (0.49);
    REQUIRE (pass() == std::vector<int> { 60, -1 });
    f.slider (0.5);
    REQUIRE (pass() == std::vector<int> { 67, 72 });
    f.slider (1.0);
    REQUIRE (pass() == std::vector<int> { 67, 72 });

    SECTION ("cycle notes switch too") {
        state.setStepNotesLength (0, 2);
        state.setStepNote (0, 1, 62);
        f.noteB (0, 1, 64);
        state.setLength (1);
        state.reset();
        std::vector<int> out;
        for (int i = 0; i < 4; ++i) out.push_back (state.tick());
        REQUIRE (out == std::vector<int> { 67, 64, 67, 64 });
    }

    SECTION ("chance glides from A's to B's") {
        state.setLength (1);
        state.setStepChance (0, 0);
        state.sceneStep (0, Step::View::B).setChance (100);
        auto plays = [&] (int n) { int p = 0; for (int i = 0; i < n; ++i) if (state.tick() >= 0) ++p; return p; };
        f.slider (0.0);
        REQUIRE (plays (200) == 0);
        f.slider (1.0);
        REQUIRE (plays (200) == 200);
        f.slider (0.5);
        const int half = plays (1000);
        REQUIRE (half > 400);
        REQUIRE (half < 600);
    }

    SECTION ("the Roll odds glide, and a rolled note replaces the note being heard") {
        state.setLength (1);
        state.setIsRandom (true);
        state.setRollPercent (0);
        f.capture (true);
        f.send ("setProbPercent", obj ({ { "percent", 100 } }));
        f.capture (false);
        REQUIRE (state.getRollPercent() == 0);
        REQUIRE (state.getRollPercentB() == 100);

        f.slider (1.0); // hearing B, and step 0 has a B note: rolls write B
        REQUIRE (state.tick() >= 0);
        state.applyPendingNoteWrites();
        REQUIRE (state.getStepNote (0, 0) == 60);
        REQUIRE (f.inB (0, 0));

        f.slider (0.0); // hearing A: rolls (0% odds) write A
        REQUIRE (state.tick() == -1);
        state.applyPendingNoteWrites();
        REQUIRE (state.getStepNote (0, 0) == -1);
        REQUIRE (f.inB (0, 0));
    }
}

TEST_CASE ("Edits go to B while capturing it, else to the note on screen", "[scene][sequence][bridge]") {
    SceneFixture f;
    auto& state = f.state;
    state.setStepNote (0, 0, 60);
    state.setStepNote (1, 0, 62);

    f.capture (true);
    f.slider (0.0); // the slider doesn't matter while capturing
    f.send ("setNote", obj ({ { "step", 0 }, { "sub", 0 }, { "note", 67 } }));
    f.send ("setChance", obj ({ { "step", 0 }, { "chance", 40 } }));
    REQUIRE (state.getStepNote (0, 0) == 60);
    REQUIRE (f.noteBOf (0, 0) == 67);
    REQUIRE (state.getStepChance (0) == 100);

    auto snap = f.snapshot();
    REQUIRE (snap["scene"]["editing"] == "B");
    REQUIRE (static_cast<int> (snap["scene"]["changes"]) == 2);
    REQUIRE (static_cast<int> (snap["steps"][0]["notes"][0]) == 67); // capturing: B's notes
    REQUIRE (static_cast<bool> (snap["steps"][0]["nb"][0]));
    REQUIRE (static_cast<int> (snap["steps"][0]["chance"]) == 100); // chance shows A, plus B's
    REQUIRE (static_cast<int> (snap["steps"][0]["chanceB"]) == 40);
    REQUIRE_FALSE (snap["steps"][1].getDynamicObject()->hasProperty ("nb"));

    f.capture (false);
    REQUIRE (static_cast<int> (f.snapshot()["steps"][0]["notes"][0]) == 60); // hearing A
    f.slider (0.8);
    REQUIRE (static_cast<int> (f.snapshot()["steps"][0]["notes"][0]) == 67); // hearing B: what's sounding

    // Not capturing, slider at B: a note B changes is edited in B, others in A
    f.send ("setNote", obj ({ { "step", 0 }, { "sub", 0 }, { "note", 69 } }));
    f.send ("setNote", obj ({ { "step", 1 }, { "sub", 0 }, { "note", 64 } }));
    REQUIRE (state.getStepNote (0, 0) == 60);
    REQUIRE (f.noteBOf (0, 0) == 69);
    REQUIRE (state.getStepNote (1, 0) == 64);
    REQUIRE_FALSE (f.inB (1, 0));

    SECTION ("Clear while capturing makes rests in B only") {
        f.capture (true);
        f.send ("clear", obj ({ { "scope", "all" } }));
        REQUIRE (state.getStepNote (0, 0) == 60);
        REQUIRE (f.noteBOf (0, 0) == -1);
        REQUIRE (f.noteBOf (1, 0) == -1);
    }
    SECTION ("hold B: clear the whole scene") {
        f.send ("clearSceneB");
        REQUIRE (state.sceneBChanges() == 0);
        REQUIRE (static_cast<int> (f.snapshot()["scene"]["changes"]) == 0);
    }
}

TEST_CASE ("Moving steps around takes their B notes along", "[scene][sequence]") {
    SceneFixture f;
    auto& state = f.state;
    state.setLength (4);
    for (int i = 0; i < 4; ++i) state.setStepNote (i, 0, 60 + i);
    f.noteB (1, 0, 80);
    state.sceneStep (1, Step::View::B).setChance (10);

    SECTION ("nudge") {
        state.nudgeLeft();
        REQUIRE (state.getStepNote (0, 0) == 61);
        REQUIRE (f.noteBOf (0, 0) == 80);
        REQUIRE (state.sceneStep (0, Step::View::B).chance() == 10);
        REQUIRE_FALSE (f.inB (1, 0));
        state.nudgeRight();
        REQUIRE (f.noteBOf (1, 0) == 80);
    }
    SECTION ("shuffle keeps each step's A and B together") {
        f.send ("shuffle");
        for (int i = 0; i < 4; ++i)
            if (state.getStepNote (i, 0) == 61) REQUIRE (f.noteBOf (i, 0) == 80);
            else REQUIRE_FALSE (f.inB (i, 0));
    }
    SECTION ("duplicate") {
        f.send ("duplicate");
        REQUIRE (state.getLength() == 8);
        REQUIRE (f.noteBOf (5, 0) == 80);
    }
    SECTION ("cycle slots: adding copies the selected slot's B note, removing moves them down") {
        state.setSelectedSubstepIndex (1, 0);
        f.send ("addSub", obj ({ { "step", 1 } }));
        REQUIRE (f.noteBOf (1, 1) == 80);
        f.send ("removeSub", obj ({ { "step", 1 }, { "sub", 0 } }));
        REQUIRE (state.getStepNotesLength (1) == 1);
        REQUIRE (f.noteBOf (1, 0) == 80);
        REQUIRE_FALSE (f.inB (1, 1));
    }
    SECTION ("undo brings B back") {
        f.capture (true);
        f.send ("clear", obj ({ { "scope", "all" } }));
        REQUIRE (f.noteBOf (2, 0) == -1);
        f.send ("undo");
        REQUIRE (f.noteBOf (2, 0) == 62);
        REQUIRE (f.noteBOf (1, 0) == 80);
    }
}

TEST_CASE ("Sequence presets and the session keep scene B; the slider stays where it is", "[scene][sequence]") {
    SceneFixture f;
    f.state.setStepNote (0, 0, 60);
    f.noteB (0, 0, 67);
    f.capture (true);
    f.send ("setProbPercent", obj ({ { "percent", 30 } }));
    f.capture (false);
    f.slider (0.25);

    SECTION ("sequence preset") {
        auto preset = f.processor.getStateAsXml();
        f.state.clearSceneB();
        f.slider (0.9);
        f.processor.loadStateFromXml (*preset);
        REQUIRE (f.noteBOf (0, 0) == 67);
        REQUIRE (f.state.getRollPercentB() == 30);
        REQUIRE (f.state.getScenePos() > 0.89f);
    }
    SECTION ("a preset from before scenes has no scene B") {
        auto preset = f.processor.getStateAsXml();
        if (auto* internal = preset->getChildByName (InternalState::IDs::ROOT_TYPE)) {
            juce::StringArray names;
            for (int i = 0; i < internal->getNumAttributes(); ++i)
                if (internal->getAttributeName (i).startsWith ("b_")) names.add (internal->getAttributeName (i));
            for (const auto& n : names) internal->removeAttribute (n);
        }
        f.processor.loadStateFromXml (*preset);
        REQUIRE (f.state.sceneBChanges() == 0);
    }
    SECTION ("session") {
        juce::MemoryBlock saved;
        f.processor.getStateInformation (saved);
        PluginProcessor reopened;
        reopened.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
        REQUIRE (reopened.getState().sceneStep (0, Step::View::B).note (0) == 67);
        REQUIRE (reopened.getState().getScenePos() > 0.24f);
        REQUIRE (reopened.getState().getScenePos() < 0.26f);
    }
}

TEST_CASE ("MIDI learn: a controller moves the slider, another toggles capturing B", "[scene][learn]") {
    SceneFixture f;
    f.send ("learnToggle");
    f.send ("learnSelect", obj ({ { "id", "scene" } }));
    f.midi (juce::MidiMessage::controllerEvent (1, 30, 10));
    f.send ("learnSelect", obj ({ { "id", "scene-b" } }));
    f.midi (juce::MidiMessage::controllerEvent (1, 31, 127));
    auto learn = f.snapshot()["learn"];
    REQUIRE (learn["mappings"]["scene"].toString() == "CH1-CC30");
    REQUIRE (learn["mappings"]["scene-b"].toString() == "CH1-CC31");
    f.send ("learnToggle");

    f.midi (juce::MidiMessage::controllerEvent (1, 30, 127));
    REQUIRE (f.state.getScenePos() > 0.99f);
    f.midi (juce::MidiMessage::controllerEvent (1, 30, 0));
    REQUIRE (f.state.getScenePos() < 0.01f);

    REQUIRE_FALSE (f.state.isEditingSceneB());
    f.midi (juce::MidiMessage::controllerEvent (1, 31, 127));
    REQUIRE (f.state.isEditingSceneB());
    f.midi (juce::MidiMessage::controllerEvent (1, 31, 0));
    f.midi (juce::MidiMessage::controllerEvent (1, 31, 127));
    REQUIRE_FALSE (f.state.isEditingSceneB());
}
