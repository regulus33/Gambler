/**
 * The audio thread and the message thread use the processor at the same time: the host automates
 * steps and sends MIDI while presets load and the editor reads the state. Nothing here checks much
 * by itself: a data race shows up as a crash, and reliably with ThreadSanitizer:
 *   F=-fsanitize=thread; cmake -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
 *     -DCMAKE_C_FLAGS=$F -DCMAKE_CXX_FLAGS=$F -DCMAKE_OBJCXX_FLAGS=$F -DCMAKE_EXE_LINKER_FLAGS=$F
 *   cmake --build build-tsan --target Tests && ./build-tsan/Tests "[threads]"
 */
#include "helpers/test_helpers.h"
#include <PluginProcessor.h>
#include <bridge/UiBridge.h>
#include <catch2/catch_test_macros.hpp>
#include <atomic>
#include <thread>

TEST_CASE ("Presets load and the editor reads while the audio thread changes steps", "[threads]") {
    GamblerTestInitialiser juceInit;
    PluginProcessor processor;
    processor.setRateAndBufferSizeDetails (48000.0, 512);
    processor.prepareToPlay (48000.0, 512);

    const std::vector<juce::String> buttons { Params::Keys::ID::NUDGE_LEFT, Params::Keys::ID::NUDGE_RIGHT, Params::Keys::ID::SHUFFLE,
                                    Params::Keys::ID::DUPLICATE, Params::Keys::ID::CLEAR_WINDOW, Params::Keys::ID::CLEAR_STEP_ALL,
                                    Params::Keys::ID::RANDOMIZE_ALL, Params::Keys::ID::PREF_BAKE };

    auto& learn = processor.getMidiLearnRegistry();
    learn.enterLearnMode();
    learn.setLearningControl (MidiControlId::BUTTON_NUDGE_LEFT);
    learn.learnMidiMessage (MidiMessageType::CC, 1, 20);
    learn.exitLearnMode();

    auto a = processor.getStateAsXml();
    processor.getState().setStepNote (0, 0, 72);
    processor.getInternalState().setStepNoteB (1, 0, 48);
    auto b = processor.getStateAsXml();

    std::atomic<bool> stop { false };
    std::atomic<int> blocks { 0 };
    std::thread audio ([&] {
        juce::AudioBuffer<float> buffer (juce::jmax (2, processor.getTotalNumOutputChannels()), 512);
        for (int n = 0; ! stop; ++n) {
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 20, n % 2 == 0 ? 127 : 0), 0);
            midi.addEvent (n % 2 == 0 ? juce::MidiMessage::noteOn (1, 60 + n % 12, 0.8f) : juce::MidiMessage::noteOff (1, 59 + n % 12), 1);
            // as a VST3 host does: automation, then the block
            auto* button = processor.getAPVTS().getParameter (buttons[(size_t) (n / 2) % buttons.size()]);
            button->setValueNotifyingHost (n % 2 == 0 ? 1.0f : 0.0f);
            const juce::ScopedLock lock (processor.getCallbackLock());
            processor.processBlock (buffer, midi);
            ++blocks;
        }
    });

    while (blocks == 0) std::this_thread::yield();
    processor.getUiBridge(); // the first editor opens: attaches the callbacks and listeners

    const auto end = juce::Time::getMillisecondCounter() + 1500;
    for (int i = 0; juce::Time::getMillisecondCounter() < end; ++i) {
        processor.loadStateFromXml (i % 2 == 0 ? *a : *b);
        processor.getUiBridge().buildSnapshot();
        juce::MemoryBlock saved;
        processor.getStateInformation (saved);
        // the MIDI-learn page: map and clear while notes and CCs come in
        learn.enterLearnMode();
        learn.setLearningControl (MidiControlId::BUTTON_NUDGE_RIGHT);
        learn.exitLearnMode();
        learn.clearMapping (MidiControlId::BUTTON_NUDGE_RIGHT);
    }
    stop = true;
    audio.join();
    REQUIRE (blocks > 10);
}
