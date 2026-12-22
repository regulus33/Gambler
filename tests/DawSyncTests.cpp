/**
 * DawSyncTests.cpp
 *
 * Behavioural tests for DAW_SYNC mode driven through a fake AudioPlayHead.
 *
 * Contract: in DAW_SYNC the plugin is *just clocked* by the host. The PPQ a
 * host reports is where the block STARTS, and a tick fires for every pulse
 * inside the block, at its exact sample, including one right at the start.
 * After a jump (loop, scrub, seek, pressing play) ticking carries on from the
 * new position: pulses that were jumped over must NOT be caught up on.
 */

#include "helpers/TestApp.h"
#include <catch2/catch_test_macros.hpp>
#include <data/Params.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <vector>

namespace DawSyncTest {

// ---------------------------------------------------------------------------
// Fake host playhead.
//
// PluginProcessor pulls position via getPlayHead()->getPosition() each block.
// We just hand back whatever the test scripted.
// ---------------------------------------------------------------------------
class FakePlayHead : public juce::AudioPlayHead {
public:
    juce::Optional<juce::AudioPlayHead::PositionInfo> getPosition() const override {
        if (returnNullopt) return {};
        juce::AudioPlayHead::PositionInfo info;
        info.setIsPlaying(isPlaying);
        info.setPpqPosition(ppq);
        info.setBpm(bpm);
        return info;
    }

    bool   isPlaying     = false;
    double ppq           = 0.0;
    double bpm           = 120.0;
    bool   returnNullopt = false;
};

// Block size chosen so that one block of continuous play at 120 BPM
// covers ~one 1/16 pulse: 6240 samples / 48 kHz × 120/60 = 0.26 PPQ. Driving
// the fake playhead by +0.26 PPQ per block therefore mimics actual continuous
// playback (and clears the new "non-continuous delta = jump" detector).
inline constexpr double kSampleRate     = 48000.0;
inline constexpr int    kBlockSize      = 6240;
inline constexpr double kPpqPerBlock    = 0.26;

// ---------------------------------------------------------------------------
// Fixture priming: 16-step chromatic ascent on chromatic scale, DAW_SYNC mode,
// 1/16 subdivision, fake playhead attached. Sequencer is moved into the
// Playing state up front so that detectDawTransport's stopped→playing flip
// is not what governs ticking — the test wants to observe DawSync alone.
// ---------------------------------------------------------------------------
inline void prime(TestApp& app, FakePlayHead& playHead,
                  double sampleRate = kSampleRate, int blockSize = kBlockSize) {
    for (int pc = 0; pc < 12; ++pc)
        app.setBoolParam(Params::Keys::ID::globalScaleNote(pc), true);

    app.state().setLength(16);
    for (int i = 0; i < 16; ++i) {
        app.state().setStepNote(i, 0, 60 + i);
        app.state().setStepNotesLength(i, 1);
        app.state().setPlayProbability(i, true);
    }

    app.setIntParam(Params::Keys::ID::CLOCK_SUBDIVISION, 2); // 1/16
    app.setIntParam(Params::Keys::ID::CLOCK_MODE, 1);        // DAW_SYNC
    app.setBoolParam(Params::Keys::ID::PREF_RESTART_ON_PLAY, false); // carry on: shows any stray tick

    // setRateAndBufferSizeDetails populates AudioProcessor::getSampleRate(),
    // which DawSync needs to compute sub-block pulse offsets. prepareToPlay
    // alone only configures the Clock helper.
    app.processor().setRateAndBufferSizeDetails(sampleRate, blockSize);
    app.processor().prepareToPlay(sampleRate, blockSize);
    app.processor().setPlayHead(&playHead);
    app.processMessages();
}

// Drive one block; return the count of note-on events emitted (= pulses ticked).
inline int driveBlock(TestApp& app, int blockSize = kBlockSize) {
    juce::AudioBuffer<float> buffer(2, blockSize);
    juce::MidiBuffer midi;
    buffer.clear();
    app.processor().processBlock(buffer, midi);

    int noteOns = 0;
    for (const auto meta : midi)
        if (meta.getMessage().isNoteOn()) ++noteOns;
    return noteOns;
}

} // namespace DawSyncTest

using namespace DawSyncTest;

// ===========================================================================
// Sanity: continuous forward playback advances the sequencer one pulse at a time.
// ===========================================================================
SCENARIO("DAW continuous forward playback ticks the sequencer one step per pulse",
         "[user-story][daw-sync][continuous]") {
    GamblerTestInitialiser juceInit;

    GIVEN("DAW_SYNC at 1/16, fake playhead playing from PPQ 0") {
        TestApp app;
        FakePlayHead playHead;
        prime(app, playHead);

        playHead.isPlaying = true;
        playHead.ppq       = 0.0;

        WHEN("PPQ advances by ~one 1/16 (0.26) per block, 4 blocks total") {
            std::vector<int> pulsesPerBlock;
            for (int i = 0; i < 4; ++i) {
                playHead.ppq = (i + 1) * 0.26;  // 0.26, 0.52, 0.78, 1.04
                pulsesPerBlock.push_back(driveBlock(app));
            }

            THEN("Each block emits exactly one tick and the sequencer reaches step 3") {
                for (size_t i = 0; i < pulsesPerBlock.size(); ++i)
                    REQUIRE(pulsesPerBlock[i] == 1);
                REQUIRE(app.state().getCurrentIndex() == 3);
            }
        }
    }
}

// ===========================================================================
// Backwards jump (loop): the pulse at the loop-start position fires on the
// loop-back block. Without this, every loop iteration silently drops a pulse
// and the sequencer drifts one step out of phase with the host per loop.
// ===========================================================================
SCENARIO("DAW loop-back fires the pulse at the loop-start position",
         "[user-story][daw-sync][loop-back]") {
    GamblerTestInitialiser juceInit;

    GIVEN("Sequencer driven forward to step 3 by four DAW pulses") {
        TestApp app;
        FakePlayHead playHead;
        prime(app, playHead);

        playHead.isPlaying = true;
        for (int i = 0; i < 4; ++i) {
            playHead.ppq = (i + 1) * 0.26;
            driveBlock(app);
        }
        REQUIRE(app.state().getCurrentIndex() == 3);

        WHEN("DAW playhead loops backwards to PPQ 0") {
            playHead.ppq = 0.0;
            int loopBlockPulses = driveBlock(app);

            THEN("The loop start and the next pulse in the block (0, 0.25) fire") {
                REQUIRE(loopBlockPulses == 2);
                REQUIRE(app.state().getCurrentIndex() == 5);
            }

            AND_WHEN("Forward playback resumes from PPQ 0 and crosses one pulse") {
                playHead.ppq = 0.26;
                int nextPulses = driveBlock(app);

                THEN("One more tick fires and the sequencer advances to step 6") {
                    REQUIRE(nextPulses == 1);
                    REQUIRE(app.state().getCurrentIndex() == 6);
                }
            }
        }
    }
}

// ===========================================================================
// Loop region starting at a non-zero integer PPQ (e.g. loop bars 2-3):
// the snap from end-of-region back to start-of-region must still emit one
// pulse so the sequencer doesn't drift.
// ===========================================================================
SCENARIO("DAW loop-back to a non-zero integer PPQ still emits the pulse there",
         "[user-story][daw-sync][loop-back]") {
    GamblerTestInitialiser juceInit;

    GIVEN("Sequencer driven to step 3 then advanced to PPQ 2.99 (end of loop region)") {
        TestApp app;
        FakePlayHead playHead;
        prime(app, playHead);

        playHead.isPlaying = true;
        // Walk PPQ forward continuously; cadence stays inside the
        // forward-jump tolerance so each block reads as continuous play.
        for (double target = 0.26; target <= 2.99 + 1e-9; target += 0.26) {
            playHead.ppq = target;
            driveBlock(app);
        }
        const int indexBeforeLoop = app.state().getCurrentIndex();

        WHEN("DAW snaps the playhead back to the loop-region start (PPQ 2.0)") {
            playHead.ppq = 2.0;
            int loopBlockPulses = driveBlock(app);

            THEN("The loop-back block fires its two pulses (2.0, 2.25)") {
                REQUIRE(loopBlockPulses == 2);
                REQUIRE(app.state().getCurrentIndex() == (indexBeforeLoop + 2) % 16);
            }
        }
    }
}

// ===========================================================================
// Phase stability across many loop iterations: the total number of pulses
// after N loop iterations of a 1-bar region must equal continuous-play of
// the same PPQ-distance. Pre-fix this dropped one pulse per loop.
// ===========================================================================
SCENARIO("Multiple DAW loop iterations produce a stable per-iteration pulse count",
         "[user-story][daw-sync][loop-back][phase]") {
    GamblerTestInitialiser juceInit;

    GIVEN("DAW_SYNC, 1/16, sequencer at step 0") {
        TestApp app;
        FakePlayHead playHead;
        prime(app, playHead);
        playHead.isPlaying = true;

        // One iteration: 4 continuous-play blocks (0.5, 0.75, 1.0, 1.25),
        // then a loop-back block from PPQ 0 (0, 0.25): 6 pulses every time,
        // so the sequencer stays locked to the host.
        WHEN("DAW loops the same region five times") {
            std::vector<int> pulsesPerIteration;
            for (int it = 0; it < 5; ++it) {
                int iterationPulses = 0;
                for (int i = 0; i < 4; ++i) {
                    playHead.ppq = (i + 1) * 0.26;
                    iterationPulses += driveBlock(app);
                }
                playHead.ppq = 0.0;
                iterationPulses += driveBlock(app);
                pulsesPerIteration.push_back(iterationPulses);
            }

            THEN("Every iteration fires the same number of pulses (no drift)") {
                REQUIRE(pulsesPerIteration[0] == 6);
                for (size_t i = 1; i < pulsesPerIteration.size(); ++i)
                    REQUIRE(pulsesPerIteration[i] == pulsesPerIteration[0]);
            }
        }
    }
}

// ===========================================================================
// Scrub-then-play: user moves the playhead while stopped, then presses play.
// First block of playback must NOT fire catch-up pulses to "match" the new
// PPQ position, only the pulses inside the block.
// ===========================================================================
SCENARIO("DAW scrub-while-stopped + play does not catch-up the sequencer",
         "[user-story][daw-sync][scrub-then-play]") {
    GamblerTestInitialiser juceInit;

    GIVEN("Sequencer driven to step 3, then DAW stops and user scrubs to PPQ 0.55") {
        TestApp app;
        FakePlayHead playHead;
        prime(app, playHead);

        playHead.isPlaying = true;
        for (int i = 0; i < 4; ++i) {
            playHead.ppq = (i + 1) * 0.26;
            driveBlock(app);
        }
        REQUIRE(app.state().getCurrentIndex() == 3);

        // DAW stops.
        playHead.isPlaying = false;
        playHead.ppq       = 1.04;
        driveBlock(app);

        // User scrubs the stopped playhead to a new position.
        playHead.ppq = 0.55;
        driveBlock(app);
        REQUIRE(app.state().getCurrentIndex() == 3);

        WHEN("DAW transport resumes from the scrubbed PPQ 0.55") {
            playHead.isPlaying = true;
            playHead.ppq       = 0.55;
            int firstPulses = driveBlock(app);

            THEN("Only the pulse inside the block (0.75) fires") {
                REQUIRE(firstPulses == 1);
                REQUIRE(app.state().getCurrentIndex() == 4);
            }
        }
    }
}

// ===========================================================================
// Forward seek during play: user nudges the playhead forward by 0.5 PPQ in
// a single block. That is not continuous playback: the pulse it jumped over
// (1.5) must not fire, only the one inside the new block (1.75).
// ===========================================================================
SCENARIO("DAW small forward seek during play does not catch-up the sequencer",
         "[user-story][daw-sync][forward-seek]") {
    GamblerTestInitialiser juceInit;

    GIVEN("Sequencer driven to step 3 via continuous play to PPQ 1.04") {
        TestApp app;
        FakePlayHead playHead;
        prime(app, playHead);

        playHead.isPlaying = true;
        for (int i = 0; i < 4; ++i) {
            playHead.ppq = (i + 1) * 0.26;
            driveBlock(app);
        }
        REQUIRE(app.state().getCurrentIndex() == 3);

        WHEN("Playhead jumps forward 0.51 PPQ in a single block (manual seek)") {
            playHead.ppq = 1.04 + 0.51; // 1.55
            int seekBlockPulses = driveBlock(app);

            THEN("Only the pulse inside the block fires, none for the skipped one") {
                REQUIRE(seekBlockPulses == 1);
                REQUIRE(app.state().getCurrentIndex() == 4);
            }

            AND_WHEN("Continuous playback resumes from PPQ 1.55 across one pulse") {
                playHead.ppq = 1.55 + 0.26;
                int nextPulses = driveBlock(app);

                THEN("Exactly one tick fires and sequencer advances to step 5") {
                    REQUIRE(nextPulses == 1);
                    REQUIRE(app.state().getCurrentIndex() == 5);
                }
            }
        }
    }
}

// ===========================================================================
// Presets carry the clock mode they were saved with. One made in the standalone (internal clock)
// must not take the plugin off the host's clock, nor the other way round.
// ===========================================================================
SCENARIO("Loading a preset keeps the clock source",
         "[user-story][daw-sync][preset]") {
    GamblerTestInitialiser juceInit;

    GIVEN("A preset saved while on the internal clock, and a plugin synced to its host") {
        TestApp app;
        FakePlayHead playHead;
        prime(app, playHead);
        app.setIntParam(Params::Keys::ID::CLOCK_MODE, 0);
        const auto preset = app.processor().getStateAsXml();
        app.setIntParam(Params::Keys::ID::CLOCK_MODE, 1);

        WHEN("The preset is loaded") {
            app.processor().loadStateFromXml(*preset);

            THEN("The plugin still follows the host") {
                REQUIRE(app.state().getClockMode() == 1);
            }
        }
    }
}

// ===========================================================================
// DawSync on its own, at the block sizes hosts really use. 48 kHz, 120 bpm: a 1/16 is 6000 samples.
// ===========================================================================
namespace DawSyncTest {
    struct Timeline {
        DawSync sync;
        FakePlayHead head;
        long long now = 0;               // samples since the start
        std::vector<long long> pulses;   // when each pulse fired

        explicit Timeline(double startPpq = 0.0) { head.isPlaying = true; head.ppq = startPpq; }

        void block(int samples) {
            for (int offset : sync.update(head.getPosition(), 48000.0, samples).newPulseOffsets)
                pulses.push_back(now + offset);
            now += samples;
            head.ppq += samples / 24000.0;
        }
    };
}

TEST_CASE("The pulse under the playhead sounds the moment the host starts", "[daw-sync]") {
    for (double start : { 0.0, 16.0, 8.25, -4.0 }) { // a negative position is a count-in
        CAPTURE(start);
        Timeline t(start);
        t.block(512);
        REQUIRE(t.pulses == std::vector<long long> { 0 });
    }
    Timeline between(16.1);
    between.block(512);
    REQUIRE(between.pulses.empty());
}

TEST_CASE("Pulses land on their exact sample however the host cuts its blocks", "[daw-sync]") {
    // Bitwig and others split a buffer at automation and events. Comparing a short block with the
    // longer one before it used to read as a jump, and dropped the pulse.
    const std::vector<std::vector<int>> patterns { { 512 }, { 2048 }, { 64 }, { 500, 12 }, { 1, 511 }, { 300, 212, 512, 7, 505 } };
    for (const auto& sizes : patterns) {
        CAPTURE(sizes);
        Timeline t;
        for (size_t i = 0; t.now < 96000; ++i) t.block(sizes[i % sizes.size()]);
        REQUIRE(t.pulses.size() >= 16);
        for (size_t i = 0; i < t.pulses.size(); ++i)
            REQUIRE(std::abs(t.pulses[i] - (long long) i * 6000) <= 1);
    }
}

TEST_CASE("A loop that wraps inside a block plays its start on time", "[daw-sync]") {
    // Loop 0..1 (24000 samples), 1000-sample blocks started so that the wrap falls mid-block.
    DawSync sync;
    juce::AudioPlayHead::PositionInfo info;
    info.setIsPlaying(true);
    info.setBpm(120.0);
    info.setIsLooping(true);
    info.setLoopPoints(juce::AudioPlayHead::LoopPoints { 0.0, 1.0 });

    info.setPpqPosition(23500.0 / 24000.0);
    REQUIRE(sync.update(info, 48000.0, 1000).newPulseOffsets == std::vector<int> { 500 });
    info.setPpqPosition(500.0 / 24000.0); // the host carries on after the wrap: nothing twice
    REQUIRE(sync.update(info, 48000.0, 1000).newPulseOffsets.empty());
}

// ===========================================================================
// Pressing play in the host: from step 1 (the default), or on from where it stopped.
// ===========================================================================
SCENARIO("Host play restarts the sequence, or carries on, by the setting",
         "[user-story][daw-sync][restart]") {
    GamblerTestInitialiser juceInit;
    TestApp app;
    REQUIRE(app.state().getRestartOnPlay()); // the default

    FakePlayHead playHead;
    prime(app, playHead);
    const auto play = [&](double from, int blocks) {
        playHead.isPlaying = true;
        for (int i = 0; i < blocks; ++i) {
            playHead.ppq = from + i * kPpqPerBlock;
            driveBlock(app);
        }
    };
    const auto stop = [&] { playHead.isPlaying = false; driveBlock(app); };
    play(0.26, 4);
    REQUIRE(app.state().getCurrentIndex() == 3);
    stop();

    SECTION("restart: step 1, whichever bar the host starts from") {
        app.setBoolParam(Params::Keys::ID::PREF_RESTART_ON_PLAY, true);
        play(16.1, 1);
        REQUIRE(app.state().getCurrentIndex() == 0);
        play(16.36, 2);
        REQUIRE(app.state().getCurrentIndex() == 2);

        // a loop or seek while playing is not pressing play
        play(8.1, 1);
        REQUIRE(app.state().getCurrentIndex() == 3);
    }
    SECTION("continue: the next step") {
        play(16.1, 1);
        REQUIRE(app.state().getCurrentIndex() == 4);
    }
    SECTION("a preset, even one from before the setting, leaves it alone") {
        auto preset = app.processor().getStateAsXml();
        auto* params = preset->getChildByName(app.processor().getAPVTS().state.getType());
        params->removeChildElement(params->getChildByAttribute("id", Params::Keys::ID::PREF_RESTART_ON_PLAY), true);
        app.processor().loadStateFromXml(*preset);
        REQUIRE_FALSE(app.state().getRestartOnPlay());
    }
}
