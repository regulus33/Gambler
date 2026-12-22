/**
 * UiBridgeTests.cpp - the contract between the sequencer and the web UI.
 *
 * These drive the engine exactly the way the page does: actions in, snapshot out.
 * No editor or web view is involved.
 */

#include "helpers/test_helpers.h"
#include <bridge/UiBridge.h>
#include <catch2/catch_test_macros.hpp>
#include <set>

namespace {
    juce::var payload (std::initializer_list<std::pair<const char*, juce::var>> fields) {
        auto* object = new juce::DynamicObject();
        for (const auto& [key, value] : fields) object->setProperty (key, value);
        return juce::var (object);
    }

    struct BridgeFixture {
        GamblerTestInitialiser juceInit;
        PluginProcessor processor;
        UiBridge& bridge { processor.getUiBridge() };
        std::vector<juce::String> events;

        BridgeFixture() {
            processor.stopSequencer();
            bridge.onEvent = [this] (const juce::Identifier& event, const juce::var&) { events.push_back (event.toString()); };
        }

        void send (const juce::String& action, const juce::var& data = {}) { bridge.handleAction (action, data); }
        juce::var snapshot() const { return bridge.buildSnapshot(); }
        SequenceState& state() { return processor.getState(); }

        int shownNote (int step, int sub = 0) const { return snapshot()["steps"][step]["notes"][sub]; }

        void setScale (std::set<int> pitchClasses) {
            for (int pc = 0; pc < 12; ++pc)
                send ("setScaleNote", payload ({ { "pc", pc }, { "on", pitchClasses.count (pc) > 0 } }));
        }

        void midi (const juce::MidiMessage& message) {
            juce::AudioBuffer<float> buffer (2, 64);
            juce::MidiBuffer midiBuffer;
            midiBuffer.addEvent (message, 0);
            processor.processBlock (buffer, midiBuffer);
        }
    };
}

TEST_CASE ("Snapshot describes a fresh sequence", "[bridge]") {
    BridgeFixture f;
    const auto s = f.snapshot();

    REQUIRE (static_cast<int> (s["length"]) == ParamConstants::DEFAULT_LENGTH);
    REQUIRE (s["steps"].size() == ParamConstants::MAX_STEPS);
    REQUIRE (s["steps"][0]["notes"].size() == ParamConstants::MAX_SUBSTEPS);
    REQUIRE (static_cast<int> (s["steps"][0]["notes"][0]) == ParamConstants::DEFAULT_NOTE);
    REQUIRE (s["scale"].size() == 12);
    REQUIRE (s["ranges"].size() == 1);
    REQUIRE (static_cast<int> (s["steps"][0]["chance"]) == 100);
    REQUIRE (static_cast<int> (s["probPercent"]) == 100);
    REQUIRE (s["colours"].size() == 12);
    REQUIRE (s["colours"][0].toString().startsWith ("#"));
    REQUIRE (s["colours"][0].toString().length() == 7);
    REQUIRE (s["transport"].toString() == "stopped");
    REQUIRE_FALSE (static_cast<bool> (s["canUndo"]));
    REQUIRE_FALSE (static_cast<bool> (s["learn"]["active"]));
}

TEST_CASE ("State is pushed after an action, coalesced into one event", "[bridge]") {
    BridgeFixture f;
    f.bridge.flush();
    f.events.clear();

    f.send ("setLength", payload ({ { "length", 12 } }));
    f.send ("setLength", payload ({ { "length", 16 } }));
    f.bridge.flush();

    REQUIRE (f.events == std::vector<juce::String> { "state" });
    REQUIRE (static_cast<int> (f.snapshot()["length"]) == 16);
}

TEST_CASE ("shiftNote moves by scale degrees and stops at the range edge", "[bridge][notes]") {
    BridgeFixture f;
    f.setScale ({ 0, 3, 5, 7, 10 });  // C minor pentatonic
    f.send ("setRange", payload ({ { "index", 0 }, { "min", 48 }, { "max", 72 } }));

    f.send ("shiftNote", payload ({ { "step", 0 }, { "sub", 0 }, { "delta", 1 } }));
    REQUIRE (f.shownNote (0) == 63);  // C4 -> Eb4

    f.send ("shiftNote", payload ({ { "step", 0 }, { "sub", 0 }, { "delta", 2 } }));
    REQUIRE (f.shownNote (0) == 67);  // -> F4 -> G4

    f.send ("shiftNote", payload ({ { "step", 0 }, { "sub", 0 }, { "delta", -3 } }));
    REQUIRE (f.shownNote (0) == 60);

    f.send ("shiftNote", payload ({ { "step", 0 }, { "sub", 0 }, { "delta", 40 } }));
    REQUIRE (f.shownNote (0) == 72);  // top of the range
}

TEST_CASE ("setNote places a note at an absolute pitch, one undo per stroke", "[bridge][notes]") {
    BridgeFixture f;

    // a drawn stroke across three steps: only the first change asks for an undo point
    f.send ("setNote", payload ({ { "step", 0 }, { "sub", 0 }, { "note", 62 }, { "undo", true } }));
    f.send ("setNote", payload ({ { "step", 1 }, { "sub", 0 }, { "note", 64 }, { "undo", false } }));
    f.send ("setNote", payload ({ { "step", 2 }, { "sub", 0 }, { "note", -1 }, { "undo", false } }));
    REQUIRE (f.shownNote (0) == 62);
    REQUIRE (f.shownNote (1) == 64);
    REQUIRE (f.shownNote (2) == -1);

    f.send ("undo");
    for (int i = 0; i < 3; ++i) REQUIRE (f.shownNote (i) == ParamConstants::DEFAULT_NOTE);
    REQUIRE_FALSE (static_cast<bool> (f.snapshot()["canUndo"]));

    // a cycle note that does not exist is ignored
    f.send ("setNote", payload ({ { "step", 0 }, { "sub", 3 }, { "note", 70 }, { "undo", true } }));
    REQUIRE (f.state().getStepNote (0, 3) != 70);
    REQUIRE_FALSE (static_cast<bool> (f.snapshot()["canUndo"]));
}

TEST_CASE ("shiftNote gives a rest a note", "[bridge][notes]") {
    BridgeFixture f;
    f.send ("selectStep", payload ({ { "step", 1 }, { "audition", false } }));
    f.send ("clear", payload ({ { "scope", "step" } }));
    REQUIRE (f.shownNote (1) == -1);

    f.send ("shiftNote", payload ({ { "step", 1 }, { "sub", 0 }, { "delta", 1 } }));
    REQUIRE (f.shownNote (1) >= 0);
}

TEST_CASE ("The first range round-trips through the window parameters", "[bridge][ranges]") {
    BridgeFixture f;
    for (int lo = 0; lo <= 127; lo += 7) {
        for (int hi = lo; hi <= 127; hi += 5) {
            f.state().setNoteRange (0, lo, hi);
            REQUIRE (f.state().getNoteRange (0).min == lo);
            REQUIRE (f.state().getNoteRange (0).max == hi);
        }
    }
}

TEST_CASE ("A range can be added while the first one covers everything", "[bridge][ranges]") {
    BridgeFixture f;
    f.send ("addRange");
    const auto ranges = f.snapshot()["ranges"];
    REQUIRE (ranges.size() == 2);
    REQUIRE (static_cast<int> (ranges[0]["min"]) == 0);
    REQUIRE (static_cast<int> (ranges[0]["max"]) == 127);
    REQUIRE (static_cast<int> (ranges[1]["min"]) == 60);
    REQUIRE (static_cast<int> (ranges[1]["max"]) == 71);
}

TEST_CASE ("Several note ranges act as one combined filter", "[bridge][ranges]") {
    BridgeFixture f;
    f.send ("setRange", payload ({ { "index", 0 }, { "min", 48 }, { "max", 52 } }));
    f.send ("addRange");
    f.send ("setRange", payload ({ { "index", 1 }, { "min", 72 }, { "max", 76 } }));

    SECTION ("the snapshot lists them") {
        const auto ranges = f.snapshot()["ranges"];
        REQUIRE (ranges.size() == 2);
        REQUIRE (static_cast<int> (ranges[1]["min"]) == 72);
        REQUIRE (static_cast<int> (ranges[1]["max"]) == 76);
    }

    SECTION ("a note between ranges snaps to the nearer one") {
        f.state().setStepNote (0, 0, 60);  // 8 above the low range, 12 below the high one
        REQUIRE (f.shownNote (0) == 52);
        f.state().setStepNote (0, 0, 66);
        REQUIRE (f.shownNote (0) == 72);
    }

    SECTION ("shiftNote crosses the gap") {
        f.state().setStepNote (0, 0, 52);
        f.send ("shiftNote", payload ({ { "step", 0 }, { "sub", 0 }, { "delta", 1 } }));
        REQUIRE (f.shownNote (0) == 72);
        f.send ("shiftNote", payload ({ { "step", 0 }, { "sub", 0 }, { "delta", -1 } }));
        REQUIRE (f.shownNote (0) == 52);
    }

    SECTION ("random notes land in both ranges and nowhere else") {
        std::set<int> seen;
        for (int i = 0; i < 400; ++i) seen.insert (f.state().generateRandomNoteUnquantized());
        for (int note : seen)
            REQUIRE (((note >= 48 && note <= 52) || (note >= 72 && note <= 76)));
        REQUIRE (*seen.begin() <= 52);
        REQUIRE (*seen.rbegin() >= 72);
    }

    SECTION ("there can be at most three, and never fewer than one") {
        f.send ("addRange");
        f.send ("addRange");
        REQUIRE (f.snapshot()["ranges"].size() == ParamConstants::MAX_NOTE_RANGES);

        f.send ("removeRange", payload ({ { "index", 0 } }));
        REQUIRE (f.snapshot()["ranges"].size() == 2);
        REQUIRE (static_cast<int> (f.snapshot()["ranges"][0]["min"]) == 72);  // later ranges move down

        f.send ("removeRange", payload ({ { "index", 0 } }));
        f.send ("removeRange", payload ({ { "index", 0 } }));
        REQUIRE (f.snapshot()["ranges"].size() == 1);
    }
}

TEST_CASE ("Cycle notes can be added and removed", "[bridge][cycle]") {
    BridgeFixture f;
    f.state().setStepNote (0, 0, 62);
    f.send ("addSub", payload ({ { "step", 0 } }));
    f.send ("addSub", payload ({ { "step", 0 } }));

    auto step = f.snapshot()["steps"][0];
    REQUIRE (static_cast<int> (step["count"]) == 3);
    REQUIRE (static_cast<int> (step["sel"]) == 2);
    REQUIRE (static_cast<int> (step["notes"][2]) == 62);  // new notes start as a copy

    f.state().setStepNote (0, 1, 65);
    f.send ("removeSub", payload ({ { "step", 0 }, { "sub", 0 } }));
    step = f.snapshot()["steps"][0];
    REQUIRE (static_cast<int> (step["count"]) == 2);
    REQUIRE (static_cast<int> (step["notes"][0]) == 65);

    f.send ("removeSub", payload ({ { "step", 0 }, { "sub", 0 } }));
    f.send ("removeSub", payload ({ { "step", 0 }, { "sub", 0 } }));
    REQUIRE (static_cast<int> (f.snapshot()["steps"][0]["count"]) == 1);
}

TEST_CASE ("Destructive actions can be undone", "[bridge][undo]") {
    BridgeFixture f;
    for (int i = 0; i < 8; ++i) f.state().setStepNote (i, 0, 60 + i);

    SECTION ("clear all") {
        f.send ("clear", payload ({ { "scope", "all" } }));
        REQUIRE (f.shownNote (3) == -1);
        REQUIRE (static_cast<bool> (f.snapshot()["canUndo"]));
        f.send ("undo");
        for (int i = 0; i < 8; ++i) REQUIRE (f.shownNote (i) == 60 + i);
        REQUIRE_FALSE (static_cast<bool> (f.snapshot()["canUndo"]));
    }

    SECTION ("clear page empties the eight visible steps only") {
        f.send ("setLength", payload ({ { "length", 16 } }));
        f.state().setStepNote (8, 0, 70);
        f.send ("setPage", payload ({ { "page", 1 } }));
        f.send ("clear", payload ({ { "scope", "page" } }));
        REQUIRE (f.shownNote (8) == -1);
        REQUIRE (f.shownNote (3) == 63);
        f.send ("undo");
        REQUIRE (f.shownNote (8) == 70);
    }

    SECTION ("duplicate doubles the length and undo restores it") {
        f.send ("duplicate");
        REQUIRE (static_cast<int> (f.snapshot()["length"]) == 16);
        REQUIRE (f.shownNote (11) == 63);
        f.send ("undo");
        REQUIRE (static_cast<int> (f.snapshot()["length"]) == 8);
    }

    SECTION ("nudge rotates and undo puts it back") {
        f.send ("nudge", payload ({ { "dir", 1 } }));
        REQUIRE (f.shownNote (0) == 67);
        REQUIRE (f.shownNote (1) == 60);
        f.send ("undo");
        REQUIRE (f.shownNote (0) == 60);
    }

    SECTION ("randomize and shuffle keep the same number of steps") {
        f.send ("randomize", payload ({ { "scope", "all" } }));
        f.send ("shuffle");
        REQUIRE (static_cast<int> (f.snapshot()["length"]) == 8);
        f.send ("undo");
        f.send ("undo");
        for (int i = 0; i < 8; ++i) REQUIRE (f.shownNote (i) == 60 + i);
    }
}

TEST_CASE ("Transport and settings actions reach the engine", "[bridge]") {
    BridgeFixture f;

    f.send ("playPause");
    REQUIRE (f.snapshot()["transport"].toString() == "playing");
    f.send ("playPause");
    REQUIRE (f.snapshot()["transport"].toString() == "paused");
    f.send ("stop");
    REQUIRE (f.snapshot()["transport"].toString() == "stopped");

    f.send ("setParam", payload ({ { "id", "bpm" }, { "value", 97 } }));
    f.send ("setParam", payload ({ { "id", "subdivision" }, { "value", 1 } }));
    f.send ("setParam", payload ({ { "id", "latch" }, { "value", true } }));
    f.send ("setParam", payload ({ { "id", "followStep" }, { "value", true } }));
    const auto s = f.snapshot();
    REQUIRE (static_cast<int> (s["bpm"]) == 97);
    REQUIRE (static_cast<int> (s["subdivision"]) == 1);
    REQUIRE (static_cast<bool> (s["latch"]));
    REQUIRE (static_cast<bool> (s["followStep"]));
    REQUIRE (static_cast<bool> (s["restartOnPlay"])); // on by default
    f.send ("setParam", payload ({ { "id", "restartOnPlay" }, { "value", false } }));
    REQUIRE_FALSE (static_cast<bool> (f.snapshot()["restartOnPlay"]));

    f.send ("roll", payload ({ { "on", true } }));
    REQUIRE (static_cast<bool> (f.snapshot()["roll"]));
    f.send ("roll", payload ({ { "on", false } }));
    REQUIRE_FALSE (static_cast<bool> (f.snapshot()["roll"]));

    f.send ("setColour", payload ({ { "pc", 4 }, { "colour", "#123abc" } }));
    REQUIRE (f.snapshot()["colours"][4].toString() == "#123abc");
}

TEST_CASE ("Per-step chance and Roll odds are set from the UI", "[bridge][chance]") {
    BridgeFixture f;
    f.send ("setChance", payload ({ { "step", 3 }, { "chance", 40 }, { "undo", true } }));
    REQUIRE (static_cast<int> (f.snapshot()["steps"][3]["chance"]) == 40);
    REQUIRE (static_cast<int> (f.snapshot()["steps"][2]["chance"]) == 100);

    // values are clamped; a bad step is ignored
    f.send ("setChance", payload ({ { "step", 3 }, { "chance", 250 } }));
    REQUIRE (static_cast<int> (f.snapshot()["steps"][3]["chance"]) == 100);
    f.send ("setChance", payload ({ { "step", 3 }, { "chance", -5 } }));
    REQUIRE (static_cast<int> (f.snapshot()["steps"][3]["chance"]) == 0);
    f.send ("setChance", payload ({ { "step", 99 }, { "chance", 10 } }));

    // one undo point per drag: undo goes back to before the drag started
    f.send ("undo");
    REQUIRE (static_cast<int> (f.snapshot()["steps"][3]["chance"]) == 100);

    f.send ("setProbPercent", payload ({ { "percent", 30 } }));
    REQUIRE (static_cast<int> (f.snapshot()["probPercent"]) == 30);
    f.send ("setProbPercent", payload ({ { "percent", 130 } }));
    REQUIRE (static_cast<int> (f.snapshot()["probPercent"]) == 100);
}

TEST_CASE ("A step's chance is rolled every time it comes round", "[bridge][chance]") {
    BridgeFixture f;
    auto& state = f.state();
    state.sequence().seedRandom (1234);
    state.setLength (1);
    state.setStepNote (0, 0, 60);
    auto plays = [&] (int passes) {
        int played = 0;
        for (int i = 0; i < passes; ++i)
            if (state.tick() >= 0) ++played;
        return played;
    };

    SECTION ("100% always plays, 0% never does") {
        REQUIRE (plays (200) == 200);
        state.setStepChance (0, 0);
        REQUIRE (plays (200) == 0);
        REQUIRE (state.getLastPlayedNote() == -1);
    }
    SECTION ("50% plays about half the time, and a miss leaves the note in place") {
        state.setStepChance (0, 50);
        const int played = plays (1000);
        REQUIRE (played > 400);
        REQUIRE (played < 600);
        REQUIRE (state.getStepNote (0, 0) == 60);
    }
    SECTION ("chance applies with Roll held too") {
        state.setIsRandom (true);
        state.setStepChance (0, 0);
        REQUIRE (plays (100) == 0);
    }
}

TEST_CASE ("Roll odds decide how many rolled steps get a note", "[bridge][chance]") {
    BridgeFixture f;
    auto& state = f.state();
    state.sequence().seedRandom (99);
    state.setLength (1);
    state.setIsRandom (true);
    auto notes = [&] (int passes) {
        int got = 0;
        for (int i = 0; i < passes; ++i) {
            if (state.tick() >= 0) ++got;
            state.applyPendingNoteWrites();
        }
        return got;
    };

    state.setRollPercent (100);
    REQUIRE (notes (100) == 100);
    state.setRollPercent (0);
    REQUIRE (notes (100) == 0);
    REQUIRE (state.getStepNote (0, 0) == -1); // Roll wrote a rest
    state.setRollPercent (50);
    const int got = notes (1000);
    REQUIRE (got > 400);
    REQUIRE (got < 600);
}

TEST_CASE ("Chance moves with its step and is reset by clearing", "[bridge][chance]") {
    BridgeFixture f;
    auto& state = f.state();
    state.setLength (4);
    for (int i = 0; i < 4; ++i) {
        state.setStepNote (i, 0, 60 + i);
        state.setStepChance (i, 10 + i);   // step i: note 60+i, chance 10+i
    }

    SECTION ("nudge") {
        f.send ("nudge", payload ({ { "dir", 1 } }));
        REQUIRE (state.getStepChance (0) == 13);
        REQUIRE (state.getStepChance (1) == 10);
        f.send ("nudge", payload ({ { "dir", -1 } }));
        f.send ("nudge", payload ({ { "dir", -1 } }));
        REQUIRE (state.getStepChance (0) == 11);
        REQUIRE (state.getStepChance (3) == 10);
    }
    SECTION ("duplicate") {
        f.send ("duplicate");
        REQUIRE (state.getLength() == 8);
        for (int i = 0; i < 4; ++i) REQUIRE (state.getStepChance (i + 4) == 10 + i);
    }
    SECTION ("shuffle keeps each step's chance with its notes") {
        f.send ("shuffle");
        for (int i = 0; i < 4; ++i)
            REQUIRE (state.getStepChance (i) == 10 + (state.getStepNote (i, 0) - 60));
    }
    SECTION ("clear page and clear all reset chance; clearing one note keeps it") {
        f.send ("clear", payload ({ { "scope", "step" } }));
        REQUIRE (state.getStepChance (0) == 10);
        f.send ("clear", payload ({ { "scope", "page" } }));
        REQUIRE (state.getStepChance (2) == 100);
        state.setStepChance (1, 5);
        f.send ("clear", payload ({ { "scope", "all" } }));
        REQUIRE (state.getStepChance (1) == 100);
    }
    SECTION ("undo restores chance") {
        f.send ("shuffle");
        f.send ("undo");
        for (int i = 0; i < 4; ++i) REQUIRE (state.getStepChance (i) == 10 + i);
    }
}

TEST_CASE ("MIDI learn maps a controller to a flat action button", "[bridge][learn]") {
    BridgeFixture f;
    f.send ("learnToggle");
    f.send ("learnSelect", payload ({ { "id", "duplicate" } }));
    REQUIRE (f.snapshot()["learn"]["selected"].toString() == "duplicate");

    f.midi (juce::MidiMessage::controllerEvent (1, 21, 127));
    auto learn = f.snapshot()["learn"];
    REQUIRE (learn["selected"].isVoid());
    REQUIRE (learn["mappings"]["duplicate"].toString() == "CH1-CC21");

    f.send ("learnToggle");
    REQUIRE (static_cast<int> (f.snapshot()["length"]) == 8);
    f.midi (juce::MidiMessage::controllerEvent (1, 21, 127));
    REQUIRE (static_cast<int> (f.snapshot()["length"]) == 16);

    f.send ("learnClear", payload ({ { "id", "duplicate" } }));
    REQUIRE (f.snapshot()["learn"]["mappings"]["duplicate"].isVoid());
}

TEST_CASE ("Held MIDI notes define the scale when latch is off", "[bridge][midi-scale]") {
    BridgeFixture f;
    f.send ("setParam", payload ({ { "id", "latch" }, { "value", false } }));
    f.setScale ({});

    f.midi (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100));  // C3
    f.midi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));  // C4
    f.midi (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100));  // E4
    REQUIRE (static_cast<bool> (f.snapshot()["scale"][0]));
    REQUIRE (static_cast<bool> (f.snapshot()["scale"][4]));

    SECTION ("a key stays on until every note of that pitch class is released") {
        f.midi (juce::MidiMessage::noteOff (1, 48));
        REQUIRE (static_cast<bool> (f.snapshot()["scale"][0]));
        f.midi (juce::MidiMessage::noteOff (1, 60));
        REQUIRE (static_cast<bool> (f.snapshot()["scale"][0]));  // releases wait briefly for a next chord
        juce::AudioBuffer<float> buffer (2, 512);
        for (int i = 0; i < 20; ++i) { juce::MidiBuffer none; f.processor.processBlock (buffer, none); }
        REQUIRE_FALSE (static_cast<bool> (f.snapshot()["scale"][0]));
        REQUIRE (static_cast<bool> (f.snapshot()["scale"][4]));
    }

    SECTION ("a note mapped to a control no longer plays the scale") {
        f.midi (juce::MidiMessage::noteOff (1, 48));
        f.midi (juce::MidiMessage::noteOff (1, 60));
        f.midi (juce::MidiMessage::noteOff (1, 64));

        f.send ("learnToggle");
        f.send ("learnSelect", payload ({ { "id", "roll" } }));
        f.midi (juce::MidiMessage::noteOn (1, 62, (juce::uint8) 100));  // D4 becomes Roll
        f.send ("learnToggle");
        f.midi (juce::MidiMessage::noteOff (1, 62));

        f.midi (juce::MidiMessage::noteOn (1, 62, (juce::uint8) 100));
        REQUIRE (static_cast<bool> (f.snapshot()["roll"]));
        REQUIRE_FALSE (static_cast<bool> (f.snapshot()["scale"][2]));
        f.midi (juce::MidiMessage::noteOn (1, 74, (juce::uint8) 100));  // D5 is not mapped
        REQUIRE (static_cast<bool> (f.snapshot()["scale"][2]));
    }
}

TEST_CASE ("A tick is reported to the UI", "[bridge]") {
    BridgeFixture f;
    f.send ("setParam", payload ({ { "id", "clockMode" }, { "value", 0 } }));
    f.send ("playPause");
    f.bridge.flush();
    f.events.clear();

    juce::AudioBuffer<float> buffer (2, 512);
    f.processor.prepareToPlay (44100.0, 512);
    for (int i = 0; i < 40; ++i) {
        juce::MidiBuffer midiBuffer;
        f.processor.processBlock (buffer, midiBuffer);
    }
    f.bridge.flush();

    REQUIRE (std::count (f.events.begin(), f.events.end(), juce::String ("tick")) == 1);
    REQUIRE (static_cast<int> (f.snapshot()["currentStep"]) >= 0);
}

TEST_CASE ("Playing sends ticks, not the whole state every step", "[bridge]") {
    BridgeFixture f;
    f.send ("setParam", payload ({ { "id", "clockMode" }, { "value", 0 } }));
    f.send ("playPause");
    f.processor.prepareToPlay (48000.0, 6000); // 120 bpm: a block is one 1/16
    juce::AudioBuffer<float> buffer (2, 6000);
    const auto step = [&] {
        juce::MidiBuffer midiBuffer;
        f.processor.processBlock (buffer, midiBuffer);
        f.bridge.flush();
    };
    const auto states = [&] { return std::count (f.events.begin(), f.events.end(), juce::String ("state")); };
    const auto ticks = [&] { return std::count (f.events.begin(), f.events.end(), juce::String ("tick")); };
    for (int i = 0; i < 3; ++i) step();
    f.events.clear();

    for (int i = 0; i < 8; ++i) step();
    REQUIRE (ticks() == 8);
    REQUIRE (states() == 0);

    SECTION ("an edit still sends it") {
        f.state().setStepNote (3, 0, 72);
        f.bridge.flush();
        REQUIRE (states() == 1);
    }
    SECTION ("so do steps the UI missed") {
        juce::MidiBuffer midiBuffer;
        f.processor.processBlock (buffer, midiBuffer);
        f.processor.processBlock (buffer, midiBuffer);
        f.bridge.flush();
        REQUIRE (states() == 1);
    }
    SECTION ("and the transport changing on its own") {
        f.processor.stopSequencer();
        f.bridge.flush();
        REQUIRE (states() == 1);
        REQUIRE (f.snapshot()["transport"].toString() == "stopped");
    }
}

// ============================================================================
// Range follows the chord held on MIDI input
// ============================================================================

namespace {
    void holdChord (BridgeFixture& f, std::initializer_list<int> notes) {
        for (int n : notes) f.midi (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100));
    }
    void releaseChord (BridgeFixture& f, std::initializer_list<int> notes) {
        for (int n : notes) f.midi (juce::MidiMessage::noteOff (1, n));
    }
    std::vector<int> ints (const juce::var& array) {
        std::vector<int> out;
        for (int i = 0; i < array.size(); ++i) out.push_back (static_cast<int> (array[i]));
        return out;
    }
    void setFollow (BridgeFixture& f, int mode) {
        f.send ("setParam", payload ({ { "id", "rangeFollow" }, { "value", mode } }));
    }
    void setLatch (BridgeFixture& f, bool on) {
        f.send ("setParam", payload ({ { "id", "latch" }, { "value", on } }));
    }
    // Let audio blocks pass with no MIDI, long enough for releases to take effect.
    void waitPastGrace (BridgeFixture& f) {
        juce::AudioBuffer<float> buffer (2, 512);
        for (int i = 0; i < 20; ++i) {  // ~230 ms at 44.1 kHz
            juce::MidiBuffer none;
            f.processor.processBlock (buffer, none);
        }
    }
    std::set<int> scaleKeys (BridgeFixture& f) {
        std::set<int> on;
        for (int pc = 0; pc < 12; ++pc) if (static_cast<bool> (f.snapshot()["scale"][pc])) on.insert (pc);
        return on;
    }
}

TEST_CASE ("Range follow Off ignores the chord", "[bridge][follow]") {
    BridgeFixture f;
    setLatch (f, false);
    f.setScale ({});
    holdChord (f, { 36, 52, 79 });  // C2 E3 G5

    REQUIRE (static_cast<int> (f.snapshot()["rangeFollow"]) == 0);
    REQUIRE (f.snapshot()["chord"].size() == 0);
    f.state().setStepNote (0, 0, 100);
    REQUIRE (f.shownNote (0) == 100);  // full manual range, C/E/G scale: 100 is E7
}

TEST_CASE ("Range follow Span: lowest to highest held note, scale still applies", "[bridge][follow]") {
    BridgeFixture f;
    setLatch (f, false);
    f.setScale ({});
    setFollow (f, 1);
    holdChord (f, { 36, 52, 79 });

    REQUIRE (ints (f.snapshot()["chord"]) == std::vector<int> { 36, 52, 79 });

    // The manual range (0-127) is stretched over the chord's span, so the melody keeps its shape.
    f.state().setStepNote (0, 0, 0);
    f.state().setStepNote (1, 0, 127);
    REQUIRE (f.shownNote (0) == 36);
    REQUIRE (f.shownNote (1) == 79);

    int previous = 36;
    for (int stored = 0; stored <= 127; stored += 9) {
        f.state().setStepNote (2, 0, stored);
        const int shown = f.shownNote (2);
        REQUIRE (shown >= previous);  // never runs backwards
        REQUIRE ((shown % 12 == 0 || shown % 12 == 4 || shown % 12 == 7));
        previous = shown;
    }

    const auto allowed = ints (f.snapshot()["allowed"]);
    REQUIRE (allowed.front() == 36);
    REQUIRE (allowed.back() == 79);
    REQUIRE (allowed.size() == 12);  // every C, E and G from C2 to G5: four octaves of three
}

TEST_CASE ("Range follow Exact: only the held notes", "[bridge][follow]") {
    BridgeFixture f;
    setLatch (f, false);
    setFollow (f, 2);
    holdChord (f, { 36, 52, 79 });

    REQUIRE (ints (f.snapshot()["allowed"]) == std::vector<int> { 36, 52, 79 });

    // Low, middle and high stored notes spread over the whole chord instead of piling onto one note.
    f.state().setStepNote (0, 0, 10);
    f.state().setStepNote (1, 0, 60);
    f.state().setStepNote (2, 0, 120);
    REQUIRE (f.shownNote (0) == 36);
    REQUIRE (f.shownNote (1) == 52);
    REQUIRE (f.shownNote (2) == 79);

    std::set<int> rolled;
    for (int i = 0; i < 300; ++i)
        rolled.insert (f.state().quantizeNoteToGlobalScale (f.state().generateRandomNoteUnquantized()));
    REQUIRE (rolled == std::set<int> { 36, 52, 79 });

    // Edits made while the chord is held land where they were put.
    f.send ("shiftNote", payload ({ { "step", 1 }, { "sub", 0 }, { "delta", 1 } }));
    REQUIRE (f.shownNote (1) == 79);
    f.send ("setNote", payload ({ { "step", 1 }, { "sub", 0 }, { "note", 36 }, { "undo", true } }));
    REQUIRE (f.shownNote (1) == 36);
}

TEST_CASE ("Range follow with Latch off: releasing the chord gives the manual range and scale back", "[bridge][follow]") {
    BridgeFixture f;
    setLatch (f, false);
    setFollow (f, 2);
    f.setScale ({ 0, 2, 4, 5, 7, 9, 11 });
    holdChord (f, { 36, 52, 79 });
    releaseChord (f, { 36 });
    REQUIRE (ints (f.snapshot()["chord"]) == std::vector<int> { 36, 52, 79 });  // a release waits briefly
    waitPastGrace (f);
    REQUIRE (ints (f.snapshot()["chord"]) == std::vector<int> { 52, 79 });  // then follows the keys still down

    releaseChord (f, { 52, 79 });
    waitPastGrace (f);
    REQUIRE (f.snapshot()["chord"].size() == 0);
    REQUIRE (scaleKeys (f) == std::set<int> { 0, 2, 4, 5, 7, 9, 11 });
}

TEST_CASE ("Range follow with Latch on: the last chord stays until a new one starts", "[bridge][follow]") {
    BridgeFixture f;
    setLatch (f, true);
    setFollow (f, 2);

    holdChord (f, { 36, 52, 79 });
    releaseChord (f, { 36, 52, 79 });
    REQUIRE (ints (f.snapshot()["chord"]) == std::vector<int> { 36, 52, 79 });

    waitPastGrace (f);
    REQUIRE (ints (f.snapshot()["chord"]) == std::vector<int> { 36, 52, 79 });  // kept with every key up

    holdChord (f, { 41, 45 });  // a new chord replaces it
    REQUIRE (ints (f.snapshot()["chord"]) == std::vector<int> { 41, 45 });
    REQUIRE (scaleKeys (f) == std::set<int> { 5, 9 });  // the keys show the chord, not toggles
}

TEST_CASE ("Range follow leaves out notes mapped to controls", "[bridge][follow]") {
    BridgeFixture f;
    setLatch (f, false);
    f.send ("learnToggle");
    f.send ("learnSelect", payload ({ { "id", "roll" } }));
    f.midi (juce::MidiMessage::noteOn (1, 62, (juce::uint8) 100));
    f.send ("learnToggle");
    f.midi (juce::MidiMessage::noteOff (1, 62));

    setFollow (f, 2);
    holdChord (f, { 48, 62, 67 });
    REQUIRE (ints (f.snapshot()["chord"]) == std::vector<int> { 48, 67 });
}

TEST_CASE ("Stuck notes are cleared by All Notes Off and by Stop", "[bridge][follow]") {
    BridgeFixture f;
    setLatch (f, false);
    setFollow (f, 1);
    f.setScale ({});

    holdChord (f, { 48, 64 });
    REQUIRE (f.snapshot()["chord"].size() == 2);
    REQUIRE (static_cast<bool> (f.snapshot()["scale"][0]));

    SECTION ("All Notes Off (CC 123)") {
        f.midi (juce::MidiMessage::allNotesOff (1));
    }
    SECTION ("Stop") {
        f.send ("stop");
    }

    REQUIRE (f.snapshot()["chord"].size() == 0);
    REQUIRE_FALSE (static_cast<bool> (f.snapshot()["scale"][0]));  // the scale keys let go too
    REQUIRE_FALSE (static_cast<bool> (f.snapshot()["scale"][4]));

    // and nothing is left counted: a fresh press and release works normally
    holdChord (f, { 60 });
    releaseChord (f, { 60 });
    waitPastGrace (f);
    REQUIRE_FALSE (static_cast<bool> (f.snapshot()["scale"][0]));
}

TEST_CASE ("Bake is ignored while the range follows a chord", "[bridge][follow]") {
    BridgeFixture f;
    setLatch (f, false);
    f.state().setStepNote (0, 0, 60);
    f.send ("setParam", payload ({ { "id", "bake" }, { "value", true } }));
    setFollow (f, 1);

    holdChord (f, { 36, 48 });
    REQUIRE (f.shownNote (0) >= 36);              // sounds inside the chord
    REQUIRE (f.shownNote (0) <= 48);
    REQUIRE (f.state().getStepNote (0, 0) == 60);  // but the stored note is untouched

    f.send ("setRange", payload ({ { "index", 0 }, { "min", 40 }, { "max", 50 } }));
    REQUIRE (f.state().getStepNote (0, 0) == 60);
}

// A chord app changing chord sends the old chord's note-offs, then the new chord's note-ons,
// often in separate audio blocks. Steps that fall in that gap must not go silent.
TEST_CASE ("The gap between two chords does not empty the chord or the scale", "[bridge][follow]") {
    for (int mode : { 0, 1, 2 }) {
        for (bool latch : { false, true }) {
            DYNAMIC_SECTION ("follow " << mode << ", latch " << latch) {
                BridgeFixture f;
                f.setScale ({});
                setLatch (f, latch);
                setFollow (f, mode);
                f.state().setStepNote (0, 0, 60);
                for (int s = 1; s < 8; ++s) f.state().setStepNote (s, 0, 30 + s * 10);

                holdChord (f, { 48, 52, 55 });   // C E G
                releaseChord (f, { 48, 52, 55 });
                for (int s = 0; s < 8; ++s) REQUIRE (f.shownNote (s) >= 0);  // still playing in the gap

                holdChord (f, { 48, 53, 57 });   // C F A, a few blocks later
                if (mode != 0 || ! latch)  // (Latch on with follow off keeps toggling keys, tested below)
                    REQUIRE (scaleKeys (f) == std::set<int> { 0, 5, 9 });  // exactly the new chord: nothing leaks
                if (mode != 0) REQUIRE (ints (f.snapshot()["chord"]) == std::vector<int> { 48, 53, 57 });
            }
        }
    }
}

TEST_CASE ("Overlapping chords settle on the newest one", "[bridge][follow]") {
    for (bool latch : { false, true }) {
        DYNAMIC_SECTION ("latch " << latch) {
            BridgeFixture f;
            setLatch (f, latch);
            setFollow (f, 2);
            holdChord (f, { 48, 52, 55 });
            holdChord (f, { 50, 53, 57 });   // the next chord arrives before the last is released
            releaseChord (f, { 48, 52, 55 });
            waitPastGrace (f);
            REQUIRE (ints (f.snapshot()["chord"]) == std::vector<int> { 50, 53, 57 });
            REQUIRE (scaleKeys (f) == std::set<int> { 2, 5, 9 });
        }
    }
}

TEST_CASE ("With Latch on and range follow off, MIDI notes still toggle scale keys", "[bridge][follow]") {
    BridgeFixture f;
    f.setScale ({});
    setLatch (f, true);
    holdChord (f, { 60, 64 });
    releaseChord (f, { 60, 64 });
    holdChord (f, { 60, 67 });
    releaseChord (f, { 60, 67 });
    waitPastGrace (f);
    REQUIRE (scaleKeys (f) == std::set<int> { 4, 7 });  // C toggled on, then off again
}

TEST_CASE ("Turning Latch off lets go of a latched chord and brings back the scale it replaced", "[bridge][follow][latch]") {
    for (int mode : { 1, 2 }) {
        DYNAMIC_SECTION ("follow " << mode) {
            BridgeFixture f;
            f.setScale ({ 0, 2, 4, 5, 7, 9, 11 });  // C major
            setLatch (f, true);
            setFollow (f, mode);
            holdChord (f, { 62, 65, 69 });  // D minor, latched
            releaseChord (f, { 62, 65, 69 });
            waitPastGrace (f);
            REQUIRE (scaleKeys (f) == std::set<int> { 2, 5, 9 });

            SECTION ("no keys down") {
                setLatch (f, false);
                REQUIRE (f.snapshot()["chord"].size() == 0);
                REQUIRE (scaleKeys (f) == std::set<int> { 0, 2, 4, 5, 7, 9, 11 });
            }
            SECTION ("a key still down stays on until it is let go") {
                holdChord (f, { 53 });
                setLatch (f, false);
                REQUIRE (scaleKeys (f) == std::set<int> { 5 });
                releaseChord (f, { 53 });
                waitPastGrace (f);
                REQUIRE (scaleKeys (f) == std::set<int> { 0, 2, 4, 5, 7, 9, 11 });
            }
        }
    }
}

TEST_CASE ("Turning Latch off keeps scale keys toggled from MIDI while it was on", "[bridge][latch]") {
    BridgeFixture f;
    f.setScale ({});
    setLatch (f, true);  // Range Follows Chord off: MIDI keys toggle scale notes
    holdChord (f, { 60, 64, 67 });
    releaseChord (f, { 60, 64, 67 });
    f.send ("setScaleNote", payload ({ { "pc", 2 }, { "on", true } }));
    waitPastGrace (f);
    REQUIRE (scaleKeys (f) == std::set<int> { 0, 2, 4, 7 });

    setLatch (f, false);
    waitPastGrace (f);
    REQUIRE (scaleKeys (f) == std::set<int> { 0, 2, 4, 7 });
}

// ============================================================================
// Bake and chords (feature survey, Nov 2026)
//
// Gambler has two modes. Bake on: notes are committed to the manual scale and
// ranges when they are written, and later scale or range changes leave them
// alone (a base sequence you "record", e.g. by sweeping the range while
// rolling). Bake off: notes are stored raw and quantized as they play, for
// live arp-style changes. A chord held on MIDI input is a live layer on top:
// it never changes what is stored, so Bake does nothing while Range Follows
// Chord is on.
// ============================================================================

namespace {
    void setBake (BridgeFixture& f, bool on) {
        f.send ("setParam", payload ({ { "id", "bake" }, { "value", on } }));
    }

    // Play one pass of the sequence with Roll on, then one with Roll off, and return
    // the notes each pass played.
    std::pair<std::vector<int>, std::vector<int>> rollThenReplay (BridgeFixture& f) {
        auto& state = f.state();
        const int length = state.getLength();
        std::vector<int> rolled, replayed;

        state.reset();
        state.setIsRandom (true);
        for (int i = 0; i < length; ++i) rolled.push_back (state.tick());
        state.applyPendingNoteWrites();

        state.setIsRandom (false);
        state.reset();
        for (int i = 0; i < length; ++i) replayed.push_back (state.tick());
        return { rolled, replayed };
    }
}

TEST_CASE ("Letting go of a chord with Latch off brings the scale back", "[bridge][follow][latch]") {
    for (int mode : { 0, 1 }) {
        DYNAMIC_SECTION ("follow " << mode) {
            BridgeFixture f;
            setLatch (f, false);
            setFollow (f, mode);
            f.setScale ({ 0, 2, 4, 5, 7, 9, 11 });  // C major

            holdChord (f, { 62, 65, 69 });  // D minor
            REQUIRE (scaleKeys (f) == std::set<int> { 2, 5, 9 });

            holdChord (f, { 64 });  // a chord change while held keeps the original scale to go back to
            releaseChord (f, { 62, 64, 65, 69 });
            waitPastGrace (f);
            REQUIRE (scaleKeys (f) == std::set<int> { 0, 2, 4, 5, 7, 9, 11 });
        }
    }
}

TEST_CASE ("Turning Latch off with nothing latched leaves the scale alone", "[bridge][latch]") {
    BridgeFixture f;
    f.setScale ({ 0, 4, 7 });
    setLatch (f, true);
    setLatch (f, false);
    REQUIRE (scaleKeys (f) == std::set<int> { 0, 4, 7 });
}

TEST_CASE ("Rolled notes play the same on the first pass as on every later pass", "[bridge][roll][bake][follow]") {
    for (bool bake : { false, true }) {
        for (int mode : { 0, 1, 2 }) {
            DYNAMIC_SECTION ("bake " << bake << ", follow " << mode) {
                BridgeFixture f;
                setLatch (f, true);
                f.setScale ({ 0, 4, 7 });
                f.send ("setRange", payload ({ { "index", 0 }, { "min", 48 }, { "max", 72 } }));
                setBake (f, bake);
                setFollow (f, mode);
                if (mode != 0) {
                    holdChord (f, { 50, 57, 65 });
                    releaseChord (f, { 50, 57, 65 });  // latched
                    waitPastGrace (f);
                }

                for (int attempt = 0; attempt < 10; ++attempt) {
                    const auto [rolled, replayed] = rollThenReplay (f);
                    REQUIRE (rolled == replayed);
                }
            }
        }
    }
}

TEST_CASE ("Bake commits notes when it is turned on, and the commit can be undone", "[bridge][bake][undo]") {
    BridgeFixture f;
    f.setScale ({ 0, 4, 7 });
    f.state().setStepNote (0, 0, 61);
    f.state().setStepNote (1, 0, 66);

    setBake (f, true);
    REQUIRE (f.state().getStepNote (0, 0) == 60);
    REQUIRE (f.state().getStepNote (1, 0) == 67);
    REQUIRE (static_cast<bool> (f.snapshot()["bake"]));

    f.send ("undo");
    REQUIRE (f.state().getStepNote (0, 0) == 61);
    REQUIRE (f.state().getStepNote (1, 0) == 66);
}

TEST_CASE ("With Bake on, changing the scale or range leaves stored notes where they are", "[bridge][bake]") {
    BridgeFixture f;
    f.setScale ({ 0, 4, 7 });
    f.state().setStepNote (0, 0, 64);
    setBake (f, true);

    f.setScale ({ 2, 5 });
    f.send ("setRange", payload ({ { "index", 0 }, { "min", 70 }, { "max", 80 } }));
    f.send ("addRange");
    REQUIRE (f.state().getStepNote (0, 0) == 64);
    REQUIRE (f.shownNote (0) == 64);  // and it still plays as baked

    // New notes are committed to the new scale and range
    f.send ("setNote", payload ({ { "step", 1 }, { "sub", 0 }, { "note", 60 }, { "undo", true } }));
    const int written = f.state().getStepNote (1, 0);
    REQUIRE (written >= 70);
    REQUIRE ((written % 12 == 2 || written % 12 == 5));
}

TEST_CASE ("Turning Range Follows Chord off with Bake on commits the notes rolled while following", "[bridge][bake][follow]") {
    BridgeFixture f;
    setLatch (f, true);
    f.setScale ({ 0, 4, 7 });
    f.send ("setRange", payload ({ { "index", 0 }, { "min", 48 }, { "max", 72 } }));
    setBake (f, true);
    setFollow (f, 1);
    holdChord (f, { 50, 65 });

    // While following, Bake does nothing: rolled notes are stored raw
    rollThenReplay (f);

    setFollow (f, 0);
    const auto scale = scaleKeys (f);  // the latched chord still sets the scale: D and F
    REQUIRE (scale == std::set<int> { 2, 5 });
    for (int i = 0; i < f.state().getLength(); ++i) {
        const int note = f.state().getStepNote (i, 0);
        if (note < 0) continue;
        INFO ("step " << i << " note " << note);
        REQUIRE (note >= 48);
        REQUIRE (note <= 72);
        REQUIRE (scale.count (note % 12) == 1);
    }
}

TEST_CASE ("Old state with Bake range on loads with Bake on", "[bridge][bake][state]") {
    BridgeFixture f;
    auto xml = f.processor.getStateAsXml();
    auto* params = xml->getChildByName (f.processor.getAPVTS().state.getType());
    REQUIRE (params != nullptr);
    auto* legacy = params->createNewChildElement ("PARAM");
    legacy->setAttribute ("id", Params::Keys::ID::LEGACY_PREF_BAKE_RANGE);
    legacy->setAttribute ("value", 1.0);

    REQUIRE_FALSE (f.state().getBake());
    f.processor.loadStateFromXml (*xml);
    REQUIRE (f.state().getBake());
}

// Reopening an AUv3 (or loading a session or preset) restores state into the processor.
TEST_CASE ("Chance and Roll odds come back after a state save and load", "[bridge][chance][state]") {
    BridgeFixture f;
    f.send ("setChance", payload ({ { "step", 5 }, { "chance", 35 } }));
    f.send ("setProbPercent", payload ({ { "percent", 60 } }));

    juce::MemoryBlock saved;
    f.processor.getStateInformation (saved);

    BridgeFixture reopened;
    reopened.processor.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    const auto after = reopened.snapshot();
    REQUIRE (static_cast<int> (after["steps"][5]["chance"]) == 35);
    REQUIRE (static_cast<int> (after["steps"][4]["chance"]) == 100);
    REQUIRE (static_cast<int> (after["probPercent"]) == 60);
}

// Sessions and presets saved before per-step chance had a chance grid that only mattered while
// Roll was held. They must play the same: every step at 100%, the grid's density as Roll odds.
TEST_CASE ("Old saves with a chance grid load with full chance and matching Roll odds", "[bridge][chance][state]") {
    BridgeFixture f;
    auto xml = f.processor.getStateAsXml();
    auto* internal = xml->getChildByName (InternalState::IDs::ROOT_TYPE);
    REQUIRE (internal != nullptr);
    for (int i = 0; i < ParamConstants::MAX_STEPS; ++i) {
        internal->removeAttribute (InternalState::IDs::stepChance (i));
        internal->setAttribute (InternalState::IDs::playProbability (i), i < 16 ? 1 : 0);  // 16 of 64 cells on
    }
    internal->removeAttribute (InternalState::IDs::ROLL_PERCENT);
    internal->setAttribute (InternalState::IDs::PROB_DIVISION_LEVEL, 0);

    BridgeFixture loaded;
    loaded.send ("setChance", payload ({ { "step", 2 }, { "chance", 10 } }));  // must not survive the load
    loaded.processor.loadStateFromXml (*xml);
    const auto s = loaded.snapshot();
    for (int i = 0; i < ParamConstants::MAX_STEPS; ++i) REQUIRE (static_cast<int> (s["steps"][i]["chance"]) == 100);
    REQUIRE (static_cast<int> (s["probPercent"]) == 25);
}
