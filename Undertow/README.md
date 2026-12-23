# Undertow

VST3 effect for Windows with four modules: a pitch shifter made for very large drops (+12 to -48 semitones, original
duration), a frequency warp drawn with the mouse, a wavetable flanger/phaser, and a Moog-style ladder low-pass.
They can be put in any order, one after the other or side by side. Every setting that shapes the sound can be automated.

LFOs, random movements and followers that listen to parts of the spectrum can move the settings.

**Status: 0.7, to judge by ear.**

## Wavetable flanger

A flanger adds a delayed copy of the sound, which cuts evenly spaced teeth in the spectrum. Here you draw the tooth, and all
the teeth take its shape: one delay line, read sixteen times (`src/dsp/Flanger.h`). It adds no latency.

- **Upper picture**: what the sound goes through. Drag across to move the teeth (**Time**, 0.1 to 50 ms), up or down for the
  **Feedback**, which sharpens them; below 0 it sharpens them on their other side.
- **Teeth**, lower picture: one tooth. Drag a point, bend the line, double-click to add or remove a point. **Shapes** has starting
  points. **A** and **B** are two drawings, **Morph** goes from one to the other.
- **Phaser** trades the delay for all-pass stages: at 0 % many evenly spaced teeth, at 100 % a few, far apart.
- **Spin** makes the teeth climb or fall for ever, without changing their spacing. **Width** moves left and right apart.
- The level stays the same whatever the drawing and the feedback, measured on noise.
- With a tooth that leans to one side, Spin or Width, the phase of the lows changes (about 4 ms at 80 Hz). Side by side with
  another module, this can hollow the sound; with a symmetrical tooth and both at 0, it does not happen.

### Wavetable

A wavetable used as a filter (`src/dsp/WaveTable.h`): each frame is a shape for the whole spectrum, each harmonic with its own
level, and **Position** travels through the frames. It works together with the teeth; for the table alone, choose
"Flat: no teeth" in the shapes of the teeth.

- The button above the picture lists the tables: six built in, **two shapes drawn by hand** (A and B, Position goes from one
  to the other), or a file. **Load** takes wavetables made for synths (2048 samples per frame, or the size written in the
  file), a single cycle, or any other sound, which is cut in frames. A file can also be dropped on the picture.
- Drag the picture to travel. To move it with an LFO: Modulation, LFO 1, **Table Position**.
- **Glide** or **Fade** is what happens between two frames. Fade: the levels go from one to the other. Glide: the peaks
  themselves travel, so a peak at harmonic 4 becomes a peak at harmonic 16 by passing through 8.
- **Tune** moves the shape along the spectrum, **Amount** flattens it (0 %) or exaggerates it (up to 200 %). The shape also
  follows **Time** and **Phaser**: with Tune at 0, each tooth has the level of its own harmonic.
- The table adds 2 ms. Its shape is worked out 750 times a second, with straight fades in between, so movements stay smooth.
- The project keeps the table itself, so the file can be moved or deleted.

## Route

- Drag a module by its name onto another one. Dropped on its left or its right, it goes before or after it (**series**);
  dropped in the middle, beside it (**parallel**). The small diagram shows the result before the mouse is released.
- The sign between two modules, `>` or `=`, switches these two between series and parallel.
- **Route** opens the fifteen ways to connect them, 1 to 4 being the modules from left to right, from `1 > 2 > 3 > 4` to `1 + 2 + 3 + 4`, where `>` is "then" and `+` is
  "side by side". With the orders, every possible connection in series and in parallel is there (`src/dsp/Route.h`).
- Side by side, the branches are aligned in time and averaged. **Level** (each module, down to silent) sets the balance;
  it can be automated and modulated, so a follower can open one branch when the lows hit and another on the attacks.
- In a row, a module that is switched off lets the sound through. In a branch of its own, it goes silent.
- The order changes the sound: a filter before the pitch has its cutoff transposed with the sound (at -48, 1600 Hz is heard
  at 100 Hz); a warp before the pitch bends the original frequencies; a warp after the filter also moves its resonance.

## Pitch

Its own algorithm (`src/dsp/PitchShifter.h`), no third-party engine. The sound is split into third-octave bands. Each
band plays real tape-speed pieces of the recording, taken where they happen in the original; joins are matched in phase,
all bands restart together on attacks, and each band follows the original's loudness contour at its original speed.

- **Glide** smooths pitch moves, **Mix** blends in the original.
- The sound above 24 kHz is used: at -48, a 96 kHz project gives real content up to 3 kHz, a 192 kHz project up to 6 kHz.

## Warp

A curve sends each input frequency (across) to an output frequency (up), in the spirit of GRM Tools Warp, with its own
algorithm (`src/dsp/SpectralWarp.h`). The straight diagonal leaves the sound untouched.

- Drag a point to move it (Ctrl = up and down only), drag anywhere else to bend the line, double-click to add or remove a
  point. **Shapes** (or right-click) gives starting points: mirror, squeeze, stretch, steps, random.
- **A / B**: two curves; clicking one edits it and lets it be heard. **Morph** slides from A to B and can be automated.
- **Amount** goes from the straight line to the full curve. **Blur** holds each frequency, up to a 10 s cloud.
- **Follow** is modulation inside the spectrum: each frequency's own loudness decides how far it goes along the curve.
  At +100 %, loud frequencies reach the curve and come home as they fade; at -100 %, they start at home and drift away.
- **Texture** uses short windows for the highs: friction, impacts, noise. **Tone** uses long ones: voices, metal, drones.
- The curves are saved with the project; the points themselves are not automated, Morph and Amount are.

## Low-pass filter

Four transistor-like stages in one feedback loop, solved without delay at 176 kHz or more (`src/dsp/LadderFilter.h`):
24 or 12 dB per octave, resonance up to self-oscillation, drive. Fully open at 20 kHz.

## Modulation

Eight sources (`src/dsp/Modulators.h`), each connected to any of twenty-three settings: pitch, pitch mix, warp amount,
morph, blur and follow, flanger time, feedback, phaser, morph, spin and mix, table position, tune and amount, cutoff, resonance, drive, the level of each
module, output. Click a source, then drag a setting on the right. Yellow marks show where a
setting is right now.

- **LFO 1 and 2**: five shapes, free or in tempo. **Random 1 and 2**: from steps to a smooth wandering. Both depend on the
  place in the project, so the same passage always moves the same way.
- **Follower 1 to 4**: each listens to its own part of the spectrum (drag it on the picture, or its edges) and measures one
  thing there: **Level**, **Bright** (where the energy sits, low or high), **Noise** (steady tone or noise) or **Hits**
  (a pulse on each attack).
- Followers listen to the sound as it comes in, before the pitch. Movements are lined up with the event that causes them.
- **Depth** scales everything a source moves and can be automated; the connections are saved with the project.

## Latency

Only the modules that are switched on add latency. The host compensates it: automation is in time, but a knob moved by
hand is heard that much later. The window shows the present value.

| Switched on, one after the other | Full | Short |
|---|---|---|
| Pitch, warp, filter | 217 ms | 106 ms |
| Pitch, filter | 131 ms | 63 ms |
| Warp, filter | 86 ms | 44 ms (54 with a follower) |
| Filter | 1 ms (41 with a follower) | same |

- **Full** has the finest sound. **Short** looks at less sound around each instant: attacks and loudness hold as well,
  dense chords and deep lows are a little less clean.
- Side by side, only the longest branch counts: 131 ms (Short: 63) with the pitch beside the warp.
- A follower needs to know the sound slightly in advance, so that what it moves is in time. It adds up to 41 ms when the
  filter comes first.
- **Pitch On**, **Warp On**, **Flanger On**, the table on or off, **Latency**, the route and the order cannot be automated, and the sound pauses for a moment
  when they are touched. To automate, use **Mix**, **Amount** and the levels. Drawing a curve switches the warp on.
- A module that is switched off costs no processor time, and in silence the whole effect sleeps.

## Window

Drag in the large fields. Shift = fine, Ctrl = whole semitones, double-click = default, wheel = small steps, click on a value to type it.

## Build

Visual Studio 2022 (C++), CMake 3.24 or later, Git. The first configure downloads JUCE 9.0.7.

```powershell
cmake -S Undertow -B Undertow/build -G "Visual Studio 17 2022" -A x64
cmake --build Undertow/build --config Release --target Undertow_VST3 undertow_host undertow_render undertow_routes
```

Result: `Undertow/build/Undertow_artefacts/Release/VST3/Undertow.vst3`. `undertow_host` loads it like a DAW and checks it;
`undertow_routes` plays through every route; `undertow_render` runs the sound engine alone on raw files. JUCE is used under the AGPLv3.
