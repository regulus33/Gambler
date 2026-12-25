# Gambler to-do

Working list for the next updates. Talk each item through before building it.

## In progress

- [x] **Per-step chance (engine side).** Done 2026-12-11: chance per step saved with presets, rolled every pass; Roll odds as a coin flip; Nudge/Duplicate/Shuffle carry chance, clears reset it, undo restores it; old saves load with 100% chance and the old grid's density as Roll odds; tests and docs updated.
- [x] **iPhone layout.** Fixed the portrait width bug (the 480px minimum) and checked on the device. Shipping it is the stretch goal below.

## Planned

- [ ] **Scale mode (idea 2026-12-26, after 1.1.0).** Today a scale is just a set of lit keys, so it means nothing visually. Pick a key and scale (e.g. C major) instead of toggling keys; steps show scale degrees with their octave instead of note names, and notes quantize within that scale. To discuss: degrees as numbers (1, b3, 5) or Roman numerals (which usually mean chords); colour by degree so the tonic always looks the same; whether changing key or scale moves the melody with it (degree 5 stays degree 5) or only relabels it; how it sits with Bake and with hand-picked keys.
- [ ] **Ratchet (parked 2026-12-11).** Idea was a per-step burst of up to 8 fast notes played every time the step comes round. Parked: a fast step size (1/32) with longer sequences covers most of it. Revisit only if mixing speeds inside one sequence turns out to matter.
- [ ] **Built-in synth.** Mirrors the user's Drambo stack. Standalone first; later a second AUv3 (an instrument, new bundle ID and plugin code, keep `Gmbl` unchanged). Only MIT-style code: no GPL (Surge, most VCV ports) in an App Store build.
  - **Voice:** two complex oscillators (Plaits-based, MIT; credit in the licences screen, no Mutable Instruments or module names anywhere). Each has model, harmonics, timbre, morph, level; osc 2 adds octave (−24…+24) and fine tune. Check the speech model's word data origin; drop that model if unclear. Plaits runs at 48 kHz, so resample or retune at other rates.
  - **Filter:** low-pass ladder with drive and a filter ADSR (± amount). Pick by ear from an A/B: JUCE `LadderFilter` (baseline), Faust ladders (`moog_vcf` is MIT-style; check `moogLadder`/`diodeLadder` licences), or our own zero-delay-feedback ladder (Zavalishin). Target: buttery, bassy, like Drambo's Analog Filter.
  - **Amp:** its own ADSR. Modes: mono (default), legato, overlap (notes ring under the next, switchable). Legato is lockable later.
  - **Effects:** tempo-synced delay; stereo widener (0–200 ms delay on L or R); huge wide reverb (Stars of the Lid). Reverbs: CloudSeed core (MIT) and Airwindows Galactic (MIT), both kept as "Drift" and "Abyss".
  - **Chunk 5, scenes and LFOs (designed with the user 2026-12-14; replaces the macro idea):** 5a LFOs + matrix done (96f57c2); 5b scene slider for the synth done (9038fd1); 5c built: the sequence half (step notes incl. rests and cycle notes, step chance, Roll %), the slider in the top bar, MIDI learn for the slider and the B button. CC lane values wait for CC lanes in the web UI.
    - **Scene slider A/B** (two scenes for now): B is stored as differences from A, set up by example (tap B to capture, change things, tap B again; hold B to clear it). Continuous values glide; stepped values switch at the halfway point, notes included (a rest in A can become a note in B). Covers every synth parameter plus the sequencer's step notes (cycle notes included), step chance, CC lane values and Roll %; not scale, length, range or clock. The slider is a parameter: MIDI-learnable, an LFO target, later step-lockable. Synth half saved in synth patches, sequence half in sequence presets. The sequence half also works in the plugin formats.
    - **3 LFOs** (sine, triangle, saw up/down, square, S&H, smooth random; synced 1/32..8 bars with dotted/triplet, or free 0.05-20 Hz; free-running or restart on note) and an **8-row mod matrix** (LFO -> target, amount -100..+100%). Targets: synth knobs, the scene slider, Roll %, overall chance, CC lane values. UI: a Mod tab on the Synth page.
  - **Chunk 6, lock lanes: built 2026-12-17** (the user tried three JS mockups, then left the final cut to Claude). A Locks tab (all formats): up to 8 lanes, each a drawn line over its own length (1-32 steps) moving a synth parameter (standalone) or a MIDI CC. + Lane picks a random unused target and a random line; each lane has a new-line dice, Snap (held steps instead of glides), a range for random lines, mute (colour edge) and a "Roll" link. Holding Gambler's Roll records new random lines into linked lanes at the playhead (All / Half / A bit per pass), the way Roll records notes. Locks replace the knob value; LFOs add on top. Dropped from the mockups to keep it small: per-point editing and bend handles, shape/points/smooth controls, a separate drift mode and the whole-line morph (Roll's recording covers both), undo for lanes. Later: lanes in scene B, the per-step CC/velocity slots (`step_X_mod_Y_*`, legacy editor only) can be retired, the README and App Store copy when this ships.
  - **Chunk 1 done (2026-12-12, not yet committed):** engine in `source/synth/`, Plaits in `third_party/mutable` (all 24 models kept, user's call), standalone-only stereo output, synth off by default, iOS background audio on, temporary Synth tab, credits in Settings. Worst case ~4% of one Mac core. User test 2026-12-13: oscillators sound great; envelopes lacked snap (JUCE's ladder glides cutoff over 50 ms; JUCE's ADSR is linear and cut the release dead with sustain 0). Replaced both with our own `AnalogEnvelope` and `LadderFilter`. Occasional crackle reported, possibly the Debug build; recheck with a Release build. CPU recheck pending (machine was busy).
  - **Chunk 1 committed 2026-12-13 (b52d444).** User: "sounds amazing"; the crackle was macOS, not us. Chunk 2 (filter shoot-out) skipped for now: the user likes our ladder.
  - **Chunk 3 done (2026-12-13):** delay (tempo synced, tone, ping-pong), widener and two reverb types in `source/synth/fx/`, in the user's Drambo order (delay -> widener -> reverb), off with the synth. The user kept both reverbs: "Drift" (CloudSeedCore) and "Abyss" (Galactic port), levels matched. A Size crackle the user heard is fixed (lines glide to new lengths; a test guards it).
  - **Chunk 4 in progress (2026-12-13):** real Synth page in the upper area (decided with the user: upper area with tabs, flat neo-brutalist knobs, no scrolling at any size, grouped cards) and synth patches separate from sequence presets (loading a sequence preset no longer changes the sound). Reviewed on iPad by the user: signed off (2026-12-14).
  - **When the synth ships:** README ("Gambler makes no sound of its own") and the App Store copy need updating.
  - **Chunks:** (1) engine core with the JUCE ladder as a stand-in, wired to the sequencer, audio out on iOS, rough controls, CPU check (4 voices × 2 oscillators + reverb); (2) filter shoot-out; (3) delay, widener, reverb shoot-out; (4) Synth tab in the web UI, settings saved in presets; (5) scenes and LFOs; (6) lock lanes (done); (7) AUv3 instrument.

## Stretch goal (no date)

- [ ] **iPhone on the App Store.** Look at it after the built-in synth. One-way door: once it ships on iPhone, later updates can't drop iPhone support, so sign the phone UI off first. Before shipping:
  - **Its own design project first (decided 2026-12-14):** a phone layout of its own rather than the iPad one squeezed down: a different tab structure that shows fewer things at once. **Designed 2026-12-17** (mockups on a design canvas; the user picked the tab-bar layout: Steps / Scale / Melody / Synth / Locks, Roll and Undo always above the tabs, 16 pads a page) **and built** (portrait only, the full-screen app; `body.is-phone` in `style.css` / `app.js`). Next: try it on the iPhone, then the AUv3 in iPhone hosts. The Synth page on a phone still uses the stacked cards (one tab at a time, scrolling).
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
- [x] 1.1.0 (synth, Locks, scenes, Zoom, Chaos; iPad only): nine new screenshots (Synth, Locks and Mod added; captures from the web UI against the mock, scripted), listing copy and review notes say the standalone has a synth now, What's New written.
- [ ] Move CI to Xcode 27 before April 2027.
- [ ] Check landscape scrolling on the iPad.
