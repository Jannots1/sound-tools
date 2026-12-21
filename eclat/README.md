# Éclat

Offline tool for sound designers. When a sound is pitched down with varispeed, its high end empties.
Éclat analyses the original and rebuilds the missing highs, locked to the motion of the sound.

End of the content of a 48 kHz file after pitching down: 12 kHz at −12 semitones, 6 kHz at −24.

**Fundamental limit:** real ultrasound was never recorded in a 48 kHz file.
The result is a plausible estimate, not an exact restoration.

## Principle
1. Pitch the sound down (varispeed).
2. Measure, band by band (ERB bands), the level and motion of the highs, stretched in time.
3. Fill the gap **only above the end of the real content**, with highs taken from the pitched-down
   sound itself: its last band still present, copied higher up (the SBR principle of audio codecs).
   The highs keep the attacks and crackles of the body. Their level follows the target band by band.
   Nothing is synthesized. (`--material grains`: older method, grains of the original.)
4. `eclat` setting: 0 = follows the slope of the pitched-down sound (big object, "natural");
   100 = keeps the brightness of the original ("reference").

## Usage
- In REAPER: `reaper/Eclat_Reconstruct_highs_after_pitch_down.lua` (see below).
- Command line:
  `python eclat.py input.wav output.wav --semitones -24 --eclat 30 [--seed 0] [--start 1.5 --duration 3]`
- Requires Python 3, `numpy`, `scipy`, `soundfile` (`python3 -m pip install numpy scipy soundfile`).
- Mono and stereo (each channel processed separately, in parallel). The source file is never modified.
- `--layers`: also writes `output_pitched.wav` and `output_highs.wav`.
- `--junction` (test, off by default): fixed EQ on the added highs so that the join with the real
  content follows a straight line (removes a dip of up to −3.5 dB near the junction; see v4 below).
- **Rule: quality comes before speed.** An optimization is kept only if the output stays identical.
  Dec. 2026: FFT smoothing and parallel channels, bit-identical output, 10 s of stereo at −24 in
  7 s instead of 19 s. A block-wise envelope computation (another 2× faster) was rejected: it
  changed the added highs (difference at −27…−30 dB).

### REAPER script (version 0.7)
Select one or more audio items and run the action. A dialog asks for the semitones, the Éclat
setting, the variation (seed), separate layers, the junction EQ, the material (body or harmonic) and the slope (wide or last). Processing runs in the background
(small progress window, REAPER stays usable). The render lands on a new "Éclat" track below the
source track, at the same position.
**Separate layers** (yes by default): two tracks, the pitched-down sound and the rebuilt highs alone
(32-bit float). Faders at 0 dB, their sum is exactly the render (checked: one 24-bit rounding step).
The highs fader sets the amount of highs without reprocessing. Changing the semitones or the
Éclat setting needs a new run.
The first run looks for a Python with numpy/scipy/soundfile (Homebrew, /usr/local, /usr/bin on Mac;
`py`/`python` on Windows) and offers to install the modules; otherwise it asks for the path. Answer
`y` to "Change Python?" to be asked again. The script looks for `eclat.py` next to itself, then in `../eclat/`.
Not handled yet: take playback rate, item volume, fades and FX; section or reversed sources (glue first).

### Listening bench (REAPER, `reaper/Eclat_Bench.lua` + `bench.py`)
For honest A/B tests against the **truth**. Select an item whose file is 88.2 kHz or more and really
contains ultrasound, run the action:
- `bench.py` builds REF = the full-resolution excerpt pitched down (real ultrasound brought down),
  and the versions to compare, made from the same excerpt converted to 48 kHz: pitched only (hidden
  anchor), v3, v3 + junction, v3 + junction with highs −4 dB, v2 grains as a control, harmonic + junction, v3 + junction with last-octave slope (edit `VERSIONS` in `bench.py` to test
  others). All are loudness matched (K-weighted, same active blocks for every file; BS.1770 gating
  was mismatching short impacts by up to 1.7 dB), then share one gain with peaks at −1 dBFS or less.
- They arrive in **one item, one take per version**, on a new track. Press **T** (next take) while
  playing. Blind mode names them A, B, C… in random order.
- Run the action again on that item: one rating per take (0–10) and a comment. The takes are renamed
  with their real version and the ratings plus objective measurements are appended to
  `Eclat_bench_results.csv` in the project folder.
- Measurements, in the zone where the reference is reliable (up to top of the recording / pitch factor):
  energy gap (dB), worst dip at the junction (1/24 octave), fine-motion correlation, sparseness
  (crackle sharpness, kurtosis ratio; 1 = like the truth).
- Command line: `python bench.py source_96k.wav out_dir --semitones -24 --eclat 30 [--start s --duration s] [--blind]`.

## Validation history

### v1 (first version)
ESC-50 test (14 sounds, highs cut then compared with the full version pitched down): mean gap of
8.7 dB at −12 and 8.0 dB at −24 (Éclat 50), against 10.9 / 10.5 dB for an advantaged exciter.
Wood too bright by 10 to 17 dB.

### Test with a true reference: CO-100K (Dec. 2026)
96 kHz recording "Squishing Soaked Cornflakes" (CO-100K microphone): real ultrasound up to 40 kHz,
33 dB above the noise. Input = excerpt converted to 48 kHz; reference = 96 kHz pitched down.
- v1 was right in median within the verifiable zone, but **at 0, about +30 dB of highs above 12 kHz**
  (rising slope extended over 2 octaves) and +6 dB on loud moments.
  Listening: **aggressive, unpleasant saturation**. The median in dB hid this defect.
- On this sound, setting 100 is darker than the truth: its ultrasound is brighter than its audible
  highs. "Brightness of the original" does not always mean "brighter".

### v2
1. One slope for the whole sound (measured instant by instant, it made the motion noisy).
2. The extended slope never rises (flat at most).
3. Beyond one octave above the end of the content, the added highs fall by 12 dB/octave
   (cautious choice: not verifiable without a 192 kHz recording).

| | CO-100K −24, Éclat 0: energy 6–9 / 9–12 kHz | loudness | ESC-50, gap Éclat 50 at −12 / −24 |
|---|---|---|---|
| v1 | +6.5 / +5.8 dB | +8.4 LU | 8.7 / 8.2 dB |
| v2 | +3.1 / +0.2 dB | +1.7 LU | 8.6 / 7.5 dB |

**Listening: v2 clearly better than v1.**

### v3 (current, Dec. 2026)
Listening to v2 against the true 96k reference: "noisy, fuzzy, crunchy, like a bit crusher" and
"highs that do not stick to the sound, as if set beside it". Causes found and fixed:
1. **Material**: grains of the original (16 ms, overlapped) made sharp crackles dense and noisy.
   Sharpness (kurtosis, dry cornflakes): truth 16 / 27 (−24 / −12), v2 12.8 / 17.0,
   **v3 17.3 / 29.1**. The highs now come from the pitched-down sound (SBR).
2. **Overlap**: reconstruction started at 60 % of the end of the content and added artificial
   content over real, already complete sound (+2 to +6 dB). It now starts exactly at the end of
   the real content.
3. **Detection** of that end: capped at 20 kHz before; now searched above the floor (noise, dither,
   cutoff), up to 0.47 × the sample rate.

| Éclat 30 | follows the real motion −24 / −12 | mean gap −24 / −12 |
|---|---|---|
| CO-100K wet, v2 | 0.42 / 0.46 | 8.9 / 8.3 dB |
| CO-100K wet, v3 | 0.60 / 0.64 | 7.9 / 7.0 dB |
| CO-100K dry, v2 | 0.63 / 0.65 | 6.9 / 6.9 dB |
| CO-100K dry, v3 | 0.78 / 0.82 | 5.8 / 5.3 dB |

ESC-50: no regression (Éclat 30: 8.1 / 7.7 dB against 8.5 / 7.8). 192 kHz stone impact: above
~30 kHz the original holds only microphone noise, so the reference is reliable only up to
~7.5 kHz at −24.

### v4 candidate: junction EQ (`--junction`, not default yet)
Listening: "a hole in the spectrum, a disconnection between the 2 layers". Measured at 1/24 octave
(dry cornflakes, right channel, Éclat 30): a dip of −3.5 dB near 6 kHz at −24 and −1.1 dB near
11 kHz at −12. With the junction EQ: −0.8 / −0.2 dB. The low mids are identical to the truth
(150 Hz – 5 kHz): no real low-mid hole. Above the junction the highs are still +2 dB (−24) and
+3…+6 dB (−12) too loud at Éclat 30. Waiting for bench results before making it the default.

### v5 candidate: harmonic material (`--material harmonic`, not default yet)
v3 copies the last octave of the body upwards by **fixed shifts in Hz**. On a pitched sound this puts
the added highs between the harmonics, which can sound metallic. The harmonic material instead
**transposes by octaves**: the analytic signal of the last octave is squared (phase doubled), then
again for the next octave. Harmonics of f0 stay harmonics of f0; no analysis window, so attacks stay
in place. Squaring also squares the envelope: dividing by sqrt(envelope × envelope smoothed over
10 ms) keeps crackles about as sharp as the source.

Synthetic harmonic sound at 96 kHz (f0 220 Hz, harmonics up to 45 kHz), share of the energy lying
on the harmonics in the rebuilt zone:

| | truth | v3 body | v2 grains | harmonic |
|---|---|---|---|---|
| −24 | 1.00 | 0.23 | 0.32 | **0.99** |
| −12 | 1.00 | 0.24 | 0.32 | **0.94** |

Crackle sharpness (kurtosis ratio, 1 = truth), Éclat 30 with junction EQ:

| | dry −24 | dry −12 | dry −24 (other spot) | wet −24 | wet −12 | stone −24 |
|---|---|---|---|---|---|---|
| v3 body | 0.99 | 1.05 | 1.03 | 1.28 | 1.57 | 2.04 |
| harmonic | 0.87 | 1.12 | 0.78 | 1.03 | 1.53 | 2.11 |

Variants rejected: dividing by the envelope alone blurred crackles (0.6–0.7, the "fuzzy" direction
of v2); no division made them far too spiky (up to 2.2). Motion following is the same as v3.
ESC-50 at Éclat 30: 8.2 / 7.8 dB (−12 / −24) against 8.1 / 7.7 for v3, no regression.
On the stone impact the measured zone is narrow (5.9–7.6 kHz) and harmonic is +4.4 dB against
+2.1 dB for v3. To be decided by listening (bench) on pitched and noisy sounds.

### Slope option (`--slope last`, not default yet)
Two 192 kHz recordings sent by the user (dry leaves, lake water splash; real ultrasound up to ~39 and
~75 kHz) showed every version far too bright at Éclat 30: +6…+7 dB (leaves) and +8…+10 dB (water) in
the verifiable zone; "highs −4 dB" still +3 / +5 dB. Listening (leaves, blind): one version "balanced",
one "too grainy", one "too bright". Cause: their spectrum keeps steepening towards the top
(leaves: about −8 dB/oct two octaves below the gap, −15 near it, beyond −35 above), while the
natural slope was measured over ~2.3 octaves below the gap. Even Éclat 100 (brightness of the original)
is +9…+13 dB on these sounds: their ultrasound is much weaker than their audible highs.
`--slope last` measures the slope on the last octave below the gap only. Energy gap, Éclat 30 + junction:

| | water −24 / −12 | leaves −24 / −12 | dry −24 / −12 | wet −24 | stone −24 | tone −24 |
|---|---|---|---|---|---|---|
| wide (default) | +9.6 / +8.0 | +6.6 / +6.3 | +0.5 / +6.2 | −2.0 | +2.1 | +0.8 |
| last | +5.2 / +4.4 | +2.9 / +2.7 | −0.4 / +5.8 | −1.7 | −0.3 | +0.6 |

Better or equal on every real-ultrasound case. But ESC-50 (artificial: highs cut at 5 kHz, slope
taken from the audible range) gets worse at −24: 8.7 dB against 7.7 (Éclat 30). Default kept until
listening tests decide.

## Tests
- `tests/test_esc50.py`: `ESC50=/path/to/ESC-50/audio python tests/test_esc50.py`
  (14 sounds from https://github.com/karolpiczak/ESC-50).
- `tests/test_co100k.py sound_96k.wav [start_s ...]`: test with a true reference; also measures
  energy per band and loudness (`pyloudnorm`, optional). Audio files are not in the repository.

## Next steps
1. Bench sessions in REAPER on several 96/192 kHz sounds; decide on the junction EQ, the slope and the default amount
   (on leaves and water every version is too bright).
2. Listen to harmonic vs body on pitched sounds (voices, resonant objects) and on crackles.
3. Check above 12 kHz with a 192 kHz recording holding real ultrasound.
4. Compare with AudioSR (MIT licence).
5. Later: restoration mode without reference (dull sounds), same engine.
