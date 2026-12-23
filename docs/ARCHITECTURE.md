# Gambler — Developer Documentation

This document is the high-level guide to Gambler's architecture, information flow, and the decisions that shape the codebase. It is aimed at developers who need to understand where logic lives, how data moves, and what the common traps are. It is **not** a class-by-class API reference; follow the file links and read the headers for that.

For building, testing and using the app, see the [README](../README.md).

---

## 1. What Gambler Is

Gambler is a JUCE-based MIDI effect / sequencer. It generates MIDI notes from a 64-step sequence, where each step can hold 1–8 substeps. It runs as a standalone app and as a plugin (AU, VST3, CLAP on macOS; AUv3 on iPad). The core loop is: a clock ticks, the sequencer advances, and the app emits note-on/off events (plus optional CC/velocity modulations) on a configurable MIDI channel.

Key concepts:

- **Step / substep**: 64 top-level steps. Each step has 1–8 substeps that cycle when the step is triggered. Substeps are the actual playable notes.
- **Scale & ranges**: A global 12-note scale and up to three MIDI note ranges constrain which notes can sound. A chord held on MIDI input can stand in for the ranges. Quantization can be live (non-destructive) or baked into stored data.
- **Chance / Roll**: Each step has a chance (0–100%), rolled every time it comes round. While Roll is held, steps get random notes from the range, or rests, by the Roll odds.
- **Clock modes**: Internal clock, DAW-synced clock, or external MIDI clock.
- **MIDI Learn**: Map external CC or note messages to on-screen controls.
- **Presets**: Saved as XML in the user's app-data directory.

---

## 2. Architectural Layers

The code is organized into a few clear layers. Know them before you change anything.

```
┌─────────────────────────────────────────┐
│  UI Layer (message thread)              │
│  WebEditor (web view showing /web)      │
│    ↕ UiBridge (JSON events / actions)   │
│  [legacy: PluginEditor → JUCE comps]    │
├─────────────────────────────────────────┤
│  Application / Controller Layer         │
│  PluginProcessor                        │
│    - APVTS (DAW-visible parameters)     │
│    - InternalState (atomics)            │
│    - SequenceState (domain facade)      │
│    - Clock / DawSync / NoteOffScheduler │
│    - PresetManager / MidiLearnRegistry  │
├─────────────────────────────────────────┤
│  Domain Layer                           │
│  Sequence → Step → InternalState        │
│  ScaleQuantizer → Scale                 │
│  EdenGrowthPattern (legacy editor only) │
├─────────────────────────────────────────┤
│  JUCE / OS / iOS Native Layer           │
│  MidiOutput, MidiBuffer, FileChooser,   │
│  iOSNativeDialogs, ContentSharer...     │
└─────────────────────────────────────────┘
```

### 2.1 PluginProcessor is the controller

`PluginProcessor` owns every long-lived object and orchestrates the audio callback. It is the only place that touches all of:

- `APVTS` — DAW-automatable parameters.
- `InternalState` — non-automatable per-step data.
- `SequenceState` — the domain API that hides the APVTS/InternalState split.
- `Clock` / `DawSync` — timing.
- `NoteOffScheduler` — sample-accurate mono note-off timing.
- `PreviewMidiFifo` — UI-to-audio preview note queue.
- `PresetManager` / `MidiLearnRegistry` — user data.

Most new features will either start here or need to be wired through here.

### 2.2 State is split in two on purpose

This is the most important design decision in the app.

| Store | Owns | Why |
|-------|------|-----|
| **APVTS** | Global scale notes, clock mode/BPM/subdivision, sequence length, selected step, random/shift flags, output channel, user preferences, all mappable button triggers, note colours | Must be visible to the DAW for automation and plugin state recall. |
| **InternalState** | Per-step note data (64 × 8), substep lengths/current/selected indices, per-step modulations (7 slots), per-step chance (64) and the Roll odds, the legacy editor's chance grid, view window, current index | Too many parameters to expose as DAW automation lanes; also changes too fast during playback. ValueTree makes listener-based UI updates easy. |

`SequenceState` is the unified read/write API over both. UI code and most processor code should go through `SequenceState`, not directly to APVTS or InternalState.

**Why this split?** JUCE hosts impose limits on parameter counts and automation lanes. Exposing 64 steps × 8 substeps × multiple properties as parameters would be unwieldy and slow. APVTS holds the "small, automatable" surface; InternalState holds the "large, per-step" surface.

### 2.3 Domain objects are thin views

- `Sequence` holds no data. It reads from APVTS/InternalState and applies playback logic.
- `Step` is a lightweight view into one step of `InternalState`.
- `ScaleQuantizer` is a view over APVTS for scale/range state.

This means domain objects are cheap to construct but must not outlive the underlying stores.

---

## 3. Information Flow

### 3.1 Audio thread: `processBlock`

The audio callback is the heartbeat. It runs independently of the UI and must stay fast.

```
processBlock(buffer, midiMessages)
  ├─ drainVirtualKeyboard(midiMessages)       // standalone computer-keyboard input
  ├─ processMidiInput(midiMessages)           // learn, mappings, external clock
  ├─ midiMessages.clear()                     // we consume input, then generate output
  ├─ previewMidiFifo.drainInto(midiMessages)  // UI-triggered preview notes
  ├─ handleNoteOffScheduling(...)             // sample-accurate note-offs
  ├─ processClockForBlock(...)                // internal or DAW-sync pulses
  ├─ emitMidiClockPulses()                    // standalone MIDI clock out
  ├─ detectDawTransport()                     // auto-resume in DAW mode
  ├─ for each pulse offset:
  │    tickSequencer(midiMessages, offset, blockSize)
  └─ synth->process(settings, buffer, midiMessages)   // standalone only: plays this block's output
```

`tickSequencer` is where MIDI is actually produced:

1. Send an immediate note-off for the previous note (mono voice).
2. Call `SequenceState::tick()` → `Sequence::tick()`.
3. `Sequence::tick()` advances the current step and its substep, takes the stored quantized note (or, in random mode, a random note or a rest by the Roll odds), then rolls the step's chance; a miss is silent for that pass.
4. Emit selected CC modulations, then a note-on.
5. Schedule a future note-off after `noteLength × samplesPerStep`.
6. Fire `onSequenceTick` callback so the UI can repaint.

### 3.2 UI thread: actions and state pushes

With the web editor, user interactions follow this path:

```
web/js/app.js gesture
  └─ send(action, payload)                      // web/js/bridge.js
       └─ WebEditor → UiBridge::handleAction()  // message thread
            ├─ SequenceState setter (setStepNote, setLength, …)
            │    ├─ writes an APVTS parameter OR an InternalState property
            │    └─ InternalState notifies its listeners (UiBridge marks itself dirty)
            └─ or a PluginProcessor helper (preview MIDI, transport, presets)
UiBridge timer (60 Hz)
  └─ if dirty: build one `state` snapshot and push it to the page
```

The legacy JUCE editor does the same job with component callbacks wired in `ApplicationComponent`, which repaints from `handleAsyncUpdate()`.

### 3.3 Audio → UI notifications

The audio thread must not touch the UI directly. It uses `std::function` callbacks on `PluginProcessor`, which `UiBridge` sets to flip atomic flags; its timer turns those flags into events on the message thread:

| Callback | Fired when | What UiBridge does |
|----------|------------|------------|
| `onSequenceTick` | Sequencer advanced | sends a `tick` event. The full state goes out too only if the UI missed steps: pushing and drawing it every step is what made the GUI expensive |
| `onNoteOff` | Scheduled note-off emitted | sends `noteOff` (clears the key highlight) |
| `onMidiLearned` | A new MIDI mapping was learned | marks state dirty |
| `onPresetCycleUp/Down` | MIDI preset-cycle triggered | cycles presets on the message thread |
| `onPlayPauseTriggered` / `onStopTriggered` | Transport triggered by MIDI | marks state dirty |

They are `SharedCallback`s: setting, clearing and calling one is safe from any thread.

### 3.4 UI → Audio preview MIDI

When the user clicks a step or moves a note slider, the UI wants to hear the note immediately. In **standalone** mode, `PluginProcessor` has an open `juce::MidiOutput` and can send directly. In **plugin** mode, the UI cannot write to the audio `MidiBuffer`, so it pushes a preview event into `PreviewMidiFifo`. The next `processBlock` drains the FIFO into `midiMessages`.

### 3.5 State persistence

Full state is saved/loaded as XML with a root `<GamblerState>` element containing:

1. APVTS copy
2. InternalState
3. Clock settings
4. MIDI Learn mappings

This same XML format is used for both DAW plugin state (`getStateInformation` / `setStateInformation`) and user presets (`PresetManager`). Loading a preset keeps the current clock mode and restart setting.

---

## 4. Core Business Logic

### 4.1 Sequencer: `Sequence` / `Step`

`Sequence` is the playback engine. Its main entry point is `tick()`:

- Advances `currentIndex` modulo sequence length.
- Advances the active substep for that step.
- In random mode, rewrites the step's note: a random note with the Roll odds, otherwise a rest (`-1`).
- Rolls the step's chance; a miss returns `-1` for this pass but leaves the stored note alone.
- Returns the quantized note, or `-1` for a rest.

`Sequence::tickStep()` is the non-random path: it just advances the substep and quantizes the stored note.

`Step` exposes substeps as `note(0..7)`, `substepCount()`, `currentSubstep()`, `selectedSubstep()`. There is an important distinction:

- `currentSubstep` = which substep will play next when the step is triggered.
- `selectedSubstep` = which substep the user is currently editing in the UI.

The two were conflated in earlier versions and are now separate. Editing the note sliders writes to `selectedSubstep`; playback reads from `currentSubstep`.

### 4.2 Scale, range, and quantization

The global scale is a 12-bit chromatic mask stored in APVTS. Note ranges (1 to `ParamConstants::MAX_NOTE_RANGES`, currently 3) are stored in APVTS too; a note is allowed if it falls inside any range. `ScaleQuantizer` owns the range logic, including **range follow** (`RANGE_FOLLOW`: off / span / exact), where a chord held on MIDI input replaces the ranges while it is held.

`ScaleQuantizer` provides two operations:

- `quantize(note)` — snap a raw note to the nearest enabled scale degree and clamp to range. Used during playback.
- `bake(note)` — snap a note to the manual scale and ranges (never a held chord) before it is stored. A no-op unless Bake is active.

Gambler has two modes, set by the single **Bake** preference (`PREF_BAKE`; its ID is still `pref_destructive_scale` so saved sessions keep it):

- **Bake on**: notes are committed to the scale and ranges when they are written, and play as stored. Later scale or range changes don't move existing notes, only new ones (sweeping the range while Roll is on "records" into it). Turning Bake on commits every stored note (`Sequence::bakeAllExistingNotes()`), and the web UI keeps an undo point for that.
- **Bake off**: notes are stored raw and quantized as they play, so scale and range changes reshape the sequence live.

Bake is only *active* (`ScaleQuantizer::bakeActive()`) while Range Follows Chord is off: the chord is a live layer and must never rewrite stored notes. Turning Range Follows Chord off with Bake on commits the notes, like turning Bake on. Bake scale and Bake range used to be separate settings; old state with Bake range on loads with Bake on (`apvtsStateFromXml` in `PluginProcessor.cpp`), and old MIDI mappings to either toggle Bake.

**Chords and the scale.** With Latch off, or with Range Follows Chord on, a chord held on MIDI input replaces the scale with its pitch classes. The chord is temporary: once it is let go (releasing the keys with Latch off, or turning Latch off), the scale from before it comes back (`PluginProcessor::syncScaleToChord`). With Latch on and Range Follows Chord off, MIDI keys toggle scale notes instead; those are edits to the scale and stay.

### 4.3 Chance / Roll

Two numbers decide what plays, both stored in InternalState and saved with presets:

- **Step chance** (`step_X_chance`, 0–100, default 100): how often a step plays. `Sequence::tick()` rolls it every time the step comes round, Roll or not. A miss is silent for that pass only; the stored note stays. The web UI shows it as the bar along the bottom of each pad. Nudge, Duplicate and Shuffle carry it with the step's notes; Clear page and Clear all reset it to 100; undo restores it.
- **Roll odds** (`roll_percent`, 0–100, default 100; the `probPercent` the UI shows): while Roll is held, the share of rolled steps that get a note rather than a rest. It is a plain coin flip per step.

In **random mode** (Roll), the step first gets a new note: a random note from the range with the Roll odds, baked (if Bake is active), stored, and played through `quantize()` exactly as every later pass plays it; otherwise a rest is stored. The step's chance is then rolled as usual.

The dice (`Sequence::rolls`) are a small `minstd_rand` owned by `Sequence` and only rolled on the audio thread; `seedRandom()` makes them repeatable in tests. `lastPlayedNote()` reports what the last tick actually sent, which the UI's `tick` event uses.

**History.** Until 1.0.x, chance was a single 8×8 / 4×4 / 2×2 "Eden growth" grid (`EdenGrowthPattern`, the `prob_X` bools) that only mattered while Roll was held. `InternalState::setState()` migrates old saves: every step gets 100% chance and the grid's share of "on" cells becomes the Roll odds, so old sessions play the same. The grid and `EdenGrowthPattern` are still compiled for the legacy JUCE editor (and its snapshot tests); playback ignores them.

### 4.4 Clock

`Clock` has three modes:

1. **INTERNAL** — counts samples using `InternalClock`. BPM and subdivision are user-controlled.
2. **DAW_SYNC** — receives PPQ position from `AudioPlayHead` via `DawSync`. The DAW is the master.
3. **EXTERNAL_MIDI_CLOCK** — counts incoming `0xF8` MIDI clock pulses and responds to Start/Stop/Continue.

`Clock` accumulates "pulses" (sub-block sample offsets) in `pendingPulseOffsets`. `processBlock` drains them and ticks the sequencer once per pulse.

`DawSync` is the subtle part. It:

- Takes the host's PPQ as where the block being rendered **starts**, and emits every pulse inside the block at its exact sample, including one right at the start (so the downbeat sounds when you press play).
- Judges whether playback is continuous against where the previous block **ended**. Hosts cut buffers into blocks of any size, so never compare one block's length with a position change that covers another block.
- After a jump (loop, seek, pressing play) carries on from the new position, without catching up on what was skipped.
- Plays a loop that wraps inside a block up to its end and on from its start, when the host reports its loop points.
- Measures the tempo from the PPQ if the host doesn't report BPM.

It follows the host's *clock*, not its position: whatever bar the host starts from, the sequence starts at step 1, or carries on from the step it stopped on with *Restart from step 1 when the host plays* off (`PREF_RESTART_ON_PLAY`, handled in `detectDawTransport`). Loops and seeks while playing never restart it.

### 4.5 Note-off scheduling

Gambler is mono: only one sequencer note can sound at a time. `NoteOffScheduler` manages this:

- `lastPlayedNote` tracks the currently sounding note.
- `sendImmediateNoteOff()` cancels any scheduled note-off and emits one now (used when the next step triggers).
- `scheduleNoteOff()` sets a future sample-accurate note-off based on the `noteLength` preference.
- `processScheduledNoteOff()` is called once per `processBlock` and emits the note-off if its sample time falls inside the block.

The preview path has a separate `sendPreviewNoteOff()` that either sends directly (standalone) or pushes into `PreviewMidiFifo` (plugin).

### 4.6 Modulations

Each step has 7 modulation slots. A slot can be:

- **Velocity** — overrides the default velocity (100).
- **CC** — emits a controller event at the same sample offset as the note-on.

Only slots marked `selected` are emitted. Modulation data lives in `InternalState`.

### 4.7 MIDI Learn

`MidiLearnRegistry` maps incoming MIDI messages (CC or Note) to a `MidiControlId`. The UI can enter "learn mode"; the next CC or note message is captured and assigned to the waiting control.

When a mapped message arrives in `processMidiInput`, `handleMidiMapping()` dispatches it. Many controls are handled by setting APVTS parameters (which then go through `parameterChanged()`), while continuous controls like note/octave/range update `SequenceState` directly.

The shift-aware buttons use `SEQ_IS_SHIFT` to decide whether to trigger the primary or secondary action.

### 4.8 Presets

`PresetManager` reads/writes XML files in the user's application-data directory (`~/Library/Application Support/Gambler/Presets` on macOS). Presets are the same `<GamblerState>` XML used for DAW state.

Loading a preset calls `PluginProcessor::loadStateFromXml()`, which replaces APVTS and InternalState. Because APVTS replacement fires `parameterChanged()`, clock settings are automatically applied to the `Clock` object.

The synth's settings are APVTS parameters, so they're in the saved session and in preset files, but loading a sequence preset keeps the synth exactly as it is (its on/off switch is an app setting, and its sound belongs to synth patches). Synth patches are their own files: `<SynthPatch>` XML with every synth parameter but `synth_on`, in `Synth Patches/` next to `Presets/`, managed by a second `PresetManager` (`PluginProcessor::getSynthPatches()`, `getSynthPatchXml()`, `applySynthPatch()`).

### 4.9 Built-in synth (standalone only)

`source/synth/` is a small subtractive synth that plays exactly what Gambler sends out, so the standalone makes sound without another instrument.

- **Voice** (`SynthVoice`): two complex oscillators (`PlaitsOscillator`, wrapping the Plaits DSP code in `third_party/mutable`), a driven 24 dB zero-delay-feedback ladder low-pass (`LadderFilter`) whose cutoff the filter envelope moves every sample, and an amp envelope. Both envelopes are `AnalogEnvelope`: RC-style curves (attack overshoots its target, decay and release fall exponentially, times are to 99% of the way). JUCE's `ADSR` and `dsp::LadderFilter` aren't used: the ADSR recomputes its release rate from the sustain level whenever its settings are set (so with sustain at 0 a note stops dead), and the ladder glides every cutoff change over a fixed 50 ms, which blunts fast envelopes.
- **Engine** (`SynthEngine`): voice modes mono (default), legato and overlap (4 voices); a late note-off for an older note never cuts the current one. Everything runs at 48 kHz, Plaits' native rate, in 12-sample blocks. The effects stop running after 8 seconds in which nothing, echoes and reverb included, was above -120 dB (`SynthFx::isAsleep`). The output is resampled to the device rate (`WindowedSincInterpolator`), or copied straight through at 48 kHz. Events land on the 12-sample block that renders them.
- **Effects** (`fx/SynthFx`): delay -> widener -> reverb, in the 48 kHz domain before the resampler; they take the voices' mono sum and make it stereo. `TempoDelay` syncs to Gambler's tempo (the host's in DAW sync, else the clock's BPM, passed in as `SynthSettings::bpm`), darkens each repeat through its Tone low-pass and has a ping-pong style. `Widener` delays one side by up to 200 ms. The reverb section is a low cut and pre-delay in front of one of two reverb types: Drift is CloudSeedCore (`third_party/cloudseed`, buffers resized for 48 kHz, about 18 MB), Abyss is a port of Airwindows Galactic (`fx/GalacticReverb`, about 1 MB). Changing Size glides each delay line to its new length (two 0.25 s smoothing stages, so the tail bends in pitch for a moment instead of clicking; the test "Turning reverb Size while it rings glides without clicks" guards it). Both use the same size/decay/tone/modulation controls and their levels are matched (`SynthFx::kCloudGain`/`kGalacticGain`, measured by the hidden `[.synth-reverb-level]` test). Only the selected type runs; switching clears the one switched to. Every effect's mix keeps the dry signal at full level up to 50%, so 100% is the effect alone. Switching the synth off clears every tail.
- **Oscillator setup**: the Plaits trigger is patched (note-ons excite the plucked, struck and spoken models; legato doesn't retrigger), and its low-pass gate is held fully open so our envelopes shape the sound. Its internal decay envelope only reaches pitch, timbre and morph through modulation amounts we keep at zero. Plaits tunes against its hardware clock (47872.34 Hz), so `PlaitsOscillator` corrects the pitch for a true 48 kHz.
- **Parameters** (`SynthParams.h`): APVTS parameters that only the standalone's layout includes. `SynthParams::Reader` keeps the raw atomics and copies them into a plain `SynthSettings` once per block. The UI gets the list from `SynthParams::uiLayout()` through the bridge (`state.synth`, actions `setSynthParam` and the `*SynthPatch` ones).
- **Page** (`web/`, `drawSynth` in `app.js`): the Synth view swaps the upper area for a header (power, patches, tabs, voice mode) over three tabs (Osc, Filter & Amp, FX), each two rows of cards in note colours. Which control goes on which card is the `SYNTH_TABS` table. Nothing scrolls: knobs size to the row; under ~780 px tall the synth takes the pads' place, under ~520 px everything below the header.
- **LFOs and mod matrix** (`SynthMod.h`): 3 LFOs (7 shapes; synced to a note value at Gambler's tempo, or free in Hz; free-running or restarting on each new note, not on legato glides; synced ones restart when the sequencer starts) and 8 rows of "LFO -> target, amount". It runs once per 12-sample engine block on a copy of the settings, so the APVTS values (what the knobs show) never move. Targets are `SynthParams::modTargets()`, moved in their 0..1 normalised range and clamped; the list is append-only because a row stores its target's position (patches also store the target's ID, so an old patch still finds it). LFO outputs are slewed over ~2 ms so square and S&H steps don't click. The UI shows it on the Synth page's Mod tab; a knob an LFO moves gets a small square in that LFO's colour.
- **A/B scene slider** (`SynthScene.h`, `SynthParams::morph`): scene A is the parameters themselves; scene B is stored as differences (`SynthScene`: one atomic value per `uiLayout()` entry, or "same as A", marked with the largest float, not NaN, because Release builds use `-Ofast`). The slider is the `scene_pos` parameter, in the main layout (`Params.h`, version hint 2) since the sequence has scenes too. Each block the processor reads A and, when B changes anything, B (`Reader::readB`); the engine mixes them at the slider: the mod targets, LFO free rates and phases and mod amounts glide in their normalised range, everything else (models, octaves, choices, LFO shapes, mod routing) switches at halfway, and both ends are exact. The LFOs then run on the mix; a mod row on "Scene" moves the slider and the mix is redone each engine block. Capturing B is apart from the slider: the B button toggles `Sequence`'s `editingB` flag (`editScene`, not saved); while it's on the UI shows B's values and `setSynthParam` writes B (a value equal to A's, or `clearSynthSceneValue`, clears it). MIDI learn and host automation always move A. Scene B is in the session (`SynthSceneB`) and in synth patches (`SceneB`); the slider's position is in neither a patch nor a sequence preset.
- **The sequence's scene B** (`InternalState`: `b_`-prefixed properties next to A's, e.g. `b_step_3_note_0`, `b_step_3_chance`, `b_roll_percent`; no property means "same as A"). Being in the same ValueTree, it goes into sequence presets, the session and nothing else needs to know. `Step` has a `View`: `A`, `B` (B's values where set, else A's; writes go to B and clear when equal to A) and `Heard` (B's notes where the slider is at B; writes change whichever note that is). `Sequence::tick` plays the heard notes (switching at 0.5), mixes chance and the Roll odds between A and B, and Roll's rolled notes replace the heard note. Edits from the UI go through `editStep` (B while capturing, else `Heard`); nudge, shuffle, duplicate, cycle slots and undo move `Step::Data` (both scenes) so B stays with its step. Cycle length is shared. MIDI learn: `scene` (the slider) and `scene-b` (capture on/off).
- **Off by default**: with `synth_on` off, `process()` adds nothing and lets go of any notes; switching it off also clears the effects.
- **Licence**: Plaits and the parts of stmlib it needs are MIT (Emilie Gillet); CloudSeedCore is MIT (Ghost Note Audio); Galactic is MIT (Chris Johnson, airwindows). No GPL code: the App Store build can't carry it. Nothing in the app or listing uses the original module's name; the models have our own names. `third_party/mutable/README.md` records where the code came from.

### 4.10 Lock lanes (the Locks page)

Up to 8 lanes, each a line that moves one target as the sequence plays: a synth parameter (any `SynthParams::modTargets()` entry but Scene; standalone only) or a MIDI CC on the output channel (every format). Each lane has its own length (1-32 steps) and loops on its own count of sequencer steps since the start (`Sequence::tickCount()`), so lanes of different lengths drift against the melody. The line is 8 cells per step, 0..1 of the target's range (the knob's normalised range, or CC 0..127); it glides between cells, or with Snap holds each step's first value.

- **Storage** (`LockModel.h`, message thread): plain `lock_` properties in InternalState (`lock_count`, `lock_write`, `lock_<i>_target` "synth:<id>" / "cc:<n>", `_length`, `_snap`, `_on`, `_linked`, `_min`, `_max`, `_cells`: 2 characters a cell, 12 bits). So sequence presets and the session carry the lanes, and older presets (which have none) clear them. A synth lane in a plugin is kept but does nothing (`live: false` in the UI).
- **Audio side** (`Locks.h`, `Locks::Engine`): the model publishes a full copy through a triple buffer after every change (and `reload()` after a preset or session loads). `PluginProcessor::processLocks` runs once per block before the block's steps play, with those steps counted in, so a step's CC goes out just before its note-on (at the last step's offset). CCs are sent only when their value changes. Synth values go to `SynthEngine::setLocks`; `SynthMod` puts the locked value in place of the knob (and the scene mix), glides changes over ~3 ms, and the LFO rows then move it. Two lanes on one target: the upper one wins.
- **Recording**: while Roll is held (playing), each linked lane (`linked`, the dice "Roll" chip) records a new random line (`Locks::randomLine`: a walk, ramps or spikes inside the lane's range; held values per step with Snap). Each cell the playhead passes moves `write` of the way to it (the "Roll writes" All / Half / A bit setting); after a whole pass the next line starts, so holding Roll keeps the lane changing, as Roll does with notes. The audio thread writes into its own copy and queues the writes (`Engine::takeWrites`); `UiBridge::flush` stores them through `LockModel::sync()` (so, like Roll's notes, they're stored once the editor has been opened). The line being recorded towards is in the UI state as `ghost` and drawn dashed.
- **UI**: the Locks tab takes the upper area (`drawLocks` in `app.js`); it keeps the actions row in short windows because Roll records into the lanes. Drawing sends `drawLock` with the changed cells; the playhead is moved on between `tick` events from `lockStep`.

---

## 5. UI Architecture

The editor is a web page. `GAMBLER_WEB_UI=1` (set in `CMakeLists.txt`) selects it; `0` builds the original JUCE component editor instead.

- `WebEditor` (`source/web/`) — the plugin window. One `juce::WebBrowserComponent` that serves the files in `/web` from `BinaryData`, forwards UI actions to the bridge and bridge events to the page, and owns the native dialogs the page can't show (MIDI export).
- `UiBridge` (`source/bridge/`) — the only seam between engine and UI. It pushes a coalesced `state` snapshot after anything changes, plus `tick`, `noteOff` and `toast` events, and turns incoming actions (`setNote`, `setRange`, `randomize`, …) into `SequenceState` / APVTS calls. Everything runs on the message thread; the audio thread only sets atomic flags that a bridge timer picks up.
- `web/` — `index.html`, `css/style.css` and `js/`: `app.js` (rendering and gestures), `bridge.js` (the message contract, documented at the top of the file) and `mock-engine.js` (a JavaScript stand-in for the engine, so the UI runs in a plain browser).
- `web/js/platform.js` decides once whether the UI is on `touch` or `desktop`. `WebEditor` passes the answer in as JUCE initialisation data; a browser uses `?platform=` or its main pointer. Mouse, wheel, keyboard and hover behaviour goes in `js/desktop.js` and `css/desktop.css`, which do nothing on touch. Gestures both share stay in `app.js` and read their thresholds from `platform.feel`. This is about input, not layout: layout depends only on window size (media queries in `style.css`), and a narrow portrait window gets the phone layout (`isPhone()` in `app.js`) on any device.

**Phone layout.** In portrait up to 560px wide (`phoneMQ` in `app.js`), the page gets `body.is-phone` and a layout of its own: one page at a time (`body.phone-steps` / `-scale` / `-melody` / `-synth` / `-locks`, remembered as `gambler.phonePage`) under a tab bar, with Roll and Undo moved into a thumb row above it (`placeForPhone`). The upper area's wrappers become `display: contents`, so each panel is a row the page shows or hides (the phone section at the end of `style.css`). A phone page holds 16 steps: `ui.page` still counts 8-step pages and stays even, and Clear page sends `clear {scope: 'steps', from, count: 16}`. Everything else (the iPad and desktop layouts) is unchanged by it.

**Melody zoom and Chaos.** Both live in `app.js` only. The roll's Zoom (`gambler.rollZoom`, on by default on a phone) shows the `padsPerPage()` steps from `ui.page`, so it follows the pads, the page strip along the top and Follow. Chaos (the More menu) is a batch of existing actions (`setSynthParam` with real values in playable ranges, `setLockLane`, `rollLockLane`, `addLockLane`); its undo, offered in the toast, sends the snapshot back (every synth param's norm; the lanes' settings and cells through `drawLock`, removing lanes it added). No engine or contract change.

The web files are embedded with `juce_add_binary_data` (`cmake/Assets.cmake`). BinaryData flattens directories, so every file name under `web/` must be unique.

### Legacy JUCE editor

`source/ui/` holds the original component editor (`PluginEditor` → `ApplicationComponent` → `MainScreenComponent` / `SettingsScreenComponent`). It is still compiled and is what the visual snapshot tests (`tests/VisualSnapshotTests.cpp`, goldens in `tests/snapshots/`) render, but it is not what users see when `GAMBLER_WEB_UI=1`.

---

## 6. Platform Differences

### 6.1 Standalone vs plugin

In **standalone** mode:

- Clock defaults to INTERNAL and starts automatically.
- `PluginProcessor` opens the first available `juce::MidiOutput` device.
- MIDI clock output can be enabled in settings to send `0xF8` to all devices.
- File export uses `FileChooser::launchAsync`.
- The processor has a stereo output and the built-in synth (section 4.9). `PluginProcessor::makeBuses()` decides this per instance from `PluginHostType::getPluginLoadedAs()`, so the plugin formats stay MIDI effects with no audio buses, exactly as shipped.
- On iOS, background audio is on, so the sequencer, MIDI out and synth keep running when you switch apps or lock the screen.

In **plugin** mode:

- Clock defaults to DAW_SYNC.
- MIDI is written to the `juce::MidiBuffer` provided by the host.
- Preview notes go through `PreviewMidiFifo` because there is no direct MIDI output.

### 6.2 iOS / AUv3

- AUv3 cannot present top-level windows. File export on iOS uses native share sheets (`iOSNativeDialogs`, `ContentSharer`) rather than `FileChooser`.
- Popup menus and dropdowns have platform-specific workarounds in `PlatformUtils`.
- iOS assertions are disabled in release builds (`JUCE_DISABLE_ASSERTIONS=1`).
- Standalone app installation also registers the AUv3 extension on the device.

The iOS build is iPad-only for now (`TARGETED_DEVICE_FAMILY "2"`). See the README for build steps.

---

## 7. Gotchas & Important Caveats

These are the things most likely to bite you.

### 7.1 InternalState is shared by the audio and message threads

Automation, MIDI and playback change steps on the audio thread while the UI edits them and presets load. So every value in `InternalState` is an atomic int (`InternalState::Slot`), and getting or setting one takes no lock and allocates nothing (setting one also calls the listeners, behind a lock that is only contended while an editor opens or closes). To add per-step data, add a slot and name it in `InternalState::slots()`; saving, loading and defaults follow from that.

- Each value is safe on its own, but an edit of many is not one step: a nudge that meets a preset load can leave some of the old steps in the new preset.
- The `lock_` properties (section 4) and `getState`/`setState` are for the message thread only.
- `MidiLearnRegistry`'s mappings are behind a lock, and the processor's callbacks are `SharedCallback`s.

`tests/ThreadSafetyTests.cpp` runs both threads against each other. Run it under ThreadSanitizer after changing any of this; the command is at the top of the file.

### 7.2 There is no command queue anymore

Older docs mention a `ProcessorCommandQueue` pattern. That has been removed. The UI now writes directly into APVTS and InternalState. Single values in both are atomic (7.1). Keep mutations small and avoid iterating the whole sequence in the audio callback.

### 7.3 Random-mode note writes cross the audio→message boundary

When `Roll` is on, the audio thread generates random notes and wants to store them. It does not write directly to `InternalState`; it pushes them into a lock-free `pendingNoteBuffer`. A `UiBridge` timer on the message thread drains it via `SequenceState::applyPendingNoteWrites()`, so notes are stored even while no editor is open. If the message thread stalls, pending writes accumulate and may be dropped when the ring buffer fills.

### 7.4 `processBlock` consumes incoming MIDI

The processor clears `midiMessages` after `processMidiInput()`. Input MIDI is used only for MIDI learn, external clock, and the virtual keyboard. It is **not** passed through to the output.

### 7.5 Note-offs are mono and scheduled

Only one scheduled note-off exists at a time. A new step trigger sends an immediate note-off for `lastPlayedNote` and schedules a new one. Long note lengths (> 1.0) are allowed and will produce overlapping note-ons, but the scheduler only tracks one note-off, so very long gates combined with fast sequences may behave unexpectedly.

### 7.6 DAW sync jump detection is heuristic

`DawSync` treats a block that starts within 0.02 quarter notes of the last one's end as continuous playback, and anything else as a jump. Hosts that lie about BPM or report very jittery PPQ can still cause missed or extra ticks. After changing it, run the built VST3 or AU through `../PluginTestHost` (a separate small project next to this repo), which plays it split blocks, loops, seeks and tempo ramps and checks every note's timing.

### 7.7 Clock mode param and `Clock` object must agree

The clock mode is stored in APVTS (`CLOCK_MODE`) and mirrored in the `Clock` object. `PluginProcessor::handleClockParam()` updates `Clock` when the param changes. The settings UI changes the param, not the clock directly. If you bypass `parameterChanged()` when setting clock mode, the two will diverge.

### 7.8 Preset loading happens on the message thread

`loadStateFromXml()` replaces APVTS and InternalState. This is intended to be called from the message thread (UI preset load). It is not safe to call from `processBlock`.

### 7.9 Preview MIDI ownership

`triggerStepMidi()` and `triggerCurrentStepMidi()` both write to `lastPlayedNote` and the preview path. Holding a step button down while moving a slider can race on `lastPlayedNote`. The code tries to cancel the slider gate timer when a step is pressed, but be cautious when adding new preview entry points.

### 7.10 Scale/range changes can invalidate stored notes

If you disable scale degrees or shrink the range, stored notes may no longer quantize to anything. `ScaleQuantizer::quantize()` returns `-1` in that case, producing a rest. With Bake on, existing notes keep playing as stored; with Bake off they are re-quantized live.

---

## 8. Where to Start When Working on...

| Task | Start here |
|------|------------|
| **Add a new parameter** | `source/data/Params.h` (add ID + layout), then `source/backend/SequenceState.h` and the UI component. |
| **Change playback behavior** | `source/backend/Sequence.h` (`tick`, `tickStep`), then `source/PluginProcessor.cpp` (`tickSequencer`). |
| **Change clock / sync** | `source/backend/Clock.h`, `source/backend/DawSync.h`, `source/PluginProcessor.cpp` (`handleClockParam`, `processClockForBlock`). |
| **Change scale / quantization** | `source/backend/ScaleQuantizer.h`, `source/backend/Scale.h`. |
| **Change chance / Roll** | `source/backend/Sequence.h` (`tick`, `rolls`), `source/backend/InternalState.cpp` (storage and the old-grid migration), `source/bridge/UiBridge.cpp` (`setChance`, `setProbPercent`). |
| **Add / wire a UI control** | `web/index.html` + `web/js/app.js` for the control, a new action in the contract at the top of `web/js/bridge.js`, then handle it in `source/bridge/UiBridge.cpp` (and in `web/js/mock-engine.js` so the browser preview keeps working). |
| **Add a preset field** | Ensure it lives in APVTS or InternalState; `getStateAsXml` / `loadStateFromXml` / `getStateInformation` / `setStateInformation` already save both stores. |
| **Add MIDI learn support** | `source/backend/MidiLearnRegistry/`, `source/backend/MidiMapping/`, and `handleMidiMapping()` in `PluginProcessor.cpp`. |
| **Change the lock lanes** | `source/backend/Locks.h` (evaluation, random lines, recording, audio side), `source/backend/LockModel.h` (storage, actions), `PluginProcessor::processLocks`, `SynthMod::setLocks`, `drawLocks` in `web/js/app.js`. Tests in `tests/LocksTests.cpp`. |
| **Change the built-in synth** | `source/synth/` (`SynthEngine` for voices and modes, `SynthVoice` for the sound, `SynthParams.h` for parameters and their UI list). Tests in `tests/SynthTests.cpp`; CPU check with a Release build: `./Tests "[.synth-cpu]"`. |
| **Add tests** | `tests/` uses Catch2. Add cases that exercise `SequenceState`, `Sequence`, `DawSync`, or `ScaleQuantizer`. |

---

## 9. Build & Test Quick Reference

```bash
# Configure and build standalone (macOS/Linux)
cmake -B build -G Ninja
cmake --build build --target Gambler2_Standalone

# Run tests
cmake --build build --target Tests
./build/Tests

# CPU use of the engine ([cpu]) and the GUI ([gui], opens a window); see benchmarks/CpuUse.mm
cmake -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target Benchmarks && ./build-release/Benchmarks "[cpu]"

# iPad (see the README for signing)
./build-ios.sh -s
```

Key CMake targets: `Gambler2_Standalone`, `Gambler2_VST3`, `Gambler2_AU`, `Gambler2_CLAP`, `Gambler2_AUv3`, `Tests`, `Benchmarks`.

---

## 10. Related Documentation

- [`README.md`](../README.md) — features, how to use the app, building and testing.
- [`web/js/bridge.js`](../web/js/bridge.js) — the UI ⇄ engine message contract.

If you are trying to understand a specific algorithm, read the header files linked above. This document is the map; the headers are the territory.
