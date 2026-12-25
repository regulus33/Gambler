// Gambler UI. Renders the latest engine snapshot and turns gestures into
// bridge actions. It holds no sequencer logic of its own; the only local state
// is view state (which page is showing, what is being dragged).
//
// Keep every file under web/ ASCII-only (use \uXXXX escapes or HTML entities):
// some web views misread non-ASCII bytes in resources the plugin serves.
(function () {
  'use strict';
  const { bridge, icons, keys: keyGeom, platform } = window.Gambler;
  const feel = platform.feel; // how gestures behave on this kind of device
  const send = bridge.send;

  const $ = (sel, root) => (root || document).querySelector(sel);
  const $$ = (sel, root) => Array.from((root || document).querySelectorAll(sel));
  const clamp = (v, lo, hi) => Math.max(lo, Math.min(hi, v));
  const el = (tag, cls, html) => {
    const node = document.createElement(tag);
    if (cls) node.className = cls;
    if (html != null) node.innerHTML = html;
    return node;
  };

  const NOTE_NAMES = ['C', 'Db', 'D', 'Eb', 'E', 'F', 'Gb', 'G', 'Ab', 'A', 'Bb', 'B'];
  const SUBDIV_LABELS = ['1/4', '1/8', '1/16', '1/32'];
  const noteName = (n) => (n < 0 ? '' : NOTE_NAMES[n % 12] + (Math.floor(n / 12) - 1));
  // on steps the pitch is what you scan for, so the octave is set smaller and lighter
  const noteHTML = (n) => (n < 0 ? '' : NOTE_NAMES[n % 12] + '<small class="oct">' + (Math.floor(n / 12) - 1) + '</small>');

  const PITCH_PX = 16;    // vertical drag distance per scale degree

  let S = null; // latest engine snapshot
  const ui = { page: 0, drag: null, lenPreview: null, playedPc: -1, range: 0, view: 'scale' };
  try {
    const saved = localStorage.getItem('gambler.view');
    ui.view = ['melody', 'synth', 'locks'].includes(saved) ? saved : 'scale';
  } catch (e) { /* storage unavailable */ }

  // ---- phone: a layout of its own (one page at a time under a tab bar, 16 pads a page, Roll and
  // Undo above the tabs). Same query as the phone rules in style.css.
  const phoneMQ = window.matchMedia('(max-aspect-ratio: 1/1) and (max-width: 560px)');
  const PHONE_PAGES = ['steps', 'scale', 'melody', 'synth', 'locks'];
  ui.phonePage = 'steps';
  try {
    const saved = localStorage.getItem('gambler.phonePage');
    if (PHONE_PAGES.includes(saved)) ui.phonePage = saved;
  } catch (e) { /* storage unavailable */ }
  const isPhone = () => phoneMQ.matches;
  const padsPerPage = () => (isPhone() ? 16 : 8);
  // The upper area's view. On a phone it follows the page tab (Steps and Scale both use 'scale').
  const view = () => (isPhone() ? (['melody', 'synth', 'locks'].includes(ui.phonePage) ? ui.phonePage : 'scale') : ui.view);

  function remember(key, value) {
    try { localStorage.setItem(key, value); } catch (e) { /* storage unavailable */ }
  }

  // ================================================================ build
  $$('[data-icon]').forEach((node) => node.insertAdjacentHTML('afterbegin', icons[node.dataset.icon]));

  // ---- keys
  const keysSvg = $('#keys');
  keysSvg.setAttribute('viewBox', keyGeom.viewBox);
  keysSvg.innerHTML = keyGeom.list
    .map((k) => '<path d="' + k.d + '" data-pc="' + k.pc + '" data-learn="key-' + k.pc + '"></path>')
    .join('');
  const keyPaths = [];
  const keyLabels = [];
  keyGeom.list.forEach((k) => {
    keyPaths[k.pc] = $('[data-pc="' + k.pc + '"]', keysSvg);
    const label = el('span', 'key-label', NOTE_NAMES[k.pc]);
    label.style.left = k.cx * 100 + '%';
    label.style.top = k.cy * 100 + '%';
    $('#key-labels').appendChild(label);
    keyLabels[k.pc] = label;
  });
  const isBlackKey = (pc) => [1, 3, 6, 8, 10].includes(pc);
  // A held / playing key looks pressed in: its colour a shade darker.
  const pressedShade = (hex) => {
    const n = parseInt(hex.slice(1), 16);
    const d = (v) => Math.round(v * 0.8);
    return 'rgb(' + d(n >> 16) + ',' + d((n >> 8) & 255) + ',' + d(n & 255) + ')';
  };

  // A step's chance in the scene being edited: B's while capturing B (where it differs), else A's.
  const editChance = (st) => (capturingB() && st.chanceB != null ? st.chanceB : st.chance);

  // ---- pads
  const padsEl = $('#pads');
  const pads = Array.from({ length: 16 }, (_, i) => { // 8 a page, 16 on a phone
    const pad = el('div', 'pad', '<span class="pad-index"></span><span class="pad-note"></span><span class="pips"></span>' +
      '<span class="pad-chance" role="slider" aria-label="Chance this step plays"><b><i></i></b></span>');
    pad.dataset.learn = 'step-' + i;
    pad.setAttribute('role', 'button');
    padsEl.appendChild(pad);
    return { root: pad, index: $('.pad-index', pad), note: $('.pad-note', pad), pips: $('.pips', pad), chance: $('.pad-chance', pad) };
  });

  // ---- cycle lane
  const cycleEl = $('#cycle');
  const slots = Array.from({ length: 8 }, (_, i) => {
    const slot = el('div', 'slot', '<span class="slot-note"></span><button class="slot-x" aria-label="Remove this note from the cycle">' + icons.close + '</button>');
    slot.dataset.learn = 'cycle-' + i;
    slot.setAttribute('role', 'button');
    cycleEl.appendChild(slot);
    return { root: slot, note: $('.slot-note', slot), x: $('.slot-x', slot) };
  });

  // ---- overview grid
  const gridEl = $('#seq-grid');
  const pageFrame = $('.page-frame', gridEl);
  const cells = Array.from({ length: 64 }, (_, i) => {
    const cell = el('div', 'seq-cell');
    cell.dataset.i = i;
    gridEl.appendChild(cell);
    return cell;
  });

  // ---- page dots
  const pagesEl = $('#pages');
  const pageDots = Array.from({ length: 8 }, (_, i) => {
    const dot = el('button', 'page-dot');
    dot.setAttribute('aria-label', 'Page ' + (i + 1));
    dot.addEventListener('click', () => { ui.page = i * (padsPerPage() / 8); render(); });
    pagesEl.appendChild(dot);
    return dot;
  });

  // ---- actions
  const ACTIONS = [
    { id: 'roll', label: 'Roll', hint: 'hold', icon: 'dice', kind: 'momentary' },
    { id: 'nudge-left', label: 'Nudge', icon: 'arrowL', run: () => send('nudge', { dir: -1 }) },
    { id: 'nudge-right', label: 'Nudge', icon: 'arrowR', run: () => send('nudge', { dir: 1 }) },
    { id: 'duplicate', label: 'Duplicate', icon: 'duplicate', run: () => send('duplicate') },
    { id: 'shuffle', label: 'Shuffle', icon: 'shuffle', run: () => send('shuffle') },
    { id: 'randomize-step', label: 'Random', hint: 'step', icon: 'random', run: () => send('randomize', { scope: 'step' }) },
    { id: 'randomize-all', label: 'Random', hint: 'all', icon: 'random', run: () => send('randomize', { scope: 'all' }) },
    { id: 'clear-step', label: 'Clear', hint: 'step', icon: 'clear', run: () => send('clear', { scope: 'step' }) },
    { id: 'clear-page', label: 'Clear', hint: 'page', icon: 'clear',
      run: () => (isPhone() ? send('clear', { scope: 'steps', from: ui.page * 8, count: 16 }) : send('clear', { scope: 'page' })) },
    { id: 'undo', label: 'Undo', icon: 'undo', run: () => send('undo') },
  ];
  const actionEls = {};
  ACTIONS.forEach((a) => {
    const btn = el('button', 'action', icons[a.icon] +
      '<span class="action-text"><b>' + a.label + '</b>' + (a.hint ? '<small>' + a.hint + '</small>' : '') + '</span>');
    if (a.id !== 'undo') btn.dataset.learn = a.id;
    $('#actions').appendChild(btn);
    actionEls[a.id] = btn;

    if (a.kind === 'momentary') {
      const set = (on) => () => send('roll', { on });
      btn.addEventListener('pointerdown', (e) => { btn.setPointerCapture(e.pointerId); set(true)(); });
      btn.addEventListener('pointerup', set(false));
      btn.addEventListener('pointercancel', set(false));
    } else {
      btn.addEventListener('click', a.run);
    }
  });

  // On a phone, Roll and Undo move to the thumb row above the tabs; the other actions scroll in a row.
  function placeForPhone() {
    const phone = isPhone();
    document.body.classList.toggle('is-phone', phone);
    const thumb = $('#thumb');
    if (phone && actionEls.roll.parentNode !== thumb) thumb.append(actionEls.roll, actionEls.undo);
    if (!phone && actionEls.roll.parentNode === thumb) { $('#actions').prepend(actionEls.roll); $('#actions').append(actionEls.undo); }
  }
  placeForPhone();
  const onPhoneChange = () => { placeForPhone(); render(); };
  if (phoneMQ.addEventListener) phoneMQ.addEventListener('change', onPhoneChange); else phoneMQ.addListener(onPhoneChange);

  // ---- settings sheet statics
  const channelSel = $('#set-channel');
  for (let c = 1; c <= 16; c++) channelSel.appendChild(new Option(String(c), String(c)));
  const colourInputs = NOTE_NAMES.map((name, pc) => {
    const wrap = el('label', 'colour', '<input type="color" id="set-colour-' + pc + '" aria-label="Colour for ' + name + '">' + name);
    $('#set-colours').appendChild(wrap);
    const input = $('input', wrap);
    input.addEventListener('input', () => send('setColour', { pc, colour: input.value }));
    return input;
  });

  // ================================================================ render
  // A full render redraws everything. The playhead's events (tick, noteOff) ask for a light one, which
  // skips the synth and lock panels: they don't change with the playhead (the lanes animate on their own).
  let renderQueued = false;
  let fullPending = false;
  function render(light) {
    if (!light) fullPending = true;
    if (renderQueued || !S) return;
    renderQueued = true;
    requestAnimationFrame(() => {
      renderQueued = false;
      const full = fullPending;
      fullPending = false;
      draw(full);
      runLockAnimation();
    });
  }
  // DOM writes only when the value changes: most redraws change little, and an innerHTML write
  // always rebuilds the nodes (and the layout around them).
  const setHTML = (node, html) => { if (node.__html !== html) { node.__html = html; node.innerHTML = html; } };
  const setClass = (node, cls) => { if (node.className !== cls) node.className = cls; };
  const setText = (node, text) => { text = String(text); if (node.__text !== text) { node.__text = text; node.textContent = text; } };
  const setVar = (node, name, value) => { const seen = node.__vars || (node.__vars = {}); if (seen[name] !== value) { seen[name] = value; node.style.setProperty(name, value); } };
  const setAttr = (node, name, value) => { value = String(value); if (node.getAttribute(name) !== value) node.setAttribute(name, value); };

  const shownSub = (st) => clamp(st.cur, 0, st.count - 1);

  function draw(full) {
    const len = ui.lenPreview != null ? ui.lenPreview : S.length;
    const pp = padsPerPage() / 8; // engine pages (of 8 steps) on screen at once
    ui.page = clamp(ui.page, 0, Math.min(7, Math.floor(S.length / 8)));
    ui.page -= ui.page % pp;
    if (ui.page !== ui.sentPage) {
      ui.sentPage = ui.page; // MIDI-mapped step buttons act on the visible page
      send('setPage', { page: ui.page });
    }
    const playing = S.transport !== 'stopped';

    document.body.classList.toggle('is-playing', S.transport === 'playing');
    document.body.classList.toggle('is-learning', S.learn.active);

    // ---- bar
    setText($('#tempo-val'), S.clockMode === 0 ? S.bpm : S.clockMode === 1 ? 'HOST' : 'MIDI');
    $('#tempo small').hidden = S.clockMode !== 0;
    setText($('#subdiv'), SUBDIV_LABELS[S.subdivision]);
    setText($('#preset-label'), S.presetName || 'Presets');

    // ---- keys
    const selStep = S.steps[S.selectedStep];
    const selNote = selStep.notes[selStep.sel];
    const activePc = playing ? ui.playedPc : selNote >= 0 ? selNote % 12 : -1;
    for (let pc = 0; pc < 12; pc++) {
      const fill = S.scale[pc] ? S.colours[pc] : isBlackKey(pc) ? '#bababa' : '#ffffff';
      setVar(keyPaths[pc], 'fill', pc === activePc ? pressedShade(fill) : fill);
      keyLabels[pc].classList.toggle('is-active', pc === activePc);
    }
    $('#latch').classList.toggle('is-on', S.latch);
    $('#bake').classList.toggle('is-on', S.bake);
    const followNames = ['Chord off', 'Chord span', 'Chord exact'];
    setText($('#follow'), followNames[S.rangeFollow || 0]);
    $('#follow').classList.toggle('is-follow', !!S.rangeFollow);
    $('#bake').classList.toggle('is-ignored', !!S.rangeFollow && S.bake);

    // ---- range and scene slider: the playhead doesn't change them (and drawRanges measures the layout)
    if (full) {
      drawRanges();
      drawScene();
    }

    // ---- roll odds: A's, or B's while capturing B (with B's shown beside A's when it differs)
    const odds = capturingB() && S.probPercentB != null ? S.probPercentB : S.probPercent;
    setText($('#prob-val'), capturingB() ? 'B ' + odds + '%'
      : S.probPercent + '%' + (S.probPercentB != null ? ' \u00b7 B ' + S.probPercentB + '%' : ''));
    const slider = $('#prob-slider');
    if (!slider.matches(':active')) slider.value = odds;

    // ---- overview grid: only the rows the sequence uses, plus one spare row to drag the length into
    // (frozen while a length drag is in progress, so cells don't move under the finger)
    const rows = ui.gridRows || Math.min(8, Math.max(Math.ceil(S.length / 8) + 1, ui.page + pp));
    setVar(gridEl, '--rows', rows);
    cells.forEach((cell, i) => {
      cell.hidden = i >= rows * 8;
      const st = S.steps[i];
      const ghost = i >= len;
      const note = st.notes[shownSub(st)];
      setClass(cell, 'seq-cell' +
        (ghost ? ' is-ghost' : note < 0 ? ' is-rest' : '') +
        (i === S.selectedStep ? ' is-selected' : '') +
        (!ghost && playing && i === S.currentStep ? ' is-playing' : ''));
      setVar(cell, '--c', !ghost && note >= 0 ? S.colours[note % 12] : '');
    });
    // the frame is placed on the grid's rows, so it follows them as they grow and shrink
    setVar(pageFrame, 'grid-row', ui.page + 1 + ' / span ' + pp);

    // ---- cycle lane
    setText($('#lane-step'), 'Step ' + (S.selectedStep + 1));
    slots.forEach((slot, i) => {
      const root = slot.root;
      const isNote = i < selStep.count;
      const isAdd = i === selStep.count && selStep.count < 8;
      root.hidden = !isNote && !isAdd;
      if (root.hidden) return;
      const note = isNote ? selStep.notes[i] : -1;
      setClass(root, 'slot' +
        (isAdd ? ' is-add' : note < 0 ? ' is-rest' : '') +
        (isNote && selStep.nb && selStep.nb[i] ? ' in-b' : '') +
        (isNote && i === selStep.sel ? ' is-selected' : '') +
        (isNote && selStep.count > 1 ? ' can-remove' : '') +
        (isNote && selStep.count > 1 && i === shownSub(selStep) ? ' is-cur' : ''));
      setVar(root, '--c', note >= 0 ? S.colours[note % 12] : '');
      setHTML(slot.note, isAdd ? icons.plus : note >= 0 ? noteHTML(note) : '\u2013');
      setAttr(root, 'aria-label', isAdd ? 'Add a note to this step\u2019s cycle' : 'Cycle note ' + (i + 1));
    });

    pageDots.forEach((dot, i) => {
      dot.hidden = i * pp >= 8;
      dot.classList.toggle('has-steps', i * pp * 8 < S.length);
      dot.classList.toggle('is-current', i * pp === ui.page);
    });
    setText($('#len-val'), len);

    // ---- pads
    pads.forEach((pad, i) => {
      pad.root.hidden = i >= padsPerPage();
      if (pad.root.hidden) return;
      const abs = ui.page * 8 + i;
      const st = S.steps[abs];
      const ghost = abs >= len;
      const editing = ui.drag && ui.drag.step === abs;
      const chancing = ui.chanceDrag === abs;
      const note = ghost ? -1 : st.notes[editing ? ui.drag.sub : shownSub(st)];
      setClass(pad.root, 'pad' +
        (ghost ? ' is-ghost' : note < 0 ? ' is-rest' : '') +
        (abs === S.selectedStep && !ghost ? ' is-selected' : '') +
        (!ghost && playing && abs === S.currentStep ? ' is-playing' : '') +
        (editing ? ' is-dragging' : '') +
        (!ghost && st.nb ? ' in-b' : '') +
        (!ghost && st.chance < 100 ? ' is-chancy' : ''));
      setVar(pad.root, '--c', note >= 0 ? S.colours[note % 12] : '');
      setText(pad.index, abs + 1);
      setHTML(pad.note, ghost ? '' : chancing ? (capturingB() ? 'B ' : '') + editChance(st) + '%' : note >= 0 ? noteHTML(note) : '\u2013');
      pad.chance.hidden = ghost;
      // the bar is A's chance; B's, where it differs, is a mark on it
      setVar(pad.chance, '--chance', ghost ? '' : st.chance + '%');
      setVar(pad.chance, '--chance-b', ghost || st.chanceB == null ? '' : st.chanceB + '%');
      pad.chance.classList.toggle('has-b', !ghost && st.chanceB != null);
      setAttr(pad.chance, 'aria-valuenow', ghost ? '' : editChance(st));
      setHTML(pad.pips, !ghost && st.count > 1
        ? Array.from({ length: st.count }, (_, k) => '<i' + (k === shownSub(st) ? ' class="is-cur"' : '') + '></i>').join('')
        : '');
    });

    // ---- actions
    actionEls.roll.classList.toggle('is-on', S.roll);
    actionEls.undo.disabled = !S.canUndo;
    actionEls.duplicate.disabled = S.length >= 64;

    // the Synth tab exists only where there's a synth (the standalone)
    $('#view-seg button[data-v="synth"]').hidden = !S.synth;
    if (ui.view === 'synth' && !S.synth) ui.view = 'scale';
    if (ui.phonePage === 'synth' && !S.synth) ui.phonePage = 'steps';
    const v = view();
    document.body.classList.toggle('view-melody', v === 'melody');
    document.body.classList.toggle('view-synth', v === 'synth');
    document.body.classList.toggle('view-locks', v === 'locks');
    $$('#view-seg button').forEach((b) => b.classList.toggle('is-on', b.dataset.v === ui.view));
    // phone: which page is showing, and its tab
    PHONE_PAGES.forEach((p) => document.body.classList.toggle('phone-' + p, ui.phonePage === p));
    $('#tabbar button[data-p="synth"]').hidden = !S.synth;
    $$('#tabbar button').forEach((b) => {
      const on = b.dataset.p === ui.phonePage;
      b.classList.toggle('is-on', on);
      if (on) b.setAttribute('aria-current', 'page'); else b.removeAttribute('aria-current');
    });
    if (v === 'melody') roll.draw(len);
    if (v === 'synth' && full) drawSynth();
    if (v === 'locks' && full) drawLocks();

    if (full) {
      drawLearn();
      if (!$('#sheet').hidden) drawSettings();
    }
  }

  // ================================================================ synth
  // The built-in synth's page (standalone only), in the upper area. A header (power, patches,
  // tabs, voice mode) over one of three tabs, each two rows of cards. Everything fits without
  // scrolling. Built once from state.synth.params; renders then only update values.
  // Cards take a note colour (S.colours index) so the page follows the user's colours.
  const LFO_PC = [1, 3, 6]; // each LFO's colour: note colours, like the cards
  const MOD_ROWS = 8;
  const SYNTH_TABS = {
    osc: [
      [{ title: 'Oscillator 1', pc: 0, ids: ['osc1_model', 'osc1_harmonics', 'osc1_timbre', 'osc1_morph', 'osc1_decay', 'osc1_octave', 'osc1_fine', 'osc1_level'] }],
      [{ title: 'Oscillator 2', pc: 4, ids: ['osc2_model', 'osc2_harmonics', 'osc2_timbre', 'osc2_morph', 'osc2_decay', 'osc2_octave', 'osc2_fine', 'osc2_level'] }],
    ],
    shape: [
      [{ title: 'Filter', pc: 2, ids: ['flt_cutoff', 'flt_res', 'flt_drive', 'flt_env'] },
       { title: 'Filter envelope', pc: 2, env: 'fenv', ids: ['fenv_a', 'fenv_d', 'fenv_s', 'fenv_r'] }],
      [{ title: 'Amp', pc: 5, env: 'aenv', ids: ['aenv_a', 'aenv_d', 'aenv_s', 'aenv_r', 'synth_volume'] }],
    ],
    fx: [
      [{ title: 'Delay', pc: 9, ids: ['dly_time', 'dly_style', 'dly_feedback', 'dly_tone', 'dly_mix'] },
       { title: 'Widener', pc: 11, ids: ['wide_offset', 'wide_mix'] }],
      [{ title: 'Reverb', pc: 7, ids: ['rev_type', 'rev_size', 'rev_decay', 'rev_tone', 'rev_mod', 'rev_predelay', 'rev_lowcut', 'rev_mix'] }],
    ],
    mod: [
      [1, 2, 3].map((n) => ({ title: 'LFO ' + n, pc: LFO_PC[n - 1], lfo: n, ids: [] })),
      [{ title: 'Mod matrix', pc: 10, matrix: true, ids: [] }],
    ],
  };
  // Short labels where the engine's would crowd a knob.
  const SYNTH_LABELS = { flt_res: 'Reso', flt_env: 'Env amt', rev_mod: 'Mod', rev_predelay: 'Pre-delay', synth_volume: 'Volume', dly_time: 'Time',
    lfo1_retrig: 'Retrig', lfo2_retrig: 'Retrig', lfo3_retrig: 'Retrig' };
  // Knobs whose zero sits in the middle.
  const BIPOLAR = new Set(['flt_env', 'osc1_fine', 'osc2_fine', 'wide_offset']);
  // The oscillator models, grouped for the picker (indices into the engine's model list).
  const MODEL_GROUPS = [
    ['Analog', [8, 9, 0, 1]],
    ['FM', [10, 2, 3, 4]],
    ['Spectral', [13, 5, 12, 11, 6, 7]],
    ['Chords & voice', [14, 15]],
    ['Noise', [16, 17, 18]],
    ['Physical', [19, 20]],
    ['Drums', [21, 22, 23]],
  ];
  ui.synthTab = 'osc';
  try { if (SYNTH_TABS[localStorage.getItem('gambler.synthTab')]) ui.synthTab = localStorage.getItem('gambler.synthTab'); } catch (e) { /* storage unavailable */ }

  // Continuous and stepped controls, for js/desktop.js to scroll:
  // node -> { get(), set(value) } in 0..1, or { step(n) } where there are only steps.
  const turnables = new WeakMap();
  const synthCtl = {};   // id -> { update(param), root? }
  let synthById = {};    // the latest synth params by id
  let synthBuilt = false;

  // Knob geometry: a 270-degree sweep from bottom left to bottom right.
  const KNOB_A0 = -135, KNOB_A1 = 135;
  const polar = (r, deg) => {
    const a = (deg - 90) * Math.PI / 180;
    return [50 + r * Math.cos(a), 50 + r * Math.sin(a)];
  };
  const arcPath = (r, d0, d1) => {
    if (Math.abs(d1 - d0) < 0.01) return '';
    const [x0, y0] = polar(r, Math.min(d0, d1));
    const [x1, y1] = polar(r, Math.max(d0, d1));
    return 'M' + x0.toFixed(2) + ' ' + y0.toFixed(2) + 'A' + r + ' ' + r + ' 0 ' + (Math.abs(d1 - d0) > 180 ? 1 : 0) + ' 1 ' + x1.toFixed(2) + ' ' + y1.toFixed(2);
  };

  function makeKnob(p, parent) {
    const root = parent.appendChild(el('div', 'ctl knob'));
    root.innerHTML = '<span class="ctl-label"></span>' +
      '<svg viewBox="0 0 100 100" role="slider" tabindex="0">' +
      '<path class="knob-track" d="' + arcPath(42, KNOB_A0, KNOB_A1) + '"/>' +
      '<path class="knob-value"/>' +
      '<path class="knob-scene"/><circle class="knob-now" r="4"/>' +
      '<circle class="knob-cap" cx="50" cy="50" r="29"/>' +
      '<line class="knob-tick" x1="50" y1="50" x2="50" y2="25"/></svg>' +
      '<b class="ctl-value"></b>';
    $('.ctl-label', root).textContent = SYNTH_LABELS[p.id] || p.label;
    const svg = $('svg', root), valueArc = $('.knob-value', root), tick = $('.knob-tick', root), text = $('.ctl-value', root);
    const sceneArc = $('.knob-scene', root), now = $('.knob-now', root);
    svg.setAttribute('aria-label', p.group + ' ' + (SYNTH_LABELS[p.id] || p.label));
    const bipolar = BIPOLAR.has(p.id);
    // The knob itself (arc and pointer) is always scene A's value. Scene B is the thin outer arc from
    // A's value to B's; while capturing B, turning the knob moves that arc's B end, not the knob.
    let local = null; // the value being set while dragging, ahead of the engine's echo
    let last = p;
    const deg = (n) => KNOB_A0 + n * (KNOB_A1 - KNOB_A0);
    const aNorm = () => (local != null && !capturingB() ? local : (last.a != null ? last.a : last.norm));
    const bNorm = () => (local != null && capturingB() ? local : last.b);
    const draw = () => {
      const a = aNorm(), b = bNorm();
      valueArc.setAttribute('d', arcPath(42, bipolar ? 0 : KNOB_A0, deg(a)));
      const [x, y] = polar(25, deg(a));
      tick.setAttribute('x2', x.toFixed(2));
      tick.setAttribute('y2', y.toFixed(2));
      text.textContent = last.text; // the value of the scene being edited
      svg.setAttribute('aria-valuetext', last.text);
      sceneArc.setAttribute('d', b != null && Math.abs(b - a) > 1e-4 ? arcPath(49, deg(a), deg(b)) : '');
      marker();
    };
    const set = (norm) => {
      local = clamp(norm, 0, 1);
      draw();
      send('setSynthParam', { id: p.id, norm: local });
    };
    let drag = null, lastTap = 0;
    svg.addEventListener('pointerdown', (e) => {
      e.preventDefault();
      const now = Date.now();
      if (now - lastTap < feel.doubleTapMs) { // double tap: out of scene B while capturing it, else the default
        lastTap = 0;
        if (capturingB()) { if (last.b != null) send('clearSynthSceneValue', { id: p.id }); }
        else if (last.def != null) { set(last.def); local = null; }
        return;
      }
      lastTap = now;
      svg.setPointerCapture(e.pointerId);
      drag = { y: e.clientY, x: e.clientX, norm: last.norm, down: { x: e.clientX, y: e.clientY }, fine: e.shiftKey || e.altKey };
      root.classList.add('is-active');
    });
    svg.addEventListener('pointermove', (e) => {
      if (!drag) return;
      // up or right turns it up; 200 px is the full sweep (Shift or Alt: five times finer)
      if (Math.hypot(e.clientX - drag.down.x, e.clientY - drag.down.y) > feel.tapSlop) lastTap = 0; // a drag, not a tap
      const fine = e.shiftKey || e.altKey;
      if (fine !== drag.fine) Object.assign(drag, { fine, x: e.clientX, y: e.clientY, norm: local != null ? local : drag.norm }); // carry on from here
      const px = (drag.y - e.clientY) + (e.clientX - drag.x) * 0.5;
      set(drag.norm + px / (fine ? 1000 : 200));
    });
    const end = () => { drag = null; local = null; root.classList.remove('is-active'); };
    svg.addEventListener('pointerup', end);
    svg.addEventListener('pointercancel', end);
    svg.addEventListener('keydown', (e) => {
      const step = { ArrowUp: 0.01, ArrowRight: 0.01, ArrowDown: -0.01, ArrowLeft: -0.01 }[e.key];
      if (step) { e.preventDefault(); set(last.norm + step * (e.shiftKey ? 0.1 : 1)); local = null; }
    });
    turnables.set(svg, { get: () => last.norm, set: (norm) => { set(norm); local = null; } });
    // where the slider has it now: a dot on the scene arc, between A's value and B's
    function marker() {
      const a = aNorm(), b = bNorm();
      const on = b != null && Math.abs(b - a) > 1e-4;
      now.style.display = on ? '' : 'none';
      if (!on) return;
      const [x, y] = polar(49, deg(a + (b - a) * scenePos()));
      now.setAttribute('cx', x.toFixed(2));
      now.setAttribute('cy', y.toFixed(2));
    }
    return {
      root,
      marker,
      update: (q) => { last = q; draw(); },
    };
  }

  // Choices: a stepper (several values in order), or a stack of buttons (two or three).
  function makeStepper(p, parent) {
    const root = parent.appendChild(el('div', 'ctl stepper'));
    root.innerHTML = '<span class="ctl-label"></span><div class="stepper-box"><button class="icon-btn small" data-d="-1">' + icons.chevL +
      '</button><b class="ctl-value"></b><button class="icon-btn small" data-d="1">' + icons.chevR + '</button></div>';
    $('.ctl-label', root).textContent = SYNTH_LABELS[p.id] || p.label;
    let last = p;
    $$('button', root).forEach((b) => b.setAttribute('aria-label', (b.dataset.d < 0 ? 'Lower ' : 'Raise ') + p.group + ' ' + p.label));
    const step = (n) => {
      const count = last.choices ? last.choices.length : null;
      const value = count ? clamp(last.value + n, 0, count - 1) : last.value + n;
      send('setSynthParam', { id: p.id, value });
    };
    turnables.set(root, { step });
    root.addEventListener('click', (e) => {
      const b = e.target.closest('button');
      if (b) step(+b.dataset.d);
    });
    return { root, update: (q) => { last = q; $('.ctl-value', root).textContent = q.text; } };
  }

  function makeToggle(p, parent) {
    const root = parent.appendChild(el('div', 'ctl toggle'));
    root.innerHTML = '<span class="ctl-label"></span><div class="toggle-box"></div>';
    $('.ctl-label', root).textContent = SYNTH_LABELS[p.id] || p.label;
    const buttons = p.choices.map((c, i) => {
      const b = $('.toggle-box', root).appendChild(el('button', 'chip small'));
      b.textContent = c;
      b.addEventListener('click', () => send('setSynthParam', { id: p.id, value: i }));
      return b;
    });
    return { root, update: (q) => buttons.forEach((b, i) => b.classList.toggle('is-on', i === q.value)) };
  }

  function makeModel(p, parent) {
    const root = parent.appendChild(el('div', 'ctl model'));
    root.innerHTML = '<span class="ctl-label">Model</span><button class="model-btn" aria-haspopup="true"><b></b>' + icons.chevDown + '</button>';
    const btn = $('button', root);
    let last = p;
    btn.addEventListener('click', () => openPopover(btn, (menu) => {
      menu.classList.add('model-menu');
      MODEL_GROUPS.forEach(([group, models]) => {
        menu.appendChild(el('span', 'label')).textContent = group;
        const row = menu.appendChild(el('div', 'model-row'));
        models.forEach((m) => {
          const b = row.appendChild(el('button', 'chip small' + (m === last.value ? ' is-on' : '')));
          b.textContent = last.choices[m];
          b.addEventListener('click', () => { closePopover(); send('setSynthParam', { id: p.id, value: m }); });
        });
      });
    }));
    return { root, update: (q) => { last = q; $('b', btn).textContent = q.text; btn.setAttribute('aria-label', q.group + ' model: ' + q.text); } };
  }

  // An LFO's shape as a small picture: tap it for the next shape (Shift: the previous one).
  const LFO_SHAPES = [
    (x) => Math.sin(2 * Math.PI * x),
    (x) => (x < 0.25 ? 4 * x : x < 0.75 ? 2 - 4 * x : 4 * x - 4),
    (x) => 2 * x - 1,
    (x) => 1 - 2 * x,
    (x) => (x < 0.5 ? 1 : -1),
    (x) => [0.6, -0.3, 0.9, -0.8, 0.2, -0.5, 0.7, -0.1][Math.floor(x * 8) % 8],
    (x) => { const k = [0.6, -0.3, 0.9, -0.8, 0.2, -0.5, 0.7, -0.1, 0.6]; const i = Math.floor(x * 8); const t = x * 8 - i; return k[i] + (k[i + 1] - k[i]) * (0.5 - 0.5 * Math.cos(Math.PI * t)); },
  ];
  function makeShape(n, parent) {
    const id = 'lfo' + n + '_shape';
    const root = parent.appendChild(el('div', 'ctl lfo-shape'));
    root.innerHTML = '<span class="ctl-label">Shape</span><button class="lfo-wave"><svg viewBox="0 0 100 50" preserveAspectRatio="none">' +
      '<line class="lfo-axis" x1="0" y1="25" x2="100" y2="25"/><path class="env-line"/></svg></button><b class="ctl-value"></b>';
    const btn = $('button', root), line = $('.env-line', root);
    let last = null;
    btn.addEventListener('click', (e) => {
      if (!last) return;
      const count = last.choices.length;
      send('setSynthParam', { id, value: (last.value + (e.shiftKey ? count - 1 : 1)) % count });
    });
    return {
      update: (byId) => {
        last = byId[id];
        const phase = byId['lfo' + n + '_phase'].value;
        const f = LFO_SHAPES[last.value] || LFO_SHAPES[0];
        const pts = [];
        for (let i = 0; i <= 96; i++) { const x = i / 96; pts.push([2 + x * 96, 25 - 21 * f(((x * 2 + phase) % 1 + 1) % 1)]); } // two cycles
        line.setAttribute('d', 'M' + pts.map((q) => q[0].toFixed(1) + ' ' + q[1].toFixed(1)).join('L'));
        $('.ctl-value', root).textContent = last.text;
        btn.setAttribute('aria-label', 'LFO ' + n + ' shape: ' + last.text + '. Tap for the next shape');
      },
    };
  }

  // A flat horizontal bar for a mod row's amount: drag sideways (the full width is the full range),
  // double-tap for the default. Bipolar: it fills from the middle.
  function makeBar(p, parent) {
    const root = parent.appendChild(el('div', 'mod-amount'));
    root.innerHTML = '<div class="bar-track" role="slider" tabindex="0"><div class="bar-fill"></div><b class="ctl-value"></b></div>';
    const track = $('.bar-track', root), fill = $('.bar-fill', root), text = $('.ctl-value', root);
    track.setAttribute('aria-label', p.group + ' amount');
    let last = p, local = null, drag = null, lastTap = 0;
    const show = (norm, label) => {
      const a = Math.min(norm, 0.5), b = Math.max(norm, 0.5);
      fill.style.left = a * 100 + '%';
      fill.style.width = (b - a) * 100 + '%';
      text.textContent = label;
      track.setAttribute('aria-valuetext', label);
    };
    const set = (norm) => { local = clamp(norm, 0, 1); show(local, last.text); send('setSynthParam', { id: p.id, norm: local }); };
    track.addEventListener('pointerdown', (e) => {
      e.preventDefault();
      const now = Date.now();
      if (now - lastTap < feel.doubleTapMs && last.def != null) { lastTap = 0; set(last.def); local = null; return; }
      lastTap = now;
      track.setPointerCapture(e.pointerId);
      drag = { x: e.clientX, norm: last.norm, w: track.clientWidth || 100, down: e.clientX, fine: e.shiftKey || e.altKey };
    });
    track.addEventListener('pointermove', (e) => {
      if (!drag) return;
      if (Math.abs(e.clientX - drag.down) > feel.tapSlop) lastTap = 0; // a drag, not a tap
      const fine = e.shiftKey || e.altKey;
      if (fine !== drag.fine) Object.assign(drag, { fine, x: e.clientX, norm: local != null ? local : drag.norm }); // carry on from here
      set(drag.norm + (e.clientX - drag.x) / drag.w / (fine ? 5 : 1));
    });
    const end = () => { drag = null; local = null; };
    track.addEventListener('pointerup', end);
    track.addEventListener('pointercancel', end);
    track.addEventListener('keydown', (e) => {
      const step = { ArrowRight: 0.01, ArrowUp: 0.01, ArrowLeft: -0.01, ArrowDown: -0.01 }[e.key];
      if (step) { e.preventDefault(); set(last.norm + step); local = null; }
    });
    turnables.set(track, { get: () => last.norm, set: (norm) => { set(norm); local = null; } });
    return { update: (q) => { last = q; if (local == null) show(q.norm, q.text); else text.textContent = q.text; } };
  }

  // One mod matrix row: which LFO (or off), what it moves, and how far.
  function makeModRow(n, byId, parent) {
    const row = parent.appendChild(el('div', 'mod-row'));
    row.appendChild(el('span', 'mod-num')).textContent = n;
    const src = row.appendChild(el('div', 'mod-src'));
    const srcButtons = ['Off', '1', '2', '3'].map((label, i) => {
      const b = src.appendChild(el('button', 'chip small'));
      b.textContent = label;
      b.setAttribute('aria-label', 'Mod ' + n + ' source: ' + (i ? 'LFO ' + i : 'off'));
      if (i) b.style.setProperty('--c', 'var(--lfo' + i + ')');
      b.addEventListener('click', () => send('setSynthParam', { id: 'mod' + n + '_source', value: i }));
      return b;
    });
    const target = row.appendChild(el('button', 'model-btn mod-target'));
    target.innerHTML = '<b></b>' + icons.chevDown;
    target.addEventListener('click', () => openPopover(target, (menu) => {
      menu.classList.add('model-menu', 'target-menu');
      const current = S.synth.params.find((q) => q.id === 'mod' + n + '_target').value;
      const pick = (value) => { closePopover(); send('setSynthParam', { id: 'mod' + n + '_target', value }); };
      const none = menu.appendChild(el('button', 'chip small' + (current === 0 ? ' is-on' : '')));
      none.textContent = 'None';
      none.addEventListener('click', () => pick(0));
      const groups = new Map();
      (S.synth.modTargets || []).forEach((t, i) => {
        const p = synthById[t.id];
        const group = p ? p.group : 'Scene';
        if (!groups.has(group)) groups.set(group, []);
        groups.get(group).push([i + 1, p ? (SYNTH_LABELS[t.id] || p.label) : t.label]);
      });
      groups.forEach((items, group) => {
        menu.appendChild(el('span', 'label')).textContent = group;
        const r = menu.appendChild(el('div', 'model-row'));
        items.forEach(([value, label]) => {
          const b = r.appendChild(el('button', 'chip small' + (value === current ? ' is-on' : '')));
          b.textContent = label;
          b.addEventListener('click', () => pick(value));
        });
      });
    }));
    const amount = makeBar(byId['mod' + n + '_amount'], row);
    return {
      update: (byIdNow) => {
        const s = byIdNow['mod' + n + '_source'].value;
        const t = byIdNow['mod' + n + '_target'].value;
        srcButtons.forEach((b, i) => b.classList.toggle('is-on', i === s));
        const info = t > 0 && S.synth.modTargets ? S.synth.modTargets[t - 1] : null;
        const p = info && synthById[info.id];
        $('b', target).textContent = !info ? 'None' : p ? (p.group.startsWith('Osc') ? 'Osc ' + p.group.slice(-1) + ' ' : p.group + ' ') + (SYNTH_LABELS[info.id] || p.label).toLowerCase() : info.label;
        target.setAttribute('aria-label', 'Mod ' + n + ' target: ' + $('b', target).textContent);
        row.classList.toggle('is-idle', s === 0 || t === 0);
        row.style.setProperty('--c', s > 0 ? 'var(--lfo' + s + ')' : 'var(--line)');
        amount.update(byIdNow['mod' + n + '_amount']);
      },
    };
  }

  // An envelope's shape from its four times/levels: segments on a square-root time scale, so
  // 1 ms and 10 s both stay visible, with the engine's analogue curves.
  function makeEnvGraph(prefix, parent) {
    const root = parent.appendChild(el('div', 'env-graph'));
    root.innerHTML = '<svg viewBox="0 0 100 50" preserveAspectRatio="none"><path class="env-fill"/><path class="env-line"/></svg>';
    const fill = $('.env-fill', root), line = $('.env-line', root);
    return {
      update: (byId) => {
        const v = (k) => byId[prefix + '_' + k].value;
        const w = (t) => Math.sqrt(t);
        const a = w(v('a')), d = w(v('d')), r = w(v('r')), hold = 0.9;
        const scale = 96 / (a + d + hold + r);
        const top = 4, bottom = 48, s = bottom - v('s') * (bottom - top);
        const pts = [];
        const seg = (x0, x1, f) => { for (let i = 0; i <= 12; i++) { const t = i / 12; pts.push([x0 + (x1 - x0) * t, f(t)]); } };
        let x = 2;
        seg(x, x += a * scale, (t) => bottom - (bottom - top) * (1 - Math.exp(-3 * t)) / (1 - Math.exp(-3)));
        seg(x, x += d * scale, (t) => s + (top - s) * Math.exp(-4.6 * t));
        seg(x, x += hold * scale, () => s);
        seg(x, x += r * scale, (t) => bottom + (s - bottom) * Math.exp(-4.6 * t));
        const dPath = 'M' + pts.map((q) => q[0].toFixed(1) + ' ' + q[1].toFixed(1)).join('L');
        line.setAttribute('d', dPath);
        fill.setAttribute('d', dPath + 'L' + pts[pts.length - 1][0].toFixed(1) + ' ' + bottom + 'L2 ' + bottom + 'Z');
      },
    };
  }

  const envGraphs = [];
  function buildSynth(byId) {
    const pagesEl = $('#synth-pages');
    Object.entries(SYNTH_TABS).forEach(([tab, rows]) => {
      const page = pagesEl.appendChild(el('div', 'synth-page'));
      page.dataset.tab = tab;
      rows.forEach((cards) => {
        const row = page.appendChild(el('div', 'synth-row'));
        cards.forEach((card) => {
          const c = row.appendChild(el('div', 'synth-card'));
          c.dataset.pc = card.pc;
          c.appendChild(el('span', 'label card-title')).textContent = card.title;
          const body = c.appendChild(el('div', 'card-body'));
          if (card.env) envGraphs.push(makeEnvGraph(card.env, body));
          if (card.lfo) {
            const n = card.lfo;
            c.dataset.lfo = n;
            envGraphs.push(makeShape(n, body));
            const rate = body.appendChild(el('div', 'lfo-rate'));
            synthCtl['lfo' + n + '_rate'] = makeStepper(byId['lfo' + n + '_rate'], rate);
            synthCtl['lfo' + n + '_hz'] = makeKnob(byId['lfo' + n + '_hz'], rate);
            synthCtl['lfo' + n + '_phase'] = makeKnob(byId['lfo' + n + '_phase'], body);
            const stack = body.appendChild(el('div', 'ctl-stack'));
            synthCtl['lfo' + n + '_sync'] = makeToggle(byId['lfo' + n + '_sync'], stack);
            synthCtl['lfo' + n + '_retrig'] = makeToggle(byId['lfo' + n + '_retrig'], stack);
            envGraphs.push({ update: (b) => { rate.dataset.sync = b['lfo' + n + '_sync'].value; } });
          }
          if (card.matrix) {
            body.classList.add('mod-grid');
            for (let n = 1; n <= MOD_ROWS; n++) envGraphs.push(makeModRow(n, byId, body));
          }
          card.ids.forEach((id) => {
            const p = byId[id];
            if (!p) return;
            if (id.endsWith('_model')) synthCtl[id] = makeModel(p, body);
            else if (p.choices && p.choices.length <= 3) synthCtl[id] = makeToggle(p, body);
            else if (p.choices || id.endsWith('_octave')) synthCtl[id] = makeStepper(p, body);
            else synthCtl[id] = makeKnob(p, body);
          });
        });
      });
    });
    const mode = byId.synth_mode;
    if (mode) {
      mode.choices.forEach((c, i) => {
        const b = $('#synth-mode').appendChild(el('button'));
        b.textContent = c;
        b.addEventListener('click', () => send('setSynthParam', { id: 'synth_mode', value: i }));
      });
    }
    synthBuilt = true;
  }

  function drawSynth() {
    const synth = S.synth;
    const byId = {};
    synth.params.forEach((p) => { byId[p.id] = p; });
    synthById = byId;
    if (!synthBuilt) buildSynth(byId);
    $('#synth-on').classList.toggle('is-on', synth.on);
    $('#synth-on').setAttribute('aria-pressed', synth.on ? 'true' : 'false');
    $('#synth').classList.toggle('is-off', !synth.on);
    $('#patch-label').textContent = synth.patch || 'Patches';
    $$('#synth-tabs button').forEach((b) => b.classList.toggle('is-on', b.dataset.t === ui.synthTab));
    $$('.synth-page').forEach((pg) => { pg.hidden = pg.dataset.tab !== ui.synthTab; });
    $$('.synth-card').forEach((c) => c.style.setProperty('--c', S.colours[+c.dataset.pc]));
    LFO_PC.forEach((pc, i) => $('#synth').style.setProperty('--lfo' + (i + 1), S.colours[pc]));
    // knobs an LFO moves: a mark in the (first) LFO's colour
    const modulated = {};
    for (let n = 1; n <= MOD_ROWS; n++) {
      const src = byId['mod' + n + '_source'], tgt = byId['mod' + n + '_target'], amt = byId['mod' + n + '_amount'];
      if (!src || !tgt || src.value === 0 || tgt.value === 0 || amt.value === 0 || !synth.modTargets) continue;
      const info = synth.modTargets[tgt.value - 1];
      if (info && !modulated[info.id]) modulated[info.id] = src.value;
    }
    Object.entries(synthCtl).forEach(([id, ctl]) => {
      if (!ctl.root) return;
      ctl.root.classList.toggle('in-b', !!byId[id] && byId[id].b != null);
      ctl.root.classList.toggle('is-mod', !!modulated[id]);
      if (modulated[id]) ctl.root.style.setProperty('--mc', 'var(--lfo' + modulated[id] + ')');
    });
    if (byId.synth_mode) $$('#synth-mode button').forEach((b, i) => b.classList.toggle('is-on', i === byId.synth_mode.value));
    Object.entries(synthCtl).forEach(([id, ctl]) => { if (byId[id]) ctl.update(byId[id]); });
    envGraphs.forEach((g) => g.update(byId));
  }

  $('#synth-on').addEventListener('click', () => send('setSynthParam', { id: 'synth_on', value: S.synth.on ? 0 : 1 }));
  $('#synth-tabs').addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    ui.synthTab = b.dataset.t;
    remember('gambler.synthTab', ui.synthTab);
    render();
  });
  $('#patch-prev').addEventListener('click', () => send('cycleSynthPatch', { dir: -1 }));
  $('#patch-next').addEventListener('click', () => send('cycleSynthPatch', { dir: 1 }));

  // The A/B scene slider (top bar): drag between the scenes. A is everything as it is; tap B to
  // capture into scene B (knobs, notes, chance and the Roll odds show and set B) and tap it again to
  // stop. Hold B to clear scene B. Notes switch at halfway; the rest glides.
  let sceneLocal = null; // position while dragging, ahead of the engine's echo
  const sceneState = () => (S && S.scene) || { pos: 0, editing: 'A', changes: 0, synthChanges: 0 };
  const capturingB = () => sceneState().editing === 'B';
  const scenePos = () => (sceneLocal != null ? sceneLocal : sceneState().pos);
  function drawScene() {
    const scene = sceneState();
    const pos = scenePos();
    const track = $('#scene-track');
    track.style.setProperty('--pos', pos);
    track.setAttribute('aria-valuetext', Math.round(pos * 100) + '% to B');
    const editingB = scene.editing === 'B';
    $('#scene-b').classList.toggle('is-on', editingB);
    $('#scene-b').setAttribute('aria-pressed', editingB ? 'true' : 'false');
    $('#scene-b').dataset.changes = scene.changes || '';
    document.body.classList.toggle('capturing-b', editingB);
  }
  const setScene = (pos) => {
    sceneLocal = clamp(pos, 0, 1);
    drawScene();
    Object.values(synthCtl).forEach((c) => c.marker && c.marker());
    send('setScenePos', { pos: sceneLocal });
  };
  (() => {
    const b = $('#scene-b');
    let timer = null, held = false;
    const cancel = () => { clearTimeout(timer); timer = null; };
    b.addEventListener('pointerdown', () => {
      held = false;
      cancel();
      timer = setTimeout(() => { // a hold: clear scene B, after a confirmation
        timer = null;
        held = true;
        const changes = sceneState().changes || 0;
        openPopover(b, (root) => {
          if (!changes) { root.appendChild(el('div', 'menu-empty', 'Scene B is the same as A.')); return; }
          root.appendChild(menuItem('close', 'Clear scene B (' + changes + ' changed)', () => { closePopover(); send('clearSceneB'); }));
          root.appendChild(menuItem(null, 'Cancel', closePopover));
        });
      }, 700);
    });
    b.addEventListener('pointerup', cancel);
    b.addEventListener('pointerleave', cancel);
    b.addEventListener('pointercancel', cancel);
    b.addEventListener('contextmenu', (e) => e.preventDefault());
    b.addEventListener('click', () => {
      if (held) { held = false; return; } // the hold opened the menu; not a toggle
      send('editScene', { scene: capturingB() ? 'A' : 'B' });
    });
  })();
  (() => {
    const track = $('#scene-track');
    let dragging = false;
    turnables.set(track, { get: scenePos, set: (pos) => { setScene(pos); sceneLocal = null; } });
    const at = (e) => { const r = track.getBoundingClientRect(); return (e.clientX - r.left) / Math.max(1, r.width); };
    track.addEventListener('pointerdown', (e) => { e.preventDefault(); dragging = true; track.setPointerCapture(e.pointerId); setScene(at(e)); });
    track.addEventListener('pointermove', (e) => { if (dragging) setScene(at(e)); });
    const end = () => { dragging = false; sceneLocal = null; };
    track.addEventListener('pointerup', end);
    track.addEventListener('pointercancel', end);
    track.addEventListener('keydown', (e) => {
      const step = { ArrowRight: 0.05, ArrowUp: 0.05, ArrowLeft: -0.05, ArrowDown: -0.05 }[e.key];
      if (step) { e.preventDefault(); setScene(sceneState().pos + step); sceneLocal = null; }
    });
  })();

  // ================================================================ locks
  // Lock lanes (state.locks): each lane is a line over its own length (1..32 steps, 8 cells a
  // step, 0..1 of its target's range) that moves a synth setting or sends a MIDI CC. Drag across a
  // lane to draw. The dice-and-Roll chip links a lane to Roll: while Roll is held, linked lanes
  // record a new random line where the playhead passes (dashed until it's written).
  const LOCK_PC = [1, 4, 7, 10, 2, 5, 8, 11]; // lane colours: note colours, by uid
  const CC_NAMES = { 1: 'Mod wheel', 2: 'Breath', 7: 'Volume', 10: 'Pan', 11: 'Expression', 71: 'Resonance', 72: 'Release',
    73: 'Attack', 74: 'Brightness', 75: 'Decay', 76: 'Vibrato rate', 77: 'Vibrato depth', 91: 'Reverb', 93: 'Chorus' };
  const LOCK_CCS = [74, 71, 1, 73, 72, 75, 10, 11, 91, 93, 76, 77];
  const CELL_CHARS = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_';
  const cellCode = {};
  for (let i = 0; i < 64; i++) cellCode[CELL_CHARS[i]] = i;
  function decodeCells(text, count) {
    const out = new Float32Array(count);
    for (let i = 0; i < count; i++) {
      const hi = cellCode[text[i * 2]], lo = cellCode[text[i * 2 + 1]];
      out[i] = hi == null ? 0.5 : (hi * 64 + (lo || 0)) / 4095;
    }
    return out;
  }
  const locksState = () => (S && S.locks) || { lanes: [], write: 1, max: 8, maxSteps: 32, cellsPerStep: 8, synthTargets: false };
  const lockTargets = () => (S.synth && locksState().synthTargets ? S.synth.modTargets.filter((t) => t.id !== 'scene_pos') : []);
  function lockLabel(target) {
    if (target.startsWith('cc:')) {
      const n = +target.slice(3);
      return 'CC ' + n + (CC_NAMES[n] ? ' ' + CC_NAMES[n] : '');
    }
    const id = target.slice(6);
    const t = S.synth && S.synth.modTargets.find((x) => x.id === id);
    return t ? t.label : id;
  }
  const lockValueText = (target, v) => (target.startsWith('cc:') ? String(Math.round(v * 127)) : Math.round(v * 100) + '%');

  const lockViews = new Map(); // uid -> view
  let lockOrder = '';
  // the lanes' playhead: from tick events, moved on smoothly between them
  const lockClock = { step: -1, at: 0, dur: 125 };
  // a drawing in progress (and until the engine's echo arrives): uid -> cells
  const lockLocal = new Map();
  const lockRangeLocal = new Map();

  function lockHead(l) {
    if (!S || S.transport === 'stopped' || lockClock.step < 0) return null;
    const frac = S.transport === 'playing' ? Math.min(0.999, (performance.now() - lockClock.at) / lockClock.dur) : 0;
    return ((lockClock.step % l.length) + l.length) % l.length + frac;
  }
  function viewSteps() {
    const longest = locksState().lanes.reduce((m, l) => Math.max(m, l.length), 0);
    return longest > 16 ? 32 : 16;
  }

  function buildLockLane(uid) {
    const root = el('div', 'lock-lane');
    root.innerHTML =
      '<button class="lock-edge" aria-label="Mute or unmute this lane"></button>' +
      '<div class="lock-side">' +
      '<div class="lock-row lock-head-row"><button class="lock-target" aria-haspopup="true"></button>' +
      '<button class="icon-btn small lock-roll" aria-label="Draw a new random line">' + icons.random + '</button>' +
      '<button class="icon-btn small lock-remove" aria-label="Remove this lane">' + icons.close + '</button></div>' +
      '<div class="lock-row"><button class="chip small lock-link" title="Linked: holding Roll records new random lines into this lane">' + icons.dice + 'Roll</button>' +
      '<button class="chip small lock-snap" title="Hold each step\u2019s value instead of gliding">Snap</button>' +
      '<div class="lock-len" role="group" aria-label="Lane length in steps"><button class="dn" aria-label="Shorter">\u2212</button><b></b><button class="up" aria-label="Longer">+</button></div></div>' +
      '<div class="lock-range" role="slider" aria-label="Range for random lines"><i></i><span><b class="lo"></b><b class="hi"></b></span></div>' +
      '</div>' +
      '<div class="lock-canvas"><canvas></canvas><i class="lock-playhead" hidden></i><i class="lock-dot" hidden></i><span class="lock-readout" hidden></span></div>';
    const lane = () => locksState().lanes.find((l) => l.uid === uid);
    const set = (fields) => send('setLockLane', Object.assign({ uid }, fields));
    $('.lock-edge', root).addEventListener('click', () => { const l = lane(); if (l) set({ on: !l.on }); });
    $('.lock-target', root).addEventListener('click', (e) => openLockTargets(e.currentTarget, uid));
    $('.lock-roll', root).addEventListener('click', () => send('rollLockLane', { uid }));
    $('.lock-remove', root).addEventListener('click', () => send('removeLockLane', { uid }));
    $('.lock-link', root).addEventListener('click', () => { const l = lane(); if (l) set({ linked: !l.linked }); });
    $('.lock-snap', root).addEventListener('click', () => { const l = lane(); if (l) set({ snap: !l.snap }); });
    const stepLength = (n) => { const l = lane(); if (l) set({ length: clamp(l.length + n, 1, locksState().maxSteps) }); };
    $('.lock-len .dn', root).addEventListener('click', () => stepLength(-1));
    $('.lock-len .up', root).addEventListener('click', () => stepLength(1));
    turnables.set($('.lock-len', root), { step: stepLength });

    // range: one strip; drag whichever end is nearer
    (() => {
      const strip = $('.lock-range', root);
      let grab = null;
      const at = (e) => { const r = strip.getBoundingClientRect(); return clamp((e.clientX - r.left) / Math.max(1, r.width), 0, 1); };
      const move = (e) => {
        const l = lane();
        if (!l || !grab) return;
        const cur = lockRangeLocal.get(uid) || { min: l.min, max: l.max };
        cur[grab] = at(e);
        if (cur.min > cur.max) { const t = cur.min; cur.min = cur.max; cur.max = t; grab = grab === 'min' ? 'max' : 'min'; }
        lockRangeLocal.set(uid, cur);
        set({ min: cur.min, max: cur.max });
        drawLocks();
      };
      strip.addEventListener('pointerdown', (e) => {
        const l = lane();
        if (!l) return;
        strip.setPointerCapture(e.pointerId);
        const v = at(e);
        grab = Math.abs(v - l.min) < Math.abs(v - l.max) ? 'min' : 'max';
        move(e);
      });
      strip.addEventListener('pointermove', move);
      const end = () => { grab = null; setTimeout(() => { lockRangeLocal.delete(uid); drawLocks(); }, 300); };
      strip.addEventListener('pointerup', end);
      strip.addEventListener('pointercancel', end);
    })();

    // drawing: drag across the line; Snap draws whole steps
    const wrap = $('.lock-canvas', root);
    const canvas = $('canvas', wrap);
    const readout = $('.lock-readout', wrap);
    let draw = null; // { last: {x, v}, lo, hi }
    const PAD = 6;
    const locate = (e) => {
      const r = canvas.getBoundingClientRect();
      return {
        x: ((e.clientX - r.left) / Math.max(1, r.width)) * viewSteps(),
        v: clamp(1 - (e.clientY - r.top - PAD) / Math.max(1, r.height - PAD * 2), 0, 1),
      };
    };
    let sendQueued = false;
    const flush = () => {
      sendQueued = false;
      const cells = lockLocal.get(uid);
      if (!draw || !cells || draw.lo > draw.hi) return;
      send('drawLock', { uid, from: draw.lo, values: Array.from(cells.slice(draw.lo, draw.hi + 1), (v) => Math.round(v * 4095) / 4095) });
      draw.lo = Infinity;
      draw.hi = -Infinity;
    };
    const paint = (from, to) => {
      const l = lane();
      const cells = lockLocal.get(uid);
      if (!l || !cells) return;
      const cps = locksState().cellsPerStep, n = l.length * cps;
      const a = from.x <= to.x ? from : to, b = from.x <= to.x ? to : from;
      let c0 = Math.floor(a.x * cps), c1 = Math.floor(b.x * cps);
      for (let c = Math.max(0, c0); c <= Math.min(n - 1, c1); c++) {
        const t = c1 > c0 ? (c - c0) / (c1 - c0) : 1;
        const v = a.v + (b.v - a.v) * t;
        const first = l.snap ? Math.floor(c / cps) * cps : c;
        const last = l.snap ? first + cps - 1 : c;
        for (let k = first; k <= last; k++) cells[k] = v;
        draw.lo = Math.min(draw.lo, first);
        draw.hi = Math.max(draw.hi, last);
      }
      readout.hidden = false;
      readout.textContent = lockValueText(l.target, to.v);
      if (!sendQueued) { sendQueued = true; requestAnimationFrame(flush); }
      drawLockCanvas(uid);
    };
    wrap.addEventListener('pointerdown', (e) => {
      const l = lane();
      if (!l) return;
      const p = locate(e);
      if (p.x >= l.length) return; // past the lane's end
      wrap.setPointerCapture(e.pointerId);
      lockLocal.set(uid, decodeCells(l.cells, locksState().maxSteps * locksState().cellsPerStep));
      draw = { last: p, lo: Infinity, hi: -Infinity, uid };
      paint(p, p);
    });
    wrap.addEventListener('pointermove', (e) => {
      if (!draw) return;
      const p = locate(e);
      paint(draw.last, p);
      draw.last = p;
    });
    const end = () => {
      if (!draw) return;
      flush();
      draw = null;
      readout.hidden = true;
      ui.lockEchoPending = uid; // keep the local line until the engine's state comes back
    };
    wrap.addEventListener('pointerup', end);
    wrap.addEventListener('pointercancel', end);

    return { root, canvas, wrap, lane, line: $('.lock-playhead', wrap), dot: $('.lock-dot', wrap), shown: null };
  }

  const LOCK_PAD = 6; // above and below the line
  // a lane's value at x steps
  function lockValueAt(l, cells, x, cps) {
    const n = l.length * cps;
    if (l.snap) return cells[(Math.floor(x) * cps) % n];
    const c = x * cps, i0 = Math.floor(c) % n, f = c - Math.floor(c);
    return cells[i0] + (cells[(i0 + 1) % n] - cells[i0]) * f;
  }

  function drawLockCanvas(uid) {
    const view = lockViews.get(uid);
    const l = view && view.lane();
    if (!l) return;
    const { canvas, wrap } = view;
    const dpr = window.devicePixelRatio || 1;
    const w = wrap.clientWidth, h = wrap.clientHeight;
    if (!w || !h) return;
    if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
      canvas.width = Math.round(w * dpr);
      canvas.height = Math.round(h * dpr);
    }
    const g = canvas.getContext('2d');
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    g.clearRect(0, 0, w, h);
    const L = locksState();
    const steps = viewSteps(), cps = L.cellsPerStep;
    const col = S.colours[LOCK_PC[l.uid % LOCK_PC.length]];
    const PAD = LOCK_PAD;
    const X = (x) => (x / steps) * w;
    const Y = (v) => PAD + (1 - v) * (h - PAD * 2);
    const cells = lockLocal.get(uid) || decodeCells(l.cells, L.maxSteps * cps);
    const valueAt = (arr, x) => lockValueAt(l, arr, x, cps);

    // step grid; past the lane's end: shaded, with the loop's repeats faint
    for (let i = 0; i < steps; i++) {
      g.fillStyle = i % 4 === 0 ? 'rgba(255,255,255,0.06)' : 'rgba(255,255,255,0.03)';
      g.fillRect(X(i) + 1, 0, X(1) - 2, h);
    }
    const end = X(l.length);
    if (l.length < steps) {
      g.fillStyle = 'rgba(20,20,20,0.55)';
      g.fillRect(end, 0, w - end, h);
      g.strokeStyle = 'rgba(255,245,225,0.45)';
      g.lineWidth = 1.5;
      g.beginPath(); g.moveTo(end, 0); g.lineTo(end, h); g.stroke();
    }
    const range = lockRangeLocal.get(uid) || l;
    g.fillStyle = col;
    g.globalAlpha = 0.08;
    g.fillRect(0, Y(range.max), end, Y(range.min) - Y(range.max));
    g.globalAlpha = 1;

    const trace = (arr, from, to, off) => {
      g.beginPath();
      for (let px = X(from); px <= X(to) + 0.5; px += 1.5) {
        const x = Math.min((px / w) * steps, to - 1e-6) - off;
        const y = Y(valueAt(arr, x));
        px === X(from) ? g.moveTo(px, y) : g.lineTo(px, y);
      }
    };
    trace(cells, 0, l.length, 0);
    g.lineTo(end, h); g.lineTo(0, h); g.closePath();
    g.fillStyle = col; g.globalAlpha = 0.16; g.fill(); g.globalAlpha = 1;
    trace(cells, 0, l.length, 0);
    g.strokeStyle = col; g.lineWidth = 2.5; g.lineJoin = 'round'; g.stroke();
    for (let off = l.length; off < steps; off += l.length) {
      trace(cells, off, Math.min(steps, off + l.length), off);
      g.strokeStyle = col; g.globalAlpha = 0.3; g.lineWidth = 1.5; g.stroke(); g.globalAlpha = 1;
    }
    // recording: the new line, dashed, that the playhead is writing in
    if (l.ghost) {
      const ghost = decodeCells(l.ghost, L.maxSteps * cps);
      trace(ghost, 0, l.length, 0);
      g.setLineDash([3, 4]); g.strokeStyle = col; g.globalAlpha = 0.75; g.lineWidth = 1.5; g.stroke();
      g.setLineDash([]); g.globalAlpha = 1;
    }
    view.shown = { l, cells, steps, cps, w, h };
    moveLockHead(view);
  }

  // The playhead is two small layers over the canvas, moved every frame: the line itself is only
  // redrawn when it changes.
  function moveLockHead(view) {
    const v = view.shown;
    const head = v ? lockHead(v.l) : null;
    if (view.line.hidden !== (head == null)) view.line.hidden = view.dot.hidden = head == null;
    if (head == null) return;
    const x = (head / v.steps) * v.w;
    const y = LOCK_PAD + (1 - lockValueAt(v.l, v.cells, head, v.cps)) * (v.h - LOCK_PAD * 2);
    view.line.style.transform = 'translateX(' + x.toFixed(1) + 'px)';
    view.dot.style.transform = 'translate(' + x.toFixed(1) + 'px,' + y.toFixed(1) + 'px)';
  }

  function drawLocks() {
    const L = locksState();
    const lanesEl = $('#lock-lanes');
    const order = L.lanes.map((l) => l.uid).join(',');
    if (order !== lockOrder) {
      lockOrder = order;
      lanesEl.innerHTML = '';
      const keep = new Map();
      L.lanes.forEach((l) => {
        const view = lockViews.get(l.uid) || buildLockLane(l.uid);
        keep.set(l.uid, view);
        lanesEl.appendChild(view.root);
      });
      lockViews.clear();
      keep.forEach((v, k) => lockViews.set(k, v));
      if (!L.lanes.length) {
        const empty = el('div', 'lock-empty', '<div>Lanes move a ' + (L.synthTargets ? 'synth setting or send a MIDI CC' : 'MIDI CC') +
          ' as the sequence plays, each over its own length.</div>');
        const add = el('button', 'chip solid', 'Add a lane');
        add.addEventListener('click', () => send('addLockLane'));
        empty.appendChild(add);
        lanesEl.appendChild(empty);
      }
    }
    $('#lock-add').disabled = L.lanes.length >= L.max;
    setHTML($('#lock-hint'), L.lanes.length ? 'Hold <b>Roll</b> to record new lines into the lanes linked to it' : '');
    $$('#lock-write button').forEach((b) => b.classList.toggle('is-on', Math.abs(+b.dataset.v - L.write) < 0.01));
    L.lanes.forEach((l) => {
      const view = lockViews.get(l.uid);
      const root = view.root;
      root.style.setProperty('--c', S.colours[LOCK_PC[l.uid % LOCK_PC.length]]);
      root.classList.toggle('is-off', !l.on);
      const target = $('.lock-target', root);
      target.textContent = lockLabel(l.target);
      target.classList.toggle('is-dead', l.live === false);
      target.title = l.live === false ? 'Synth settings only move in the standalone app' : '';
      $('.lock-link', root).classList.toggle('is-on', l.linked);
      $('.lock-snap', root).classList.toggle('is-on', l.snap);
      $('.lock-len b', root).textContent = l.length;
      const range = lockRangeLocal.get(l.uid) || l;
      const bar = $('.lock-range i', root);
      bar.style.left = range.min * 100 + '%';
      bar.style.width = (range.max - range.min) * 100 + '%';
      $('.lock-range .lo', root).textContent = lockValueText(l.target, range.min);
      $('.lock-range .hi', root).textContent = lockValueText(l.target, range.max);
      drawLockCanvas(l.uid);
    });
  }

  // while playing, the playheads move between ticks: a frame loop that runs only then
  let lockAnimating = false;
  function runLockAnimation() {
    if (lockAnimating) return;
    const wanted = () => S && view() === 'locks' && S.transport === 'playing' && lockViews.size > 0;
    if (!wanted()) return;
    lockAnimating = true;
    (function frame() {
      if (!wanted()) { lockAnimating = false; return; }
      lockViews.forEach(moveLockHead);
      requestAnimationFrame(frame);
    })();
  }
  if (window.ResizeObserver) new ResizeObserver(() => { if (S && view() === 'locks') drawLocks(); }).observe($('#lock-lanes'));

  $('#lock-add').addEventListener('click', () => send('addLockLane'));
  $('#lock-write').addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (b) send('setLockWrite', { amount: +b.dataset.v });
  });

  function openLockTargets(anchor, uid) {
    openPopover(anchor, (root) => {
      root.classList.add('model-menu', 'lock-menu');
      const lane = locksState().lanes.find((l) => l.uid === uid);
      if (!lane) return;
      const used = new Set(locksState().lanes.map((l) => l.target));
      const pick = (target) => { closePopover(); send('setLockLane', { uid, target }); };
      const group = (title, items) => {
        root.appendChild(el('div', 'label', title));
        const row = root.appendChild(el('div', 'model-row'));
        items.forEach(([target, label]) => {
          const b = row.appendChild(el('button', 'chip small' + (target === lane.target ? ' is-on' : used.has(target) ? ' is-used' : '')));
          b.textContent = label;
          b.addEventListener('click', () => pick(target));
        });
      };
      const synth = lockTargets().map((t) => ['synth:' + t.id, t.label]);
      const ccs = LOCK_CCS.map((n) => ['cc:' + n, lockLabel('cc:' + n)]);
      const surprise = root.appendChild(el('button', 'chip small', icons.dice + 'Surprise me'));
      surprise.style.alignSelf = 'flex-start';
      surprise.style.display = 'inline-flex';
      surprise.style.gap = '4px';
      surprise.addEventListener('click', () => {
        const pool = (synth.length ? synth : ccs).map((x) => x[0]);
        const fresh = pool.filter((t) => !used.has(t));
        const from = fresh.length ? fresh : pool;
        pick(from[Math.floor(Math.random() * from.length)]);
      });
      if (synth.length) group('Synth', synth);
      group('MIDI CC (output channel)', ccs);
      const row = el('form', 'menu-row', '<input type="number" min="0" max="127" inputmode="numeric" placeholder="Any CC, 0\u2013127" aria-label="CC number"><button class="chip solid" type="submit">Use</button>');
      row.addEventListener('submit', (ev) => {
        ev.preventDefault();
        const n = Math.round(+$('input', row).value);
        if ($('input', row).value !== '' && n >= 0 && n <= 127) pick('cc:' + n);
      });
      root.appendChild(row);
    });
  }

  // The range strip shows all 128 MIDI notes as keys; note n fills [n/128, (n+1)/128) of the width.
  const notePct = (n) => (n / 128) * 100 + '%';
  (function buildRangeKeys() {
    // A keyboard: white keys across the full height, black keys over the top 58%.
    const pos = (n) => (n / 128) * 100 + '%';
    const black = [];
    const seams = [];
    for (let n = 0; n < 128; n++) {
      if ([1, 3, 6, 8, 10].includes(n % 12)) black.push('transparent ' + pos(n), '#262523 ' + pos(n), '#262523 ' + pos(n + 1), 'transparent ' + pos(n + 1));
      if (n > 0 && (n % 12 === 0 || n % 12 === 5)) seams.push('transparent calc(' + pos(n) + ' - 1px)', '#3a3835 calc(' + pos(n) + ' - 1px)', '#3a3835 ' + pos(n), 'transparent ' + pos(n));
    }
    const track = $('#range-track');
    track.style.backgroundImage = 'linear-gradient(90deg, ' + black.join(', ') + '), linear-gradient(90deg, ' + seams.join(', ') + ')';
    track.style.backgroundSize = '100% 58%, 100% 100%';
    track.style.backgroundRepeat = 'no-repeat';
    const octaves = $('#range-octaves');
    for (let n = 0; n < 128; n += 12) {
      const label = el('span', 'range-octave', noteName(n));
      label.style.left = notePct(n);
      label.dataset.note = n;
      octaves.appendChild(label);
    }
  })();

  // Hide octave names that a range edge would cut through (the range's badge names its ends).
  function hideCutOctaves() {
    const width = $('#range-track').clientWidth;
    if (!width) return;
    const edges = S.ranges.flatMap((r) => [(r.min / 128) * width, ((r.max + 1) / 128) * width]);
    const margin = 6; // the range border plus a little air
    $('#range-octaves').querySelectorAll('.range-octave').forEach((label) => {
      const left = label.offsetLeft + 3; // matches the label's translateX
      const right = left + label.offsetWidth;
      label.style.visibility = edges.some((x) => x > left - margin && x < right + margin) ? 'hidden' : '';
    });
  }
  window.addEventListener('resize', () => { if (S) render(); }); // octave labels and the page frame are placed in pixels

  let rangeEls = [];
  let chordMarks = []; // the held chord drawn over the range strip
  function drawRanges() {
    const track = $('#range-track');
    if (rangeEls.length !== S.ranges.length) {
      rangeEls.forEach((parts) => Object.values(parts).forEach((node) => node.remove()));
      chordMarks.forEach((mark) => mark.remove());
      chordMarks = [];
      rangeEls = S.ranges.map(() => {
        const parts = { fill: el('div', 'range-fill', '<span></span>'), min: el('div', 'range-handle'), max: el('div', 'range-handle') };
        track.append(parts.fill, parts.min, parts.max);
        return parts;
      });
    }
    ui.range = clamp(ui.range, 0, S.ranges.length - 1);
    S.ranges.forEach((r, i) => {
      const parts = rangeEls[i];
      parts.fill.style.left = notePct(r.min);
      parts.fill.style.width = ((r.max + 1 - r.min) / 128) * 100 + '%';
      parts.min.style.left = 'calc(' + notePct(r.min) + ' + 7px)';
      parts.max.style.left = 'calc(' + notePct(r.max + 1) + ' - 7px)';
      parts.fill.firstChild.textContent = noteName(r.min) + '\u2013' + noteName(r.max);
      Object.values(parts).forEach((node) => node.classList.toggle('is-active', i === ui.range));
    });
    // a chord on MIDI input is setting the range: draw it over the manual ranges
    const chord = S.chord || [];
    const following = !!S.rangeFollow && chord.length > 0;
    $('#range').classList.toggle('is-following', following);
    const marks = following ? (S.rangeFollow === 1 ? 1 : chord.length) : 0;
    while (chordMarks.length > marks) chordMarks.pop().remove();
    while (chordMarks.length < marks) chordMarks.push(track.appendChild(el('div')));
    if (following && S.rangeFollow === 1) {
      chordMarks[0].className = 'range-chord';
      chordMarks[0].style.left = notePct(chord[0]);
      chordMarks[0].style.width = ((chord[chord.length - 1] + 1 - chord[0]) / 128) * 100 + '%';
    } else {
      chordMarks.forEach((mark, i) => { mark.className = 'range-tick'; mark.style.left = notePct(chord[i] + 0.5); mark.style.width = ''; });
    }

    const active = S.ranges[ui.range];
    const label = $('#range-label');
    label.classList.toggle('is-following', following);
    label.textContent = !following ? noteName(active.min) + '\u2013' + noteName(active.max)
      : S.rangeFollow === 1 ? noteName(chord[0]) + '\u2013' + noteName(chord[chord.length - 1])
      : chord.length + (chord.length === 1 ? ' note' : ' notes');
    // The badge inside the range already names it; the side label is only needed while a chord
    // sets the range or when the range is too narrow for its badge. visibility keeps the layout still.
    const badge = rangeEls[ui.range].fill;
    const badgeFits = badge.firstChild.offsetWidth + 8 <= badge.clientWidth;
    label.style.visibility = following || !badgeFits ? '' : 'hidden';
    hideCutOctaves();
    $('#range-add').hidden = S.ranges.length >= 3;
    $('#range-remove').hidden = S.ranges.length < 2;
  }

  function drawLearn() {
    $('#learn-banner').hidden = !S.learn.active;
    if (!S.learn.active && !document.querySelector('[data-map]')) return;
    const selected = S.learn.selected;
    $$('[data-learn]').forEach((node) => {
      const id = node.dataset.learn;
      const mapped = S.learn.mappings[id];
      if (mapped) node.dataset.map = mapped;
      else delete node.dataset.map;
      node.classList.toggle('is-learn-selected', S.learn.active && id === selected);
    });
    const canClear = !!(ui.learnFocus && S.learn.mappings[ui.learnFocus]);
    $('#learn-text').textContent = selected ? 'Move a knob or play a key\u2026' : feel.tap + ' a control to map it';
    $('#learn-text').hidden = canClear && !selected;
    $('#learn-clear').hidden = !canClear || !!selected;
  }

  function drawSettings() {
    const focused = document.activeElement;
    $$('#sheet .seg').forEach((seg) => {
      const value = S[seg.dataset.param];
      $$('button', seg).forEach((b) => b.classList.toggle('is-on', +b.dataset.v === value));
    });
    const setIfIdle = (input, value) => { if (input !== focused) input.value = value; };
    setIfIdle($('#set-bpm'), S.bpm);
    $('#set-bpm').disabled = S.clockMode !== 0;
    setIfIdle(channelSel, S.channel);
    setIfIdle($('#set-notelen'), Math.round(S.noteLength * 100));
    $('#set-notelen-val').textContent = Math.round(S.noteLength * 100) + '%';
    $('#set-preview').checked = S.previewNotes;
    $('#set-follow').checked = S.followStep;
    $('#set-restart').checked = S.restartOnPlay;
    $('#set-restart').parentNode.hidden = S.clockMode !== 1;
    colourInputs.forEach((input, pc) => setIfIdle(input, S.colours[pc].toLowerCase()));
  }

  // ================================================================ gestures
  // Has the pointer moved far enough from where it went down to count as a drag?
  const travelled = (from, e) => Math.hypot(e.clientX - from.x, e.clientY - from.y) >= feel.dragSlop;

  // Vertical drag = change pitch, tap = select, optional horizontal swipe.
  function pitchGesture(node, opts) {
    node.addEventListener('pointerdown', (e) => {
      if (e.button) return;
      const target = opts.target(e);
      if (!target) return;
      node.setPointerCapture(e.pointerId);
      const g = { id: e.pointerId, x: e.clientX, y: e.clientY, mode: null, applied: 0 };

      const move = (ev) => {
        if (ev.pointerId !== g.id) return;
        const dx = ev.clientX - g.x;
        const dy = ev.clientY - g.y;
        if (!g.mode) {
          if (Math.abs(dy) > 8 && Math.abs(dy) >= Math.abs(dx) && target.editable) {
            g.mode = 'pitch';
            g.y = ev.clientY;
            ui.drag = { step: target.step, sub: target.sub };
            opts.onEditStart(target);
          } else if (Math.abs(dx) > 14 && Math.abs(dx) > Math.abs(dy) && opts.onSwipe) {
            g.mode = 'swipe';
          } else {
            return;
          }
        }
        if (g.mode === 'pitch') {
          const want = Math.round((g.y - ev.clientY) / PITCH_PX);
          if (want !== g.applied) {
            send('shiftNote', { step: target.step, sub: target.sub, delta: want - g.applied });
            g.applied = want;
          }
        }
      };

      const end = (ev) => {
        if (ev.pointerId !== g.id) return;
        node.removeEventListener('pointermove', move);
        node.removeEventListener('pointerup', end);
        node.removeEventListener('pointercancel', end);
        if (ev.type === 'pointerup') {
          if (!g.mode) opts.onTap(target);
          else if (g.mode === 'swipe' && Math.abs(ev.clientX - g.x) > 40) opts.onSwipe(ev.clientX < g.x ? 1 : -1);
        }
        ui.drag = null;
        render();
      };

      node.addEventListener('pointermove', move);
      node.addEventListener('pointerup', end);
      node.addEventListener('pointercancel', end);
    });
  }

  // ---- pads
  pads.forEach((pad, i) => {
    const absOf = () => ui.page * 8 + i;
    pitchGesture(pad.root, {
      target: (e) => {
        if (e.target.closest('.pad-chance')) return null; // the chance bar has its own gesture
        const step = absOf();
        return { step, sub: S.steps[step].sel, editable: step < S.length };
      },
      onEditStart: (t) => send('selectStep', { step: t.step, audition: false }),
      onTap: (t) => {
        if (t.step >= S.length) send('setLength', { length: t.step + 1 }); // tap an empty slot to extend up to it
        else send('selectStep', { step: t.step, audition: true });
      },
      onSwipe: (dir) => { ui.page += dir * (padsPerPage() / 8); render(); },
    });

    if (feel.wheel !== 'basic') return;
    let wheelAcc = 0;
    pad.root.addEventListener('wheel', (e) => {
      const step = absOf();
      if (step >= S.length) return;
      e.preventDefault();
      wheelAcc += e.deltaY;
      if (Math.abs(wheelAcc) < 40) return;
      send('selectStep', { step, audition: false });
      send('shiftNote', { step, sub: S.steps[step].sel, delta: wheelAcc < 0 ? 1 : -1 });
      wheelAcc = 0;
    }, { passive: false });
  });

  // ---- chance bars: drag sideways to set how often the step plays, double tap for 100%
  pads.forEach((pad, i) => {
    const bar = pad.chance;
    let g = null;
    let lastTap = 0;
    bar.addEventListener('pointerdown', (e) => {
      const step = ui.page * 8 + i;
      if (e.button || step >= S.length) return;
      bar.setPointerCapture(e.pointerId);
      g = { id: e.pointerId, step, x: e.clientX, start: editChance(S.steps[step]), moved: false, width: bar.clientWidth };
    });
    bar.addEventListener('pointermove', (e) => {
      if (!g || e.pointerId !== g.id) return;
      const dx = e.clientX - g.x;
      if (!g.moved && Math.abs(dx) < 6) return;
      const chance = clamp(Math.round(g.start + (dx / Math.max(60, g.width)) * 100), 0, 100);
      if (!g.moved || chance !== editChance(S.steps[g.step])) {
        send('setChance', { step: g.step, chance, undo: !g.moved });
        // show it now; the engine's state push confirms it
        if (capturingB()) S.steps[g.step].chanceB = chance; else S.steps[g.step].chance = chance;
      }
      g.moved = true;
      ui.chanceDrag = g.step;
      render();
    });
    const end = (e) => {
      if (!g || e.pointerId !== g.id) return;
      if (!g.moved && e.type === 'pointerup') {
        const now = performance.now();
        if (now - lastTap < 350) send('setChance', { step: g.step, chance: 100, undo: true });
        lastTap = now;
      }
      g = null;
      ui.chanceDrag = null;
      render();
    };
    bar.addEventListener('pointerup', end);
    bar.addEventListener('pointercancel', end);
  });

  // ---- cycle slots
  slots.forEach((slot, i) => {
    pitchGesture(slot.root, {
      target: (e) => {
        if (e.target.closest('.slot-x')) return null;
        const st = S.steps[S.selectedStep];
        return { step: S.selectedStep, sub: i, editable: i < st.count, add: i >= st.count };
      },
      onEditStart: (t) => send('selectSub', { step: t.step, sub: t.sub, audition: false }),
      onTap: (t) => {
        if (t.add) send('addSub', { step: t.step });
        else send('selectSub', { step: t.step, sub: t.sub, audition: true });
      },
    });
    slot.x.addEventListener('click', () => send('removeSub', { step: S.selectedStep, sub: i }));
  });

  // ---- overview grid: tap = select + page, drag = set length, double tap = move playhead
  (function () {
    const cellAt = (e) => {
      const hit = document.elementFromPoint(e.clientX, e.clientY);
      const cell = hit && hit.closest('.seq-cell');
      return cell ? +cell.dataset.i : -1;
    };
    let g = null;
    gridEl.addEventListener('pointerdown', (e) => {
      const start = cellAt(e);
      if (start < 0) return;
      gridEl.setPointerCapture(e.pointerId);
      g = { start, dragged: false, x: e.clientX, y: e.clientY };
      ui.gridRows = +gridEl.style.getPropertyValue('--rows'); // hold the row count until the finger lifts
    });
    gridEl.addEventListener('pointermove', (e) => {
      if (!g || (!g.dragged && !travelled(g, e))) return;
      const at = cellAt(e);
      if (at < 0 || (!g.dragged && at === g.start)) return;
      g.dragged = true;
      ui.lenPreview = at + 1;
      render();
    });
    const end = (e) => {
      if (!g) return;
      if (e.type === 'pointerup') {
        if (g.dragged) send('setLength', { length: ui.lenPreview });
        else {
          ui.page = Math.floor(g.start / 8);
          if (g.start < S.length) send('selectStep', { step: g.start, audition: true });
        }
      }
      g = null;
      ui.lenPreview = null;
      ui.gridRows = 0;
      render();
    };
    gridEl.addEventListener('pointerup', end);
    gridEl.addEventListener('pointercancel', end);
    gridEl.addEventListener('dblclick', (e) => {
      const at = cellAt(e);
      if (at >= 0) send('jumpTo', { step: at });
    });
  })();

  // ---- keys: latch on = tap toggles; latch off = in the scale only while held
  (function () {
    const wrap = $('.keys-wrap');
    const held = new Map(); // pointerId -> pitch class
    const downAt = new Map(); // pointerId -> where it went down, until it starts to drag
    const pcAt = (e) => {
      const hit = document.elementFromPoint(e.clientX, e.clientY);
      return hit && hit.dataset && hit.dataset.pc != null ? +hit.dataset.pc : -1;
    };
    const press = (id, pc) => {
      if (S.latch) send('setScaleNote', { pc, on: !S.scale[pc] });
      else send('setScaleNote', { pc, on: true });
      held.set(id, pc);
    };
    const release = (id) => {
      if (!S.latch && held.has(id)) send('setScaleNote', { pc: held.get(id), on: false });
      held.delete(id);
    };
    wrap.addEventListener('pointerdown', (e) => {
      const pc = pcAt(e);
      if (pc < 0) return;
      wrap.setPointerCapture(e.pointerId);
      downAt.set(e.pointerId, { x: e.clientX, y: e.clientY });
      press(e.pointerId, pc);
    });
    wrap.addEventListener('pointermove', (e) => {
      if (!held.has(e.pointerId)) return;
      const from = downAt.get(e.pointerId);
      if (from && !travelled(from, e)) return;
      downAt.delete(e.pointerId);
      const pc = pcAt(e);
      if (pc < 0 || pc === held.get(e.pointerId)) return;
      release(e.pointerId);
      press(e.pointerId, pc);
    });
    wrap.addEventListener('pointerup', (e) => release(e.pointerId));
    wrap.addEventListener('pointercancel', (e) => release(e.pointerId));
  })();

  // ---- note range strip, built for fingers:
  //   drag a range to move it, drag near its edge to resize that edge,
  //   tap or drag on empty keys to jump the selected range there (keeping its width),
  //   pinch with two fingers to widen or narrow the selected range around its middle.
  let rangeHit; // (clientX) -> { mode, index }, shared with js/desktop.js
  (function () {
    const range = $('#range');
    const track = $('#range-track');
    const pointers = new Map(); // pointerId -> clientX
    let g = null;
    const rect = () => track.getBoundingClientRect();
    const noteAtX = (x) => { const r = rect(); return ((x - r.left) / r.width) * 128; }; // fractional
    const xOfNote = (n) => { const r = rect(); return r.left + (n / 128) * r.width; };

    // What a press at this x would do: resize an edge, move a range, or jump the selected one.
    function hitTest(clientX) {
      const n = noteAtX(clientX);
      const keyPx = rect().width / 128;
      let best = null; // an edge within reach (the selected range wins ties)
      S.ranges.forEach((r, index) => {
        const reach = feel.rangeEdge((r.max + 1 - r.min) * keyPx, keyPx);
        [['min', r.min], ['max', r.max + 1]].forEach(([mode, edge]) => {
          const dist = Math.abs(clientX - xOfNote(edge)) - (index === ui.range ? 0.5 : 0);
          const inside = mode === 'min' ? n >= edge : n < edge;
          if (dist <= (inside ? reach.inside : reach.outside) && (!best || dist < best.dist)) best = { index, mode, dist };
        });
      });
      if (best) return best;
      const under = (r) => n >= r.min && n < r.max + 1;
      const index = under(S.ranges[ui.range]) ? ui.range : S.ranges.findIndex(under);
      return index >= 0 ? { mode: 'move', index } : { mode: 'jump', index: ui.range };
    }
    rangeHit = hitTest;

    function set(index, min, max) {
      min = clamp(Math.round(min), 0, 127);
      max = clamp(Math.round(max), 0, 127);
      if (max < min) [min, max] = [max, min];
      const r = S.ranges[index];
      if (r && r.min === min && r.max === max) return;
      send('setRange', { index, min, max });
    }

    function startPinch() {
      const [a, b] = [...pointers.values()];
      const r = S.ranges[ui.range];
      g = { mode: 'pinch', index: ui.range, dist: Math.max(8, Math.abs(a - b)), mid: noteAtX((a + b) / 2),
            centre: (r.min + r.max + 1) / 2, width: r.max + 1 - r.min };
    }

    range.addEventListener('pointerdown', (e) => {
      range.setPointerCapture(e.pointerId);
      pointers.set(e.pointerId, e.clientX);
      range.classList.add('is-dragging');
      if (pointers.size === 2) { startPinch(); return; }
      if (pointers.size > 2) return;

      const n = noteAtX(e.clientX);
      const hit = hitTest(e.clientX);
      const r0 = S.ranges[ui.range];
      if (hit.mode === 'min' || hit.mode === 'max') {
        ui.range = hit.index;
        g = { mode: hit.mode, index: hit.index };
      } else if (hit.mode === 'move') {
        ui.range = hit.index;
        const r = S.ranges[hit.index];
        g = { mode: 'move', index: hit.index, from: n, min: r.min, max: r.max };
      } else {
        // jump: centre the selected range on the finger, then keep dragging it
        const width = r0.max - r0.min;
        const min = clamp(Math.round(n - width / 2), 0, 127 - width);
        set(ui.range, min, min + width);
        g = { mode: 'move', index: ui.range, from: n, min, max: min + width };
      }
      render();
    });

    range.addEventListener('pointermove', (e) => {
      if (!pointers.has(e.pointerId)) return;
      pointers.set(e.pointerId, e.clientX);
      if (!g || !S.ranges[g.index]) return;
      const r = S.ranges[g.index];
      if (g.mode === 'pinch') {
        if (pointers.size < 2) return;
        const [a, b] = [...pointers.values()];
        const width = clamp(g.width * (Math.max(8, Math.abs(a - b)) / g.dist), 1, 128);
        const centre = g.centre + (noteAtX((a + b) / 2) - g.mid);
        let min = Math.round(centre - width / 2);
        min = clamp(min, 0, 128 - Math.round(width));
        set(g.index, min, min + Math.round(width) - 1);
        return;
      }
      const n = noteAtX(e.clientX);
      if (g.mode === 'min') set(g.index, Math.min(Math.floor(n + 0.5), r.max), r.max);
      else if (g.mode === 'max') set(g.index, r.min, Math.max(Math.ceil(n - 0.5) - 1, r.min));
      else {
        const shift = clamp(Math.round(n - g.from), -g.min, 127 - g.max);
        set(g.index, g.min + shift, g.max + shift);
      }
    });

    const end = (e) => {
      pointers.delete(e.pointerId);
      if (pointers.size === 1 && g && g.mode === 'pinch') {
        // one finger left after a pinch: carry on moving with it
        const x = [...pointers.values()][0];
        const r = S.ranges[g.index];
        g = { mode: 'move', index: g.index, from: noteAtX(x), min: r.min, max: r.max };
      } else if (pointers.size === 0) {
        g = null;
        range.classList.remove('is-dragging');
      }
    };
    range.addEventListener('pointerup', end);
    range.addEventListener('pointercancel', end);
  })();

  $('#range-add').addEventListener('click', () => { ui.range = S.ranges.length; send('addRange'); });
  $('#range-remove').addEventListener('click', () => send('removeRange', { index: ui.range }));

  $('#prob-slider').addEventListener('input', (e) => send('setProbPercent', { percent: +e.target.value }));

  // ---- length: drag sideways, or tap the left / right half
  (function () {
    const len = $('#len');
    let g = null;
    len.addEventListener('pointerdown', (e) => {
      len.setPointerCapture(e.pointerId);
      g = { x: e.clientX, from: S.length, dragged: false };
    });
    len.addEventListener('pointermove', (e) => {
      if (!g) return;
      const delta = Math.round((e.clientX - g.x) / 10);
      if (!g.dragged && delta === 0) return;
      g.dragged = true;
      const next = clamp(g.from + delta, 1, 64);
      if (next !== S.length) send('setLength', { length: next });
    });
    len.addEventListener('pointerup', (e) => {
      if (g && !g.dragged) {
        const r = len.getBoundingClientRect();
        send('setLength', { length: clamp(S.length + (e.clientX < r.left + r.width / 2 ? -1 : 1), 1, 64) });
      }
      g = null;
    });
    len.addEventListener('pointercancel', () => { g = null; });
  })();

  // ---- bar
  $('#play').addEventListener('click', () => send('playPause'));
  $('#stop').addEventListener('click', () => send('stop'));
  $('#subdiv').addEventListener('click', () => send('setParam', { id: 'subdivision', value: (S.subdivision + 1) % 4 }));
  $('#latch').addEventListener('click', () => send('setParam', { id: 'latch', value: !S.latch }));
  $('#bake').addEventListener('click', () => send('setParam', { id: 'bake', value: !S.bake }));
  $('#follow').addEventListener('click', () => send('setParam', { id: 'rangeFollow', value: ((S.rangeFollow || 0) + 1) % 3 }));
  $('#preset-prev').addEventListener('click', () => send('cyclePreset', { dir: -1 }));
  $('#preset-next').addEventListener('click', () => send('cyclePreset', { dir: 1 }));

  // tempo: drag up / down to change, tap to open settings
  (function () {
    const tempo = $('#tempo');
    let g = null;
    tempo.addEventListener('pointerdown', (e) => {
      tempo.setPointerCapture(e.pointerId);
      g = { y: e.clientY, from: S.bpm, dragged: false };
    });
    tempo.addEventListener('pointermove', (e) => {
      if (!g || S.clockMode !== 0) return;
      const delta = Math.round((g.y - e.clientY) / 3);
      if (!g.dragged && Math.abs(delta) < 2) return;
      g.dragged = true;
      send('setParam', { id: 'bpm', value: clamp(g.from + delta, 20, 999) });
    });
    tempo.addEventListener('pointerup', () => {
      if (g && !g.dragged) openSettings();
      g = null;
    });
    tempo.addEventListener('pointercancel', () => { g = null; });
  })();

  // ================================================================ melody view
  // The whole sequence as a grid: steps left to right, allowed notes bottom to top.
  // The note a step plays next is a solid block; its other cycle notes are ghosts.
  const roll = (function () {
    const panel = $('#roll');
    const canvas = $('#roll-canvas');
    const ctx = canvas.getContext('2d');
    const GUTTER = 48;   // note names
    const REST_H = 16;   // lane along the bottom for rests
    const STRIP = 22;    // page strip along the top: the whole sequence, a segment per page of pads
    const MIN_ROW = 13;  // rows never get thinner than this; extra rows scroll
    const token = (name) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();
    const C = { panel: token('--panel'), raise: token('--raise'), line: token('--line'), ink: token('--ink'),
      mute: token('--mute'), cream: token('--cream'), rest: token('--rest'), bg: token('--bg') };

    let geo = null;
    let scroll = null; // index of the top visible row; null until first layout
    // Zoom: show only the page of steps the pads show (8 on an iPad, 16 on a phone). On by default on a phone.
    let zoom = isPhone();
    try { const z = localStorage.getItem('gambler.rollZoom'); if (z != null) zoom = z === '1'; } catch (e) { /* storage unavailable */ }
    const zoomBtn = $('#roll-zoom');
    zoomBtn.addEventListener('click', () => {
      zoom = !zoom;
      remember('gambler.rollZoom', zoom ? '1' : '0');
      render();
    });

    // Rows: every note the engine allows right now (scale, ranges, a held chord),
    // plus any note already in the sequence.
    function rowNotes(len) {
      const notes = new Set(S.allowed);
      for (let i = 0; i < len; i++) {
        const st = S.steps[i];
        for (let k = 0; k < st.count; k++) if (st.notes[k] >= 0) notes.add(st.notes[k]);
      }
      return Array.from(notes).sort((a, b) => b - a);
    }

    function layout(len) {
      const w = panel.clientWidth;
      const h = panel.clientHeight;
      const dpr = window.devicePixelRatio || 1;
      if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
        canvas.width = Math.round(w * dpr);
        canvas.height = Math.round(h * dpr);
      }
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);

      const rows = rowNotes(len);
      const index = new Map(rows.map((n, i) => [n, i]));
      const gridH = h - REST_H - STRIP;
      const visible = Math.max(1, Math.min(rows.length, Math.floor(gridH / MIN_ROW)));
      const maxScroll = Math.max(0, rows.length - visible);
      if (scroll == null) {
        // start centred on the notes in use
        const used = [];
        for (let i = 0; i < len; i++) { const n = S.steps[i].notes[shownSub(S.steps[i])]; if (n >= 0) used.push(index.get(n)); }
        used.sort((a, b) => a - b);
        scroll = used.length ? used[Math.floor(used.length / 2)] - Math.floor(visible / 2) : 0;
      }
      scroll = clamp(Math.round(scroll), 0, maxScroll);
      const total = Math.min(64, Math.max(16, Math.ceil(len / 8) * 8)); // steps across the page strip
      const cols = zoom ? padsPerPage() : total;                            // steps across the grid
      const start = zoom ? ui.page * 8 : 0;
      geo = { w, h, rows, index, gridH, visible, maxScroll, cols, start, total, len, rowH: gridH / visible, colW: (w - GUTTER) / cols };
    }

    function block(x, y, w, h, radius) {
      ctx.beginPath();
      if (ctx.roundRect) ctx.roundRect(x, y, w, h, radius); else ctx.rect(x, y, w, h);
    }

    function draw(len) {
      if (!panel.clientWidth) return;
      layout(len);
      const { w, h, rows, index, gridH, visible, cols, start, total, rowH, colW } = geo;
      const end = start + cols;
      const playing = S.transport !== 'stopped';
      const colX = (col) => GUTTER + (col - start) * colW;
      const T = STRIP; // the grid starts below the page strip
      if (zoomBtn.getAttribute('aria-pressed') !== String(zoom)) zoomBtn.setAttribute('aria-pressed', String(zoom));

      ctx.clearRect(0, 0, w, h);
      ctx.fillStyle = C.panel;
      ctx.fillRect(0, 0, w, h);

      // the page strip: the whole sequence, one segment per page of pads, the shown one filled
      const perPage = padsPerPage();
      const stripW = w - GUTTER - 4;
      const segW = (stripW * perPage) / total;
      const current = Math.floor((ui.page * 8) / perPage);
      ctx.textBaseline = 'middle';
      ctx.textAlign = 'center';
      ctx.font = '600 10px Inter, system-ui, sans-serif';
      for (let b = 0; b * perPage < total; b++) {
        const x = GUTTER + 2 + b * segW;
        const sw = Math.min(segW, GUTTER + 2 + stripW - x) - 3;
        ctx.globalAlpha = b * perPage >= len ? 0.4 : 1;
        ctx.fillStyle = b === current ? C.ink : C.raise;
        block(x, 3, sw, T - 7, 4);
        ctx.fill();
        if (sw > 14) {
          ctx.fillStyle = b === current ? C.bg : C.mute;
          ctx.fillText(String(b + 1), x + sw / 2, T / 2 - 0.5);
        }
      }
      ctx.globalAlpha = 1;
      if (playing && S.currentStep >= 0 && S.currentStep < len) {
        ctx.fillStyle = C.cream;
        ctx.fillRect(Math.round(GUTTER + 2 + ((S.currentStep + 0.5) * stripW) / total) - 1, 1, 2, T - 3);
      }
      ctx.textAlign = 'left';

      // the steps the pads below are showing (the whole grid when zoomed)
      if (!zoom) {
        ctx.fillStyle = C.raise;
        ctx.fillRect(colX(ui.page * 8), T, colW * perPage, h - T);
      }

      // rows and note names
      ctx.textBaseline = 'middle';
      ctx.font = '600 ' + Math.min(11, Math.max(8, rowH - 3)) + 'px Inter, system-ui, sans-serif';
      // nothing allowed (e.g. Latch off with no scale keys held): say so instead of an empty row
      if (!rows.length) {
        ctx.fillStyle = C.mute;
        ctx.textAlign = 'center';
        ctx.fillText('No notes allowed: turn on scale keys or hold a chord', GUTTER + (w - GUTTER) / 2, T + gridH / 2);
        ctx.textAlign = 'left';
      }
      for (let v = 0; v < Math.min(visible, rows.length); v++) {
        const note = rows[scroll + v];
        const y = T + v * rowH;
        if (note % 12 === 0) { ctx.fillStyle = 'rgba(255,255,255,0.045)'; ctx.fillRect(GUTTER, y, w - GUTTER, rowH); }
        ctx.fillStyle = S.colours[note % 12];
        ctx.fillRect(0, y + 1, 5, rowH - 2);
        ctx.fillStyle = note % 12 === 0 ? C.ink : C.mute;
        ctx.fillText(noteName(note), 10, y + rowH / 2 + 0.5);
        ctx.fillStyle = C.line;
        ctx.globalAlpha = 0.35;
        ctx.fillRect(GUTTER, Math.round(y + rowH) - 0.5, w - GUTTER, 1);
        ctx.globalAlpha = 1;
      }

      // column lines: faint per step, stronger per beat of four, strongest per page of eight
      for (let col = start; col <= end; col++) {
        ctx.fillStyle = C.line;
        ctx.globalAlpha = col % 8 === 0 ? 1 : col % 4 === 0 ? 0.6 : 0.25;
        ctx.fillRect(Math.round(colX(col)) - 0.5, T, 1, h - T);
      }
      ctx.globalAlpha = 1;

      // rest lane
      ctx.fillStyle = C.bg;
      ctx.globalAlpha = 0.55;
      ctx.fillRect(GUTTER, T + gridH, w - GUTTER, REST_H);
      ctx.globalAlpha = 1;
      ctx.fillStyle = C.mute;
      ctx.fillText('rest', 10, T + gridH + REST_H / 2 + 0.5);

      // playhead column
      if (playing && S.currentStep >= start && S.currentStep < Math.min(len, end)) {
        ctx.fillStyle = C.cream;
        ctx.globalAlpha = 0.1;
        ctx.fillRect(colX(S.currentStep), T, colW, h - T);
        ctx.globalAlpha = 1;
      }

      // notes: ghosts first so the solid "plays next" block sits on top
      const pad = Math.min(2, colW * 0.12);
      for (const pass of ['ghost', 'main']) {
        for (let step = start; step < Math.min(len, end); step++) {
          const st = S.steps[step];
          const shown = shownSub(st);
          for (let k = 0; k < st.count; k++) {
            const isMain = k === shown;
            if (isMain !== (pass === 'main')) continue;
            const note = st.notes[k];
            const selected = step === S.selectedStep && k === st.sel;
            const x = colX(step) + pad;
            const bw = colW - pad * 2;

            if (note < 0) {
              if (!isMain) continue;
              ctx.fillStyle = C.rest;
              block(x, T + gridH + 3, bw, REST_H - 6, 3);
              ctx.fill();
              if (selected) { ctx.strokeStyle = C.cream; ctx.lineWidth = 2; ctx.stroke(); }
              continue;
            }

            const v = index.get(note) - scroll;
            if (v < 0 || v >= visible) {
              if (!isMain) continue; // off-screen: a small marker at the edge it left through
              ctx.fillStyle = S.colours[note % 12];
              const top = v < 0;
              ctx.beginPath();
              ctx.moveTo(x + bw / 2, T + (top ? 2 : gridH - 2));
              ctx.lineTo(x + bw / 2 - 4, T + (top ? 8 : gridH - 8));
              ctx.lineTo(x + bw / 2 + 4, T + (top ? 8 : gridH - 8));
              ctx.fill();
              continue;
            }

            const isPlaying = isMain && playing && step === S.currentStep;
            ctx.globalAlpha = isMain ? 1 : 0.36;
            ctx.fillStyle = isPlaying ? C.cream : S.colours[note % 12];
            block(x, T + v * rowH + 1.5, bw, rowH - 3, 3);
            ctx.fill();
            ctx.globalAlpha = 1;
            if (selected) { ctx.strokeStyle = C.cream; ctx.lineWidth = 2; ctx.stroke(); }
          }
        }
      }

      // steps beyond the sequence length
      if (len < end) {
        const x = colX(Math.max(len, start));
        ctx.fillStyle = C.bg;
        ctx.globalAlpha = 0.6;
        ctx.fillRect(x, T, w - x, h - T);
        ctx.globalAlpha = 1;
      }

      // more rows above or below
      ctx.fillStyle = C.mute;
      if (scroll > 0) { ctx.beginPath(); ctx.moveTo(GUTTER - 12, T + 3); ctx.lineTo(GUTTER - 16, T + 9); ctx.lineTo(GUTTER - 8, T + 9); ctx.fill(); }
      if (scroll < geo.maxScroll) { ctx.beginPath(); ctx.moveTo(GUTTER - 12, T + gridH - 3); ctx.lineTo(GUTTER - 16, T + gridH - 9); ctx.lineTo(GUTTER - 8, T + gridH - 9); ctx.fill(); }
    }

    // ---- gestures
    function locate(e) {
      const r = canvas.getBoundingClientRect();
      const x = e.clientX - r.left;
      const y = e.clientY - r.top;
      const row = clamp(Math.floor((y - STRIP) / geo.rowH), 0, geo.visible - 1);
      return {
        y,
        gutter: x < GUTTER,
        strip: y < STRIP ? stripStep(x) : null, // over the page strip: a step in the segment there
        col: geo.start + Math.floor((x - GUTTER) / geo.colW),
        // null: over the grid but there are no rows to land on
        note: y >= STRIP + geo.gridH ? -1 : geo.rows.length ? geo.rows[scroll + row] : null,
      };
    }

    let g = null;

    // The page strip: which step is under x, and showing (and putting on the pads) the page holding one.
    const stripStep = (x) => clamp(Math.floor(((x - GUTTER - 2) / (geo.w - GUTTER - 4)) * geo.total), 0, geo.total - 1);
    function pickPage(step) {
      const page = Math.floor(Math.min(step, Math.max(0, geo.len - 1)) / padsPerPage()) * (padsPerPage() / 8);
      if (page === ui.page) return;
      ui.page = page;
      render();
    }

    // Drawing: put the step's "plays next" note where the pointer is, one step at a time.
    function paint(at) {
      if (at.col < 0 || at.col >= geo.len) return;
      if (at.col === g.col && at.note === g.note) return;
      const from = { col: g.col, note: g.note };
      const put = (col, note) => {
        send('setNote', { step: col, sub: shownSub(S.steps[col]), note, undo: !g.changed });
        g.changed = true;
      };
      // steps a fast drag jumped over get the notes on the line between
      if (feel.fillGaps && from.col >= 0 && Math.abs(at.col - from.col) > 1) {
        const dir = Math.sign(at.col - from.col);
        const a = geo.index.get(from.note);
        const b = geo.index.get(at.note);
        for (let col = from.col + dir; col !== at.col; col += dir) {
          const t = (col - from.col) / (at.col - from.col);
          put(col, a == null || b == null ? at.note : geo.rows[Math.round(a + (b - a) * t)]);
        }
      }
      g.col = at.col;
      g.note = at.note;
      put(at.col, at.note);
    }

    canvas.addEventListener('pointerdown', (e) => {
      if (e.button || !geo) return;
      canvas.setPointerCapture(e.pointerId);
      const at = locate(e);

      if (at.gutter) { g = { mode: 'scroll', y: at.y, from: scroll }; return; }
      if (at.strip != null) { g = { mode: 'page' }; pickPage(at.strip); return; }
      if (at.col >= geo.len) { g = { mode: 'extend', col: at.col }; return; }
      if (at.note == null) return;

      const st = S.steps[at.col];
      const shown = shownSub(st);
      let sub = -1;
      if (at.note >= 0) {
        if (st.notes[shown] === at.note) sub = shown;
        else for (let k = 0; k < st.count && sub < 0; k++) if (st.notes[k] === at.note) sub = k;
      } else if (st.notes[shown] < 0) {
        sub = shown;
      }

      ui.page = Math.floor(at.col / 8);
      if (sub >= 0) {
        // grabbed an existing note: drag it, or just tap to select it
        g = { mode: 'move', step: at.col, sub, note: at.note, changed: false };
        send('selectStep', { step: at.col, audition: false });
        send('selectSub', { step: at.col, sub, audition: false });
      } else {
        g = { mode: 'draw', col: -1, note: null, changed: false };
        send('selectStep', { step: at.col, audition: false });
        paint(at);
      }
    });

    canvas.addEventListener('pointermove', (e) => {
      if (!g) return;
      const at = locate(e);
      if (g.mode === 'scroll') {
        scroll = clamp(g.from - Math.round((at.y - g.y) / geo.rowH), 0, geo.maxScroll);
        render();
      } else if (g.mode === 'page') {
        pickPage(stripStep(e.clientX - canvas.getBoundingClientRect().left));
      } else if (at.note == null) {
        return;
      } else if (g.mode === 'move') {
        if (at.note === g.note) return;
        g.note = at.note;
        send('setNote', { step: g.step, sub: g.sub, note: at.note, undo: !g.changed });
        g.changed = true;
      } else if (g.mode === 'draw') {
        paint(at);
      }
    });

    const end = (e) => {
      if (!g) return;
      if (e.type === 'pointerup') {
        if (g.mode === 'move' && !g.changed) send('selectSub', { step: g.step, sub: g.sub, audition: true });
        if (g.mode === 'draw' && g.col >= 0) { ui.page = Math.floor(g.col / 8); send('selectStep', { step: g.col, audition: false }); }
        if (g.mode === 'extend' && locate(e).col === g.col) send('setLength', { length: g.col + 1 });
      }
      g = null;
      render();
    };
    canvas.addEventListener('pointerup', end);
    canvas.addEventListener('pointercancel', end);
    if (feel.wheel === 'basic') canvas.addEventListener('wheel', (e) => {
      if (!geo || !geo.maxScroll) return;
      e.preventDefault();
      scroll = clamp(scroll + (e.deltaY > 0 ? 1 : -1), 0, geo.maxScroll);
      render();
    }, { passive: false });

    if (window.ResizeObserver) new ResizeObserver(() => render()).observe(panel);
    else window.addEventListener('resize', () => render());

    function scrollBy(rows) {
      if (!geo || scroll == null) return;
      scroll = clamp(scroll + rows, 0, geo.maxScroll);
      render();
    }

    // The cursor for what a press here would do.
    function cursorAt(e) {
      if (!geo) return '';
      const at = locate(e);
      if (at.gutter) return geo.maxScroll ? 'grab' : 'default';
      if (at.strip != null) return 'pointer';
      if (at.col >= geo.len) return 'pointer';
      const st = S.steps[at.col];
      const onNote = st && at.note >= 0 && at.note != null && st.notes.slice(0, st.count).includes(at.note);
      return onNote ? 'ns-resize' : 'crosshair';
    }

    return { draw, scrollBy, cursorAt };
  })();

  $('#tabbar').addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    ui.phonePage = b.dataset.p;
    remember('gambler.phonePage', ui.phonePage);
    render();
  });

  $('#view-seg').addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    ui.view = b.dataset.v;
    remember('gambler.view', ui.view);
    render();
  });

  // ================================================================ popovers
  const popover = $('#popover');
  let popoverAnchor = null;
  function openPopover(anchor, build) {
    if (!popover.hidden && popoverAnchor === anchor) return closePopover();
    popoverAnchor = anchor;
    popover.innerHTML = '';
    build(popover);
    popover.hidden = false;
    const a = anchor.getBoundingClientRect();
    const p = popover.getBoundingClientRect();
    popover.style.top = Math.min(a.bottom + 6, window.innerHeight - p.height - 8) + 'px';
    // open towards whichever side of the window has room
    const left = a.left + a.width / 2 < window.innerWidth / 2 ? a.left : a.right - p.width;
    popover.style.left = clamp(left, 8, window.innerWidth - p.width - 8) + 'px';
  }
  function closePopover() {
    popover.hidden = true;
    popoverAnchor = null;
  }
  document.addEventListener('pointerdown', (e) => {
    if (popover.hidden || popover.contains(e.target) || (popoverAnchor && popoverAnchor.contains(e.target))) return;
    closePopover();
  });

  const menuItem = (icon, text, onClick, extra) => {
    const item = el('button', 'menu-item', (icon ? icons[icon] : '') + '<span class="grow"></span>' + (extra ? '<small>' + extra + '</small>' : ''));
    $('.grow', item).textContent = text;
    item.addEventListener('click', onClick);
    return item;
  };

  // Synth patches: the synth's sound on its own, separate from the sequence presets.
  $('#patch-name').addEventListener('click', (e) => {
    openPopover(e.currentTarget, (root) => {
      const synth = S.synth;
      if (!synth.patches.length) root.appendChild(el('div', 'menu-empty', 'No saved patches yet.'));
      synth.patches.forEach((name) => {
        const item = menuItem(null, name, () => { closePopover(); send('loadSynthPatch', { name }); });
        item.classList.toggle('is-on', name === synth.patch);
        const del = el('span', 'menu-del', icons.close);
        del.setAttribute('role', 'button');
        del.setAttribute('aria-label', 'Delete patch ' + name);
        del.addEventListener('click', (ev) => { ev.stopPropagation(); closePopover(); send('deleteSynthPatch', { name }); });
        item.appendChild(del);
        root.appendChild(item);
      });
      if (sceneState().synthChanges) {
        root.appendChild(el('div', 'menu-sep'));
        root.appendChild(menuItem(null, 'Clear the synth\u2019s scene B (' + sceneState().synthChanges + ' changed)', () => { closePopover(); send('clearSynthSceneB'); }));
      }
      root.appendChild(el('div', 'menu-sep'));
      const row = el('form', 'menu-row', '<input type="text" maxlength="40" placeholder="Patch name" aria-label="Patch name" autocomplete="off"><button class="chip solid" type="submit">Save</button>');
      $('input', row).value = synth.patch;
      row.addEventListener('submit', (ev) => {
        ev.preventDefault();
        const name = $('input', row).value.trim();
        if (name) { closePopover(); send('saveSynthPatch', { name }); }
      });
      root.appendChild(row);
    });
  });

  $('#menu-btn').addEventListener('click', (e) => {
    openPopover(e.currentTarget, (root) => {
      root.appendChild(menuItem('download', 'Export MIDI file', () => { closePopover(); send('exportMidi'); }));
      root.appendChild(menuItem('learn', 'MIDI learn', () => { closePopover(); send('learnToggle'); }, S.learn.active ? 'on' : ''));
      root.appendChild(menuItem('settings', 'Settings', () => { closePopover(); openSettings(); }));
      root.appendChild(el('div', 'menu-sep'));
      root.appendChild(menuItem('random', 'Chaos', () => { closePopover(); chaos(); }, S.synth ? 'synth, mod, locks' : 'locks'));
      root.appendChild(menuItem('bug', 'Report a bug', () => { closePopover(); send('reportBug'); }));
      if (bridge.isMock) {
        root.appendChild(el('div', 'menu-sep'));
        root.appendChild(menuItem('sound', 'Prototype sound', () => { closePopover(); send('setParam', { id: 'sound', value: !S.sound }); }, S.sound ? 'on' : 'off'));
      }
    });
  });

  $('#preset-name').addEventListener('click', (e) => {
    openPopover(e.currentTarget, (root) => {
      if (!S.presets.length) root.appendChild(el('div', 'menu-empty', 'No saved presets yet.'));
      S.presets.forEach((name) => {
        const item = menuItem(null, name, () => { closePopover(); send('loadPreset', { name }); });
        item.classList.toggle('is-on', name === S.presetName);
        const del = el('span', 'menu-del', icons.close);
        del.setAttribute('role', 'button');
        del.setAttribute('aria-label', 'Delete preset ' + name);
        del.addEventListener('click', (ev) => { ev.stopPropagation(); closePopover(); send('deletePreset', { name }); });
        item.appendChild(del);
        root.appendChild(item);
      });
      root.appendChild(el('div', 'menu-sep'));
      const row = el('form', 'menu-row', '<input id="preset-save-name" type="text" maxlength="40" placeholder="Preset name" aria-label="Preset name" autocomplete="off"><button class="chip solid" type="submit">Save</button>');
      $('input', row).value = S.presetName;
      row.addEventListener('submit', (ev) => {
        ev.preventDefault();
        const name = $('input', row).value.trim();
        if (!name) return $('input', row).focus();
        closePopover();
        send('savePreset', { name });
      });
      root.appendChild(row);
    });
  });

  // ================================================================ chaos
  // One tap, everything sideways: a random synth sound (in ranges that stay playable: the volume
  // stays, the filter never shuts, the effects stay moderate), new LFOs and 3-6 mod rows, and new
  // targets, lengths and lines for the lock lanes (adding lanes up to 2-4). Notes are Roll's job.
  // The synth and the lanes have no undo of their own, so the toast offers one.
  function chaos() {
    const R = Math.random;
    const span = (a, b) => a + R() * (b - a);
    const expSpan = (a, b) => a * Math.pow(b / a, R());
    const pick = (list) => list[Math.floor(R() * list.length)];
    const synth = S.synth;
    const L = locksState();
    const before = {
      params: synth ? synth.params.map((p) => ({ id: p.id, norm: p.norm })) : [],
      lanes: L.lanes.map((l) => ({ ...l })),
    };

    if (synth) {
      const set = (id, value) => send('setSynthParam', { id, value });
      const norm = (id, n) => send('setSynthParam', { id, norm: n });
      set('osc1_model', Math.floor(R() * 21));          // not the drums on the main oscillator
      set('osc2_model', Math.floor(R() * 24));
      for (const n of [1, 2]) for (const k of ['harmonics', 'timbre', 'morph', 'decay']) norm('osc' + n + '_' + k, R());
      set('osc1_level', span(0.6, 0.9));
      set('osc2_level', R() < 0.25 ? 0 : span(0.2, 0.8));
      set('osc1_octave', pick([-1, 0, 0, 1]));
      set('osc2_octave', pick([-2, -1, 0, 0, 1]));
      set('osc2_fine', R() < 0.5 ? 0 : span(-15, 15));
      set('flt_cutoff', expSpan(300, 8000));
      set('flt_res', span(0, 0.75));
      set('flt_drive', span(1, 5));
      set('flt_env', span(-0.4, 0.9));
      set('fenv_a', expSpan(0.001, 0.05)); set('fenv_d', expSpan(0.05, 1.2)); set('fenv_s', span(0, 0.7)); set('fenv_r', expSpan(0.05, 1));
      set('aenv_a', expSpan(0.001, 0.03)); set('aenv_d', expSpan(0.08, 1)); set('aenv_s', span(0.2, 1)); set('aenv_r', expSpan(0.03, 0.8));
      set('dly_time', Math.floor(R() * 12));
      set('dly_feedback', span(0, 0.7));
      norm('dly_tone', R());
      set('dly_style', R() < 0.5 ? 0 : 1);
      set('dly_mix', R() < 0.4 ? 0 : span(0.05, 0.35));
      set('wide_offset', span(-30, 30));
      norm('wide_mix', R());
      set('rev_type', R() < 0.7 ? 0 : 1);
      set('rev_size', R()); set('rev_decay', span(0.2, 0.85)); set('rev_tone', R()); set('rev_mod', R());
      set('rev_predelay', span(0, 120));
      set('rev_lowcut', expSpan(80, 400));
      set('rev_mix', R() < 0.3 ? 0 : span(0.05, 0.35));
      for (const n of [1, 2, 3]) {
        set('lfo' + n + '_shape', Math.floor(R() * 7));
        set('lfo' + n + '_sync', R() < 0.8 ? 1 : 0);
        set('lfo' + n + '_rate', 2 + Math.floor(R() * 12)); // 1/16 .. 2 bars
        set('lfo' + n + '_hz', expSpan(0.1, 8));
        set('lfo' + n + '_retrig', R() < 0.3 ? 1 : 0);
        norm('lfo' + n + '_phase', R());
      }
      // mod rows: 3-6 on, each an LFO onto a knob (not the volume or the scene slider)
      const targets = synth.modTargets.map((t, i) => ({ id: t.id, n: i + 1 })).filter((t) => t.id !== 'synth_volume' && t.id !== 'scene_pos');
      const rows = 3 + Math.floor(R() * 4);
      for (let n = 1; n <= 8; n++) {
        const on = n <= rows;
        set('mod' + n + '_source', on ? 1 + Math.floor(R() * 3) : 0);
        set('mod' + n + '_target', on ? pick(targets).n : 0);
        if (on) set('mod' + n + '_amount', (R() < 0.5 ? -1 : 1) * span(0.15, 0.6));
      }
    }

    // lock lanes: a fresh target, length and line each, and a few more lanes when there are few
    const pool = synth && L.synthTargets
      ? synth.modTargets.filter((t) => t.id !== 'synth_volume' && t.id !== 'scene_pos').map((t) => 'synth:' + t.id)
      : [74, 71, 1, 73, 72, 10, 91, 93, 11, 75, 76, 77].map((cc) => 'cc:' + cc);
    const fresh = pool.slice().sort(() => R() - 0.5);
    for (const l of L.lanes) {
      send('setLockLane', { uid: l.uid, target: fresh.pop() || pick(pool), length: pick([16, 16, 12, 8, 7, 6, 5, 3]), snap: R() < 0.3, on: true });
      send('rollLockLane', { uid: l.uid });
    }
    const want = Math.min(L.max, Math.max(L.lanes.length, 2 + Math.floor(R() * 3)));
    for (let i = L.lanes.length; i < want; i++) send('addLockLane', { target: fresh.pop() || pick(pool) });

    showToast('Chaos!', 'Undo', () => undoChaos(before), 6000);
  }

  function undoChaos(before) {
    for (const p of before.params) send('setSynthParam', { id: p.id, norm: p.norm });
    const L = locksState();
    const kept = new Set(before.lanes.map((l) => l.uid));
    for (const l of L.lanes) if (!kept.has(l.uid)) send('removeLockLane', { uid: l.uid });
    const now = new Set(L.lanes.map((l) => l.uid));
    for (const l of before.lanes) {
      if (!now.has(l.uid)) continue;
      send('setLockLane', { uid: l.uid, target: l.target, length: l.length, snap: l.snap, on: l.on, linked: l.linked, min: l.min, max: l.max });
      send('drawLock', { uid: l.uid, from: 0, values: Array.from(decodeCells(l.cells, L.maxSteps * L.cellsPerStep)) });
      lockLocal.delete(l.uid);
    }
  }

  // ================================================================ settings
  function openSettings() {
    $('#sheet').hidden = false;
    drawSettings();
  }
  $('#sheet-close').addEventListener('click', () => { $('#sheet').hidden = true; });
  $('#sheet').addEventListener('pointerdown', (e) => { if (e.target.id === 'sheet') $('#sheet').hidden = true; });
  $$('#sheet .seg').forEach((seg) => seg.addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (b) send('setParam', { id: seg.dataset.param, value: +b.dataset.v });
  }));
  $('#set-bpm').addEventListener('change', (e) => send('setParam', { id: 'bpm', value: +e.target.value || 120 }));
  channelSel.addEventListener('change', (e) => send('setParam', { id: 'channel', value: +e.target.value }));
  $('#set-notelen').addEventListener('input', (e) => send('setParam', { id: 'noteLength', value: +e.target.value / 100 }));
  $('#set-preview').addEventListener('change', (e) => send('setParam', { id: 'previewNotes', value: e.target.checked }));
  $('#set-follow').addEventListener('change', (e) => send('setParam', { id: 'followStep', value: e.target.checked }));
  $('#set-restart').addEventListener('change', (e) => send('setParam', { id: 'restartOnPlay', value: e.target.checked }));
  $('#set-colours-reset').addEventListener('click', () => send('resetColours'));

  // ================================================================ MIDI learn
  // While learning, every control with data-learn is a target: one capture-phase
  // listener swallows the gesture and selects the control instead.
  ['pointerdown', 'click'].forEach((type) => document.addEventListener(type, (e) => {
    if (!S || !S.learn.active) return;
    const target = e.target.closest && e.target.closest('[data-learn]');
    if (!target) return;
    e.stopPropagation();
    e.preventDefault();
    if (type === 'pointerdown') {
      ui.learnFocus = target.dataset.learn;
      send('learnSelect', { id: ui.learnFocus });
    }
  }, true));
  $('#learn-done').addEventListener('click', () => { ui.learnFocus = null; send('learnToggle'); });
  $('#learn-clear').addEventListener('click', () => send('learnClear', { id: ui.learnFocus }));

  // ================================================================ engine events
  const toastEl = $('#toast');
  let toastTimer = null;
  // A short message, optionally with one button (e.g. an undo).
  function showToast(text, action, onAction, ms) {
    toastEl.textContent = text;
    if (action) {
      const b = el('button', 'toast-action');
      b.textContent = action;
      b.addEventListener('click', () => { toastEl.hidden = true; onAction(); });
      toastEl.append(' ', b);
    }
    toastEl.hidden = false;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => { toastEl.hidden = true; }, ms || 2600);
  }
  bridge.on('toast', (text) => showToast(text));

  bridge.on('state', (state) => {
    S = state;
    if (ui.lockEchoPending != null) { lockLocal.delete(ui.lockEchoPending); ui.lockEchoPending = null; }
    if (S.transport === 'stopped') lockClock.step = -1;
    else if (lockClock.step < 0 && S.lockStep >= 0) lockClock.step = S.lockStep;
    if (S.transport === 'stopped') ui.playedPc = -1;
    render();
  });

  bridge.on('tick', (t) => {
    if (!S) return;
    S.currentStep = t.step;
    S.steps[t.step].cur = t.sub;
    ui.playedPc = t.note >= 0 ? t.note % 12 : -1;
    if (S.followStep) ui.page = Math.floor(t.step / 8);
    if (t.lockStep != null) {
      const now = performance.now();
      if (t.lockStep === lockClock.step + 1 && now - lockClock.at < 4000) lockClock.dur = Math.max(20, now - lockClock.at);
      lockClock.step = t.lockStep;
      lockClock.at = now;
    }
    render(true);
  });

  bridge.on('noteOff', () => {
    ui.playedPc = -1;
    render(true);
  });

  document.addEventListener('contextmenu', (e) => e.preventDefault());

  // What js/desktop.js builds on.
  window.Gambler.app = {
    send, ui, render, roll, rangeHit, turnables, editChance, capturingB,
    state: () => S,
    turnPage(dir) { ui.page += dir * (padsPerPage() / 8); render(); },
    closeOverlay() { // the topmost open popover or sheet; false if there was none
      if (!popover.hidden) closePopover();
      else if (!$('#sheet').hidden) $('#sheet').hidden = true;
      else return false;
      return true;
    },
  };
  bridge.ready();
})();
