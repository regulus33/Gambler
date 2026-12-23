// Which kind of device the UI is running on, and how its gestures should feel there.
// This is the one place that decides; everything else asks Gambler.platform:
//   - js/desktop.js and css/desktop.css hold what only desktop has (wheel, hover, tooltips...)
//   - `feel` below holds the numbers and switches app.js needs inside the shared gestures
// The layout itself does not depend on the device, only on the window size (css/style.css).
(function () {
  'use strict';
  const G = (window.Gambler = window.Gambler || {});

  // Inside the plugin the native side says what it was built for (WebEditor.cpp). An iPad
  // with a trackpad is still 'touch'. In a browser: ?platform=desktop|touch, else the main pointer.
  function detect() {
    const data = window.__JUCE__ && window.__JUCE__.initialisationData;
    const native = data && data.platform && data.platform[0];
    const asked = native || new URLSearchParams(window.location.search).get('platform');
    if (asked === 'desktop' || asked === 'touch') return asked;
    return window.matchMedia('(hover: hover) and (pointer: fine)').matches ? 'desktop' : 'touch';
  }

  const FEEL = {
    touch: {
      // px either side of a range's edge that grab it
      rangeEdge: (rangePx, keyPx) => { const reach = Math.max(16, keyPx * 1.5); return { inside: reach, outside: reach }; },
      dragSlop: 0,      // px the pointer must travel before a click on a small cell becomes a drag
      fillGaps: false,  // draw the melody steps a fast drag jumped over
      doubleTapMs: 300, // knobs and mod amounts: two presses this close reset them...
      tapSlop: Infinity, // ...unless the first one moved further than this (px)
      wheel: 'basic',   // app.js handles the wheel on pads and the melody (iPad trackpads)
      tap: 'Tap',
    },
    desktop: {
      // a mouse is precise: keep the middle of even a one-octave range free for moving it
      rangeEdge: (rangePx) => ({ inside: Math.min(8, rangePx / 4), outside: 8 }),
      dragSlop: 6,
      fillGaps: true,
      doubleTapMs: 400,
      tapSlop: 3,
      wheel: 'desktop', // js/desktop.js handles the wheel everywhere
      tap: 'Click',
    },
  };

  const kind = detect();
  G.platform = { kind, isDesktop: kind === 'desktop', feel: FEEL[kind] };
  document.documentElement.classList.add('platform-' + kind);
})();
