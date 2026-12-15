// Bridge: the single seam between the UI and whatever runs the sequencer.
// Inside the plugin that is the JUCE WebBrowserComponent backend; in a plain
// browser it is the mock engine. The UI never talks to either directly.
//
// ---------------------------------------------------------------- CONTRACT
// Engine -> UI events
//   state  full snapshot, pushed (coalesced) after anything changes:
//     length, selectedStep, currentStep, transport ('stopped'|'playing'|'paused'), roll
//     steps[64]   { count, cur, sel, chance, notes[8] }  notes are quantized for display, -1 = rest
//                 chance 0..100: how often the step plays, rolled every time it comes round
//     scale[12]   bool per pitch class;  latch, bake
//     ranges[1..3] { min, max } MIDI notes; a note is allowed if it is inside any range
//     rangeFollow 0 off | 1 span | 2 exact;  chord[] the MIDI chord in use (empty if none)
//     allowed[]   every note editing and Roll can land on right now (melody grid rows)
//     probPercent while Roll is held, the % of steps that get a new note rather than a rest
//     colours[12] '#rrggbb'
//     bpm, subdivision (0..3), clockMode (0 internal, 1 host, 2 MIDI clock)
//     channel, noteLength, previewNotes, followStep
//     presets[] names, presetName
//     learn       { active, selected, mappings: { controlId: 'CC 21' } }
//     canUndo
//     synth       null where there's no built-in synth (the plugin formats), else
//                 { on, patch (name of the loaded synth patch, or ''), patches[] names,
//                   params[] { id, group, label, norm 0..1, def (default norm), value (real units), text, choices[]? },
//                   modTargets[] { id, label }: what a mod row can move (row target value n = modTargets[n - 1]),
//                   scene { pos 0..1 (the A/B slider), editing 'A'|'B' (the scene the knobs show and setSynthParam
//                   changes; picked with editSynthScene, apart from the slider), changes (how many settings B changes) } }
//                 A param scene B changes also has a, b: each scene's norm.
//   tick   { step, sub, note }  once per sequencer step (note -1: a rest, or the step's chance said no)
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
//   setScaleNote {pc, on}            setRange {index, min, max}  addRange  removeRange {index}
//   setProbPercent {percent}         setChance {step, chance, undo}  undo: true on the first change of a gesture
//   playPause  stop
//   setParam {id, value}             ids: bpm subdivision clockMode channel noteLength
//                                         previewNotes followStep latch bake rangeFollow
//   setColour {pc, colour}           resetColours
//   savePreset {name}  loadPreset {name}  deletePreset {name}  cyclePreset {dir}
//   learnToggle  learnSelect {id}  learnClear {id}
//   exportMidi
//   setSynthParam {id, norm} or {id, value}   norm 0..1 (sliders); value in real units (a choice index,
//                                    an octave, synth_on 0/1). Ids come from state.synth.params, plus synth_on and scene_pos.
//                                    While editing B a synth setting changes scene B only.
//   editSynthScene {scene}           'B': capture into scene B (the knobs show and change B); 'A': stop (the slider stays put)
//   clearSynthSceneValue {id}        that setting back to "the same as A" in scene B
//   clearSynthSceneB                 scene B back to "the same as A"
//   saveSynthPatch {name}  loadSynthPatch {name}  deleteSynthPatch {name}  cycleSynthPatch {dir}
//                                    the synth's sound on its own (every synth param but synth_on, and
//                                    scene B; not the slider), separate from the sequence presets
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
