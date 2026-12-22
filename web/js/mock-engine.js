// Mock engine: a browser-only stand-in for the C++ backend so the UI can be
// developed and tried without the plugin. It implements the same contract as
// the native bridge (see bridge.js) and makes sound with WebAudio.
// Nothing in here ships as plugin logic; the real behaviour lives in C++.
(function () {
  'use strict';
  const G = (window.Gambler = window.Gambler || {});

  const MAX_STEPS = 64;
  const MAX_SUBS = 8;
  const MAX_RANGES = 3;
  const PPQ = [1, 2, 4, 8]; // quarter, eighth, sixteenth, thirty-second
  const DEFAULT_COLOURS = [
    '#ff6b6b', '#ff8e53', '#ffd93d', '#6bcb77', '#4ecdc4', '#45b7d1',
    '#5c7aea', '#9b59b6', '#e056fd', '#ff6b9d', '#ff9f43', '#feca57',
  ];
  const clamp = (v, lo, hi) => Math.max(lo, Math.min(hi, v));

  G.createMockEngine = function () {
    const listeners = [];
    const emit = (type, data) => listeners.forEach((fn) => fn(type, data));

    const makeStep = (note) => ({
      notes: [note, ...Array(MAX_SUBS - 1).fill(-1)],
      count: 1,
      cur: -1,
      sel: 0,
      chance: 100, // % chance the step plays each time it comes round
      notesB: Array(MAX_SUBS).fill(null), // scene B: a note (or -1, a rest) where B differs, else null
      chanceB: null,
    });

    // ---------- scenes: notes switch at halfway, chance and the Roll odds glide ----------
    const hearingB = () => s.scenePos >= 0.5;
    const capturing = () => s.editing === 'B';
    const noteB = (st, i) => (st.notesB[i] != null ? st.notesB[i] : st.notes[i]);
    // the note as heard (and, outside capture, edited); B's while capturing
    const shownNote = (st, i) => (capturing() || hearingB() ? noteB(st, i) : st.notes[i]);
    const mix = (a, b) => (b == null || a === b ? a : Math.round(a + (b - a) * s.scenePos));
    function writeNote(st, i, v) { // capturing: B; else the note on screen
      if (capturing() || (hearingB() && st.notesB[i] != null)) st.notesB[i] = v === st.notes[i] ? null : v;
      else st.notes[i] = v;
    }

    const s = {
      length: 16,
      selectedStep: 0,
      currentStep: -1,
      transport: 'stopped',
      roll: false,
      page: 0,
      steps: [],
      scale: [1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0].map(Boolean), // C minor pentatonic
      latch: true,
      ranges: [{ min: 48, max: 72 }], // up to MAX_RANGES; a note is allowed if it falls in any of them
      bake: false,
      rangeFollow: 0,
      chord: [], // set by the test-only action midiChord: there is no MIDI input in a browser
      probPercent: 100, // while rolling: % of rolled steps that get a note rather than a rest
      probPercentB: null, // scene B's, where it differs
      scenePos: 0, // the A/B scene slider
      editing: 'A', // 'B' while capturing into scene B
      colours: DEFAULT_COLOURS.slice(),
      bpm: 120,
      subdivision: 2,
      clockMode: 0,
      channel: 1,
      noteLength: 0.9,
      previewNotes: true,
      followStep: false,
      restartOnPlay: true,
      presets: [],
      presetName: '',
      learn: { active: false, selected: null, mappings: {} },
      sound: true,
      locks: { write: 1, nextUid: 1, lanes: [] }, // lock lanes: cells are LOCK_CELLS values 0..1
      lockTicks: 0, // steps played since the start: the lanes count their loops from it
    };

    const demo = [48, 55, 60, -1, 63, 60, 58, 55, 53, -1, 60, 65, 67, 63, 60, 58];
    for (let i = 0; i < MAX_STEPS; i++) s.steps.push(makeStep(i < demo.length ? demo[i] : 60));
    Object.assign(s.steps[2], { notes: [60, 63, 67, -1, -1, -1, -1, -1], count: 3 });
    Object.assign(s.steps[6], { notes: [58, 70, -1, -1, -1, -1, -1, -1], count: 2 });
    s.steps[5].chance = 50;
    s.steps[7].chance = 25;

    // ---------- lock lanes (ported from Locks.h and LockModel.h) ----------
    const LOCK_MAX = 8, LOCK_STEPS = 32, CPS = 8, LOCK_CELLS = LOCK_STEPS * CPS;
    const CELL_CHARS = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_';
    const encodeCells = (cells) => Array.from(cells, (v) => {
      const q = clamp(Math.round(v * 4095), 0, 4095);
      return CELL_CHARS[q >> 6] + CELL_CHARS[q & 63];
    }).join('');
    // A random line inside the lane's range: a walk, ramps, or spikes; with Snap a held value per step.
    function randomLine(l) {
      const steps = clamp(l.length, 1, LOCK_STEPS), n = steps * CPS;
      const lo = Math.min(l.min, l.max), hi = Math.max(l.min, l.max), span = hi - lo;
      const r = Math.random, inRange = () => lo + r() * span;
      const out = l.cells.slice();
      if (l.snap) {
        let y = inRange();
        for (let st = 0; st < steps; st++) {
          if (r() < 0.7) y = clamp(y + (r() - 0.5) * 0.9 * span, lo, hi);
          for (let k = 0; k < CPS; k++) out[st * CPS + k] = y;
        }
        return out;
      }
      const pts = [];
      const shape = Math.min(2, Math.floor(r() * 3));
      const want = clamp(2 + Math.floor(r() * Math.max(1, Math.floor(steps / 2) + 2)), 2, 12);
      if (shape === 0) {
        let y = inRange();
        for (let i = 0; i < want; i++) {
          pts.push({ x: (i + (i ? (r() - 0.5) * 0.6 : 0)) * steps / want, y, bend: (r() - 0.5) * 1.2 });
          y = clamp(y + (r() - 0.5) * 0.7 * span, lo, hi);
        }
      } else if (shape === 1) {
        const m = Math.max(2, Math.floor(want / 2));
        let up = r() < 0.5;
        for (let i = 0; i < m; i++) {
          pts.push({ x: (i + (i ? (r() - 0.5) * 0.5 : 0)) * steps / m, y: up ? hi - r() * 0.25 * span : lo + r() * 0.25 * span, bend: (r() - 0.5) * 1.8 });
          up = !up;
        }
      } else {
        const base = lo + r() * 0.2 * span;
        pts.push({ x: 0, y: base, bend: 0 });
        let x = 0;
        for (let i = 0; i < clamp(Math.floor(want / 3) + 1, 1, Math.max(1, Math.floor(steps / 2))); i++) {
          x = Math.max(x + 1, Math.floor(r() * steps));
          if (x + 0.7 >= steps) break;
          pts.push({ x, y: base, bend: 0 }, { x: x + 0.12, y: hi - r() * 0.3 * span, bend: -0.5 - r() * 0.4 }, { x: x + 0.7, y: base, bend: 0 });
          x += 1;
        }
      }
      for (let c = 0; c < n; c++) {
        const x = c / CPS;
        let i = pts.length - 1;
        pts.forEach((p, j) => { if (p.x <= x) i = j; });
        const a = pts[i], wrapped = x < pts[0].x, b = pts[(i + 1) % pts.length];
        const x0 = wrapped ? a.x - steps : a.x;
        const x1 = i + 1 < pts.length && !wrapped ? b.x : b.x + steps;
        const t = x1 > x0 ? clamp((x - x0) / (x1 - x0), 0, 1) : 0;
        out[c] = clamp(a.y + (b.y - a.y) * Math.pow(t, Math.pow(2, a.bend * 3)), 0, 1);
      }
      return out;
    }
    const lockRec = new Map(); // uid -> { target, written }: lanes recording while Roll is held
    const lockLane = (uid) => s.locks.lanes.find((l) => l.uid === uid);
    function addLockLane(target) {
      if (s.locks.lanes.length >= LOCK_MAX) return emit('toast', 'Eight lanes is the most');
      const used = s.locks.lanes.map((l) => l.target);
      const pool = synth.modTargets.filter((t) => t.id !== 'scene_pos' && t.id !== 'synth_volume').map((t) => 'synth:' + t.id);
      const fresh = pool.filter((t) => !used.includes(t));
      const from = fresh.length ? fresh : pool;
      const t = target || from[Math.floor(Math.random() * from.length)];
      const cc = t.startsWith('cc:');
      const l = { uid: s.locks.nextUid++, target: t, length: [16, 16, 12, 8, 6, 5][Math.floor(Math.random() * 6)], snap: Math.random() < 0.25,
        on: true, linked: true, min: cc ? 0 : 0.2, max: cc ? 1 : 0.8, cells: Array(LOCK_CELLS).fill(0.5) };
      l.cells = randomLine(l);
      s.locks.lanes.push(l);
      return l;
    }
    function recordLocks() {
      if (!s.roll) { lockRec.clear(); return false; }
      let any = false;
      s.locks.lanes.forEach((l) => {
        if (!l.linked || !l.on) { lockRec.delete(l.uid); return; }
        const n = l.length * CPS;
        let rec = lockRec.get(l.uid);
        if (!rec || rec.written >= n) lockRec.set(l.uid, (rec = { target: randomLine(l), written: 0 }));
        const step = (s.lockTicks - 1) % l.length;
        for (let k = 0; k < CPS; k++) {
          const c = step * CPS + k;
          l.cells[c] += (rec.target[c] - l.cells[c]) * s.locks.write;
        }
        rec.written += CPS;
        any = true;
      });
      return any;
    }

    // ---------- scale / range (ported from ScaleQuantizer) ----------
    const inScale = (n) => s.scale[((n % 12) + 12) % 12];
    const anyScale = () => s.scale.some(Boolean);

    // Range follow: a chord on MIDI input replaces the ranges (span) or the whole filter (exact).
    const chord = () => (s.rangeFollow && s.chord.length ? s.chord : null);
    const exactChord = () => (s.rangeFollow === 2 ? chord() : null);
    function inRange(n) {
      const c = chord();
      if (c) return n >= c[0] && n <= c[c.length - 1];
      return s.ranges.some((r) => n >= r.min && n <= r.max);
    }
    // Bake commits notes to the manual scale and ranges; it does nothing while a chord sets the range.
    const bakeActive = () => s.bake && !s.rangeFollow;

    // Closest note that passes `ok`, preferring the lower one on a tie.
    function nearest(n, ok) {
      if (ok(n)) return n;
      for (let d = 1; d <= 127; d++) {
        if (n - d >= 0 && ok(n - d)) return n - d;
        if (n + d <= 127 && ok(n + d)) return n + d;
      }
      return -1;
    }

    // What a stored note sounds as: baked constraints are already in the data, so skip them.
    // Project a stored note from the manual range onto the held chord, keeping its relative height.
    const manualLo = () => Math.min(...s.ranges.map((r) => r.min));
    const manualHi = () => Math.max(...s.ranges.map((r) => r.max));
    const position = (n, lo, hi) => (hi <= lo ? 0.5 : clamp((n - lo) / (hi - lo), 0, 1));
    function project(n) {
      const c = chord();
      const t = position(n, manualLo(), manualHi());
      if (s.rangeFollow === 2) return c[Math.round(t * (c.length - 1))];
      return c[0] + Math.round(t * (c[c.length - 1] - c[0]));
    }
    function unproject(m) {
      const c = chord();
      if (!c) return m;
      let t = 0.5;
      if (s.rangeFollow === 2) {
        let best = 0;
        c.forEach((note, i) => { if (Math.abs(note - m) < Math.abs(c[best] - m)) best = i; });
        if (c.length > 1) t = best / (c.length - 1);
      } else {
        t = position(m, c[0], c[c.length - 1]);
      }
      return manualLo() + Math.round(t * (manualHi() - manualLo()));
    }

    function quantize(n) {
      if (n < 0) return n;
      if (chord()) n = project(n);
      const exact = exactChord();
      if (exact) return nearest(n, (m) => exact.includes(m));
      if (bakeActive()) return n; // already committed to the scale and ranges
      if (!anyScale()) return -1;
      return nearest(n, (m) => inRange(m) && inScale(m));
    }

    // Baking never uses the chord: stored notes only change through the manual scale and ranges.
    function bake(n) {
      if (n < 0 || !bakeActive()) return n;
      if (!anyScale()) return -1;
      const manualRange = (m) => s.ranges.some((r) => m >= r.min && m <= r.max);
      return nearest(n, (m) => manualRange(m) && inScale(m));
    }

    // Notes a gesture or Roll can land on right now.
    const allowedNote = (n) => (exactChord() ? exactChord().includes(n) : inScale(n) && inRange(n));

    function bakeAll() {
      s.steps.forEach((st) => (st.notes = st.notes.map(bake)));
    }

    // Random notes are made in the manual range; playback projects them onto a held chord.
    function randomNote() {
      const pool = [];
      for (let n = 0; n <= 127; n++) if (s.ranges.some((r) => n >= r.min && n <= r.max)) pool.push(n);
      return pool[Math.floor(Math.random() * pool.length)];
    }

    // ---------- chance ----------
    function shuffled(n) {
      const a = Array.from({ length: n }, (_, i) => i);
      for (let i = n - 1; i > 0; i--) {
        const j = Math.floor(Math.random() * (i + 1));
        [a[i], a[j]] = [a[j], a[i]];
      }
      return a;
    }
    const rolls = (percent) => Math.random() * 100 < percent;

    // ---------- undo ----------
    const undoStack = [];
    function pushUndo() {
      undoStack.push(JSON.stringify({ steps: s.steps, length: s.length }));
      if (undoStack.length > 20) undoStack.shift();
    }

    // ---------- presets ----------
    const presetData = {};
    function capturePreset() {
      const { presets, presetName, learn, transport, currentStep, sound, lockTicks, ...rest } = s;
      return JSON.stringify(rest);
    }
    function savePreset(name) {
      presetData[name] = capturePreset();
      if (!s.presets.includes(name)) s.presets.push(name);
      s.presets.sort();
      s.presetName = name;
    }
    function loadPreset(name) {
      if (!presetData[name]) return;
      Object.assign(s, JSON.parse(presetData[name]));
      s.presetName = name;
      resetPlayhead();
    }

    // ---------- sound ----------
    let ctx = null;
    function playNote(midi, ms) {
      if (!s.sound || midi < 0) return;
      try {
        ctx = ctx || new (window.AudioContext || window.webkitAudioContext)();
        if (ctx.state === 'suspended') ctx.resume();
        const t = ctx.currentTime;
        const dur = Math.max(0.05, ms / 1000);
        const osc = ctx.createOscillator();
        const gain = ctx.createGain();
        const filter = ctx.createBiquadFilter();
        osc.type = 'triangle';
        osc.frequency.value = 440 * Math.pow(2, (midi - 69) / 12);
        filter.type = 'lowpass';
        filter.frequency.value = 2400;
        gain.gain.setValueAtTime(0, t);
        gain.gain.linearRampToValueAtTime(0.22, t + 0.006);
        gain.gain.exponentialRampToValueAtTime(0.001, t + dur);
        osc.connect(filter).connect(gain).connect(ctx.destination);
        osc.start(t);
        osc.stop(t + dur + 0.02);
      } catch (e) {
        /* no audio available: stay silent */
      }
    }

    // ---------- clock ----------
    let timer = null;
    let nextAt = 0;
    const stepMs = () => 60000 / s.bpm / PPQ[s.subdivision];

    function advanceSub(st) {
      st.cur = (st.cur + 1) % Math.max(1, st.count);
      return st.cur;
    }

    function tick() {
      s.lockTicks++;
      if (recordLocks()) emitState();
      const idx = (s.currentStep + 1) % s.length;
      s.currentStep = idx;
      const st = s.steps[idx];
      const sub = advanceSub(st);
      let note;
      let changed = false;

      // rolled notes replace the note being heard
      const heardB = hearingB() && st.notesB[sub] != null;
      if (s.roll) {
        const v = rolls(mix(s.probPercent, s.probPercentB)) ? bake(randomNote()) : -1;
        if (heardB) st.notesB[sub] = v; else st.notes[sub] = v;
        note = quantize(v);
        changed = true;
      } else {
        note = quantize(hearingB() ? noteB(st, sub) : st.notes[sub]);
      }

      // the step's own chance is rolled on every pass, rolling or not
      if (note >= 0 && !rolls(mix(st.chance, st.chanceB))) note = -1;

      playNote(note, stepMs() * s.noteLength);
      emit('tick', { step: idx, sub, note, lockStep: s.lockTicks - 1 });
      if (changed) emitState();
    }

    function loop() {
      tick();
      nextAt += stepMs();
      timer = setTimeout(loop, Math.max(0, nextAt - performance.now()));
    }

    function startClock() {
      clearTimeout(timer);
      nextAt = performance.now();
      loop();
    }

    function resetPlayhead() {
      s.lockTicks = 0;
      lockRec.clear();
      s.currentStep = -1;
      s.steps.forEach((st) => (st.cur = -1));
    }

    // ---------- synth ----------
    // Stands in for the standalone's built-in synth: same parameter list, no sound. Values map
    // linearly here (the engine skews cutoff and times).
    const synth = (() => {
      const models = ['Filtered analog', 'Phase distortion', '6-op FM 1', '6-op FM 2', '6-op FM 3', 'Wave terrain',
        'String machine', 'Chiptune', 'Virtual analog', 'Waveshaper', '2-op FM', 'Formant', 'Harmonic', 'Wavetable',
        'Chords', 'Speech', 'Swarm', 'Filtered noise', 'Particles', 'String', 'Modal', 'Bass drum', 'Snare drum', 'Hi-hat'];
      const params = [];
      const add = (group, id, label, unit, min, max, value, choices) =>
        params.push({ id, group, label, unit, min, max, value, def: value, choices });
      add('Voice', 'synth_mode', 'Mode', 'choice', 0, 2, 0, ['Mono', 'Legato', 'Overlap']);
      add('Voice', 'synth_volume', 'Volume', 'db', -60, 6, -6);
      [1, 2].forEach((n) => {
        const g = 'Oscillator ' + n;
        add(g, 'osc' + n + '_model', 'Model', 'choice', 0, models.length - 1, 8, models);
        ['harmonics', 'timbre', 'morph', 'decay'].forEach((k) => add(g, 'osc' + n + '_' + k, k[0].toUpperCase() + k.slice(1), 'pct', 0, 1, 0.5));
        add(g, 'osc' + n + '_level', 'Level', 'pct', 0, 1, n === 1 ? 0.8 : 0);
        add(g, 'osc' + n + '_octave', 'Octave', 'int', -2, 2, 0);
        add(g, 'osc' + n + '_fine', 'Fine', 'cents', -100, 100, 0);
      });
      add('Filter', 'flt_cutoff', 'Cutoff', 'hz', 20, 20000, 1200);
      add('Filter', 'flt_res', 'Resonance', 'pct', 0, 1, 0.2);
      add('Filter', 'flt_drive', 'Drive', 'x', 1, 10, 1.5);
      add('Filter', 'flt_env', 'Env amount', 'bipolar', -1, 1, 0.4);
      [['Filter envelope', 'fenv', [0.005, 0.4, 0.3, 0.4]], ['Amp envelope', 'aenv', [0.005, 0.3, 0.7, 0.4]]].forEach(([g, pre, d]) => {
        ['Attack', 'Decay', 'Sustain', 'Release'].forEach((label, k) =>
          add(g, pre + '_' + 'adsr'[k], label, k === 2 ? 'pct' : 's', k === 2 ? 0 : 0.001, k === 2 ? 1 : 10, d[k]));
      });
      add('Delay', 'dly_time', 'Time', 'choice', 0, 11, 6,
        ['1/32', '1/16T', '1/16', '1/16D', '1/8T', '1/8', '1/8D', '1/4T', '1/4', '1/4D', '1/2', '1/2D']);
      add('Delay', 'dly_feedback', 'Feedback', 'pct', 0, 0.95, 0.4);
      add('Delay', 'dly_tone', 'Tone', 'pct', 0, 1, 0.6);
      add('Delay', 'dly_style', 'Style', 'choice', 0, 1, 0, ['Stereo', 'Ping-pong']);
      add('Delay', 'dly_mix', 'Mix', 'pct', 0, 1, 0);
      add('Widener', 'wide_offset', 'Offset', 'side', -200, 200, 0);
      add('Widener', 'wide_mix', 'Mix', 'pct', 0, 1, 1);
      add('Reverb', 'rev_type', 'Type', 'choice', 0, 1, 0, ['Drift', 'Abyss']);
      add('Reverb', 'rev_size', 'Size', 'pct', 0, 1, 0.7);
      add('Reverb', 'rev_decay', 'Decay', 'pct', 0, 1, 0.7);
      add('Reverb', 'rev_tone', 'Tone', 'pct', 0, 1, 0.5);
      add('Reverb', 'rev_mod', 'Modulation', 'pct', 0, 1, 0.4);
      add('Reverb', 'rev_predelay', 'Pre-delay', 'ms', 0, 500, 20);
      add('Reverb', 'rev_lowcut', 'Low cut', 'hz', 20, 1000, 120);
      add('Reverb', 'rev_mix', 'Mix', 'pct', 0, 1, 0.3);
      const shapes = ['Sine', 'Triangle', 'Saw up', 'Saw down', 'Square', 'S&H', 'Random'];
      const rates = ['1/32', '1/16T', '1/16', '1/16D', '1/8T', '1/8', '1/8D', '1/4T', '1/4', '1/4D', '1/2', '1/2D', '1 bar', '2 bars', '4 bars', '8 bars'];
      [1, 2, 3].forEach((n) => {
        const g = 'LFO ' + n;
        add(g, 'lfo' + n + '_shape', 'Shape', 'choice', 0, shapes.length - 1, 0, shapes);
        add(g, 'lfo' + n + '_sync', 'Sync', 'choice', 0, 1, 1, ['Hz', 'Sync']);
        add(g, 'lfo' + n + '_rate', 'Rate', 'choice', 0, rates.length - 1, 12, rates);
        add(g, 'lfo' + n + '_hz', 'Rate', 'hzlfo', 0.05, 20, 1);
        add(g, 'lfo' + n + '_retrig', 'Retrigger', 'choice', 0, 1, 0, ['Free', 'Note']);
        add(g, 'lfo' + n + '_phase', 'Phase', 'deg', 0, 1, 0);
      });
      // the engine's modTargets(): every continuous synth knob
      const modTargets = params.filter((p) => !p.choices && p.unit !== 'int' && !p.id.startsWith('lfo'))
        .map((p) => ({ id: p.id, label: (p.group.startsWith('Osc') ? 'Osc ' + p.group.slice(-1) + ' ' : '') + p.label }))
        .concat([{ id: 'scene_pos', label: 'Scene' }]);
      for (let n = 1; n <= 8; n++) {
        const g = 'Mod ' + n;
        add(g, 'mod' + n + '_source', 'Source', 'choice', 0, 3, 0, ['Off', 'LFO 1', 'LFO 2', 'LFO 3']);
        add(g, 'mod' + n + '_target', 'Target', 'choice', 0, modTargets.length, 0, ['None', ...modTargets.map((t) => t.label)]);
        add(g, 'mod' + n + '_amount', 'Amount', 'bipolar', -1, 1, 0.5);
      }
      // scene: the A/B slider; sceneB: id -> value where scene B differs from A
      return { on: false, params, modTargets, patch: '', patches: {}, sceneB: {} }; // patches: name -> { id: value }
    })();

    function synthSnapshot() {
      return {
        on: synth.on,
        patch: synth.patch,
        patches: Object.keys(synth.patches).sort((a, b) => a.localeCompare(b)),
        modTargets: synth.modTargets,
        params: synth.params.map((p) => {
          const norm = (v) => (v - p.min) / (p.max - p.min);
          const inB = p.id in synth.sceneB;
          const value = s.editing === 'B' && inB ? synth.sceneB[p.id] : p.value;
          return {
            id: p.id, group: p.group, label: p.label, value,
            norm: norm(value),
            def: norm(p.def),
            text: p.choices ? p.choices[value] : synthFormat[p.unit](value),
            ...(p.choices ? { choices: p.choices } : {}),
            ...(inB ? { a: norm(p.value), b: norm(synth.sceneB[p.id]) } : {}),
          };
        }),
      };
    }
    const synthFormat = {
      db: (v) => (v <= -59.9 ? '-inf dB' : v.toFixed(1) + ' dB'),
      pct: (v) => Math.round(v * 100) + '%',
      bipolar: (v) => (v > 0 ? '+' : '') + Math.round(v * 100) + '%',
      int: (v) => (v > 0 ? '+' : '') + Math.round(v),
      cents: (v) => (v > 0 ? '+' : '') + Math.round(v) + ' ct',
      hz: (v) => (v >= 1000 ? (v / 1000).toFixed(2) + ' kHz' : Math.round(v) + ' Hz'),
      x: (v) => v.toFixed(1) + 'x',
      hzlfo: (v) => (v < 1 ? v.toFixed(2) : v.toFixed(1)) + ' Hz',
      deg: (v) => Math.round(v * 360) + '\u00b0',
      s: (v) => (v < 1 ? Math.round(v * 1000) + ' ms' : v.toFixed(2) + ' s'),
      ms: (v) => Math.round(v) + ' ms',
      side: (v) => (Math.round(Math.abs(v)) === 0 ? 'Off' : (v < 0 ? 'L ' : 'R ') + Math.round(Math.abs(v)) + ' ms'),
    };

    // ---------- snapshot ----------
    function snapshot() {
      return {
        ...s,
        steps: s.steps.map((st) => {
          const nb = st.notesB.map((v, i) => v != null && i < st.count);
          return {
            count: st.count,
            cur: st.cur,
            sel: st.sel,
            chance: st.chance,
            ...(st.chanceB != null ? { chanceB: st.chanceB } : {}),
            notes: st.notes.map((_, i) => quantize(shownNote(st, i))), // the UI only ever shows what will sound
            ...(nb.some(Boolean) ? { nb } : {}),
          };
        }),
        scene: { pos: s.scenePos, editing: s.editing, changes: sceneChanges() + synthChanges(), synthChanges: synthChanges() },
        canUndo: undoStack.length > 0,
        ranges: s.ranges.map((r) => ({ ...r })),
        chord: chord() ? s.chord.slice() : [],
        allowed: Array.from({ length: 128 }, (_, n) => n).filter(allowedNote),
        learn: { ...s.learn, mappings: { ...s.learn.mappings } },
        synth: synthSnapshot(),
        locks: {
          lanes: s.locks.lanes.map((l) => {
            const rec = lockRec.get(l.uid);
            return { uid: l.uid, target: l.target, length: l.length, snap: l.snap, on: l.on, linked: l.linked, min: l.min, max: l.max,
              cells: encodeCells(l.cells), live: true, ...(rec ? { ghost: encodeCells(rec.target) } : {}) };
          }),
          write: s.locks.write, max: LOCK_MAX, maxSteps: LOCK_STEPS, cellsPerStep: CPS, synthTargets: true,
        },
        lockStep: s.lockTicks - 1,
      };
    }

    function sceneChanges() {
      let n = s.probPercentB != null ? 1 : 0;
      s.steps.forEach((st) => { n += st.notesB.filter((v) => v != null).length + (st.chanceB != null ? 1 : 0); });
      return n;
    }
    const synthChanges = () => Object.keys(synth.sceneB).length;

    let pending = false;
    function emitState() {
      if (pending) return;
      pending = true;
      queueMicrotask(() => {
        pending = false;
        emit('state', snapshot());
      });
    }

    // ---------- actions ----------
    const audition = (step, sub) => {
      if (s.previewNotes) playNote(quantize(shownNote(s.steps[step], sub)), 220);
    };

    const actions = {
      ready() {},

      selectStep({ step, audition: play }) {
        s.selectedStep = clamp(step, 0, MAX_STEPS - 1);
        const st = s.steps[s.selectedStep];
        if (play) audition(s.selectedStep, st.sel);
      },
      selectSub({ step, sub, audition: play }) {
        const st = s.steps[step];
        st.sel = clamp(sub, 0, st.count - 1);
        if (play) audition(step, st.sel);
      },
      jumpTo({ step }) {
        if (step < s.length) s.currentStep = step - 1;
      },
      // Move a note by whole scale degrees, staying inside the note range.
      shiftNote({ step, sub, delta }) {
        if (!anyScale()) return;
        const st = s.steps[step];
        let n = quantize(shownNote(st, sub));
        const allowed = allowedNote;
        if (n < 0) {
          n = nearest(Math.round((s.ranges[0].min + s.ranges[0].max) / 2), allowed);
          if (n < 0) return;
        } else {
          const dir = Math.sign(delta);
          for (let k = Math.abs(delta); k > 0; k--) {
            let m = n + dir;
            while (m >= 0 && m <= 127 && !allowed(m)) m += dir;
            if (m < 0 || m > 127) break;
            n = m;
          }
        }
        writeNote(st, sub, chord() ? unproject(n) : n);
        audition(step, sub);
      },
      setNote({ step, sub, note, undo }) {
        const st = s.steps[step];
        if (!st || sub < 0 || sub >= st.count) return;
        if (undo) pushUndo();
        writeNote(st, sub, note < 0 ? -1 : chord() ? unproject(note) : bake(clamp(note, 0, 127)));
        if (note >= 0) audition(step, sub);
      },
      addSub({ step }) {
        const st = s.steps[step];
        if (st.count >= MAX_SUBS) return;
        pushUndo();
        st.notes[st.count] = st.notes[st.sel];
        st.notesB[st.count] = st.notesB[st.sel];
        st.sel = st.count;
        st.count++;
        audition(step, st.sel);
      },
      removeSub({ step, sub }) {
        const st = s.steps[step];
        if (st.count <= 1) return;
        pushUndo();
        st.notes.splice(sub, 1);
        st.notes.push(-1);
        st.notesB.splice(sub, 1);
        st.notesB.push(null);
        st.count--;
        st.sel = clamp(st.sel, 0, st.count - 1);
        if (st.cur >= st.count) st.cur = -1;
      },

      setLength({ length }) {
        s.length = clamp(length, 1, MAX_STEPS);
        if (s.currentStep >= s.length) s.currentStep = -1;
      },
      midiChord({ notes }) {
        s.chord = (notes || []).filter((n) => n >= 0 && n <= 127).sort((a, b) => a - b);
      },
      setPage({ page }) {
        s.page = clamp(page, 0, 7);
      },
      roll({ on }) {
        s.roll = !!on;
      },
      nudge({ dir }) {
        pushUndo();
        const live = s.steps.slice(0, s.length);
        if (dir < 0) live.push(live.shift());
        else live.unshift(live.pop());
        s.steps.splice(0, s.length, ...live);
      },
      duplicate() {
        if (s.length >= MAX_STEPS) return;
        pushUndo();
        const newLen = Math.min(MAX_STEPS, s.length * 2);
        for (let i = s.length; i < newLen; i++) {
          const src = s.steps[i - s.length];
          s.steps[i] = { ...src, notes: src.notes.slice(), notesB: src.notesB.slice(), cur: -1 };
        }
        s.length = newLen;
      },
      shuffle() {
        pushUndo();
        const order = shuffled(s.length);
        const live = s.steps.slice(0, s.length);
        order.forEach((from, to) => (s.steps[to] = live[from]));
      },
      randomize({ scope }) {
        pushUndo();
        const targets = scope === 'all' ? s.steps.slice(0, s.length) : [s.steps[s.selectedStep]];
        targets.forEach((st) => {
          for (let i = 0; i < st.count; i++) writeNote(st, i, bake(randomNote()));
        });
        if (scope !== 'all') audition(s.selectedStep, s.steps[s.selectedStep].sel);
      },
      clear({ scope, from, count }) {
        pushUndo();
        const wipe = (i) => { // capturing B: rests in B only (the cycle length is shared)
          if (!capturing()) { s.steps[i] = makeStep(-1); return; }
          const st = s.steps[i];
          for (let k = 0; k < MAX_SUBS; k++) st.notesB[k] = st.notes[k] === -1 ? null : -1;
          st.chanceB = st.chance === 100 ? null : 100;
        };
        if (scope === 'all') {
          for (let i = 0; i < s.length; i++) wipe(i);
        } else if (scope === 'page') {
          for (let i = s.page * 8; i < s.page * 8 + 8; i++) wipe(i);
        } else if (scope === 'steps') {
          const a = clamp(from | 0, 0, MAX_STEPS);
          for (let i = a; i < Math.min(MAX_STEPS, a + (count | 0)); i++) wipe(i);
        } else {
          const st = s.steps[s.selectedStep];
          writeNote(st, st.sel, -1);
        }
      },
      undo() {
        const last = undoStack.pop();
        if (!last) return;
        const data = JSON.parse(last);
        s.steps = data.steps;
        s.length = data.length;
      },

      setScaleNote({ pc, on }) {
        s.scale[pc] = !!on;
      },
      setRange({ index, min, max }) {
        if (!s.ranges[index]) return;
        s.ranges[index] = { min: clamp(Math.min(min, max), 0, 127), max: clamp(Math.max(min, max), 0, 127) };
      },
      // New ranges start as the octave above the highest one, or below the lowest if there is no room.
      addRange() {
        if (s.ranges.length >= MAX_RANGES) return;
        const top = Math.max(...s.ranges.map((r) => r.max));
        const bottom = Math.min(...s.ranges.map((r) => r.min));
        if (top + 13 <= 127) s.ranges.push({ min: top + 2, max: top + 13 });
        else if (bottom - 13 >= 0) s.ranges.push({ min: bottom - 13, max: bottom - 2 });
        else s.ranges.push({ min: 60, max: 71 });
      },
      removeRange({ index }) {
        if (s.ranges.length <= 1 || !s.ranges[index]) return;
        s.ranges.splice(index, 1);
      },

      setProbPercent({ percent }) {
        const v = clamp(percent, 0, 100);
        if (capturing()) s.probPercentB = v === s.probPercent ? null : v;
        else s.probPercent = v;
      },
      setChance({ step, chance, undo }) {
        const st = s.steps[step];
        if (!st) return;
        if (undo) pushUndo();
        const v = clamp(Math.round(chance), 0, 100);
        if (capturing()) st.chanceB = v === st.chance ? null : v;
        else st.chance = v;
      },

      playPause() {
        if (s.transport === 'playing') {
          s.transport = 'paused';
          clearTimeout(timer);
        } else {
          s.transport = 'playing';
          startClock();
        }
      },
      stop() {
        s.transport = 'stopped';
        clearTimeout(timer);
        resetPlayhead();
      },

      setParam({ id, value }) {
        switch (id) {
          case 'bpm': s.bpm = clamp(Math.round(value), 20, 999); break;
          case 'subdivision': s.subdivision = clamp(value, 0, 3); break;
          case 'clockMode': s.clockMode = clamp(value, 0, 2); break;
          case 'channel': s.channel = clamp(value, 1, 16); break;
          case 'noteLength': s.noteLength = clamp(value, 0.1, 2); break;
          case 'previewNotes': s.previewNotes = !!value; break;
          case 'followStep': s.followStep = !!value; break;
          case 'restartOnPlay': s.restartOnPlay = !!value; break;
          case 'latch': s.latch = !!value; break;
          case 'bake':
            if (value && !s.bake) pushUndo(); // turning Bake on commits every note; keep an undo point
            s.bake = !!value;
            bakeAll();
            break;
          case 'rangeFollow': s.rangeFollow = clamp(Math.round(value), 0, 2); bakeAll(); break;
          case 'sound': s.sound = !!value; break;
        }
      },
      setColour({ pc, colour }) {
        s.colours[pc] = colour;
      },
      resetColours() {
        s.colours = DEFAULT_COLOURS.slice();
      },

      savePreset({ name }) {
        const clean = String(name || '').trim();
        if (!clean) return;
        savePreset(clean);
        emit('toast', 'Saved "' + clean + '"');
      },
      loadPreset({ name }) {
        loadPreset(name);
      },
      deletePreset({ name }) {
        delete presetData[name];
        s.presets = s.presets.filter((p) => p !== name);
        if (s.presetName === name) s.presetName = '';
      },
      cyclePreset({ dir }) {
        if (!s.presets.length) return;
        const i = s.presets.indexOf(s.presetName);
        const next = (i + dir + s.presets.length) % s.presets.length;
        loadPreset(s.presets[i < 0 ? 0 : next]);
      },

      learnToggle() {
        s.learn.active = !s.learn.active;
        s.learn.selected = null;
      },
      learnSelect({ id }) {
        s.learn.selected = id;
        // No MIDI in the browser: pretend a controller answered after a moment.
        setTimeout(() => {
          if (!s.learn.active || s.learn.selected !== id) return;
          s.learn.mappings[id] = 'CC ' + (20 + Object.keys(s.learn.mappings).length);
          s.learn.selected = null;
          emitState();
        }, 1200);
      },
      learnClear({ id }) {
        delete s.learn.mappings[id];
        if (s.learn.selected === id) s.learn.selected = null;
      },

      exportMidi() {
        emit('toast', 'MIDI export runs in the plugin, not in this prototype');
      },
      setSynthParam({ id, norm, value }) {
        if (id === 'synth_on') { synth.on = !!value; return; }
        const p = synth.params.find((q) => q.id === id);
        if (!p) return;
        let v = norm !== undefined ? p.min + Math.min(1, Math.max(0, norm)) * (p.max - p.min) : value;
        if (p.choices || p.unit === 'int') v = Math.round(v);
        v = Math.min(p.max, Math.max(p.min, v));
        if (s.editing === 'B') { // editing B: scene B changes, A stays
          if (v === p.value) delete synth.sceneB[p.id]; else synth.sceneB[p.id] = v;
          return;
        }
        p.value = v;
      },
      // ---- lock lanes
      addLockLane({ target }) {
        addLockLane(target);
      },
      removeLockLane({ uid }) {
        s.locks.lanes = s.locks.lanes.filter((l) => l.uid !== uid);
      },
      setLockLane({ uid, ...fields }) {
        const l = lockLane(uid);
        if (!l) return;
        if (typeof fields.target === 'string' && /^(synth|cc):/.test(fields.target)) l.target = fields.target;
        if (fields.length != null) l.length = clamp(Math.round(fields.length), 1, LOCK_STEPS);
        ['snap', 'on', 'linked'].forEach((k) => { if (fields[k] != null) l[k] = !!fields[k]; });
        ['min', 'max'].forEach((k) => { if (fields[k] != null) l[k] = clamp(+fields[k], 0, 1); });
      },
      drawLock({ uid, from, values }) {
        const l = lockLane(uid);
        if (!l) return;
        values.forEach((v, k) => { if (from + k >= 0 && from + k < LOCK_CELLS) l.cells[from + k] = clamp(+v, 0, 1); });
      },
      rollLockLane({ uid }) {
        const l = lockLane(uid);
        if (l) l.cells = randomLine(l);
      },
      setLockWrite({ amount }) {
        s.locks.write = clamp(+amount, 0.05, 1);
      },
      // ---- the A/B scene slider
      setScenePos({ pos }) {
        s.scenePos = clamp(+pos || 0, 0, 1);
      },
      editScene({ scene }) {
        s.editing = scene === 'B' ? 'B' : 'A';
      },
      clearSceneB() {
        pushUndo();
        s.steps.forEach((st) => { st.notesB.fill(null); st.chanceB = null; });
        s.probPercentB = null;
        synth.sceneB = {};
      },
      clearSynthSceneValue({ id }) {
        delete synth.sceneB[id];
      },
      clearSynthSceneB() {
        synth.sceneB = {};
      },
      saveSynthPatch({ name }) {
        synth.patches[name] = { ...Object.fromEntries(synth.params.map((p) => [p.id, p.value])), sceneB: { ...synth.sceneB } };
        synth.patch = name;
        emit('toast', 'Saved patch \u201c' + name + '\u201d');
      },
      loadSynthPatch({ name }) {
        const saved = synth.patches[name];
        if (!saved) return;
        synth.params.forEach((p) => { if (p.id in saved) p.value = saved[p.id]; });
        synth.sceneB = { ...(saved.sceneB || {}) };
        synth.patch = name;
      },
      deleteSynthPatch({ name }) {
        delete synth.patches[name];
        if (synth.patch === name) synth.patch = '';
      },
      cycleSynthPatch({ dir }) {
        const names = Object.keys(synth.patches).sort((a, b) => a.localeCompare(b));
        if (!names.length) return;
        const i = names.indexOf(synth.patch);
        const next = names[(i < 0 ? (dir > 0 ? 0 : names.length - 1) : (i + dir + names.length) % names.length)];
        actions.loadSynthPatch({ name: next });
      },
      reportBug() {
        const url = 'https://github.com/regulus33/Gambler/issues/new?template=bug_report.yml&labels=bug&host=Browser%20prototype';
        if (!window.open(url, '_blank')) emit('toast', 'Report bugs at github.com/regulus33/Gambler/issues');
      },
    };

    // two lanes to start with in the browser preview
    [['synth:flt_cutoff', 16, false], ['cc:74', 5, true]].forEach(([target, length, snap]) => {
      const l = addLockLane(target);
      Object.assign(l, { length, snap });
      l.cells = randomLine(l);
    });

    savePreset('Night Bus');
    s.presetName = '';

    return {
      on(fn) {
        listeners.push(fn);
        emitState();
      },
      dispatch(action, payload) {
        const fn = actions[action];
        if (!fn) return console.warn('mock engine: unknown action', action);
        fn(payload || {});
        emitState();
      },
    };
  };
})();
