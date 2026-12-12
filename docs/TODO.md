# Gambler to-do

Working list for the next updates. Talk each item through before building it.

## In progress

- [x] **Per-step chance (engine side).** Done 2026-12-11: chance per step saved with presets, rolled every pass; Roll odds as a coin flip; Nudge/Duplicate/Shuffle carry chance, clears reset it, undo restores it; old saves load with 100% chance and the old grid's density as Roll odds; tests and docs updated.
- [x] **iPhone layout.** Fixed the portrait width bug (the 480px minimum) and checked on the device. Shipping it is the stretch goal below.

## Planned

- [ ] **Ratchet (parked 2026-12-11).** Idea was a per-step burst of up to 8 fast notes played every time the step comes round. Parked: a fast step size (1/32) with longer sequences covers most of it. Revisit only if mixing speeds inside one sequence turns out to matter.
- [ ] **Built-in synth (vector synthesis).** Morph between sine, triangle, saw and square, for example with an XY pad that blends the four waves. Envelope sweeping a ladder low-pass filter, plus a wide stereo reverb and delay. Build it in the standalone first. Later, ship it as a second AUv3 (an instrument) next to the existing MIDI one, with a new bundle ID and plugin code. Keep `Gmbl` unchanged.

## Stretch goal (no date)

- [ ] **iPhone on the App Store.** Look at it after the built-in synth. One-way door: once it ships on iPhone, later updates can't drop iPhone support, so sign the phone UI off first. Before shipping:
  - Test the AUv3 in two or three iPhone hosts (AUM, Drambo, Loopy Pro); their plugin windows are small and oddly shaped.
  - Decide on the melody roll full-screen button (it matters most on phones).
  - Fix or accept iPhone SE scrolling (375×667 is ~28px too tall).
  - Make the iPhone screenshot set (6.9") with captions.
  - Set the release device family to iPhone + iPad (`GAMBLER_DEVICE_FAMILY` in `cmake/PamplejuceIOS.cmake`, now `"2"`).

## UI improvements

- [x] **Cycle chip "now playing" dot.** The dot sits too close to the chip's border when the chip is selected. Done: no dot; the cycle notes not playing dim to 50%.
- [x] **Step pads too tall in iPad mini landscape.** They waste vertical space another component could use and look stretched. Done: pads are never taller than wide; the keys and overview get the height.
- [x] **iPhone portrait scrolls.** Fit everything on one screen. Done: shorter keys and overview, tighter gaps, shorter action buttons.
- [x] **Latch / Bake / Chord off are pills.** Done: rounded rectangles, cream fill when on.
- [x] **Scale keys too tall in iPad mini portrait.** Give the space to the rest, e.g. the action buttons (Roll etc.), which look squashed. Done.
- [x] **Active scale key marker.** The black circle behind the letter (letter turns white) looks unconsidered. Done: the key darkens like it's pressed in.
- [ ] **Melody roll: full screen + bar paging (proposal 2026-12-11).** Expand button in the roll's corner hides range/cycle/pads/actions (top bar stays). Show a window of 8/16/32/64 steps, the widest that keeps columns readable (~22px+), following the pads' page; page dots in the roll when it's full screen; optional follow-playhead while playing.
- [ ] **Watch: one-off overlap on first launch.** Action buttons drew over the pads in portrait right after installing; didn't come back. Screenshot it if it does.
- [x] **iPhone fixes from device testing (2026-12-11).** Dropped the bar under the active key (darkening only); clear the camera notch at the top; portrait fits one screen exactly; the melody roll fills the leftover height instead of a fixed 46vh.

## Release chores

- [x] Retake the App Store screenshots (keyboard strip changed; deselect the cycle chip first; re-tune the slide 3 crop) and remove the duplicate screenshot.
- [x] Upload dSYMs with builds.
- [x] Fix the flaky timer test.
- [x] Write the "What's New" text. 1.0.1 (6.1) uploaded 2026-12-12.
- [ ] Move CI to Xcode 27 before April 2027.
- [ ] Check landscape scrolling on the iPad.
