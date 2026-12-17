/**
 * LocksTests.cpp - the parameter-lock lanes (the Locks page): lines drawn over each lane's own
 * length that move a synth parameter or send a MIDI CC, and record new random lines at the
 * playhead while Roll is held.
 */

#include "helpers/test_helpers.h"
#include <backend/LockModel.h>
#include <bridge/UiBridge.h>
#include <synth/SynthMod.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>

namespace {
    juce::var obj (std::initializer_list<std::pair<const char*, juce::var>> fields) {
        auto* object = new juce::DynamicObject();
        for (const auto& [key, value] : fields) object->setProperty (key, value);
        return juce::var (object);
    }

    juce::var values (int count, float v) {
        juce::Array<juce::var> a;
        for (int i = 0; i < count; ++i) a.add (v);
        return a;
    }

    Locks::Lane flatLane (int length, float v) {
        Locks::Lane l;
        l.length = length;
        l.cells.fill (v);
        return l;
    }

    struct LocksFixture {
        GamblerTestInitialiser juceInit;
        PluginProcessor processor; // a plugin: MIDI CC lanes only
        UiBridge& bridge { processor.getUiBridge() };
        LockModel& locks { processor.getLocks() };

        LocksFixture() { processor.stopSequencer(); }
        void send (const juce::String& action, const juce::var& data = {}) { bridge.handleAction (action, data); }
        juce::var lanes() const { return bridge.buildSnapshot()["locks"]["lanes"]; }
        int uid (int i) const { return (int) lanes()[i]["uid"]; }

        // Plays with the internal clock, 120 BPM 1/16 at 48 kHz (6000 samples a step), in 500-sample blocks.
        void startPlaying() {
            auto& apvts = processor.getAPVTS();
            auto set = [&] (const juce::String& id, float value) {
                auto* p = dynamic_cast<juce::RangedAudioParameter*> (apvts.getParameter (id));
                p->setValueNotifyingHost (p->convertTo0to1 (value));
            };
            set (Params::Keys::ID::CLOCK_MODE, 0.0f);
            set (Params::Keys::ID::CLOCK_BPM, 120.0f);
            set (Params::Keys::ID::CLOCK_SUBDIVISION, 2.0f);
            processor.prepareToPlay (48000.0, 500);
            processor.getClock().setSampleRate (48000.0);
            processor.getClock().setBpm (120.0);
            processor.getClock().start();
            processor.togglePlayPause();
        }
        // Runs `steps` steps' worth of blocks; returns the CCs sent (number, value).
        std::vector<std::pair<int, int>> run (double steps) {
            std::vector<std::pair<int, int>> ccs;
            juce::AudioBuffer<float> buffer (2, 500);
            for (int b = 0; b < (int) (steps * 12.0); ++b) {
                juce::MidiBuffer midi;
                processor.processBlock (buffer, midi);
                for (const auto m : midi)
                    if (m.getMessage().isController()) ccs.push_back ({ m.getMessage().getControllerNumber(), m.getMessage().getControllerValue() });
            }
            return ccs;
        }
    };
}

TEST_CASE ("A lane's line survives the trip through storage", "[locks]") {
    std::array<float, Locks::kCells> in {}, out {};
    for (int i = 0; i < Locks::kCells; ++i) in[(size_t) i] = (float) ((i * 37) % 101) / 100.0f;
    in[0] = 0.0f;
    in[1] = 1.0f;
    const auto text = Locks::encodeCells (in.data(), Locks::kCells);
    REQUIRE (text.length() == Locks::kCells * 2);
    Locks::decodeCells (text, out.data(), 0.5f);
    for (int i = 0; i < Locks::kCells; ++i) REQUIRE (out[(size_t) i] == Catch::Approx (in[(size_t) i]).margin (0.51 / 4095.0));
    REQUIRE (out[0] == 0.0f);
    REQUIRE (out[1] == 1.0f);

    Locks::decodeCells ("", out.data(), 0.25f); // nothing stored: the fill
    REQUIRE (out[100] == 0.25f);
}

TEST_CASE ("A line glides between its cells, and Snap holds each step's value", "[locks]") {
    auto l = flatLane (4, 0.0f);
    for (int c = 0; c < l.cellCount(); ++c) l.cells[(size_t) c] = (float) c / (float) l.cellCount();
    REQUIRE (Locks::valueAt (l, 1.0) == Catch::Approx (8.0 / 32.0));
    REQUIRE (Locks::valueAt (l, 1.0 + 1.0 / 16.0) == Catch::Approx (8.5 / 32.0)); // halfway between cells
    // the last cell glides back to the first across the loop
    REQUIRE (Locks::valueAt (l, 4.0 - 1.0 / 16.0) == Catch::Approx (31.0 / 32.0 / 2.0));

    l.snap = true;
    REQUIRE (Locks::valueAt (l, 1.0) == Catch::Approx (8.0 / 32.0));
    REQUIRE (Locks::valueAt (l, 1.9) == Catch::Approx (8.0 / 32.0));
    REQUIRE (Locks::valueAt (l, 2.0) == Catch::Approx (16.0 / 32.0));
}

TEST_CASE ("Random lines stay inside the lane's range and differ each time", "[locks]") {
    Locks::Rng rng;
    for (bool snap : { false, true }) {
        for (int length : { 1, 3, 7, 16, 32 }) {
            auto l = flatLane (length, 0.0f);
            l.snap = snap;
            l.min = 0.3f;
            l.max = 0.6f;
            std::array<float, Locks::kCells> a {}, b {};
            Locks::randomLine (l, rng, a.data());
            Locks::randomLine (l, rng, b.data());
            INFO ("length " << length << (snap ? " snapped" : ""));
            for (int c = 0; c < l.cellCount(); ++c) {
                REQUIRE (a[(size_t) c] >= 0.3f - 1.0e-5f);
                REQUIRE (a[(size_t) c] <= 0.6f + 1.0e-5f);
            }
            if (snap) // each step holds one value
                for (int c = 0; c < l.cellCount(); ++c) REQUIRE (a[(size_t) c] == a[(size_t) (c / Locks::kCellsPerStep * Locks::kCellsPerStep)]);
            if (length > 2) REQUIRE_FALSE (std::equal (a.begin(), a.begin() + l.cellCount(), b.begin()));
        }
    }
}

TEST_CASE ("Lanes are added, edited and removed from the Locks page", "[locks]") {
    LocksFixture f;
    REQUIRE (f.lanes().size() == 0);

    f.send ("addLockLane");
    f.send ("addLockLane", obj ({ { "target", "cc:20" } }));
    REQUIRE (f.lanes().size() == 2);
    // a plugin has no synth, so a random lane is a MIDI CC
    REQUIRE (f.lanes()[0]["target"].toString().startsWith ("cc:"));
    REQUIRE (f.lanes()[1]["target"].toString() == "cc:20");
    REQUIRE (f.lanes()[0]["uid"] != f.lanes()[1]["uid"]);

    const int b = f.uid (1);
    f.send ("setLockLane", obj ({ { "uid", b }, { "length", 5 }, { "snap", true }, { "on", false }, { "linked", false }, { "min", 0.1 }, { "max", 0.4 } }));
    auto lane = f.lanes()[1];
    REQUIRE ((int) lane["length"] == 5);
    REQUIRE ((bool) lane["snap"]);
    REQUIRE_FALSE ((bool) lane["on"]);
    REQUIRE_FALSE ((bool) lane["linked"]);
    REQUIRE ((double) lane["min"] == Catch::Approx (0.1));
    REQUIRE ((double) lane["max"] == Catch::Approx (0.4));
    f.send ("setLockLane", obj ({ { "uid", b }, { "length", 99 } }));
    REQUIRE ((int) f.lanes()[1]["length"] == Locks::kMaxSteps);

    f.send ("drawLock", obj ({ { "uid", b }, { "from", 8 }, { "values", values (8, 1.0f) } }));
    std::array<float, Locks::kCells> cells {};
    Locks::decodeCells (f.lanes()[1]["cells"].toString(), cells.data(), 0.0f);
    REQUIRE (cells[8] == 1.0f);
    REQUIRE (cells[15] == 1.0f);

    // eight at most
    for (int i = 0; i < 10; ++i) f.send ("addLockLane");
    REQUIRE (f.lanes().size() == Locks::kMaxLanes);

    // removing one moves the rest up
    const int third = f.uid (2);
    f.send ("removeLockLane", obj ({ { "uid", f.uid (1) } }));
    REQUIRE (f.lanes().size() == Locks::kMaxLanes - 1);
    REQUIRE (f.uid (1) == third);
    REQUIRE (f.locks.indexOf (b) == -1);
}

TEST_CASE ("Lanes are saved with presets and the session; older presets have none", "[locks]") {
    LocksFixture f;
    auto empty = f.processor.getStateAsXml(); // before any lanes
    f.send ("addLockLane", obj ({ { "target", "cc:74" } }));
    f.send ("setLockLane", obj ({ { "uid", f.uid (0) }, { "length", 7 } }));
    f.send ("setLockWrite", obj ({ { "amount", 0.25 } }));
    const auto cells = f.lanes()[0]["cells"].toString();

    juce::MemoryBlock session;
    f.processor.getStateInformation (session);
    {
        PluginProcessor other;
        other.setStateInformation (session.getData(), (int) session.getSize());
        auto lanes = other.getUiBridge().buildSnapshot()["locks"];
        REQUIRE (lanes["lanes"].size() == 1);
        REQUIRE (lanes["lanes"][0]["target"].toString() == "cc:74");
        REQUIRE ((int) lanes["lanes"][0]["length"] == 7);
        REQUIRE (lanes["lanes"][0]["cells"].toString() == cells);
        REQUIRE ((double) lanes["write"] == Catch::Approx (0.25));
    }

    f.processor.loadStateFromXml (*empty);
    REQUIRE (f.lanes().size() == 0);
}

TEST_CASE ("A CC lane sends its value on the output channel when it changes", "[locks]") {
    LocksFixture f;
    f.send ("addLockLane", obj ({ { "target", "cc:74" } }));
    const int uid = f.uid (0);
    f.send ("setLockLane", obj ({ { "uid", uid }, { "length", 4 }, { "linked", false } }));
    f.send ("drawLock", obj ({ { "uid", uid }, { "from", 0 }, { "values", values (Locks::kCells, 0.5f) } }));
    f.send ("drawLock", obj ({ { "uid", uid }, { "from", 16 }, { "values", values (8, 1.0f) } })); // the third step: full

    f.startPlaying();
    const auto ccs = f.run (4.5);
    REQUIRE_FALSE (ccs.empty());
    for (const auto& [number, value] : ccs) REQUIRE (number == 74);
    // 64 from the start, up to 127 for the third step and back: only changes are sent, so no long runs of one value
    REQUIRE (ccs.front().second == 64);
    REQUIRE (std::any_of (ccs.begin(), ccs.end(), [] (auto cc) { return cc.second == 127; }));
    for (size_t i = 1; i < ccs.size(); ++i) REQUIRE (ccs[i].second != ccs[i - 1].second);

    // a muted lane sends nothing
    f.send ("setLockLane", obj ({ { "uid", uid }, { "on", false } }));
    REQUIRE (f.run (4.0).empty());
}

TEST_CASE ("While Roll is held, linked lanes record a new line at the playhead", "[locks]") {
    LocksFixture f;
    f.send ("addLockLane", obj ({ { "target", "cc:1" } }));
    f.send ("addLockLane", obj ({ { "target", "cc:2" } }));
    const int linked = f.uid (0), unlinked = f.uid (1);
    for (int uid : { linked, unlinked }) {
        f.send ("setLockLane", obj ({ { "uid", uid }, { "length", 8 }, { "snap", false }, { "min", 0.6 }, { "max", 0.9 } }));
        f.send ("drawLock", obj ({ { "uid", uid }, { "from", 0 }, { "values", values (Locks::kCells, 0.1f) } }));
    }
    f.send ("setLockLane", obj ({ { "uid", unlinked }, { "linked", false } }));
    const auto before = f.lanes()[1]["cells"].toString();

    f.startPlaying();
    f.run (2.0);
    f.send ("roll", obj ({ { "on", true } }));
    f.run (3.0); // records steps 2..4
    f.bridge.flush();
    REQUIRE (f.lanes()[0].hasProperty ("ghost")); // the line it's recording towards
    f.send ("roll", obj ({ { "on", false } }));
    f.run (1.0);
    f.bridge.flush();

    std::array<float, Locks::kCells> cells {};
    Locks::decodeCells (f.lanes()[0]["cells"].toString(), cells.data(), 0.0f);
    int recorded = 0, untouched = 0;
    for (int c = 0; c < 8 * Locks::kCellsPerStep; ++c) {
        if (cells[(size_t) c] >= 0.6f - 1.0e-3f) ++recorded;          // in the range: the new line
        else if (cells[(size_t) c] == Catch::Approx (0.1f).margin (1.0e-3)) ++untouched;
    }
    // about three steps of the eight were written; the rest still has the old line
    REQUIRE (recorded >= 2 * Locks::kCellsPerStep);
    REQUIRE (recorded <= 4 * Locks::kCellsPerStep);
    REQUIRE (recorded + untouched == 8 * Locks::kCellsPerStep);
    REQUIRE_FALSE (f.lanes()[0].hasProperty ("ghost"));

    REQUIRE (f.lanes()[1]["cells"].toString() == before); // not linked: left alone
}

TEST_CASE ("Recording at less than 100% moves the line part of the way each pass", "[locks]") {
    Locks::Engine engine;
    auto& set = engine.lanes.writeBuffer();
    set.count = 1;
    set.write = 0.5f;
    set.lanes[0] = flatLane (2, 0.0f);
    set.lanes[0].uid = 1;
    set.lanes[0].kind = Locks::Kind::Cc;
    set.lanes[0].min = set.lanes[0].max = 1.0f; // the new line is all 1.0
    engine.lanes.publish();

    Locks::Engine::Output out;
    auto pass = [&] { // one pass over the 2 steps, in eighth-steps
        for (int s = 0; s < 2; ++s)
            for (int k = 0; k < Locks::kCellsPerStep; ++k) engine.process (s, (k + 0.5) / Locks::kCellsPerStep, true, out);
    };
    pass();
    std::vector<float> written;
    engine.takeWrites ([&] (int, int, float v) { written.push_back (v); });
    REQUIRE (written.size() >= 15);
    for (float v : written) REQUIRE (v == Catch::Approx (0.5f));
    pass();
    written.clear();
    engine.takeWrites ([&] (int, int, float v) { written.push_back (v); });
    REQUIRE_FALSE (written.empty());
    for (float v : written) REQUIRE (v == Catch::Approx (0.75f));
}

TEST_CASE ("A synth lock replaces the knob, and LFOs move the locked value", "[locks][synth]") {
    const auto& targets = SynthParams::modTargets();
    size_t timbre = 0;
    while (targets[timbre].id != "osc1_timbre") ++timbre;

    SynthMod mod;
    SynthParams::SynthSettings s, out;
    s.osc[0].timbre = 0.2f;
    std::array<float, 64> locks {};
    locks.fill (-1.0f);
    locks[timbre] = 0.7f;
    mod.setLocks (locks);
    mod.process (s, out);
    REQUIRE (out.osc[0].timbre == Catch::Approx (0.7f)); // the first value lands at once

    locks[timbre] = 0.3f; // changes glide over a few ms (no clicks)
    mod.setLocks (locks);
    mod.process (s, out);
    REQUIRE (out.osc[0].timbre < 0.7f);
    REQUIRE (out.osc[0].timbre > 0.3f);
    for (int i = 0; i < 200; ++i) mod.process (s, out);
    REQUIRE (out.osc[0].timbre == Catch::Approx (0.3f).margin (1.0e-3));

    // an LFO row on the same knob moves around the locked value
    s.mod[0] = { 1, (int) timbre + 1, 0.2f };
    s.lfo[0].synced = false;
    s.lfo[0].hz = 5.0f;
    float lo = 1.0f, hi = 0.0f;
    for (int i = 0; i < (int) SynthMod::kControlRate; ++i) {
        mod.process (s, out);
        lo = std::min (lo, out.osc[0].timbre);
        hi = std::max (hi, out.osc[0].timbre);
    }
    REQUIRE (lo == Catch::Approx (0.1f).margin (0.02));
    REQUIRE (hi == Catch::Approx (0.5f).margin (0.02));

    locks.fill (-1.0f); // unlocked: back to the knob
    mod.setLocks (locks);
    s.mod[0] = {};
    mod.process (s, out);
    REQUIRE (out.osc[0].timbre == Catch::Approx (0.2f));
}

TEST_CASE ("What the playhead recorded isn't lost when the model hands over a new copy", "[locks]") {
    Locks::Engine engine;
    auto publish = [&] (int applied) {
        auto& set = engine.lanes.writeBuffer();
        set.count = 1;
        set.write = 1.0f;
        set.applied = applied;
        set.lanes[0] = flatLane (4, 0.0f);
        set.lanes[0].uid = 7;
        set.lanes[0].kind = Locks::Kind::Cc;
        set.lanes[0].min = set.lanes[0].max = 1.0f;
        engine.lanes.publish();
    };
    publish (0);
    Locks::Engine::Output out;
    for (int k = 0; k < 4; ++k) engine.process (0, (k + 0.5) / Locks::kCellsPerStep, true, out); // cells 0..3 recorded
    REQUIRE (out.cc[0].value == 127);

    // the model republishes before it has stored those writes: its copy still has the old line
    publish (engine.consumed());
    engine.process (0, 3.0 / Locks::kCellsPerStep, false, out);
    // the recorded cell is still there (no flicker back to the old value)
    REQUIRE (out.ccCount == 0); // unchanged since the last CC (127)
}
