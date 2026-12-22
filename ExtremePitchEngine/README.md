# Extreme Pitch Engine

Offline pitch-down of sound effects by **-24 to -48 semitones**. C++20, command line.

**Status: phase 1.** Listening tests ruled out phase vocoders: Rubber Band (removed) and Signalsmith Stretch (kept for
comparison) lose far too much detail next to the varispeed. The `sel-*` engines take a different approach: they keep
intact pieces of the varispeed and leave the rest out. `--highs` rebuilds the empty top octaves (first version).

## Easiest way to use it (Windows)

Drag one or more WAV files onto `epe.exe`, answer four questions (Enter accepts the default), and the result is written
next to each file. See `HOW_TO_USE.txt`.
Latest version, always at the same address:
[ExtremePitchEngine_Windows.zip](https://github.com/Jannots1/sound-tools/releases/download/epe-latest/ExtremePitchEngine_Windows.zip).
After that, double-click `Update.bat` in the folder. Files at 96 or 192 kHz are
used as they are (see below).

## Engines

| id | Engine | Duration |
|---|---|---|
| `varispeed` | tape-style resampling, 256-zero-crossing Kaiser sinc | x4 / x8 / x16 at -24 / -36 / -48 |
| `sel-transient` | varispeed pieces, attacks first | x1 up to varispeed |
| `sel-tonal` | varispeed pieces, long joins phase-aligned per frequency band | x1 up to varispeed |
| `sel-texture` | varispeed pieces, long joins, faithful level and spectrum | x1 up to varispeed |
| `ss-default` | Signalsmith Stretch, default preset | kept (or `--duration`) |
| `ss-dense` | Signalsmith Stretch, 120 ms blocks, 16x overlap | kept (or `--duration`) |

`varispeed` is the reference: it has no spectral processing, but it changes the duration.
All engines implement `src/pitch/IPitchEngine.h`.

## 96 and 192 kHz recordings

Their ultrasonic content is real sound that a pitch-down brings into hearing range, so nothing is converted: a 192 kHz file
at -24 `varispeed` gives back its own samples, played four times slower. The engine measures how high the recording
really goes, by comparing its loudest and quietest moments; above that there is only noise, and `--highs` rebuilds from
there. A file that was converted up from 48 kHz is recognized and treated as a 48 kHz file.

On a ceramic mug at 192 kHz (real content up to at least 88 kHz), the rebuilt highs of the 48 kHz path were 14 dB too
loud at 12-19 kHz at -24; now they are the recording. At -48 the real sound goes up to 5 kHz instead of 1.25 kHz.
Real highs are usually darker than rebuilt ones: raise `--highs` if needed. `--convert` gives the old behaviour.

## Segment selection (`sel-*`)

The varispeed is the reference; duration is a control, not a constant. `--duration 1` keeps the original duration,
`--duration 4` (or 8, or 16) gives the varispeed itself. In between, the engine chooses which pieces of the varispeed
to keep: at -48 and the original duration, that is 6 % of it.

An optimal path through the sound follows the level contour, keeps attacks near their original time, and jumps
forward between similar moments or just before an attack. It never repeats anything, and all channels share the same
cuts. `epe process` and `results.csv` report the share kept and the number of cuts.

A piece decays at varispeed speed, up to 16 times slower than the original. The missing decay is measured at every cut,
in ten frequency bands, and spread over the piece as a straight line in dB, so a ringing sound fades smoothly instead
of stepping down.

Limits: what is left out is gone; an event may be missing, and dense textures keep their detail but not every
grain. The three strategies are separate on purpose, to be compared by ear. There is no automatic choice yet.

## Rebuilding the highs (`--highs`)

At -48, everything above 1.25 to 1.5 kHz is empty. `--highs` fills it with real pieces of the same recording, one octave
at a time. For every instant of the pitched sound, it finds the most similar instant of the source (level, spectrum and
fine envelope just below the junction) and grafts the octave the source really has above it. Nothing is synthesized,
distorted, or added as noise.

- `--highs 0`: natural slope. A bigger object, darker than the source.
- `--highs 100`: the spectral balance of the source. Values in between are a mix, in dB. It lifts real ultrasonic highs too.
- `--layers`: also writes `_base.wav` and `_highs.wav`. Their sum is the output, so a fader can set the highs.

This is a plausible continuation, not a recovery of ultrasonic content that was never recorded. If the
source stops earlier, as after a lossy codec, that limit is detected.

Checked at -24 against the same five recordings at 96 or 192 kHz, really played four times slower (levels above 6 kHz):

| Recording | Level error | Previous tool (Eclat 0) |
|---|---|---|
| leaves | +1.2 dB | +6.4 dB |
| water | +2.4 dB | +13.5 dB |
| wet cornflakes | -3.2 dB | -7.0 dB |
| rock | -4.2 dB | -1.4 dB |
| dry cornflakes | -1.3 dB | +0.7 dB |

The natural slope (6 dB per octave below the source's own) was set on these same recordings, so other material may fall
further from the truth. Timing against the truth is slightly less exact than Eclat's (correlation 0.70 against 0.76).

Known limits:
- At -48, a 3 s sound has to supply up to 48 s of highs, so moments are reused. One heard less than 2 s ago is avoided
  when there is an alternative, which short impacts do not always offer.
- Rebuilt partials of ringing sounds ripple slightly: about 0.3 dB on a varispeed, up to 2 dB in the top octave when
  the original duration is kept at -48. Only tested on synthetic metal.

## Build

You need CMake 3.24 or later, Git, and an internet connection for the first configure.

**Windows** (Visual Studio 2022 with "Desktop development with C++"), in *Developer PowerShell for VS 2022*:

```powershell
cmake -S ExtremePitchEngine -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release -j 4 --output-on-failure
```

The executable is `build\Release\epe.exe`. The GitHub workflow *Extreme Pitch Engine* also builds it on every push.

**Linux** (GCC 13 or Clang 18):

```bash
cmake -S ExtremePitchEngine -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build -j 4 --output-on-failure
```

## Use

```
epe engines
epe process in.wav out.wav --engine sel-transient --semitones -36 --duration 2
epe process in.wav out.wav --engine sel-transient --semitones -48 --highs 30 --layers
epe convert in_96k.wav out_48k.wav
epe gen-signals corpus/synthetic
epe bench corpus results --semitones -24,-36,-48 --durations 1,2,4
```

`process` writes 48 kHz 32-bit float WAV. `bench` takes a folder of WAV files (sub-folders are
categories) and renders every file with every engine at every pitch. It writes:

- level-matched 32-bit float renders, named `<sound>__m36__sel-transient.wav`;
- `results.csv`: durations, processing time, raw peak and loudness, gain applied, onset shift, stereo correlation, invalid samples;
- `info.txt`: engine settings and the measurement method.

Renders of one sound at one pitch have the same K-weighted loudness, then share one gain that keeps every peak at
-1 dBFS or below. Runs are reproducible: random seeds are fixed. Keep `varispeed` excerpts short: 10 s becomes 160 s at -48.

## Measured limitations

Steady 2 kHz sine, from the test suite (`epe_tests`):

| Engine | Pitch error -24 / -36 / -48 (cents) | Level error -24 / -36 / -48 (dB) |
|---|---|---|
| `varispeed` | 0 / 0 / 0 | 0 / 0 / 0 |
| `sel-*` | 0 / 0 / 0 | 0 / 0 / 0 |
| `ss-default` | -0.7 / -13 / signal lost | +1.0 / -0.2 / **-51** |
| `ss-dense` | -0.6 / -3.5 / -13 | +0.1 / 0 / -0.4 |

- `ss-default`: the preset's 4x overlap cancels steady tones at some ratios near -48 (up to about -60 dB). `ss-dense`
  exists for this reason; its worst case over -24 to -48 is about -3 dB.
- Signalsmith Stretch smears attacks, because the energy of a short event is spread over its analysis window: for a
  20 ms noise burst at -48, the first 5 % of the energy arrives 6 ms early with `ss-dense`. `onset_shift_ms` in
  `results.csv` shows the shift per file (negative = sound before the attack).
- A 48 kHz source holds nothing above 24 kHz, so a plain pitch-down holds almost nothing above 6 / 3 / 1.5 kHz at
  -24 / -36 / -48. Every engine sounds dark at these settings; that is what `--highs` addresses.

These numbers describe test signals, not sound quality. The choice of engine is made by ear.
Licences: see [THIRD_PARTY.md](THIRD_PARTY.md).
