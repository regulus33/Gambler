// Bridge: the single seam between the UI and whatever runs the sequencer.
// Inside the plugin that is the JUCE WebBrowserComponent backend; in a plain
// browser it is the mock engine. The UI never talks to either directly.
//
// ---------------------------------------------------------------- CONTRACT
// Engine -> UI events
//   state  full snapshot, pushed (coalesced) after anything changes:
//     length, selectedStep, currentStep, transport ('stopped'|'playing'|'paused'), roll
//     steps[64]   { count, cur, sel, chance, chanceB?, notes[8], nb[8]? }  notes are quantized for display, -1 = rest
//                 chance 0..100: how often the step plays, rolled every time it comes round
//                 notes: scene B's while capturing B, else as heard (B's where the slider is at B and B has
//                 them); nb: which notes scene B changes (only when it changes any). chance is A's; chanceB
//                 is B's, where it differs.
//     scene       { pos 0..1 (the A/B slider), editing 'A'|'B' ('B': capturing into scene B), changes (how
//                 many values B changes, sequence and synth), synthChanges (the synth's share) }
//     scale[12]   bool per pitch class;  latch, bake
//     ranges[1..3] { min, max } MIDI notes; a note is allowed if it is inside any range
//     rangeFollow 0 off | 1 span | 2 exact;  chord[] the MIDI chord in use (empty if none)
//     allowed[]   every note editing and Roll can land on right now (melody grid rows)
//     probPercent while Roll is held, the % of steps that get a new note rather than a rest (A's);
//                 probPercentB: B's, where it differs
//     colours[12] '#rrggbb'
//     bpm, subdivision (0..3), clockMode (0 internal, 1 host, 2 MIDI clock)
//     channel, noteLength, previewNotes, followStep
//     restartOnPlay  host clock: play in the host starts from step 1 (else it carries on where it stopped)
//     presets[] names, presetName
//     learn       { active, selected, mappings: { controlId: 'CC 21' } }
//     canUndo
//     synth       null where there's no built-in synth (the plugin formats), else
//                 { on, patch (name of the loaded synth patch, or ''), patches[] names,
//                   params[] { id, group, label, norm 0..1, def (default norm), value (real units), text, choices[]? },
//                   modTargets[] { id, label }: what a mod row can move (row target value n = modTargets[n - 1]) }
//                 A param's norm/value/text are the edited scene's (B while capturing B); a param scene B
//                 changes also has a, b: each scene's norm.
//     locks       the lock lanes: { lanes[], write (0.05..1: how much of a new line Roll writes per pass),
//                 max (lanes), maxSteps, cellsPerStep, synthTargets (false in the plugins: CCs only) }
//                 lane { uid, target ('synth:<param id>' | 'cc:<number>'), length (steps), snap, on, linked
//                 (Roll records into it), min, max (range of random lines, 0..1), cells (maxSteps x
//                 cellsPerStep values, 2 chars each, 12 bits: see decodeCells in app.js), live (false: a
//                 synth target in a plugin), ghost? (while recording: the line it's recording towards) }
//     lockStep    the lanes' step count since the sequencer started (-1 before); a lane is at lockStep % length
//   tick   { step, sub, note, lockStep }  once per sequencer step (note -1: a rest, or the step's chance said no)
//   noteOff  the sounding note ended (clears the key highlight)
//   toast  string
//
// UI -> engine actions: send(action, payload)
//   selectStep {step, audition}      selectSub {step, sub, audition}   jumpTo {step}
//   shiftNote {step, sub, delta}     delta in scale degrees, staying inside the note ranges
//   setNote {step, sub, note, undo}  absolute pitch (-1 = rest); undo: true on the first change of a gesture
//   addSub {step}                    removeSub {step, sub}
//   setLength {length}               roll {on}     setPage {page}  (which 8 steps are visible)
//   nudge {dir}  duplicate  shuffle  randomize {scope}  clear {scope}  undo
//                                    scope: 'step' | 'page' (clear only) | 'all'
//                                    clear also takes scope 'steps' with {from, count}: those steps (the phone's 16-step page)
//   setScaleNote {pc, on}            setRange {index, min, max}  addRange  removeRange {index}
//   setProbPercent {percent}         setChance {step, chance, undo}  undo: true on the first change of a gesture
//                                    While capturing B, notes, chance and the Roll odds change scene B (setNote,
//                                    shiftNote, randomize, clear too). Otherwise a note edit changes the note
//                                    on screen (B's where the slider is at B and B has one).
//   setScenePos {pos}                the A/B slider, 0..1
//   editScene {scene}                'B': capture into scene B; 'A': stop (the slider stays put)
//   clearSceneB                      all of scene B (sequence and synth) back to "the same as A"
//   playPause  stop
//   setParam {id, value}             ids: bpm subdivision clockMode channel noteLength
//                                         previewNotes followStep restartOnPlay latch bake rangeFollow
//   setColour {pc, colour}           resetColours
//   savePreset {name}  loadPreset {name}  deletePreset {name}  cyclePreset {dir}
//   learnToggle  learnSelect {id}  learnClear {id}
//   exportMidi
//   setSynthParam {id, norm} or {id, value}   norm 0..1 (sliders); value in real units (a choice index,
//                                    an octave, synth_on 0/1). Ids come from state.synth.params, plus synth_on.
//                                    While capturing B a synth setting changes scene B only.
//   clearSynthSceneValue {id}        that setting back to "the same as A" in scene B
//   clearSynthSceneB                 the synth's scene B back to "the same as A"
//   saveSynthPatch {name}  loadSynthPatch {name}  deleteSynthPatch {name}  cycleSynthPatch {dir}
//                                    the synth's sound on its own (every synth param but synth_on, and
//                                    scene B; not the slider), separate from the sequence presets
//   addLockLane {target?}            a lane with a random target (or the one given) and a random line; 8 at most
//   removeLockLane {uid}  rollLockLane {uid} (a new random line now)
//   setLockLane {uid, target?, length?, snap?, on?, linked?, min?, max?}
//   drawLock {uid, from, values[]}  cells from `from` on (0..1)
//   setLockWrite {amount}            how much of the new line Roll writes on each pass (1 = all)
//   reportBug                       opens a pre-filled GitHub issue (an AUv3 copies the link and toasts instead)
//   midiChord {notes}               mock engine only: stands in for a chord held on MIDI input
// -------------------------------------------------------------------------
(function () {
  'use strict';
  const G = (window.Gambler = window.Gambler || {});

  const handlers = { state: [], tick: [], noteOff: [], toast: [] };
  const emit = (type, data) => (handlers[type] || []).forEach((fn) => fn(data));

  const native = window.__JUCE__ && window.__JUCE__.backend;
  let send;
  let ready; // called by the UI once its handlers are registered; triggers the first state push

  if (native) {
    Object.keys(handlers).forEach((type) => native.addEventListener(type, (data) => emit(type, data)));
    send = (action, payload) => native.emitEvent('action', { action, payload: payload || {} });
    ready = () => send('ready');
  } else {
    const engine = G.createMockEngine();
    send = engine.dispatch;
    ready = () => engine.on(emit);
  }

  G.bridge = {
    isMock: !native,
    on: (type, fn) => handlers[type].push(fn),
    send,
    ready,
  };
})();
