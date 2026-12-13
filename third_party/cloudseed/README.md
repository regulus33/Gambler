# CloudSeedCore (the "Drift" reverb)

One of the built-in synth's two reverb types ("Drift"): the core DSP of Ghost Note Audio's
**Cloud Seed 2**, MIT licensed (see `LICENSE` and the notice at the top of every file). Credit to
Ghost Note Audio as the original author, as the upstream readme asks.

## Where it came from

https://github.com/GhostNoteAudio/CloudSeedCore, commit `deb21ded9eb7dad9b3ff94ce1ba96a963716594e`.

## What's kept

`DSP/` (all of it) and `Parameters.{h,cpp}`. Left out: the demo program (`PluginProcessor.cpp`),
`Programs.h` (its "Dark Plate" values are copied into `source/synth/fx/CloudReverb.cpp`) and the
Visual Studio project.

## Changes (each marked `// Gambler:`)

- The delay buffers are sized for 48 kHz, the rate the synth's effects run at, instead of
  192 kHz: `ModulatedDelay` and `MultitapDelay` hold 2 s, `ModulatedAllpass` 125 ms. That takes
  the reverb from about 66 MB to about 18 MB.
- `Parameters.h`: `strcpy_s` (Microsoft only) is replaced with `snprintf`.
- Changing the size no longer clicks. `ModulatedDelay` glides to a new delay through two
  smoothing stages (0.25 s each), updating every sample while it glides, where it used to jump.
  `DelayLine` eases its feedback gain (about 40 ms), which is recomputed from the size.

`BUFFER_SIZE` and `MAX_STR_SIZE` are defined in `cmake/CloudSeed.cmake`.
