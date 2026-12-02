---
id: WP-1039
title: "Plan section 3, sing/hum to instrument, step 1. Pure core function: a mono mix of a stereo buffer (same mono and non-finite rules as estimateKeyFromAudio) to one entry per hop {time in seconds, f0 in Hz or none, confidence 0..1} with a YIN-style difference function (state frame, hop, threshold, parabolic interpolation, search range 50..1000 Hz exactly). Unvoiced frames (silence, noise, chords) are none, never a made-up pitch. Deterministic, 44100 and 48000 Hz, refuses what it cannot judge (state exactly). Tests with generated tones, glides, vibrato and octave-trap tones (strong 2nd harmonic) within stated cent tolerances."
phase: C
status: ready
depends_on: []
estimate_agent_hours: 5
human_review: none
touches: [include/EstimatePitchTrack.h, src/core/EstimatePitchTrack.cpp, src/core/CMakeLists.txt, tests/src/core/EstimatePitchTrackTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §3 ("sing or hum to instrument") wants the user to hum a melody into the piano roll. Step 1 is the
part that has to be right before any of that is wired up: **audio in, one pitch per time slice out, and no pitch at
all when the slice does not hold one**. Everything else - following notes, snapping to a scale, making a clip - is a
later package; nothing here is consumed yet.

Measured on the base commit (`3469d697c1d0`), verify it yourself:

- **Nothing in the tree estimates a pitch track.** `include/AudioAnalysis.h` (WP-1015) gives peak, RMS, DC offset,
  clipped samples and silence. `src/core/BandEnergy.cpp` (WP-1021) answers three band energies.
  `src/core/EstimateKeyFromAudio.cpp` (WP-1030/1036) answers one key for a whole buffer.
  `src/core/EstimateTempo.cpp` (WP-1022/1037) is the only file that speaks of lags, and it autocorrelates the loudness
  **envelope** over hop lags (`grep -rlnE "\blag\b" src/core include` names just that file) - nothing measures a
  period of the samples themselves.
- **The mono mix and the refusal pattern to copy are already there.** `src/core/EstimateKeyFromAudio.cpp` mixes with
  `(left + right) * 0.5`, averages **per channel sample in double** before the measurement, takes a non-finite sample
  as `0.0` **per channel before** that average, and returns `std::nullopt` for a null buffer, `sampleRate <= 0` and a
  buffer shorter than one analysis frame. Rules 1, 3 and 4 below are that same contract, restated for this package.
- **2048 frames at a 512-frame hop, not WP-1030's 8192/4096.** A pitch track has to follow a note change: at 44100 Hz
  2048 frames are 46.5 ms and a hop is 11.6 ms, while WP-1030's 8192-frame window is 186 ms - three to four notes of
  a lead line. WP-1030 needed 8192 to *separate* 110 Hz from 116.5 Hz in a spectrum; a period measurement does not.
  Do not "align with WP-1030" and change the geometry.
- **No FFTW needed and none used.** The measurement below is a sum of squared differences in the time domain; the
  reference implementation is 219 lines (plus a 76-line header) with no `<fftw3.h>` include. FFTW is already linked if
  you want it, but an
  FFT-based autocorrelation is *not* what is asked for here: rule 5's difference function is what makes the octave
  trap of rule 8 work (measured: a plain autocorrelation locks onto 440 Hz for a 220 Hz tone whose second harmonic is
  twice as loud).

This is one pure core function over an in-memory buffer: no CLI action, no GUI, no widget, no project model, no
engine, no LLM call, no "which note does this become" decision.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/EstimatePitchTrack.h` (new) - the two structs and the function below, in `namespace lmms`, include guard
  `LMMS_ESTIMATE_PITCH_TRACK_H`, GPL header like `include/EstimateKeyFromAudio.h`. It needs `<optional>`, `<vector>`,
  `"LmmsTypes.h"`, `"SampleFrame.h"` and `"lmms_export.h"` - nothing else.
- `src/core/EstimatePitchTrack.cpp` (new) - the implementation, in LMMS style (tabs, `namespace lmms`). Its includes
  are its own header and C++ standard headers only: no other LMMS header, no engine, no GUI (engine and GUI includes
  are probed). No file output, nothing printed.
- `src/core/CMakeLists.txt` - ONE added line `	core/EstimatePitchTrack.cpp`, keeping that list in its existing
  sorted order (it belongs between `core/EstimateKeyFromAudio.cpp` and `core/EstimateTempo.cpp`). Add nothing else,
  change nothing else.
- `tests/src/core/EstimatePitchTrackTest.cpp` (new) - QtTest class `EstimatePitchTrackTest`,
  `QTEST_GUILESS_MAIN(EstimatePitchTrackTest)`.
- `tests/CMakeLists.txt` - ONE added line `	src/core/EstimatePitchTrackTest.cpp`, keeping that list in its existing
  sorted order (it belongs between `src/core/EstimateKeyTest.cpp` and `src/core/EstimateTempoTest.cpp`).
(+ `TASKS/WP-1039-estimatepitchtrack-pitch-monophonic-voic.md` with the Handoff report filled.)

### Interface (exact)
```cpp
struct PitchEntry
{
	double time = 0.0;                       // seconds, the centre of the frame
	std::optional<double> frequency = {};    // the f0 in Hz, empty for an unvoiced frame
	double confidence = 0.0;                 // 0..1, 0 for an unvoiced frame
};

struct PitchTrack
{
	int sampleRate = 0;                      // echoed back as given
	f_cnt_t frames = 0;                      // echoed back as given
	f_cnt_t entries = 0;                     // one per hop that fitted into the buffer
	std::vector<PitchEntry> pitch;           // `entries` entries, in time order
};

LMMS_EXPORT auto estimatePitchTrack(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate) -> std::optional<PitchTrack>;
```
Declared exactly like that (same names, same spelling, same `-> std::optional<PitchTrack>;` trailing return type),
with no constructor of its own. Checked with runs of whitespace collapsed to one space, and no space kept after `(`,
so a legal line wrap still passes; these fragments must appear verbatim in `include/EstimatePitchTrack.h`:
`LMMS_ESTIMATE_PITCH_TRACK_H`, `namespace lmms`, `struct PitchEntry {`, `double time = 0.0;`,
`std::optional<double> frequency = {};`, `double confidence = 0.0;`, `struct PitchTrack {`, `int sampleRate = 0;`,
`f_cnt_t frames = 0;`, `f_cnt_t entries = 0;`, `std::vector<PitchEntry> pitch;`, and
`LMMS_EXPORT auto estimatePitchTrack(const SampleFrame* buffer, f_cnt_t frames, int sampleRate)
 -> std::optional<PitchTrack>;`.
`buffer` holds `frames` stereo frames of `SampleFrame` and is **only read**. The values are **returned, never
printed**: none of `qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`, `qCDebug`, `qCInfo`, `qCWarning`, `qCCritical`,
`clog`, `cout`, `cerr`, `printf`, `fprintf`, `sprintf`, `puts`, `fputs`, `stdout`, `stderr` may appear in
`src/core/EstimatePitchTrack.cpp` or `include/EstimatePitchTrack.h` (as whole words, anywhere in the file, comments
included), and neither file may include a GUI header or reach for `Engine` / `AudioEngine` / `ProjectJournal`.

### The measurement (normative)
1. **A refused request returns `std::nullopt`** - no entries, not a track of unvoiced entries - for a null `buffer`,
   `sampleRate <= 0`, and `frames < 2048` (a buffer shorter than one analysis frame). Which of those tests fires first
   is not observable and is not specified - they all give the same `std::nullopt`.
2. **Geometry.** Frame `frameFrames = 2048` analysis frames, hop `hopFrames = 512` (4x overlap). Entry `m` covers
   exactly the buffer frames `m * 512 ... m * 512 + 2047`; only entries lying completely inside the buffer count, so
   `entries = (frames - 2048) / 512 + 1` (integer division) and `pitch.size() == entries`. Nothing is ever
   zero-padded, clipped at the end of the buffer, or slid back so that it ends at the last sample.
   `sampleRate` and `frames` are echoed back exactly as given.
   `time` is the **centre** of the frame: `time = (m * 512 + 1024) / sampleRate` seconds, as a `double`.
3. **The mono mix is measured, not the channels.** Each frame is mixed to mono with `(left + right) * 0.5`, the two
   channel samples averaged **in double** per frame sample, exactly as `EstimateKeyFromAudio.cpp` does.
4. **A sample that is not finite counts as `0.0`, per channel, before that average** - NaN, +Inf and -Inf alike, in
   either channel. Replacing a channel's non-finite sample by `0.0` must change nothing, bit for bit.
5. **Difference function over a fixed half frame.** With `x[]` the 2048 mono samples of the frame and
   `longestLag = frameFrames / 2 = 1024`, for every lag `tau = 1 ... 1024`
   `d(tau) = sum over j = 0 ... 1023 of (x[j] - x[j + tau])^2`, accumulated in `double`. Every lag is summed over
   **exactly 1024 terms**: not over the shrinking rest of the frame (that would measure a long lag over fewer samples
   than a short one and make a long period look more alike for that alone), and not over the whole frame.
6. **Cumulative mean normalized difference.** `c(tau) = d(tau) / mean(d(1) ... d(tau - 1))`, where the mean is over
   the `tau - 1` lags before it; `c(1) = 1` because that mean is empty. Where the mean is exactly `0` - digital
   silence, a constant current - `c(tau)` is `1`, so such a frame is never read as a repetition.
7. **Where the period is looked for.** Starting at `tau = 1` and going up, take the first lag whose `c` falls below
   the threshold `0.15`; then walk to longer lags while `c` keeps falling (`c(tau + 1) < c(tau)`). Searching from lag
   1 rather than from the judged range is what lets a period *outside* the range be found and then refused; a period
   is never reported as the nearest edge of the range for having started outside it (rule 8). If no lag falls below
   the threshold, the frame is unvoiced. If `c` is still falling at `tau = 1024`, the minimum lies beyond the frame and
   the frame is unvoiced.
8. **The judged range is 50 Hz to 1000 Hz, both edges included, in lags:** the shortest judged lag is
   `ceil(sampleRate / 1000.0)` and the longest is `min(1024, floor(sampleRate / 50.0))`, which is **45 through 882 at
   44100 Hz** and **48 through 960 at 48000 Hz**. (Both are `max(2, ...)` in the reference, which only matters at
   sample rates below 2000 Hz - not specified, not probed.) A located lag below the shortest judged lag or above the
   longest one makes the frame **unvoiced** - never the edge value, never a wrapped or folded frequency. Therefore
   **every reported frequency lies within 50.0-1000.0 Hz**, and at 44100 Hz the highest frequency that can be
   reported is `44100 / 45 = 980` Hz.
9. **Parabolic interpolation, only strictly inside the judged range.** For a located lag strictly between the shortest
   and the longest judged lag, refine the period from `c(lag - 1)`, `c(lag)` and `c(lag + 1)`:
   `curvature = 2 * (before - 2 * at + after)`, `shift = (before - after) / curvature`,
   `period = lag + shift`, used only when `curvature != 0`, `shift` is finite and `|shift| <= 1`; otherwise
   `period = lag`. At an edge of the judged range there is no dip to refine - the period stays the whole number of
   frames. The period is finally clamped to the judged lag range, so no reported frequency leaves 50-1000 Hz.
10. **The answer of a voiced frame** is `frequency = sampleRate / period` (a `double`) and
    `confidence = clamp(1 - c(lag), 0.0, 1.0)` - the confidence of the located dip, not of the interpolated period.
11. **An unvoiced frame has no frequency at all** (`std::nullopt`) **and a confidence of exactly `0.0`** - not `0.0`
    frequency, not a frequency with confidence 0. Silence, a constant current, noise, and every frame rule 7 or rule 8
    refuses, come out like this. The entry still exists (the entry count is pure geometry, rule 2).
12. **Deterministic and side-effect free.** The same buffer analysed twice gives bit-identical `time`, `frequency`
    and `confidence`; `buffer` is not modified; no state leaks between calls (a silent buffer analysed after a loud
    one is still silent). Only `sampleRate` 44100 and 48000 are specified as inputs; every rule above holds at both.

### Worked examples - the reference's measured numbers
Every row is what the reference returns for a generated buffer; `6000` frames at 44100 Hz gives 8 entries and at
48000 Hz 8 entries, at `time` 0.0232199546, 0.0347845805, 0.0463492063, ... (`+512` frames apart) at 44100 Hz and
0.0213333333, 0.0320000000, ... at 48000 Hz. Tones are `0.5 * sin(2 * pi * f * n / sampleRate)` in both channels
unless stated. **Assert the stated tolerance, not the digits**, which are this reference's measurements.

| input | what the reference answers |
|---|---|
| 220 Hz, 6000 frames | every entry voiced, `frequency` 220.001 at 44100 Hz and 220.002-220.003 at 48000 Hz (within **5 cents** of 220), `confidence` >= 0.999 |
| **entries boundary** 2047 / 2048 / 2559 / 2560 / 4096 / 6000 frames @ 44100 | `std::nullopt` / `entries` 1 / 1 / 2 / 5 / 8; `frames` and `sampleRate` echoed exactly; `time` of entry `m` is `(m * 512 + 1024) / sampleRate` exactly (within 1e-12 s) |
| 50 Hz @ 44100 and @ 48000 | `frequency` **exactly 50.000** (within 1e-6) in every entry, `confidence` 1.0000: the period is exactly the longest judged lag (882 / 960), so no interpolation happens at the edge |
| 51 Hz @ 44100 and @ 48000 | `frequency` within **1 cent** of 51 (the reference gives 51.000 to 1e-6 - that is the parabolic interpolation of rule 9 doing its job; without it you get 44100/865 = 50.983) |
| 49.5, 49, 44, 43, 30 Hz @ both rates | **every entry unvoiced** - the period is longer than the longest judged lag, and it is refused, not reported as 50 Hz |
| 1000 Hz @ 48000 | `frequency` **exactly 1000.000** (within 1e-6), `confidence` 1.0000 - the period is exactly lag 48, the shortest judged lag at that rate |
| 1000 Hz @ 44100 | **every entry unvoiced**: the period is 44.1 frames, nearer to lag 44 than to the shortest judged lag 45, so the located lag is outside the range |
| 990 Hz @ 44100 | every entry **980.000** (= 44100 / 45, the range edge), `confidence` 0.9980; 985 Hz and 970 Hz answer 980.000 the same way. Near the top edge the resolution is 20 cents and several tones collapse onto the edge lag: stated, not hidden |
| 990 Hz @ 48000 | **1000.000** (= 48000 / 48), within 20 cents of 990, `confidence` 0.9981 |
| 1050, 1200, 1500 Hz @ both rates | **every entry unvoiced** - the period is shorter than the shortest judged lag; a sawtooth at 1200 Hz with 6 harmonics is unvoiced too (its harmonics do not make a period inside the range) |
| **octave trap**: `0.25 * (sin(2*pi*220*t) + 2 * sin(2*pi*440*t))`, the second harmonic twice as loud | 220.001 at 44100 Hz (`confidence` 0.9997) and 220.002-220.003 at 48000 Hz (`confidence` 1.0000) - **not** 440 Hz. A plain autocorrelation answers 440 here |
| sawtooth at 220 Hz with 12 harmonics (amplitudes `1/k`) | 220.001 at 44100 Hz (`confidence` 0.9992), 220.003 at 48000 Hz (0.9999) - a bright voice is still judged at its fundamental |
| 220 Hz at amplitude **0.002** | 220.001 at 44100 Hz, `confidence` 0.9999 - the measurement is a ratio, so the level does not change the answer, and there is no magnitude or energy gate anywhere |
| **digital silence** (every sample exactly 0.0) @ both rates | `entries` is still the geometry of rule 2, and **every entry is unvoiced with `confidence` exactly 0.0** |
| **constant 0.4 in both channels** (pure DC) @ both rates | every entry unvoiced - `d(tau)` is exactly 0 everywhere, so the cumulative mean is 0 and `c` is 1 by rule 6 |
| **white noise**, `std::mt19937` seeded `20261201u` uniform in +-0.5, both channels @ both rates | every entry unvoiced |
| 220 Hz **in the left channel only** | voiced at 220 Hz within 5 cents (the mix halves the amplitude, the answer is unchanged) |
| the same tone **anti-phase** in the two channels | **every entry unvoiced** - the mix is exactly silence; nothing is measured per channel |
| a **non-finite sample in one channel** (NaN, +Inf, -Inf) of a tone that lives in the other one | bit-identical `frequency` and `confidence` to the same buffer with that channel at `0.0`, for all three values and both channels |
| a tone that starts at buffer frame **2048** of a buffer of `2048 + 8 * 512` frames | `entries` 9; entries 0, 1 and 2 unvoiced; entry 4 - the frame that starts exactly at frame 2048 - voiced at 220 Hz within 5 cents. No padded, clipped or slid-back frame |
| **vibrato**: 220 Hz, +-25 cents, 5 Hz, phase integrated (`2*pi*220*t - (depth/5) * cos(2*pi*5*t)`), 2 s @ 44100 (169 entries) / 48000 (184 entries) | every entry voiced; every entry within **40 cents** of the fixture's instantaneous frequency; the answer's own swing is at least **35 cents** peak-to-peak (the reference spans 216.876-223.130 Hz at 44100 Hz and 216.868-223.144 at 48000 Hz, worst off 7.6 / 6.7 cents) |
| **glide**: exponential 200 -> 600 Hz over 2 s, phase integrated @ both rates | every entry voiced; every entry within **60 cents** of the fixture's instantaneous frequency; the answer climbs monotonically instead of locking onto one end (the reference is worst off 10.2 cents at 44100 Hz, 9.3 at 48000 Hz, with a systematic ~8-cent lag: the difference function sees the **first half** of the frame, about 11.6 ms before the reported centre - that is what `time` means here, and it is why a real recording scores best at a small negative offset) |
| **dyad 330 + 440 Hz**, equal amplitude | **110.000 Hz** in every entry, `confidence` 1.0000 at 44100 Hz and 0.9998 at 48000 Hz: the samples really do repeat every 401 frames, and nothing in this package can tell that frame from a single voice at 110 Hz - see the deviation note below |

### Deviation from the brief, stated and proposed
The brief lists "chords" among the frames that must come out as none. The reference answers a chord whose notes are
harmonically related **at the period they share**, and refuses the ones that share none. Measured on generated
fixtures at both sample rates (`tools/chords.cpp` in the handover notes):

| chord | answer |
|---|---|
| 220 + 440 (1:2) | 220.001, conf 0.9997 |
| 330 + 440 (2:3) | 110.000, conf 1.0000 |
| 110 + 165 (2:3) | 55.000, conf 1.0000 |
| 220 + 330 + 440 (2:3:4) | 110.000, conf 1.0000 |
| A minor triad, equal temperament (220, 261.63, 329.63) | **all entries unvoiced** |
| C major triad, equal temperament (261.63, 329.63, 392.00) | 65.5 Hz, conf 0.989-0.994 |
| 220 + 311 (unrelated) | 105.7 Hz, conf 0.895-0.910 |
| 330 + 466 (unrelated) | 158.4 Hz, conf 0.892-0.906 |

No statistic this package computes separates those answers from a real single voice: in the real recording the check
scores (below) 545 of the 583 entries voiced over a note sit at confidence **0.95 or above** and the minimum is 0.86, while the C
major triad sits at **0.989** - so any cut that called the triad unvoiced would also throw away the singing note, and
a YIN-style "chord veto" on the local maximum of the difference function was tried and measured to make exactly that
trade (see the handover notes). `PROPOSE: a later package decides whether a frame held one note or several (a
polyphony/onset estimator over the same buffer); this package answers "what period does this frame repeat at, if any",
and a harmonically related chord does repeat at its shared fundamental.` The brief's requirement is honoured for
silence, noise, out-of-range periods and the chords that share no period; the shared-period case is answered, not
invented - the number it returns is the true common period of the samples in the frame.

### Real recordings (the owner rule - measured, and one of them is asserted by the check)
Truth comes from the project itself, so it is not a guess: seconds = `ticks * 60 / bpm / 48` (`DefaultTicksPerBar`
192, `DefaultBeatsPerBar` 4, `include/TimePos.h`), and sounding pitch = `440 * 2^((key - baseNote) / 12)`
(`src/core/NotePlayHandle.cpp:546-548`, `InstrumentTrack::baseNote()` at `src/tracks/InstrumentTrack.cpp:162`).
The audio is the track **rendered alone**: `lmms rendertracks data/projects/shorties/Surrender-Main.mmpz -f wav -o
<dir>`, which writes one WAV per track; pair a WAV to its truth by track **name**, not by the numeric prefix (the
prefix also counts beat and bassline instruments). Scoring: an entry counts for the note its centre time falls in,
`|cents| <= 50` is matched, `||cents| - 1200| <= 50` is an octave error, anything else a wrong error; one global
offset over the truth grid is searched over +-1500 samples in steps of 32 first, because a render's onsets sit 10-30
ms off the notated positions (and rule 9's frame-half lag goes the other way).

**Asserted by the check** - `Surrender-Main.mmpz`, track `Lead` (`1_Lead.wav`, tripleoscillator, base note 57, no
arpeggiator, no chord creator, no effects, 33 notes from 329.6 to 587.3 Hz, 44100 Hz, 1298 entries). The
per-track WAV runs to that track's last event, not to the end of the song: `1_Lead.wav` is 666112 frames of
16-bit stereo at 44100 Hz = 15.11 s, and the last `Lead` note ends at 13.43 s):

```
shift=-764 entries=1298 voiced=583  matched=582 meanCents=1.5 p95Cents=2.7 worstCents=4.5
octaveErr=1 wrongErr=0 missed=14 voicedInRest=21  confMin=0.86 confMed=0.99
```

The check re-renders that project with the implementer's build and requires at least
`matched >= 520`, `octaveErr <= 5`, `wrongErr <= 20`, `meanCents <= 10`, `p95Cents <= 30`,
`voicedInRest <= 60`, and every voiced frequency inside 50-1000 Hz. Its probe prints the line it scored
(`Lead: shift=... matched=... confMin=... confMed=... confAtLeast0_95=...`), so the same numbers - including the
confidence split quoted above - are visible in the test output of any run.

**Held back - measured, deliberately not asserted** (they judge the rules above on material the check does not
cover; do not tune anything to them):

| recording | result at its best offset | what it says |
|---|---|---|
| `AngryLlama-NewFangled.mmpz` track `Melody` (lb302, 62 notes 493.9-1760 Hz) | 992 matched, mean 4.0 c, p95 13.7 c, worst 48.1 c, octaveErr 15, wrongErr 18, voicedInRest 174 | the top notes are above 1000 Hz, so rule 8 refuses them - matched entries stop where the range ends |
| `AngryLlama-NewFangled.mmpz` track `Bass Line` (lb302, 94 notes 61.7-220 Hz) | 981 matched, mean 13.5 c, p95 40.9 c, worst 49.8 c, octaveErr 43, wrongErr 543 | lb302 has portamento: the tracker follows the glide (correctly, per the glide row above) while the truth names the target note |
| `Surrender-Main.mmpz` track `Strings` (chord creator enabled) | 1046 matched, mean 2.7 c, p95 6.2 c, worst 24.2 c, octaveErr 4, wrongErr 77 | the chord creator sounds notes the project does not notate, so "wrong" here is not the tracker being wrong |

**Not usable as pitch truth at all** (measured, so you do not go looking): any track with
`arpeggiator arp-enabled="1"` or `chordcreator chord-enabled="1"` (the sounding pitches are not the notated ones -
TobyDox-Psycho `7_Space Bass.wav` gives 775 voiced entries, none inside a notated note); instruments with their own
pitch offset (TripleOscillator per-oscillator coarse detune: CapDan-ZeroSumGame `3_sub.wav` reports **exactly twice**
the notated frequency in 2256 of 2256 entries; `Surrender-Main.mmpz` track `Bass` coarse-tunes its three oscillators
0 / -12 / -24 semitones, so what sounds is two octaves under the notated note - 24.5-36.7 Hz, below the 50 Hz floor -
and all 577 entries over its notes come back unvoiced, which is rule 8 working, not a failure); `zynaddsubfx` tracks,
which render digital silence in this build
(CapDan `1_slow attack synth.wav`: 0 voiced entries); sample / `audiofileprocessor` tracks; tracks whose chain has
LADSPA plugins (Socceroos-Progress `3_Ominus 1.wav`: 7250 entries score as wrong).

### Your own test (named cases required)
`tests/src/core/EstimatePitchTrackTest.cpp` must contain slots named exactly
`refusesWhatItCannotJudge`, `entryGeometry`, `plainTones`, `judgedRangeEdges`, `refusesOutOfRangePeriods`,
`doesNotFallForAStrongSecondHarmonic`, `followsTheFundamentalOfABrightVoice`, `refusesSilenceNoiseAndDc`,
`judgesAQuietTone`, `mixesDownToMonoFirst`, `treatsNonFiniteSamplesAsZero`, `followsAGlide`, `followsVibrato`,
`windowsLieFullyInsideTheBuffer`, `isDeterministic` and `relatedNotesAnswerAtTheirCommonFundamental`, and each must
assert what its name says. Generate every signal in the test (`std::sin`, a phase-integrated glide and vibrato, a
fixed-seed `std::mt19937` for the noise) and hard-code only the expected values and tolerances of the rows above.
Cover at least: every refusal of rule 1 and the `2047 / 2048` boundary; the entry-count set and the exact `time` of
every entry at **both** sample rates; the 50 Hz edge (exact), 51 Hz (1 cent), 49.5 / 49 / 44 / 43 / 30 Hz refused,
1000 Hz exact at 48000 and refused at 44100, 990 Hz at the 980 Hz edge at 44100 and inside the range at 48000,
1050 / 1200 / 1500 Hz and a 1200 Hz sawtooth refused; the octave trap; the 12-harmonic sawtooth; the 0.002-amplitude
tone; silence, DC and noise (all unvoiced, `confidence` exactly 0.0); left-only against anti-phase; a non-finite
sample in **each** channel of a tone living in the other one, bit-compared to `0.0` there; a tone starting at frame
2048 (entries 0-2 unvoiced, entry 4 voiced); the glide and the vibrato at both rates; and the 330+440 dyad at 110 Hz.

## Acceptance criteria
- [ ] A 220 Hz sine of amplitude 0.5 over 6000 frames gives 8 entries at both sample rates, every entry voiced within
      **5 cents** of 220 Hz with `confidence >= 0.999`; a 12-harmonic sawtooth at 220 Hz and a 220 Hz tone at
      amplitude 0.002 do the same (no level gate anywhere).
- [ ] Geometry (rule 2): `entries` is `1 / 1 / 2 / 5 / 8` for 2048 / 2559 / 2560 / 4096 / 6000 frames, `pitch.size()`
      equals `entries`, `frames` and `sampleRate` are echoed exactly, and entry `m` has
      `time == (m * 512 + 1024) / sampleRate` within 1e-12 s at **44100 and 48000 Hz**.
- [ ] The judged range is exactly 50-1000 Hz (rule 8): 50 Hz answers **exactly 50.000** at both rates, 51 Hz within
      1 cent, 1000 Hz answers **exactly 1000.000** at 48000 Hz and is **refused** at 44100 Hz, 49.5 / 49 / 44 / 43 /
      30 Hz and 1050 / 1200 / 1500 Hz are refused at both rates (every entry unvoiced), a 1200 Hz sawtooth with 6
      harmonics is refused, and 990 Hz answers at the range edge (980.000 = 44100/45 at 44100 Hz, 1000.000 =
      48000/48 at 48000 Hz). No entry of any buffer ever reports a frequency outside 50.0-1000.0 Hz.
- [ ] The octave trap (`220 Hz + 2 x 440 Hz`, the second harmonic twice as loud) answers **220 Hz** within 5 cents at
      both rates with `confidence >= 0.999`, never 440 Hz.
- [ ] Unvoiced means none (rule 11): digital silence, a constant 0.4, and fixed-seed white noise give the geometry's
      entry count with **every entry unvoiced (`std::nullopt` frequency) and `confidence` exactly 0.0**; the same for
      every refused period above.
- [ ] The mono mix is the average of the channel samples (rule 3): a left-only tone is judged at its pitch, and the
      same tone **anti-phase** in the two channels is unvoiced in every entry.
- [ ] A non-finite sample counts as `0.0` **per channel before the mix** (rule 4): NaN, +Inf and -Inf in one channel
      of a tone living in the other give bit-identical `frequency` and `confidence` to that tone with the channel at
      `0.0`, for both channels; nothing in a result is NaN.
- [ ] A frame partly outside the buffer is never invented (rule 2): a tone starting at frame 2048 of a
      `2048 + 8 * 512`-frame buffer leaves entries 0, 1 and 2 unvoiced and entry 4 voiced at 220 Hz; `2047` frames
      give `std::nullopt`.
- [ ] A glide (exponential 200 -> 600 Hz over 2 s) is followed within **60 cents** at both rates and a vibrato
      (220 Hz, +-25 cents, 5 Hz) within **40 cents** with its own swing at least **35 cents** peak to peak; neither
      locks onto one value.
- [ ] The 330+440 dyad answers **110.000 Hz** in every entry (the shared period; see the deviation note).
- [ ] Real music (the owner rule): rendering `data/projects/shorties/Surrender-Main.mmpz` with `rendertracks` and
      analysing the `Lead` track's WAV against the project's own note events gives at least **520 matched** entries
      within 50 cents, at most 5 octave errors, at most 20 wrong entries, a mean error of at most 10 cents, a p95 of
      at most 30 cents and at most 60 voiced entries in rests (the reference: 582 / 1 / 0 / 1.5 c / 2.7 c / 21).
- [ ] The same buffer analysed twice is bit-identical, the buffer is not modified, and silence analysed after a loud
      buffer is still silent. Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including
      `EstimatePitchTrackTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no CLI action, no GUI, no widget, no piano-roll or copilot integration, no
  project model, no `main.cpp` change, and no change to `src/core/CMakeLists.txt` / `tests/CMakeLists.txt` beyond the
  one added line each. Nothing here is wired into a song, a track or a clip.
- **No note segmentation**: no onsets, no note boundaries, no "this run of entries is one note", no median filter or
  smoothing across entries, no snapping to a scale or to the project's key, no MIDI, no clip. `estimatePitchTrack`
  answers one number per hop and nothing about how hops group.
- **No polyphony decision** - see the deviation note. No chord veto, no harmonic-salience test, no second estimator,
  no threshold that would turn a harmonically related chord into none (measured to cost real sung notes; do not
  invent one).
- No frame other than 2048 and no hop other than 512; no other threshold than 0.15; no other search range than
  50-1000 Hz; no variable or adaptive frame/hop; no sample-rate conversion or resampling; no window function
  (the frame is not windowed - a Hann would bias the difference function); no pre-emphasis, no high-pass, no noise
  gate, no magnitude/energy/RMS threshold anywhere (a tone at 0.002 is judged like one at 0.5).
- No interpolation at the edges of the judged range, no clamping of an out-of-range lag to an edge, no fallback that
  reports the lowest lag in range when nothing is found, and no confidence-based refusal.
- No FFTW, no new dependency (FFTW is linked but this measurement does not need it), no `fft_helpers` change, no test
  fixtures added to `data/`, no audio files generated into the repository, no network.
- Tuning other than "frequency in Hz": no cents-to-MIDI mapping, no note names, no A4 = 440 assumption anywhere (the
  answer is a frequency, not a note), no microtonal support.

## Git
- Branch `wp-1039-pitch-track-from-audio` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1039: estimatePitchTrack() - one pitch entry per
  hop of an audio buffer from a YIN-style difference function`. Stage explicit paths only (never `git add -A`).
  Include `TASKS/WP-1039-estimatepitchtrack-pitch-monophonic-voic.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1039-pitch-track-from-audio`, from the integration base `13a10fb42`. The five
named source files plus this task file; nothing else touched (`git show --stat` at the
bottom). No file was added to `data/`, no audio was generated into the repo, and the
verification tooling I wrote for the real-music criterion lives outside the repo (see
"Tooling"), so the tree is clean apart from this commit.

### Build - warning-free

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1039-estimatepitchtrack-pitch-monophonic-voic/build/lzb.ctERTS
$ grep -icE "warning" "$B/lz_build.log"
0
$ grep -cE "EstimatePitchTrack" "$B/lz_build.log"      # the new files were really compiled
14
```

### Unit tests - 37/37 pass, including EstimatePitchTrackTest

```
$ "$B/tests/EstimatePitchTrackTest"
********* Start testing of EstimatePitchTrackTest *********
PASS   : EstimatePitchTrackTest::initTestCase()
PASS   : EstimatePitchTrackTest::refusesWhatItCannotJudge()
PASS   : EstimatePitchTrackTest::entryGeometry()
PASS   : EstimatePitchTrackTest::plainTones()
PASS   : EstimatePitchTrackTest::judgedRangeEdges()
PASS   : EstimatePitchTrackTest::refusesOutOfRangePeriods()
PASS   : EstimatePitchTrackTest::doesNotFallForAStrongSecondHarmonic()
PASS   : EstimatePitchTrackTest::followsTheFundamentalOfABrightVoice()
PASS   : EstimatePitchTrackTest::refusesSilenceNoiseAndDc()
PASS   : EstimatePitchTrackTest::judgesAQuietTone()
PASS   : EstimatePitchTrackTest::mixesDownToMonoFirst()
PASS   : EstimatePitchTrackTest::treatsNonFiniteSamplesAsZero()
PASS   : EstimatePitchTrackTest::windowsLieFullyInsideTheBuffer()
PASS   : EstimatePitchTrackTest::followsAGlide()
PASS   : EstimatePitchTrackTest::followsVibrato()
PASS   : EstimatePitchTrackTest::isDeterministic()
PASS   : EstimatePitchTrackTest::relatedNotesAnswerAtTheirCommonFundamental()
PASS   : EstimatePitchTrackTest::cleanupTestCase()
Totals: 18 passed, 0 failed, 0 skipped, 0 blacklisted, 771ms
```

and through the build tool's ctest run:

```
100% tests passed, 0 tests failed out of 37
Total Test time (real) =  16.51 sec
```

### The worked examples, measured against this build

Before the tests were written I ran every row of the spec's table through the
implementation and compared against the reference's stated numbers (scratch program,
not committed). This build reproduces them; the tests then assert the stated
tolerances, not the digits.

| input | this build | the task file's reference |
|---|---|---|
| 220 Hz, 6000 frames | 220.0009-220.0012 (44100), 220.0017-220.0025 (48000), conf 0.99990/0.99999 | 220.001, 220.002-220.003, conf >= 0.999 |
| entries for 2047/2048/2559/2560/4096/6000 | nullopt / 1 / 1 / 2 / 5 / 8, both rates | same |
| 50 Hz | exactly 50.000000 at both rates, conf 1.000000 | 50.000, conf 1.0000 |
| 51 Hz | 51.000006-51.000045 (44100), 51.000014-51.000039 (48000) | 51.000 to 1e-6 |
| 49.5 / 49 / 44 / 43 / 30 Hz | all entries unvoiced, conf exactly 0.0, both rates | refused |
| 1000 Hz | exactly 1000.000000 at 48000 (conf 1.000000); all entries unvoiced at 44100 | same |
| 990 / 985 / 970 Hz @ 44100 | 980.000000, conf 0.9980 / 0.9995 / 0.9980 | 980.000, conf 0.9980 |
| 990 Hz @ 48000 | 1000.000000, conf 0.9981 | 1000.000, conf 0.9981 |
| 1050 / 1200 / 1500 Hz, 1200 Hz saw (6 harm) | all entries unvoiced, both rates | refused |
| 220 Hz + 2 x 440 Hz | 220.0008-220.0014 conf 0.99965 (44100); 220.0018-220.0026 conf 0.99995 (48000) | 220.001 conf 0.9997; 220.002-220.003 conf 1.0000 |
| 220 Hz saw, 12 harmonics | conf 0.99917 (44100), 0.99989 (48000) | 0.9992, 0.9999 |
| 220 Hz at amplitude 0.002 | 220.0009-220.0012, conf 0.99990 - identical to the 0.5 tone's pitch | 220.001, conf 0.9999 |
| silence / DC 0.4 / noise (seed 20261201u) | 8 entries, every entry unvoiced with conf exactly 0.0, both rates | same |
| left-only / anti-phase | 220 Hz within 0.01 cents / every entry unvoiced | same |
| tone starting at frame 2048 of 6144 | entries 9; 0,1,2,3 unvoiced; entry 4 = 220.0011 (44100), 220.0022 (48000) | entries 9; 0-2 unvoiced; 4 voiced |
| vibrato 220 Hz +-25 c at 5 Hz, 2 s | 169 / 184 entries, all voiced, spans 216.876-223.130 Hz (44100) and 216.868-223.144 (48000), worst 7.55 / 6.68 cents, swing 49.2 / 49.4 cents | 216.876-223.130, 216.868-223.144, worst 7.6 / 6.7 |
| glide 200 -> 600 Hz, 2 s | every entry voiced, worst 10.19 cents (44100) / 9.32 (48000), monotone climb | worst 10.2 / 9.3, ~8-cent lag |
| dyad 330 + 440 | 110.00007-110.00045 conf 0.99999 (44100), 110.00005-110.00031 conf 0.9998 (48000) | 110.000, conf 1.0000 / 0.9998 |
| the eight chords of the deviation table | 220.001 / 110.000 / 55.000 / 110.000 / unvoiced / 65.52-65.56 conf 0.989-0.994 / 105.66-105.76 conf 0.895-0.910 / 158.32-158.53 conf 0.892-0.906 | the table, row for row |

`outOfRangeMismatches()` in the test checks every fixture's every entry against
50.0-1000.0 Hz and against NaN/infinite numbers; none ever leaves the range.

### Real music (the owner rule) - re-rendered with this build

```
$ "$B/lmms" rendertracks data/projects/shorties/Surrender-Main.mmpz -f wav -o <dir>
$ ls <dir>            # one WAV per track, paired by track name, not by prefix
1_Lead.wav  2_Bass.wav  3_Strings.wav  4_Arp.wav  5_Loop.wav  6_Kick I.wav  7_Kick II.wav
$ "$B/lmms" dump data/projects/shorties/Surrender-Main.mmpz    # note truth: bpm 143,
                                        # Lead basenote 57, 33 notes, no arp, no chord creator
$ <scorer, see Tooling> "1_Lead.wav" <truth> Lead
Lead: 666112 frames at 44100 Hz, 33 notes
Lead: shift=-764 entries=1298 voiced=604 matched=582 meanCents=1.5 p95Cents=2.7 worstCents=4.5
octaveErr=1 wrongErr=0 missed=14 voicedInRest=21 confMin=0.86 confMed=0.99 confAtLeast0_95=545
voiced frequency range 164.782-588.215 Hz (must stay inside 50.0-1000.0)
```

Against the required floors: `matched 582 >= 520`, `octaveErr 1 <= 5`, `wrongErr 0 <= 20`,
`meanCents 1.5 <= 10`, `p95Cents 2.7 <= 30`, `voicedInRest 21 <= 60`, every voiced
frequency inside 50-1000 Hz. This is the reference line row for row - the reference's
`voiced=583` counts only the entries that fall inside a note (582 matched + 1 octave
error); this scorer prints the total voiced count, 583 + 21 in rests = 604, so the two
agree. The confidence split the task file quotes (545 of the 583 entries over a note at
0.95 or above, minimum 0.86) reproduces exactly.

The three held-back recordings were not re-measured: they assert nothing here and the
package must not be tuned to them.

### Interface and purity probes

```
$ grep -nEw "qDebug|qInfo|qWarning|qCritical|qFatal|qCDebug|qCInfo|qCWarning|qCCritical|clog|\
cout|cerr|printf|fprintf|sprintf|puts|fputs|stdout|stderr" \
    include/EstimatePitchTrack.h src/core/EstimatePitchTrack.cpp     # no output
$ grep -nE "Engine|AudioEngine|ProjectJournal|Q[A-Z]" \
    include/EstimatePitchTrack.h src/core/EstimatePitchTrack.cpp     # no output
$ grep -n "^#include" include/EstimatePitchTrack.h src/core/EstimatePitchTrack.cpp
include/EstimatePitchTrack.h:30:#include <optional>
include/EstimatePitchTrack.h:31:#include <vector>
include/EstimatePitchTrack.h:33:#include "LmmsTypes.h"
include/EstimatePitchTrack.h:34:#include "SampleFrame.h"
include/EstimatePitchTrack.h:35:#include "lmms_export.h"
src/core/EstimatePitchTrack.cpp:27:#include "EstimatePitchTrack.h"
src/core/EstimatePitchTrack.cpp:29:#include <algorithm>
src/core/EstimatePitchTrack.cpp:30:#include <cmath>
src/core/EstimatePitchTrack.cpp:31:#include <vector>
```

The declared interface and the 16 required slot names were checked the way the hidden
check does it (runs of whitespace collapsed to one space, no space kept after `(`): all
twelve interface fragments and the declaration appear verbatim in the header, and all 16
slots are defined.

### Notes on the spec, and one PROPOSE

* **The worked-example row's 44100 Hz times disagree with rule 2.** It states
  `0.0232199546, 0.0347845805, 0.0463492063 ... (+512 frames apart)`; those second and
  third numbers are `(1024 + 510 * m) / 44100` - 510 frames apart, not 512. Rule 2
  ("`time = (m * 512 + 1024) / sampleRate`"), the acceptance criterion (the same formula
  within 1e-12 s) and that row's own "+512 frames apart" all say hop 512, and the 48000 Hz
  digits in the same row do follow 512 exactly. The implementation follows rule 2 -
  1024, 1536, 2048 frames at both rates - and `entryGeometry()` asserts the formula at
  both rates plus the row's first 44100 Hz time and its 48000 Hz times.
  `PROPOSE:` a one-line fix to those two digits in the task file's table (0.0348299320,
  0.0464399093); no code change.
* **Entry 3 of the "tone starting at frame 2048" fixture** (512 frames of silence plus
  1536 of tone) also comes out unvoiced. The task only requires entries 0-2 unvoiced and
  entry 4 voiced; a frame that is a quarter silence and three quarters tone has no
  difference-function dip below the threshold, so the refusal is rule 7 rather than a
  rule being bent. Asserted as measured.
* **The deviation note is implemented as written**: no chord veto, no harmonic-salience
  test and no confidence-based refusal anywhere. A harmonically related chord is answered
  at its shared period, and `relatedNotesAnswerAtTheirCommonFundamental()` asserts both
  sides of that - 330+440 at 110.000, 110+165 at 55.000, and the equal-tempered A minor
  triad unvoiced in every entry at both rates - so a later package that decides
  one-note-or-several has this behaviour pinned down to build on.

### Tooling

The row-by-row probe and the real-music scorer (a WAV reader plus the ~40 lines of
offset search and cent scoring quoted above, and a 30-line project-XML note extractor:
`seconds = ticks * 60 / bpm / 48`, `freq = 440 * 2^((key - basenote) / 12)`) are scratch
programs under `<workspace>/scratch/wp1039/`, deliberately outside the repo: they read
the implementation directly, generate no audio into the tree, and are not part of the
commit. The scoring semantics used are the task file's - centre time inside a note window,
`|cents| <= 50` matched, `||cents| - 1200| <= 50` octave, one global shift searched over
+-1500 samples in steps of 32.

### Commit

```
$ git diff --numstat HEAD          # staged, before committing
1	0	src/core/CMakeLists.txt
1	0	tests/CMakeLists.txt
(new) include/EstimatePitchTrack.h                      105 lines
(new) src/core/EstimatePitchTrack.cpp                   239 lines
(new) tests/src/core/EstimatePitchTrackTest.cpp        1234 lines
(new) TASKS/WP-1039-estimatepitchtrack-pitch-monophonic-voic.md
```

Exactly one added line in each CMakeLists file, in the sorted position the task file
names (`core/EstimateKeyFromAudio.cpp` / `core/EstimatePitchTrack.cpp` /
`core/EstimateTempo.cpp`, and `src/core/EstimateKeyTest.cpp` /
`src/core/EstimatePitchTrackTest.cpp` / `src/core/EstimateTempoTest.cpp`).
