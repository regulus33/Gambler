<p align="center">
  <img src="docs/images/icon.png" width="128" height="128" alt="Gambler app icon">
</p>

<h1 align="center">Gambler</h1>

<p align="center">
  <b>A probability-driven MIDI step sequencer that lets chance write the riff and keeps it in key.</b><br>
  Free and open source · iPad (standalone + AUv3) · macOS (standalone, AU, VST3, CLAP)
</p>

<p align="center">
  <img src="docs/images/hero.png" alt="Gambler on iPad: every step rolls the dice" width="820">
</p>

---

## What it does

Gambler is a step sequencer that rolls the dice for you. You set the odds, choose which notes are allowed and how high or low they can go, and Gambler plays MIDI patterns that surprise you but always stay musical.

Gambler makes no sound of its own: it plays your synths. Load it as a MIDI plugin in a host or DAW, or run the standalone app and send MIDI to other apps and hardware.

- **Up to 64 steps**, each holding up to **8 notes** that cycle every time the step comes round
- **Chance per step**: set how often each step plays, from always to never; it's rolled every time the step comes round
- **Roll**: hold it and every step plays a fresh random note from your range, with odds you set
- **Scale lock**: choose any of the 12 notes and up to three note ranges, set on a full keyboard you can drag, pinch and tap; every note stays in key
- **Chord input**: play a chord on MIDI input and it becomes the note range
- **Melody view**: see and edit the whole line on a piano roll
- **Clock**: internal, host sync or external MIDI clock
- **MIDI Learn**, **presets**, **undo** and **MIDI file export**

## Using Gambler

![The main screen with its seven areas numbered](docs/images/tour.png)

| | Area | What it does |
|---|---|---|
| **1** | **Top bar** | Presets (‹ › to step through, tap the name to save or load). **Scale / Melody** switches the upper half. Drag the tempo up or down; **1/16** sets the step size. Play/pause, stop, and **⋯** for *Export MIDI file*, *MIDI learn*, *Settings*, *Chaos* (a random synth sound, mod matrix and lock lanes, with an undo in the message that pops up) and *Report a bug*. |
| **2** | **Scale keys** | The notes Gambler is allowed to play. With **Latch** on, tap a key to add or remove it; with Latch off, a key is only in the scale while you hold it. |
| **3** | **Range strip** | A keyboard of every MIDI note with the note range on it. Drag the range to move it, drag an edge to resize it, pinch to widen or narrow it, or tap anywhere to jump it there; **+** adds up to three ranges. **Chord off / Span / Exact** lets a chord on MIDI input set the range. **Bake** writes the scale and range into the notes as they are made, so later changes leave them alone; with Bake off, the scale and range apply as notes play. |
| **4** | **Steps overview** | All 64 steps at a glance, showing the rows in use plus one spare. Tap a row to jump to that page, drag to set the sequence length, double-tap to move the playhead. The **Roll** slider below sets how many rolled steps get a note rather than a rest while Roll is held. |
| **5** | **Cycle** | The notes inside the selected step. Each pass of the sequence plays the next one. **+** adds a note (up to 8), ✕ removes one. **LEN** sets the sequence length. |
| **6** | **Steps** | The 8 steps on the current page. Tap to select, drag up or down to change the note, swipe sideways to change page. Drag the bar along the bottom of a step sideways to set its chance (striped when below 100%); double-tap the bar to reset it. |
| **7** | **Actions** | **Roll** (hold) plays random notes. **Nudge** rotates the whole sequence one step left or right, **Duplicate** doubles the sequence by copying it onto the end, **Shuffle** mixes the order of the steps, **Random** re-rolls one step or all of them, **Clear** empties the step or page, **Undo** takes it back. |

The **Melody view** shows the same sequence as a piano roll. Drag a note to change it, drag across steps to draw, or drag the note names to scroll. **Zoom** shows only the page of steps the pads show; the strip along the top picks the page.

**With a mouse or trackpad** (desktop builds):

- Scroll over a pad or cycle note to change its pitch, and over a chance bar, knob, scene slider, tempo, length, Roll odds or the range strip to change those. Scroll sideways over the pads or the melody to turn the page.
- Hold Shift while dragging or scrolling a knob for fine steps. Double-click it to reset.
- Option-scroll or pinch on the range strip widens or narrows the range.
- Shift-click **Roll** to keep it on while you move the range or keys. Click it again to stop.

![Melody view](docs/images/melody-view.png)

**Settings** (⋯ → Settings): clock source (Internal / Host / MIDI clock), tempo and step size, *Restart from step 1 when the host plays* (host sync only; off carries on where it stopped), MIDI output channel, note length, *Play notes while editing*, *Follow the playhead*, and the note colours.

**MIDI Learn** (⋯ → MIDI learn): tap a control, then move a knob or press a key or pad on your controller to map it.

**Report a bug** (⋯ → Report a bug): opens a GitHub bug report with the app version, device and host already filled in. Inside an AUv3 host, iOS doesn't let plugins open links, so the link is copied instead; paste it into Safari.

### Getting sound out of it

- **On iPad**: add Gambler as a MIDI processor in an AUv3 host that supports MIDI plugins, and route its output to a synth. The standalone app sends MIDI to connected MIDI devices and apps.
- **On macOS**: load the AU, VST3 or CLAP as a MIDI effect in your DAW and route it to an instrument track, or run the standalone app and pick a MIDI output.

---

## Building from source

### Requirements

- macOS with **Xcode 16** or later (for macOS and iOS builds)
- **CMake 3.25+** and **Ninja** (`brew install cmake ninja`)
- Git, with submodules

```bash
git clone --recurse-submodules https://github.com/regulus33/Gambler.git
cd Gambler
# already cloned without submodules?
git submodule update --init --recursive
```

### macOS

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build --target Gambler2_Standalone   # or Gambler2_AU, Gambler2_VST3, Gambler2_CLAP
```

Built plugins are copied to `~/Library/Audio/Plug-Ins/` automatically.

### iPad (standalone + AUv3)

```bash
./build-ios.sh -s          # Debug build for the iOS Simulator
./build-ios.sh -d          # Debug build for a device (needs signing, see below)
./build-ios.sh -r -d       # Release build for a device
./open-xcode.sh            # just generate and open the Xcode project
```

This generates `build-ios/Gambler2.xcodeproj` and opens it in Xcode. Choose the **Gambler2_Standalone** scheme and press Run; installing the app also installs the AUv3 extension.

**Signing:** the development team is set in [`cmake/PamplejuceIOS.cmake`](cmake/PamplejuceIOS.cmake) (`CMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM`). Put in your own Team ID (or pass `-DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM=XXXXXXXXXX`). Use separate build folders for simulator and device builds, or add `-c` for a clean build when switching.

### Releasing

iPad releases are built, signed and uploaded to App Store Connect by GitHub Actions when a version tag is pushed (`git tag v1.0.1 && git push origin v1.0.1`). See [`docs/RELEASING.md`](docs/RELEASING.md) for the one-time signing setup.

### Tests

```bash
cmake --build build --target Tests
./build/Tests                          # all tests (Catch2)
./build/Tests "[visual]"               # visual snapshot tests only
UPDATE_SNAPSHOTS=1 ./build/Tests "[visual]"   # accept new snapshot goldens
./scripts/pluginval.sh                 # validate the built VST3 with pluginval
```

CI runs the tests on every push and pull request to `main` (`.github/workflows/tests.yml`).

### Working on the UI without a build

The editor is a web page in [`web/`](web/). Open `web/index.html` in a browser and it runs against a mock engine ([`web/js/mock-engine.js`](web/js/mock-engine.js)), so you can work on the UI without compiling the plugin. Add `?platform=touch` or `?platform=desktop` to the address to choose the input profile.

---

## How it's put together

```
source/
  PluginProcessor.*   the controller: owns state, clock, MIDI in/out, presets
  backend/            Sequence, Step, SequenceState, Clock, DawSync, ScaleQuantizer, MIDI learn
  algorithms/         the old "Eden growth" chance grid (legacy editor only)
  bridge/UiBridge.*   the one seam between the engine and the UI (events out, actions in)
  web/WebEditor.*     the plugin window: a WKWebView/WebView2 showing web/
  ui/                 the original JUCE component editor (still built, used by the visual tests)
  data/Params.h       every parameter ID and its range
web/                  the UI: index.html, css/, js/ (app.js, bridge.js, mock-engine.js; platform.js and desktop.js for desktop)
tests/                Catch2 tests, including visual snapshots in tests/snapshots/
packaging/            icons, iOS asset catalog and Info.plist, App Store kit (packaging/appstore/)
```

- The audio thread ticks the sequencer, which writes MIDI into the host's buffer (or a MIDI output in the standalone app).
- State lives in two places on purpose: **APVTS** for small, automatable parameters, and an **InternalState** for the large per-step data.
- The UI talks to the engine through a small JSON message contract documented at the top of [`web/js/bridge.js`](web/js/bridge.js).
- The web files are compiled into the binary (`cmake/Assets.cmake`). Their directories are flattened, so file names under `web/` must be unique.

Read [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) for the full tour: threading, information flow, the clock, and the gotchas.

## Contributing

Issues and pull requests are welcome. Found a bug? Use **⋯ → Report a bug** in the app, or [open an issue](https://github.com/regulus33/Gambler/issues/new?template=bug_report.yml).

1. Fork the repo and create a branch.
2. Make your change and add or update tests in `tests/` where it makes sense.
3. Run `./build/Tests` and make sure everything passes. Optionally run `git config core.hooksPath scripts/git-hooks` once: pushes to `main` then build and run the tests first and refuse to send signing files or keys.
4. Open a pull request against `main` describing what changed and why.

Code style is set by [`.clang-format`](.clang-format).

## Credits & license

- Gambler is released under the [MIT License](LICENSE).
- Built with [JUCE](https://juce.com), starting from the [Pamplejuce](https://github.com/sudara/pamplejuce) template. JUCE is not covered by Gambler's MIT license: the official App Store builds use JUCE under its Starter licence, and if you distribute your own builds you need your own JUCE licence (AGPLv3, or a free/paid commercial tier).
- Uses [clap-juce-extensions](https://github.com/free-audio/clap-juce-extensions), [melatonin_inspector](https://github.com/sudara/melatonin_inspector) and [Catch2](https://github.com/catchorg/Catch2).
- The standalone's built-in synth uses Emilie Gillet's Plaits and stmlib DSP code (MIT), in [third_party/mutable](third_party/mutable/README.md); Ghost Note Audio's CloudSeedCore reverb (MIT), in [third_party/cloudseed](third_party/cloudseed/README.md); and a port of the Galactic reverb by Chris Johnson / Airwindows (MIT), in `source/synth/fx/GalacticReverb.cpp`.
- Font: [Inter](https://rsms.me/inter/) by Rasmus Andersson, [SIL Open Font License](web/fonts/OFL.txt).
