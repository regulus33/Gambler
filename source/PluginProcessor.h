#pragma once

#include "backend/Clock.h"
#include "backend/DawSync.h"
#include "backend/InternalState.h"
#include "backend/LockModel.h"
#include "backend/MidiLearnRegistry/MidiLearnRegistry.h"
#include "backend/MidiNoteRouter.h"
#include "backend/NoteOffScheduler.h"
#include "backend/PresetManager.h"
#include "backend/PreviewMidiFifo.h"
#include "backend/SequenceState.h"
#include "data/Params.h"
#include "synth/SynthEngine.h"
#include "synth/SynthScene.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>

#if (MSVC)
#include "ipps.h"
#endif

using APVTS = juce::AudioProcessorValueTreeState;

class UiBridge;

class PluginProcessor : public juce::AudioProcessor, private juce::AudioProcessorValueTreeState::Listener
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    APVTS& getAPVTS() noexcept { return apvts; }
    const APVTS& getAPVTS() const noexcept { return apvts; }

    // The built-in synth exists only in the standalone (the plugin formats are MIDI effects with
    // no audio output). See docs/ARCHITECTURE.md.
    bool hasSynth() const noexcept { return synth != nullptr; }
    static bool isStandaloneInstance();

    // Access to APVTS-backed state (thread-safe, single source of truth)
    SequenceState& getState() noexcept { return *sequenceState; }
    const SequenceState& getState() const noexcept { return *sequenceState; }

    // Access to InternalState (ValueTree-backed, for non-MIDI-mappable state)
    InternalState& getInternalState() noexcept { return internalState; }
    const InternalState& getInternalState() const noexcept { return internalState; }

    // The lock lanes (the Locks page): the model (message thread) and its audio-thread side.
    LockModel& getLocks() noexcept { return *lockModel; }
    Locks::Engine& getLockEngine() noexcept { return *lockEngine; }

    Clock& getClock() noexcept { return clock; }
    const Clock& getClock() const noexcept { return clock; }

    // Callback for UI updates when sequence ticks (called from audio thread)
    // The callback should be thread-safe (e.g., trigger an AsyncUpdater)
    std::function<void()> onSequenceTick;

    // Callback for UI updates when note-off is sent (called from audio thread)
    // Used to clear the active note highlight in the UI
    std::function<void()> onNoteOff;

    // Callback for UI updates when MIDI learn mapping is created (called from audio thread)
    // The callback should be thread-safe (e.g., trigger an AsyncUpdater)
    std::function<void()> onMidiLearned;

    // Callbacks for preset cycling (triggered by MIDI or DAW automation)
    // These should be wired up by the UI to cycle through presets
    std::function<void()> onPresetCycleUp;
    std::function<void()> onPresetCycleDown;

    // Callbacks for transport controls (triggered by MIDI or DAW automation)
    // These should be wired up by the UI to update button visual state
    std::function<void()> onPlayPauseTriggered;
    std::function<void()> onStopTriggered;

    // Called (often from the audio thread) when the chord held on MIDI input changes.
    std::function<void()> onChordChanged;

    /**
     * Forget every MIDI note we think is held: clears the chord used by range
     * follow and, with Latch off, releases scale keys held from MIDI. Used for
     * All Notes Off and when the transport stops, so a lost note-off can't leave
     * a key stuck on. Safe to call from any thread.
     */
    void releaseHeldMidiNotes();

    /**
     * Latch was switched off by the user: let go of a kept chord and of scale keys that
     * were toggled on while Latch was on, so the keys show only what is held.
     */
    void latchTurnedOff();

    /**
     * Trigger MIDI note for a specific step (for UI preview/audition)
     * This sets the current index to the given step and sends MIDI note on/off.
     * Called from UI thread when user clicks a step or edits note controls.
     * @param stepIndex The step index to trigger (0-63)
     */
    void triggerStepMidi(int stepIndex);

    /**
     * Trigger MIDI note for the current step (for UI preview/audition)
     * Sends MIDI note on/off for whatever note is at the current step.
     * Called from UI thread when user edits note/octave sliders.
     *
     * @param noteOverride If >= 0, plays this note instead of reading from the step.
     *                     This avoids race conditions when the note was just changed
     *                     via a queued command that hasn't executed yet.
     */
    void triggerCurrentStepMidi(int noteOverride = -1);

    /**
     * Release the held UI-preview note. Sends a MIDI note-off for the most
     * recent preview note-on (set by triggerStepMidi / triggerCurrentStepMidi).
     * Called on step-button mouse-up so a tapped step doesn't leave a stuck note.
     */
    void releasePreviewMidi();

    /**
     * Internal: fires when the slider-preview gate timer elapses.
     * Public only because juce::Timer::timerCallback is invoked from a
     * private member class. Not intended for outside callers.
     */
    void firePreviewGateOff();

    /**
     * Sequencer playback states
     */
    enum class PlaybackState {
        Stopped,  // Not playing, index at 0
        Playing,  // Advancing through sequence
        Paused    // Holding at current index
    };

    /**
     * Toggle play/pause
     * - If stopped: starts playing from index 0
     * - If playing: pauses at current index
     * - If paused: resumes playing from current index
     * Thread-safe - can be called from any thread.
     */
    void togglePlayPause();

    /**
     * Stop the sequencer playback
     * Disables the sequencer from responding to clock ticks and resets to step 0.
     * Thread-safe - can be called from any thread.
     */
    void stopSequencer();

    /**
     * Get the current sequencer state
     * @return Current state (Stopped, Playing, or Paused)
     */
    PlaybackState getSequencerState() const { return sequencerState.load(); }

    // Preset manager
    PresetManager& getPresetManager() noexcept { return presetManager; }
    const PresetManager& getPresetManager() const noexcept { return presetManager; }

    // The built-in synth's patches (its sound on its own, apart from the sequence presets).
    // Null where there's no synth.
    PresetManager* getSynthPatches() noexcept { return synthPatches.get(); }
    const PresetManager* getSynthPatches() const noexcept { return synthPatches.get(); }
    // Every synth setting except on/off, as a <SynthPatch>; and applying one (message thread).
    std::unique_ptr<juce::XmlElement> getSynthPatchXml() const;
    void applySynthPatch (const juce::XmlElement& patch);
    // Scene B of the synth's A/B scene slider (null where there's no synth).
    SynthScene* getSynthScene() noexcept { return synthScene.get(); }
    // Capturing scene B: edits (synth knobs, notes, chance, Roll odds) go to B. Apart from the slider.
    bool isEditingSceneB() const { return sequenceState->isEditingSceneB(); }
    void setEditingSceneB (bool b) { sequenceState->setEditingSceneB (b); }

    // MIDI learn registry
    MidiLearnRegistry& getMidiLearnRegistry() noexcept { return midiLearnRegistry; }
    const MidiLearnRegistry& getMidiLearnRegistry() const noexcept { return midiLearnRegistry; }

    // Virtual keyboard state (for standalone computer-keyboard-as-MIDI)
    juce::MidiKeyboardState& getKeyboardState() noexcept { return keyboardState; }

    /**
     * The bridge the web UI talks to. Created on first use (message thread) and
     * kept for the life of the processor, so it keeps running between editor opens.
     */
    UiBridge& getUiBridge();

    /**
     * Get the current plugin state as XML (for preset saving)
     * This creates a complete snapshot of all state that should be saved.
     */
    std::unique_ptr<juce::XmlElement> getStateAsXml();

    /**
     * Load plugin state from XML (for preset loading)
     * This restores all state from a previously saved snapshot.
     * Should be called from the message thread - will queue commands for audio thread.
     */
    void loadStateFromXml(const juce::XmlElement& xml);

    /**
     * Open all available MIDI devices for clock output (standalone mode only)
     * This should be called when the user wants to send MIDI clock to all devices.
     */
    void openAllMidiClockOutputs();

    /**
     * Close all MIDI clock output devices
     */
    void closeAllMidiClockOutputs();

    /**
     * Get list of available MIDI output device names
     */
    juce::StringArray getAvailableMidiOutputDeviceNames() const;

    /**
     * Get the configured MIDI output channel (1-16)
     * Reads from APVTS parameter for thread-safe access.
     */
    int getMidiOutputChannel() const;

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginProcessor)

    // ========================================
    // Application Layer - Controller
    // ========================================

    // Persistence layer (APVTS) - single source of truth for MIDI-mappable state
    APVTS apvts;

    // Built-in synth (standalone only, else null) and its parameters
    std::unique_ptr<SynthEngine> synth;
    std::unique_ptr<SynthParams::Reader> synthParams;
    SynthParams::SynthSettings synthSettings, synthSettingsB; // scene A and scene B, read each block
    std::unique_ptr<SynthScene> synthScene;                    // scene B's differences (standalone only)

    // APVTS-backed state accessor (thread-safe)
    std::unique_ptr<SequenceState> sequenceState;

    // ValueTree-backed state for non-MIDI-mappable parameters
    InternalState internalState;

    // Lock lanes (made in the constructor, after internalState)
    std::unique_ptr<Locks::Engine> lockEngine;
    std::unique_ptr<LockModel> lockModel;
    Locks::Engine::Output lockOutput;
    juce::int64 lastTickSample = 0;

    // Clock and DAW synchronization
    Clock clock; // clock just tells us if we shouldTick()
    DawSync dawSync; // daw sing

    // Preset manager
    PresetManager presetManager;
    std::unique_ptr<PresetManager> synthPatches; // standalone only, like the synth

    // Sequencer playback state
    std::atomic<PlaybackState> sequencerState { PlaybackState::Playing };  // Start playing by default

    // Track DAW transport state for auto-resume in external clock mode
    bool previousDawIsPlaying = false;

    // Note-off scheduling and MIDI state (last-played note, timed note-offs)
    NoteOffScheduler noteOffScheduler;
    juce::int64 currentSamplePosition = 0;  // Running sample counter for note-off timing

    // Direct MIDI output for standalone mode
    std::unique_ptr<juce::MidiOutput> midiOutput;

    // MIDI clock output devices (for sending clock to all devices in standalone mode)
    std::vector<std::unique_ptr<juce::MidiOutput>> midiClockOutputs;

    // Track MIDI clock timing
    int midiClockPulsesSinceLastTick = 0;
    static constexpr int MIDI_CLOCKS_PER_TICK = 6;  // 24 PPQN = 6 clocks per 16th note at default subdivision

    // Preview MIDI queue (for UI-triggered notes in DAW mode)
    // Thread-safe queue to pass MIDI from UI thread to audio thread
    PreviewMidiFifo previewMidiFifo;

    // Slider-preview note-off gate. When the user nudges the note/octave
    // slider, triggerCurrentStepMidi sends a preview note-on and starts this
    // timer for `noteLength × stepDurationMs`. When it fires, we emit the
    // matching note-off so the preview can't get stuck.
    class PreviewGateTimer : public juce::Timer {
    public:
        explicit PreviewGateTimer(PluginProcessor& p) : processor_(p) {}
        void timerCallback() override {
            stopTimer();
            processor_.firePreviewGateOff();
        }
    private:
        PluginProcessor& processor_;
    };
    PreviewGateTimer previewGateTimer { *this };

    // MIDI learn registry for user-configurable mappings
    MidiLearnRegistry midiLearnRegistry;

    // Virtual keyboard state — MidiKeyboardComponent writes note-on/off here from the UI thread,
    // processNextMidiBuffer() drains them into the audio MIDI buffer.
    juce::MidiKeyboardState keyboardState;

    // How many held MIDI notes currently map to each scale key (momentary mode).
    std::array<int, 12> heldScaleNotes {};

    // The scale a held chord replaced (see syncScaleToChord); put back when the chord is let go.
    // Written on the audio thread, and on the message thread when Latch is turned off.
    std::array<std::atomic<bool>, 12> scaleBeforeChord {};
    std::atomic<bool> scaleBeforeChordSaved { false };

    // How long a release waits for the next chord before it takes effect (see HeldNotes).
    static constexpr double chordReleaseGraceSeconds = 0.1;

    bool isLatchOn() const;
    // The scale keys show the chord played on MIDI input: always with Latch off, and with
    // Latch on while range follow is on. Otherwise (Latch on, follow off) notes toggle keys.
    bool scaleMirrorsChord() const;
    void updateHeldChord();
    void chordChanged();
    void syncScaleToChord();

    // Declared after everything it observes so it is destroyed first.
    std::unique_ptr<UiBridge> uiBridge;

    // Helper function to create parameter layout
    static APVTS::ParameterLayout createParameterLayout (bool withSynth);
    static BusesProperties makeBuses();

    // Called when APVTS parameter changes (from UI or preset load)
    void parameterChanged(const juce::String& parameterID, float newValue) override;

    // MIDI input processing
    /**
     * Process incoming MIDI messages and trigger mapped controls
     * Called from processBlock() before clearing the MIDI buffer
     * @param midiMessages Incoming MIDI buffer from DAW/hardware
     */
    void processMidiInput(const juce::MidiBuffer& midiMessages);

    /** Forward real-time transport messages to the clock when slaved to
     *  external MIDI clock. Returns true if the message was consumed. */
    bool handleTransportMessage(const juce::MidiMessage& msg, int sampleOffsetInBlock);

    /** Dispatch a Control Change message to learn-mode or user mapping. */
    void handleControlChange(const juce::MidiMessage& msg);

    /** Dispatch a Note On/Off message to learn-mode or user mapping. */
    void handleNoteMessage(const juce::MidiMessage& msg);

    /** Shared learn-or-map routing for any learnable (CC / Note) message. */
    void routeLearnableMessage(MidiMessageType type,
                               int channel,
                               int midiNumber,
                               int value,
                               bool isOnOrPositive);

    /** Fire the onMidiLearned UI callback race-safely. */
    void notifyMidiLearned();

    /**
     * Handle a single MIDI mapping by queuing the appropriate command
     * @param mapping The MIDI mapping configuration
     * @param midiValue The MIDI value (0-127)
     * @param isNoteOnOrCCPositive True for Note On or positive CC value
     */
    void handleMidiMapping(const MidiMapping& mapping, int midiValue, bool isNoteOnOrCCPositive);

    // --- handleMidiMapping helpers (split by control category) ---
    void fireTickCallback();
    void setTriggerParam(const juce::String& paramId, bool isOn);
    void sendPreviewNoteWithMods(int note, const std::vector<StepModulationData>& mods);
    void handleOctaveSlider(int midiValue);
    void handleNoteSlider(int midiValue);
    void handleProbabilitySlider(float normalizedValue);
    void handleShiftAwareButton(const juce::String& primaryParam, const juce::String& shiftParam, bool isOn);
    void toggleParamOnPress(const juce::String& paramId, bool isOn);
    void handleStepSelect(MidiControlId controlId);
    void handleSubseqMinus();
    void handleSubseqPlus();
    void handleSubseqBarSelect(MidiControlId controlId);
    void handleNoteRangeMin(int midiValue);
    void handleNoteRangeMax(int midiValue);
    void handleSubdivision(int midiValue);
    void handleScaleNote(MidiControlId controlId, bool isOn);

    // --- parameterChanged helpers (split by param category) ---
    void handlePrimaryRowParam(const juce::String& id, bool isOn);
    void handleSecondaryRowParam(const juce::String& id, bool isOn);
    void handleBakeParam(const juce::String& id);
    void handlePresetCycleParam(const juce::String& id, bool isOn);
    void handleTransportParam(const juce::String& id, bool isOn);
    void handleClockParam(const juce::String& id, float newValue);
    void performShuffle();

    // --- processBlock helpers (split by responsibility) ---
    void drainVirtualKeyboard(juce::MidiBuffer& midiMessages, int numSamples);
    void handleNoteOffScheduling(juce::MidiBuffer& midiMessages, int numSamples);
    void processClockForBlock(int numSamples);
    void emitMidiClockPulses();
    void detectDawTransport();
    void tickSequencer(juce::MidiBuffer& midiMessages, int sampleOffsetInBlock, int blockSize);
    // The lock lanes for this block, with the steps it is about to play counted in: synth values
    // and CCs (sent at the last step's offset, just before its note).
    void processLocks(juce::MidiBuffer& midiMessages, int blockSize, int lastPulseOffset, int pulseCount);
    void emitCcModulations(juce::MidiBuffer& midiMessages,
                           const std::vector<StepModulationData>& mods,
                           juce::uint8& velocityOut,
                           int sampleOffsetInBlock);
    double computeCurrentDawBpm();
};
