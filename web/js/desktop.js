// Desktop only: what a mouse, trackpad and keyboard add on top of the shared gestures in
// app.js. Does nothing on touch devices (see js/platform.js). Looks live in css/desktop.css.
(function () {
  'use strict';
  const { platform, app } = window.Gambler;
  if (!platform.isDesktop) return;

  const { send, ui, render, roll, turnables } = app;
  const $ = (sel) => document.querySelector(sel);
  const clamp = (v, lo, hi) => Math.max(lo, Math.min(hi, v));
  const isMac = /Mac/.test(navigator.platform);

  // ---- only the main button edits. Right-click (or ctrl-click on a Mac) must not change anything.
  document.addEventListener('pointerdown', (e) => {
    if ((e.button !== 0 || (isMac && e.ctrlKey)) && e.target.closest('#app')) e.stopPropagation();
  }, true);

  // ---- Roll: a mouse can't hold Roll and sweep the range at once, so shift-click keeps it on.
  (function () {
    const root = $('#app'); // the button moves between two rows in a narrow window
    const onRoll = (e) => e.target.closest('[data-learn="roll"]');
    let locked = false;
    let swallowUp = false;
    root.addEventListener('pointerdown', (e) => {
      if (!onRoll(e)) return;
      if (locked && !app.state().roll) locked = false; // switched off elsewhere (MIDI, host)
      if (!e.shiftKey && !locked) return;
      e.stopPropagation();
      locked = !locked;
      swallowUp = true;
      send('roll', { on: locked });
    }, true);
    window.addEventListener('pointerup', (e) => {
      if (!swallowUp) return;
      swallowUp = false;
      e.stopPropagation(); // the button's own pointerup would switch Roll off
    }, true);
  })();

  // ================================================================ wheel and trackpad
  // Each control says what one step does. `start` runs once per scroll gesture and returns the
  // step function, so a gesture sticks to the control (and step) it began on: a trackpad's
  // momentum never spills onto whatever the pointer passes over next. Values are tracked
  // locally during the gesture because the engine's snapshots arrive a little later.
  const indexIn = (node) => Array.prototype.indexOf.call(node.parentNode.children, node);

  function pitchSteps(step, sub, select) {
    return (n) => {
      if (select) { select(); select = null; }
      send('shiftNote', { step, sub, delta: n });
    };
  }

  function rangeSteps(e) {
    const hit = app.rangeHit(e.clientX);
    if (hit.mode !== 'jump') { ui.range = hit.index; render(); }
    const index = ui.range;
    const r = Object.assign({}, app.state().ranges[index]);
    return (n, ev) => {
      if (ev.altKey) { // widen or narrow both ends
        const min = clamp(r.min - n, 0, 127);
        const max = clamp(r.max + n, 0, 127);
        if (min > max) return;
        r.min = min;
        r.max = max;
      } else {
        const shift = clamp(n, -r.min, 127 - r.max);
        r.min += shift;
        r.max += shift;
      }
      send('setRange', { index, min: r.min, max: r.max });
    };
  }

  // A knob, bar or slider from app.js: one step is 1% (Shift or Option: a fifth of that).
  function turn(e, node) {
    const t = turnables.get(node);
    if (!t) return null;
    if (t.step) return t.step;
    let value = t.get();
    return (n, ev) => { value = clamp(value + n * (ev.shiftKey || ev.altKey ? 0.002 : 0.01), 0, 1); t.set(value); };
  }

  // px: scroll distance per step. max: most steps one wheel event may cause.
  // sideways: scrolling sideways counts too. paging: sideways turns the page instead.
  // content: scrolls what it shows, so it follows the system's scroll direction as is.
  const WHEEL = [
    { sel: '.pad-chance', px: 8, max: 5, start: (e, node) => {
      const step = ui.page * 8 + indexIn(node.closest('.pad'));
      const S = app.state();
      if (step >= S.length) return null;
      let chance = app.editChance(S.steps[step]);
      let undo = true;
      return (n) => { chance = clamp(chance + n, 0, 100); send('setChance', { step, chance, undo }); undo = false; };
    } },
    { sel: '.knob svg', px: 8, max: 8, start: turn },
    { sel: '.bar-track, .scene-track', px: 8, max: 8, sideways: true, start: turn },
    { sel: '.stepper, .lock-len', px: 40, max: 1, start: turn },
    { sel: '.pad', px: 40, max: 1, paging: true, start: (e, node) => {
      const step = ui.page * 8 + indexIn(node);
      const S = app.state();
      return step < S.length && pitchSteps(step, S.steps[step].sel, () => send('selectStep', { step, audition: false }));
    } },
    { sel: '.slot', px: 40, max: 1, start: (e, node) => {
      const S = app.state();
      const step = S.selectedStep;
      const sub = indexIn(node);
      return sub < S.steps[step].count && pitchSteps(step, sub, () => send('selectSub', { step, sub, audition: false }));
    } },
    { sel: '#tempo', px: 16, max: 5, start: () => {
      if (app.state().clockMode !== 0) return null;
      let bpm = app.state().bpm;
      return (n) => { bpm = clamp(bpm + n, 20, 999); send('setParam', { id: 'bpm', value: bpm }); };
    } },
    { sel: '#len', px: 40, max: 1, start: () => {
      let length = app.state().length;
      return (n) => { length = clamp(length + n, 1, 64); send('setLength', { length }); };
    } },
    { sel: '.roll-odds', px: 8, max: 5, start: () => {
      const S = app.state();
      let percent = app.capturingB() && S.probPercentB != null ? S.probPercentB : S.probPercent;
      return (n) => { percent = clamp(percent + n, 0, 100); send('setProbPercent', { percent }); };
    } },
    { sel: '#range', px: 16, max: 4, sideways: true, start: rangeSteps },
    { sel: '#roll', px: 14, max: 8, content: true, paging: true, start: () => (n) => roll.scrollBy(-n) },
  ];

  const GAP_MS = 160;   // silence that ends a scroll gesture
  const NOTCH_PX = 3;   // a first event this big is a mouse wheel click: act on it at once
  const PAGE_PX = 60;   // sideways scroll that turns the page
  let g = null;

  function scrollsAround(node) {
    if (document.documentElement.scrollHeight > window.innerHeight + 1 && getComputedStyle(document.body).overflowY !== 'hidden') return true;
    for (let n = node.parentElement; n && n !== document.body; n = n.parentElement) {
      if (n.scrollHeight > n.clientHeight + 1 && /auto|scroll/.test(getComputedStyle(n).overflowY)) return true;
    }
    return false;
  }

  document.addEventListener('wheel', (e) => {
    if (e.ctrlKey) { e.preventDefault(); return; } // never zoom the page
    const S = app.state();
    if (!S || S.learn.active || e.buttons) return;
    const fresh = !g || e.timeStamp - g.last > GAP_MS;
    if (fresh) {
      const control = WHEEL.find((c) => e.target.closest(c.sel));
      const node = control && e.target.closest(control.sel);
      // where the area around a control scrolls (narrow windows, many lanes), scrolling wins
      if (!control || (!control.content && scrollsAround(node))) g = { control: null };
      else g = { control, node, acc: 0, x: 0, axis: null, paged: false, step: control.start(e, node) };
    }
    g.last = e.timeStamp;
    const control = g.control;
    if (!control) return; // the browser scrolls, even if a control slides under the pointer
    e.preventDefault();
    if (!g.node.contains(e.target)) return; // leftover momentum from another control

    const unit = e.deltaMode === 1 ? 40 : 1;
    let dx = e.deltaX * unit;
    let dy = -e.deltaY * unit; // up is more
    // With natural scrolling the deltas follow the content. For values, follow the fingers.
    if (e.webkitDirectionInvertedFromDevice && !control.content) { dx = -dx; dy = -dy; }
    if (e.shiftKey && !dy) { dy = -dx; dx = 0; } // a Mac turns Shift + wheel sideways
    if (!g.axis && (dx || dy)) g.axis = Math.abs(dx) > Math.abs(dy) ? 'x' : 'y';

    if (g.axis === 'x' && !control.sideways) {
      g.x += e.deltaX * unit;
      if (control.paging && !g.paged && Math.abs(g.x) > PAGE_PX) {
        g.paged = true;
        app.turnPage(g.x > 0 ? 1 : -1);
      }
      return;
    }
    const d = g.axis === 'x' ? dx : dy;
    if (!d || !g.step) return;

    if (fresh && Math.abs(d) >= NOTCH_PX && Math.abs(d) < control.px) {
      g.step(Math.sign(d), e);
      return;
    }
    g.acc += d;
    const n = Math.trunc(g.acc / control.px);
    if (!n) return;
    g.acc %= control.px;
    g.step(clamp(n, -control.max, control.max), e);
  }, { passive: false });

  // In a narrow window the actions are one row that scrolls sideways, with no scrollbar:
  // let an ordinary wheel move it.
  $('#actions').addEventListener('wheel', (e) => {
    const row = e.currentTarget;
    if (row.scrollWidth <= row.clientWidth + 1 || Math.abs(e.deltaX) > Math.abs(e.deltaY)) return;
    e.preventDefault();
    row.scrollLeft += e.deltaY;
  }, { passive: false });

  // ---- trackpad pinch on the range strip, like two fingers on iPad (WebKit's gesture events)
  (function () {
    let pinch = null;
    ['gesturestart', 'gesturechange', 'gestureend'].forEach((type) => document.addEventListener(type, (e) => {
      e.preventDefault(); // never zoom the page
      if (type === 'gesturestart') {
        const S = app.state();
        if (!S || S.learn.active || !e.target.closest('#range')) return;
        const hit = app.rangeHit(e.clientX);
        if (hit.mode !== 'jump') ui.range = hit.index;
        const r = S.ranges[ui.range];
        pinch = { index: ui.range, centre: (r.min + r.max + 1) / 2, width: r.max + 1 - r.min, sent: '' };
        render();
      } else if (type === 'gestureend') {
        pinch = null;
      } else if (pinch) {
        const width = Math.round(clamp(pinch.width * e.scale, 1, 128));
        const min = clamp(Math.round(pinch.centre - width / 2), 0, 128 - width);
        if (pinch.sent === min + ':' + width) return;
        pinch.sent = min + ':' + width;
        send('setRange', { index: pinch.index, min, max: min + width - 1 });
      }
    }, { passive: false }));
  })();

  // ================================================================ hover
  // The cursor says what a press would do before you press.
  const RANGE_CURSORS = { min: 'ew-resize', max: 'ew-resize', move: 'grab', jump: 'pointer' };
  $('#range').addEventListener('pointermove', (e) => {
    if (e.buttons || !app.state()) return;
    $('#range').style.cursor = RANGE_CURSORS[app.rangeHit(e.clientX).mode];
  });
  $('#roll-canvas').addEventListener('pointermove', (e) => {
    if (!e.buttons && app.state()) e.currentTarget.style.cursor = roll.cursorAt(e);
  });

  // ---- tooltips: icon-only buttons explain themselves on hover, and touch wording is replaced
  const TIPS = {
    '#tempo': 'Drag up or down, or scroll, to change the tempo. Click for clock settings.',
    '#len': 'Sequence length. Drag sideways, scroll, or click either side.',
    '#range-label': 'Scroll over the keys to move the range, Option-scroll or pinch to widen it, drag its edges to resize.',
    '#subdiv': 'Step size',
    '#scene-track': 'Drag or scroll to morph between scenes A and B',
    '[data-learn="roll"]': 'Hold to roll. Shift-click to keep it on, so you can move the range or keys meanwhile.',
    '[data-learn="nudge-left"]': 'Move every step one to the left',
    '[data-learn="nudge-right"]': 'Move every step one to the right',
  };
  Object.keys(TIPS).forEach((sel) => { $(sel).title = isMac ? TIPS[sel] : TIPS[sel].replace('Option', 'Alt'); });
  const forMouse = (text) => text.replace(/\bTap\b/g, 'Click').replace(/\btap\b/g, 'click').replace(/\bpinch\b/g, 'Option-scroll');
  document.querySelectorAll('[title]').forEach((node) => { node.title = forMouse(node.title); });
  // Lanes and synth controls are built later and rename themselves, so theirs are set on hover.
  const NAMED = '.icon-btn, .page-dot, .slot-x, .lfo-wave, .lock-edge, .lock-len button, #scene-b, .synth-power';
  const own = new WeakSet(); // tooltips set here, kept in step with the control's name
  document.addEventListener('pointerover', (e) => {
    const knob = e.target.closest('.knob, .mod-amount');
    if (knob && !knob.title) knob.title = 'Drag or scroll to turn. Hold Shift for fine steps, double-click to reset.';
    const node = e.target.closest(NAMED);
    if (!node || (node.title && !own.has(node)) || !node.getAttribute('aria-label')) return;
    own.add(node);
    node.title = forMouse(node.getAttribute('aria-label'));
  });

  // ---- Escape closes whatever is open
  document.addEventListener('keydown', (e) => {
    if (e.key === 'Escape' && app.closeOverlay()) e.preventDefault();
  });
})();
