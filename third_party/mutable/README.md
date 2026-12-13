# Mutable Instruments DSP code (Plaits)

The built-in synth's complex oscillator is Emilie Gillet's **Plaits** DSP code, with the parts of
**stmlib** it needs. Both are MIT licensed (see `LICENSE` in this folder and the notice at the top
of every file).

"Mutable Instruments" is a registered trademark. Gambler doesn't use the name or the module's name
anywhere in the app or its store listing; the oscillator models have our own names
(`source/synth/SynthParams.h`).

## Where it came from

| Folder | Repository | Commit |
|--------|------------|--------|
| `plaits/` | https://github.com/pichenettes/eurorack (`plaits/`) | `f4cfa7697095a28d292bff758beb51deb49b5a86` |
| `stmlib/` | https://github.com/pichenettes/stmlib (the commit `eurorack` pins) | `e3bd7c9cc00e4364166f9905c0509b6ffd0535ec` |

## What's kept

- `plaits/dsp/` (all of it), `plaits/resources.{h,cc}` and `plaits/user_data.h`.
- From stmlib: `stmlib.h`, the `dsp/` headers Plaits includes (plus `units.cc`), and `utils/`
  `buffer_allocator.h`, `dsp.h`, `random.{h,cc}`.
- Left out: the module's firmware (drivers, UI, settings, bootloader, hardware) and the Python
  resource generators.

No source changes. It's built with `TEST` defined (`cmake/Plaits.cmake`), which selects the desktop
code paths instead of the STM32 ones.

The speech and six-operator FM models are kept. The speech model's word data says it was
"extracted from various TI ROMs", and the six-op FM models load banks of DX7-format patches.
