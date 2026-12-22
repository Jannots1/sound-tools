# Extreme Pitch Engine

Offline pitch-down of sound effects by **-24 to -48 semitones**. C++20, command line.

**Status: phase 1, second round.** First listening test: Rubber Band and Signalsmith lose far too much detail next to
the varispeed. The `sel-*` engines are a different approach: keep intact pieces of the varispeed, leave the rest out. No spectral reconstruction is included:
it starts once the benchmark has been validated by ear.

## Engines

| id | Engine | Duration |
|---|---|---|
| `varispeed` | tape-style resampling, 256-zero-crossing Kaiser sinc | x4 / x8 / x16 at -24 / -36 / -48 |
| `sel-transient` | varispeed pieces, attacks first | x1 up to varispeed |
| `sel-tonal` | varispeed pieces, long joins phase-aligned per frequency band | x1 up to varispeed |
| `sel-texture` | varispeed pieces, long joins, faithful level and spectrum | x1 up to varispeed |
| `rb-r3` | Rubber Band R3, standard window | kept |
| `rb-r3-short` | Rubber Band R3, short window | kept |
| `rb-r2` | Rubber Band R2, crisp transients | kept |
| `ss-default` | Signalsmith Stretch, default preset | kept |
| `ss-dense` | Signalsmith Stretch, 120 ms blocks, 16x overlap | kept |

`varispeed` is the reference: it has no spectral processing, but it changes the duration.
All engines implement `src/pitch/IPitchEngine.h`.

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

## Build

You need CMake 3.24 or later, Git, and an internet connection for the first configure.

**Windows** (Visual Studio 2022 with "Desktop development with C++"), in *Developer PowerShell for VS 2022*:

```powershell
cmake -S ExtremePitchEngine -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The executable is `build\Release\epe.exe`. The GitHub workflow *Extreme Pitch Engine* also builds it on every push.

**Linux** (GCC 13 or Clang 18):

```bash
cmake -S ExtremePitchEngine -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

## Use

```
epe engines
epe process in.wav out.wav --engine sel-transient --semitones -36 --duration 2
epe convert in_96k.wav out_48k.wav
epe gen-signals corpus/synthetic
epe bench corpus results --semitones -24,-36,-48 --durations 1,2,4
```

`process` writes 32-bit float WAV at the input's sample rate. `bench` takes a folder of WAV files (sub-folders are
categories), converts them to 48 kHz, and renders every file with every engine at every pitch. It writes:

- level-matched 32-bit float renders, named `<sound>__m36__rb-r3.wav`;
- `results.csv`: durations, processing time, raw peak and loudness, gain applied, onset shift, stereo correlation, invalid samples;
- `info.txt`: engine settings and the measurement method.

Renders of one sound at one pitch have the same K-weighted loudness, then share one gain that keeps every peak at
-1 dBFS or below. Runs are reproducible: random seeds are fixed. Keep `varispeed` excerpts short: 10 s becomes 160 s at -48.

## Measured limitations

Steady 2 kHz sine, from the test suite (`epe_tests`):

| Engine | Pitch error -24 / -36 / -48 (cents) | Level error -24 / -36 / -48 (dB) |
|---|---|---|
| `varispeed` | 0 / 0 / 0 | 0 / 0 / 0 |
| `rb-r3`, `rb-r3-short` | below 0.1 | below 0.01 |
| `rb-r2` | +1.3 / +1.9 / +3.0 | -1.5 / -1.0 / -0.8 |
| `ss-default` | -0.7 / -13 / signal lost | +1.0 / -0.2 / **-51** |
| `ss-dense` | -0.6 / -3.5 / -13 | +0.1 / 0 / -0.4 |

- `ss-default`: the preset's 4x overlap cancels steady tones at some ratios near -48 (up to about -60 dB). `ss-dense`
  exists for this reason; its worst case over -24 to -48 is about -3 dB.
- Engines that keep the duration smear attacks, because the energy of a short event is spread over their analysis
  window. For a 20 ms noise burst at -48, the first 5 % of the energy arrives 6 ms early with `ss-dense`, 37 ms early with `rb-r3`
  and 43 ms early with `rb-r2`. `onset_shift_ms` in `results.csv` shows it per file (negative = sound before the attack).
- `rb-r3-short` also places the whole sound early: about 20 / 40 / 100 ms at -24 / -36 / -48. Not corrected.
- A 48 kHz source holds nothing above 24 kHz, so a plain pitch-down holds almost nothing above 6 / 3 / 1.5 kHz at
  -24 / -36 / -48. Every engine sounds dark at these settings; that is what later phases address.
- `rb-r2` prints "shiftIncrement == 0" warnings below about -30 st: it runs outside its design range.

These numbers describe test signals, not sound quality. The choice of engine is made by ear.
Licences: see [THIRD_PARTY.md](THIRD_PARTY.md).
