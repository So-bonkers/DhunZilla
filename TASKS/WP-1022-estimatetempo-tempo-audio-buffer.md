---
id: WP-1022
title: estimateTempo() - BPM and the first beat of an audio buffer from an onset-strength envelope
phase: C
status: ready
depends_on: []
estimate_agent_hours: 2
human_review: none
touches: [include/EstimateTempo.h, src/core/EstimateTempo.cpp, src/core/CMakeLists.txt, tests/src/core/EstimateTempoTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §3, row "Key / BPM detect on import" (T1): an imported loop has to come in with the song tempo
offered from its own audio, and the spike note there says the tempo was guessed. Nothing in LMMS measures a tempo:
`Song` only stores one (`MinTempo` 10, `DefaultTempo` 140, `MaxTempo` 999 in `include/Song.h`), and the sample-clip
code has no idea what is inside a WAV. This package is only the measurement: one pure function over a buffer of
frames, no engine, no GUI, no CLI. A later package calls it from the import job and offers the result as the song
tempo - that step is deliberately **not** here, so this stays testable on generated audio.

Existing code (read it first; do not change it, do not call it):
- `include/AudioAnalysis.h` / `src/core/AudioAnalysis.cpp` (WP-1015) - same shape as here: a plain struct of results,
  a function over `(const SampleFrame* buffer, f_cnt_t frames, int sampleRate, ...)`, everything accumulated in
  `double` because float loses the ordering of the differences over a long buffer. Copy the file style (GPL header,
  `namespace lmms`, tabs).
- `include/SampleFrame.h` - `SampleFrame::operator[](size_t)` gives the two channels; `DEFAULT_CHANNELS` (2) is in
  `include/lmms_constants.h`. `sample_t` is `float`, `f_cnt_t` is **unsigned** 64 bit (`include/LmmsTypes.h`) - a
  subtraction of frame counts that can go negative is a bug waiting to happen.
- `include/QuantizeNotes.h` / `include/StemBundle.h` - the `std::optional` result style this package copies: no
  result is `std::nullopt`, and an out-parameter is only written on failure.
- Measured on this base with a render of the bundled demo project: LMMS's own playback/render sample rate for it is
  44100 Hz, and the two rates the tests below use (44100 and 48000) are the two that occur in practice. The measured
  numbers in this task come from generated click tracks, not from LMMS audio.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/EstimateTempo.h` (new) - the struct and the function below, in `namespace lmms`, include guard
  `LMMS_ESTIMATE_TEMPO_H`, GPL header like `include/AudioAnalysis.h`. `<optional>`, `"LmmsTypes.h"`,
  `"SampleFrame.h"` and `"lmms_export.h"` are what it needs to declare this.
- `src/core/EstimateTempo.cpp` (new) - the implementation. No engine header, no GUI header, nothing printed.
  Its includes are only the standard or Qt headers that carry no file extension and no directory - `<cmath>`,
  `<vector>`, `<algorithm>`, `<optional>`, `<cstddef>`, `<numeric>` are fine, `<math.h>` and
  `<QtCore/QtGlobal>` are not - plus, quoted, exactly these LMMS headers and no other one: `EstimateTempo.h`,
  `SampleFrame.h`, `lmms_constants.h`, `LmmsTypes.h`, `lmms_export.h`. `lmms_math.h` is not needed here, and no
  third-party or vendored header is: the envelope is the time-domain energy difference of rules 4-6, with no
  FFT, DFT or Fourier call anywhere.
- `src/core/CMakeLists.txt` - ONE added line `	core/EstimateTempo.cpp`, in that list's existing sorted position
  (case-insensitive, as the list itself is; it goes between `core/EstimateKey.cpp` and `core/fft_helpers.cpp`).
  Add nothing else, change nothing else.
- `tests/src/core/EstimateTempoTest.cpp` (new) - QtTest class `EstimateTempoTest`,
  `QTEST_GUILESS_MAIN(EstimateTempoTest)`. The function needs no engine, so no `Engine::init` anywhere in this test.
  Generate the test's audio in code (like the fixtures in the spec below), never from a file.
- `tests/CMakeLists.txt` - ONE added line `	src/core/EstimateTempoTest.cpp`, in that list's existing sorted position
  (between `src/core/EstimateKeyTest.cpp` and `src/core/Loudness1770Test.cpp`).
(+ `TASKS/WP-1022-estimatetempo-tempo-audio-buffer.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {

struct TempoEstimate
{
	double bpm = 0;                 // detected tempo; always 60 <= bpm <= 200
	double confidence = 0;          // 0 .. 1; 0 means "no periodicity found"
	f_cnt_t firstBeatFrame = 0;     // frame of the first beat inside the buffer
};

LMMS_EXPORT std::optional<TempoEstimate> estimateTempo(const SampleFrame* buffer,
	f_cnt_t frames, int sampleRate);

} // namespace lmms
```
There are no defaults and no out-parameter. `firstBeatFrame` is a frame index **into the buffer**, not a time.

### The constants (exact; give them these names in the .cpp)
| name | value | meaning |
|---|---|---|
| `FRAME_SIZE` | 512 | the analysis window, in frames - one envelope sample per window |
| `HOP_SIZE` | 256 | how far the window advances between two envelope samples |
| `BPM_MIN` / `BPM_MAX` | 60.0 / 200.0 | the tempo range the search is restricted to |
| `SMOOTH_WIDTH` | 3 | width of the centred moving average of the onset envelope |
| `OCTAVE_BAND` | 0.5 | a peak competes for the tempo at >= half the highest peak |
| `BEAT_WINDOW` | 256 | half-width, in frames, of the energy window a beat collects |

### The algorithm, in this order (every step is what the result has to come from)
1. `sampleRate <= 0` - no result. Nothing of `buffer` is read.
2. The tempo range as a range of envelope lags, in hops:
   `lagMin = ceil(60 * sampleRate / (BPM_MAX * HOP_SIZE))` and
   `lagMax = floor(60 * sampleRate / (BPM_MIN * HOP_SIZE))`. The rounding is deliberate: every lag in
   `[lagMin, lagMax]` maps back into `[BPM_MIN, BPM_MAX]`. Measured: 44100 Hz gives 52..172, 48000 Hz gives 57..187.
   If `lagMax < lagMin` - no result (a sample rate that low leaves nothing to search: at 200 Hz it is 1..0).
3. The number of analysis windows that fit: `n = frames >= FRAME_SIZE ? (frames - FRAME_SIZE) / HOP_SIZE + 1 : 0`
   (integer division). If `n < 2 * lagMax` - no result: the buffer has to show the slowest tempo of the range twice.
   Measured boundary, and the two probes of it: at 44100 Hz `(2 * 172 - 1) * 256 + 512 = 88320` frames is accepted and
   88319 is not; at 48000 Hz 96000 is accepted and 95999 is not.
4. `energy[k]` = the sum of the squares of **both channels** of frames `k * HOP_SIZE .. k * HOP_SIZE + FRAME_SIZE - 1`.
   Every sample is widened to `double` before squaring, and the sums accumulate in `double`.
5. Onset strength: `onset[0] = 0`, and for `k >= 1` `onset[k] = max(0.0, energy[k] - energy[k - 1])` - the *positive*
   energy difference, so the envelope only rises at an onset and falling energy counts as nothing.
6. Smoothing: `envelope[k]` = the mean of `onset` over the `SMOOTH_WIDTH` centred steps, clamped at both ends - an
   edge step averages the steps that exist (at `k = 0` the mean of `onset[0]` and `onset[1]`), never mirrored,
   skipped or zero-padded.
7. Mean removal: `mean` = the mean of `envelope`, `variation[k] = envelope[k] - mean`. If the sum of the squares of
   `variation` is exactly 0 - no result. This is the silence case *and* the constant-signal case: a buffer of 0.5
   everywhere has energy, but nothing that varies.
8. Normalized autocorrelation of the envelope, for every `lag` in `lagMin .. lagMax`, each lag normalized by the
   energies of the two stretches that actually overlap:
   `num = sum over i of variation[i] * variation[i + lag]`, `first = sum over i of variation[i] * variation[i]`,
   `second = sum over i of variation[i + lag] * variation[i + lag]`, all three over
   `i = 0 .. n - lag - 1`, and `correlation[lag] = max(0.0, num / sqrt(first * second))`.
   `correlation[lag]` is 0 when `first` or `second` is 0 (then `num / sqrt(...)` is undefined; after the mean removal of
   rule 7 this hardly ever happens). Clamping the value at 0 is what keeps the confidence in `[0, 1]` and
   keeps an aperiodic buffer at 0 instead of a negative number.
9. The octave rule. `highest` = the largest value of `correlation` in the range, `band = OCTAVE_BAND * highest`.
   The chosen `peak` is the **smallest** lag in the range that is a local maximum - `correlation[lag]` at least its
   neighbour on each side, with the neighbour outside the range ignored at the two range ends - **and** reaches
   `band`. Such a lag always exists (the lag of the largest value is a local maximum and reaches the band; with
   `highest` 0 the first lag of the range does), so there is no fallback and no second pass. Why: a half-tempo or
   double-tempo read of a beat has a clearly weaker peak than the true period, and the true period is the shortest
   lag among the peaks that compete. Taking the largest value instead of the shortest competing peak reads impulse
   clicks at 160 and 180 BPM as their half - that is what `the_octave_rule_rejects_the_half_tempo_reading` shows.
10. Parabolic peak refinement, **only when `lagMin < peak < lagMax`**: at a range end one of the two neighbours the
    fit needs is outside the search, so the integer `peak` is used unchanged. Inside the range,
    `delta = 0.5 * (correlation[peak - 1] - correlation[peak + 1])
    / (correlation[peak - 1] - 2 * correlation[peak] + correlation[peak + 1])`,
    and `lag = peak + delta`. When that denominator is exactly 0, `delta` is 0. No clamping of `delta` is needed and
    none must be applied: for a local maximum `|delta| <= 1` always holds, which is why the refined tempo stays
    inside the range.
    Measured consequence, and a probe of it: on the click fixtures at 131.5, 137, 142.5 and 153.5 BPM at 44100 Hz and
    at 131.5, 164.5 and 192 BPM at 48000 Hz, the answer is more than **0.4 BPM** away from the tempo of its own
    integer lag, `60 * sampleRate / (round(60 * sampleRate / (bpm * HOP_SIZE)) * HOP_SIZE)` - the refinement really
    does move it off the lag grid - while staying within 0.5 BPM of the true tempo. Skipping the refinement costs up
    to 1.43 BPM on exactly those fixtures.
    Measured consequence of the two range ends, and a probe of them: impulse clicks at 60 BPM put the chosen peak
    exactly on `lagMax` (172 hops at 44100 Hz, 187 at 48000 Hz) and impulse clicks at 199 BPM exactly on `lagMin`
    (52 and 57 hops), so there the answer is that integer lag's own tempo - 60.092655 and 198.768029 BPM at
    44100 Hz, 60.160432 and 197.368421 BPM at 48000 Hz, to within 1e-6 - with confidence above 0 (measured 0.878,
    0.989, 0.781 and 0.835). Refining a range end, or treating the neighbour outside the search as a 0 to fit
    against, moves the answer off that value.
11. `bpm = 60 * sampleRate / (lag * HOP_SIZE)`. Because `lagMin <= lag <= lagMax`, `bpm` is inside
    `[BPM_MIN, BPM_MAX]` - 60..200 inclusive, for every input that gives a result.
12. The first beat. Build prefix sums of the per-frame energy (both channels) of the **whole** buffer. Let
    `period = max(1, round(lag * HOP_SIZE))` frames - the refined period in samples, a half rounding away from zero.
    For every phase `p` in `0 .. period - 1`, its score is the sum over the beat positions `p`, `p + period`,
    `p + 2 * period`, ... that are inside the buffer, of the energy in the window
    `position - BEAT_WINDOW .. position + BEAT_WINDOW` (the window is clamped at the buffer ends; a position whose
    window reaches past the end still counts with what is inside). `firstBeatFrame` is the **smallest** phase with
    the largest score - a tie keeps the earlier phase.
    Measured consequence, and a probe of it: one click at frame P in an otherwise silent buffer has a comb period of
    `lagMin * HOP_SIZE` (rules 8 and 9), every phase whose window reaches the click scores exactly the same, and the
    smallest of them wins, so `firstBeatFrame` is `P % (lagMin * HOP_SIZE) - BEAT_WINDOW` - 12236 for P = 132300
    (3.0 s at 44100 Hz) and 12416 for P = 144000 (3.0 s at 48000 Hz). The click frame itself, the latest tied phase
    or another window half-width all give a different number.
13. `confidence = min(1.0, correlation[peak])` - the height of the chosen peak. The normalization is at most 1 by
    Cauchy-Schwarz; the cap is there because rounding can land a hair above it. `bpm`, `confidence` and
    `firstBeatFrame` are all filled; there is no partially filled result.

### What is not a result
`std::nullopt` in exactly these cases, checked in the order above, and nowhere else:
`sampleRate <= 0`; `lagMax < lagMin`; `n < 2 * lagMax`; a `variation` with no energy at all. Everything that has
energy and is long enough gets a result - a 440 Hz tone and white noise included (measured: 44100 Hz, 10 s, a 440 Hz
sine of amplitude 0.5 gives bpm 186.757 with confidence 0.965 - probed to within 0.01 and 0.002, since it is the one
input whose whole chain, rules 4-8 and 13, shows in one number -; white noise gives bpm 84.192 with confidence 0.081:
the tempo of those is meaningless, but the function does not reject them, and it must not start rejecting things). A null `buffer` is
allowed only where the call cannot produce a result without reading it - `frames` 0 is such a call.

An input with no periodicity inside the range gets confidence 0: by rule 8 all values are 0, so rule 9 picks
`lagMin`, so `bpm` is exactly `60 * sampleRate / (lagMin * HOP_SIZE)` (198.768 at 44100 Hz, 197.368 at 48000 Hz).
Measured for click tracks at 40 and 50 BPM, which are below the search range.

### Determinism
Same arguments, same result - byte for byte, on every call, in the same process and across processes. No engine, no
`Song`, no file access, no global or static mutable state, no randomness, no threads, and nothing printed or logged
(`qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`, `qCDebug`, `cout`, `cerr`, `clog`, `printf`, `puts`, `stdout`,
... - code only: naming one in a comment is fine). `buffer` is only read. The result must not depend on the channel
balance beyond the total energy: both channels are summed (rule 4), so the same clicks in the right channel alone
give the same `bpm`, `confidence` and `firstBeatFrame` as in the left one.

### Your own test must have these five slots (exact names)
`click_tracks_from_70_to_180_bpm_are_found_within_half_a_bpm`,
`silence_constant_and_too_short_input_give_no_result`,
`the_octave_rule_rejects_the_half_tempo_reading`,
`the_first_beat_sits_on_the_click_grid`,
`the_function_is_deterministic_and_only_reads_its_input`.
Generate the fixtures in code - clicks every `60 / bpm` seconds (a single-sample impulse, or a `width`-sample burst
that decays by 0.6 per sample), optional white noise from a fixed-seed generator, both channels equal. Test more than
those five slots: the acceptance criteria below are what you have to show.

## Acceptance criteria
- [ ] Generated click tracks at every tempo of the form `60 + 5.5 * i` that lies inside 70..180 - 71, 76.5, 82, ...,
      175.5 - at 44100 and at 48000 Hz, as impulse clicks and as 440-sample bursts, clean and with white noise up to
      0.1: the returned `bpm` is within **0.5 BPM** of the true tempo. That grid is fixed, not "start at 70", because
      it contains 131.5, 137, 142.5, 153.5, 164.5, 170 and 175.5, where the refinement of rule 10 decides whether the
      answer is inside the tolerance. Measured with the reference: the worst case of that whole grid is under 0.3 BPM,
      while the worst case without the refinement is 1.43 BPM - which is why the tolerance is 0.5.
- [ ] `bpm` is always inside 60..200 and `confidence` always inside [0, 1] - for click tracks, for click tracks at
      40, 50, 240 and 300 BPM (outside the search range: a result inside it, e.g. 240 BPM reads as 120), for a
      steady tone, and for white noise.
- [ ] The octave rule: impulse clicks at 119.5, 120, 160 and 180 BPM at both rates are read within 0.5 BPM of the
      true tempo - not at their half.
- [ ] The refinement is visible: for the burst click fixtures at 131.5, 137, 142.5 and 153.5 BPM at 44100 Hz and at
      131.5, 164.5 and 192 BPM at 48000 Hz, `bpm` is within 0.5 of the true tempo **and** more than 0.4 BPM away from
      the tempo of its own integer lag, `60 * sampleRate / (round(60 * sampleRate / (bpm * HOP_SIZE)) * HOP_SIZE)`.
- [ ] A peak at a range end is used as it stands (rules 9 and 10): impulse clicks at 60 and at 199 BPM, at both
      rates, answer exactly `60 * sampleRate / (lagMax * HOP_SIZE)` and `60 * sampleRate / (lagMin * HOP_SIZE)` -
      60.092655 and 198.768029 at 44100 Hz, 60.160432 and 197.368421 at 48000 Hz - to within 1e-6, each with
      `confidence` above 0. No neighbour outside the search, no parabolic fit.
- [ ] The first beat: for click tracks with and without a 0.7 s lead-in, `firstBeatFrame` sits on the click grid to
      within **20 ms** (the distance to the grid, folded into one period). Measured worst case 7 ms.
- [ ] The first beat exactly, on the single-click input: one click at frame `P = round(3.0 * sampleRate)` in an
      otherwise silent 6 s buffer gives `firstBeatFrame` equal to `P % (lagMin * HOP_SIZE) - BEAT_WINDOW` - 12236 at
      44100 Hz, 12416 at 48000 Hz (the earliest of the tied phases, with the 256-frame window of rule 12).
- [ ] No result for: silence, a constant signal (0.5 everywhere), `frames` 0 (also with a null `buffer`), a buffer
      one frame below the length boundary of rule 3 (88319 at 44100 Hz, 95999 at 48000 Hz) - and a result at exactly
      that boundary. No result for `sampleRate` 0, a negative sample rate, and `sampleRate` 200 at a length that is
      long enough (`lagMax < lagMin`).
- [ ] A result everywhere else: a steady 440 Hz tone, white noise, clicks outside the searched range. White noise
      gives confidence below 0.2; adding noise 0.1 to a 120 BPM click track lowers the confidence and still reads
      120 within 0.5 BPM, and the **clean** track's confidence is above **0.8** (measured 0.944 at 44100 Hz and
      0.915 at 48000 Hz - the peak height is a strength, so a beat track has to score high and noise has to pull it
      down).
- [ ] Input with no periodicity inside 60..200 BPM: click tracks at 40 and at 50 BPM, and a buffer holding a single
      click, give `confidence` exactly 0 and - by rules 8 and 9 - a `bpm` equal to `60 * sampleRate / (lagMin *
      HOP_SIZE)` (198.768 at 44100 Hz, 197.368 at 48000 Hz) to within 1e-6. A single click is not silence: it still
      gives a result.
- [ ] `firstBeatFrame` is always a frame index inside the buffer, for click tracks with a lead-in of 0, 0.05 and
      1.3 s.
- [ ] A steady 440 Hz tone and white noise both give a result whose `bpm` is inside 60..200 and whose `confidence` is
      inside [0, 1] - and the tone's answer is pinned: 10 s at 44100 Hz, 440 Hz, amplitude **0.5**, gives
      `bpm` 186.757 within **0.01** and `confidence` 0.965 within **0.002** (that one pair of numbers comes out of
      rules 4-8 and 13 together, so it is the whole chain's fingerprint).
- [ ] The energy is the sum over both channels: identical clicks in channel 0 only and in channel 1 only give the
      same `bpm`, `confidence` and `firstBeatFrame`, also with a lead-in of 0.3 s, where `firstBeatFrame` is within 20 ms of the
      click grid for both; and anti-phase channels (R = -L) give exactly the same three fields as R = L (energy is
      L^2 + R^2, never the energy of a downmix).
- [ ] `firstBeatFrame` stays within 20 ms of the click grid on 20 s burst click tracks (440 samples, 0.3 s lead-in) at 131.5,
      137, 142.5 and 153.5 BPM, at both rates: the comb period is the refined one.
- [ ] A DC bias changes nothing: a 120 BPM click track with **+0.01 added to channel 0 and -0.01 added to channel 1**
      of every frame still gives a result, and its `bpm` is within **0.5 BPM** of the same track without the bias -
      at both rates.
- [ ] Two calls with the same buffer give the same three fields, and the buffer is unchanged afterwards. The same
      clicks in a buffer whose sample rate argument is 48000 instead of 44100 are not required to give the same tempo
      - the signal is different then - but each must still be read at its own rate.
- [ ] `EstimateTempoTest` has the five named slots, needs no engine, and passes; the build is warning-free and every
      unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- Everything except the 5 files above. No CLI action, no GUI, no `main.cpp`, no change to `Song`, `AudioAnalysis`,
  `SampleClip` or any other existing class, no plugin, no new dependency.
- Setting the song tempo from the result, and beat tracking beyond the first beat: a later package does that.
- Tempos outside 60..200 BPM are not detected - a click track at 240 BPM reads as 120, one at 40 BPM reads near the
  top of the range with confidence 0. That is the search range, not a bug to fix here.
- Metric-vs-melodic, tempo changes inside one buffer, and the *strong-weak* bar structure. One constant tempo, and no
  claim that a beat is the downbeat.
- A known, accepted limitation, deliberately not probed: a track whose beats alternate in loudness can read as half
  tempo, because then the sub-harmonic is the strongest periodicity there is. Measured on this base: clicks at 120 BPM
  with every second click 4x quieter give bpm 60.093 with confidence 0.878 at 44100 Hz (the peak at the true period
  reaches only 0.118 of the highest peak). Nothing in this task has to handle that.
- Streaming, and buffers of many minutes: the function is over one in-memory buffer and uses about 8 bytes per input
  frame for the beat windows plus about 0.03 bytes per frame for the envelope.
- Sample rates that make `lagMax < lagMin` are reported as no result; nothing else about an unusable sample rate is
  handled.

## Git
- Branch `wp-1022-tempo-detection-from-an-audio-buffer` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1022: estimateTempo - detect BPM and the first beat of an audio buffer`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1022-estimatetempo-tempo-audio-buffer.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What was written
Exactly the five files of the "Files" section, plus this task file:
`include/EstimateTempo.h` (new), `src/core/EstimateTempo.cpp` (new),
`tests/src/core/EstimateTempoTest.cpp` (new), one line in `src/core/CMakeLists.txt`
(between `core/EstimateKey.cpp` and `core/fft_helpers.cpp`), one line in
`tests/CMakeLists.txt` (between `src/core/EstimateKeyTest.cpp` and
`src/core/Loudness1770Test.cpp`). Nothing else touched:

```
$ git diff --stat; git status --short
 src/core/CMakeLists.txt | 1 +
 tests/CMakeLists.txt    | 1 +
 2 files changed, 2 insertions(+)
 M src/core/CMakeLists.txt
 M tests/CMakeLists.txt
?? TASKS/WP-1022-estimatetempo-tempo-audio-buffer.md
?? include/EstimateTempo.h
?? src/core/EstimateTempo.cpp
?? tests/src/core/EstimateTempoTest.cpp
```

### Build + all unit tests (`lz_build.sh "$PWD" --test`)
`export QT_QPA_PLATFORM=offscreen` for every run. The first from-scratch run of the
documented command:
```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1); echo "EXIT=$?"
EXIT=0
$ echo "$B"
<worktree>/build/lzb.z1fMlP
```
That directory was removed by the harness part-way through the package, so the
final verification ran the same command again from scratch and then once more with
`--out` to reuse the directory. The run the evidence below comes from:
```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1); echo "EXIT=$?"
EXIT=0
$ echo "$B"
<worktree>/build/lzb.MNBdIz
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B" | tail -1); echo "EXIT=$?"
EXIT=0
```
From `$B/lz_build.log`, the ctest run of that command:
```
 5/27 Test #12: EstimateTempoTest ................   Passed    0.63 sec
100% tests passed, 0 tests failed out of 27
```
All 27 tests passed in the earlier full run as well (EstimateTempoTest,
ProjectSummaryTest, AiDataTest, AiJobRecordsTest, AudioEngineTeardownTest,
StemIntegrityTest, StemImportTest, AudioAnalysisTest, StemResidualTest,
SongLoadTest, ControlCatalogTest, AutomatableModelTest, QuantizeNotesTest,
StemBundleTest, Loudness1770Test, ArrayVectorTest, BandEnergyTest, EstimateKeyTest,
AudioBufferTest, MathTest, RelativePathsTest, ProjectVersionTest, TimelineTest,
AutomationTrackTest, SampleTrackExportTest, StemSplitJobTest, AiSidecarClientTest).

Warning-free: `grep -ci "warning\|error" $B/lz_build.log` -> `0`. The only lines
that ever matched in a from-scratch build were two pre-existing lrelease notes
about duplicate messages in `data/locale/bs.qm` and `data/locale/sr.qm` - data
packaging, not compilation, and present without this package.

### The new test alone
```
$ QT_QPA_PLATFORM=offscreen $B/tests/EstimateTempoTest
********* Start testing of EstimateTempoTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : EstimateTempoTest::initTestCase()
PASS   : EstimateTempoTest::click_tracks_from_70_to_180_bpm_are_found_within_half_a_bpm()
PASS   : EstimateTempoTest::silence_constant_and_too_short_input_give_no_result()
PASS   : EstimateTempoTest::the_octave_rule_rejects_the_half_tempo_reading()
PASS   : EstimateTempoTest::the_first_beat_sits_on_the_click_grid()
PASS   : EstimateTempoTest::the_function_is_deterministic_and_only_reads_its_input()
PASS   : EstimateTempoTest::bpm_and_confidence_stay_inside_their_bounds()
PASS   : EstimateTempoTest::the_refinement_moves_the_answer_off_the_lag_grid()
PASS   : EstimateTempoTest::a_peak_at_a_range_end_is_used_as_it_stands()
PASS   : EstimateTempoTest::the_single_click_first_beat_is_the_earliest_tied_phase()
PASS   : EstimateTempoTest::a_steady_tone_and_white_noise_get_a_result()
PASS   : EstimateTempoTest::no_periodicity_inside_the_range_gives_confidence_zero()
PASS   : EstimateTempoTest::the_first_beat_frame_is_a_frame_index_in_the_buffer()
PASS   : EstimateTempoTest::both_channels_carry_the_energy()
PASS   : EstimateTempoTest::the_first_beat_holds_on_a_long_buffer()
PASS   : EstimateTempoTest::a_dc_bias_changes_the_answer_nothing()
PASS   : EstimateTempoTest::the_same_buffer_at_two_sample_rates()
PASS   : EstimateTempoTest::cleanupTestCase()
Totals: 18 passed, 0 failed, 0 skipped, 0 blacklisted, 457ms
```
The five required slot names are there with their exact spelling; the other eleven
slots carry the rest of the acceptance criteria. No `Engine::init` and no engine
header anywhere in the test (`grep -nE "Engine|init\(" tests/src/core/EstimateTempoTest.cpp`
-> no match). Every fixture is generated in code.

### Measured numbers (a throwaway probe, not committed)
The slots above assert the criteria; the probe prints the underlying measurements so
the review can see the margins instead of only PASS lines. It is a standalone
program in `<workspace>/probe_wp1022/probe.cpp`, outside the repo, compiled against
the object file the build produced
(`$B/src/CMakeFiles/lmmsobjs.dir/core/EstimateTempo.cpp.o`) - the same code the test
links, no reimplementation:

```
$ g++ -std=c++20 -O2 -I$R/include -I$B -I$B/src probe.cpp $B/src/CMakeFiles/lmmsobjs.dir/core/EstimateTempo.cpp.o -o probe && ./probe
lag range: 44100 -> 52..172 (tempos 60.092660 .. 198.768029), 48000 -> 57..187 (tempos 60.160428 .. 197.368421)
length boundary: 44100 -> 88320 accepted, 88319 not; 48000 -> 96000 accepted, 95999 not
grid 70..180 (impulse+440-sample bursts, clean and noise 0.1, both rates): worst error 0.283 BPM (164.5 BPM at 44100 Hz, width 1, noise 0.1)
lag-grid quantization error alone on that grid (what skipping the refinement costs): 0.941 BPM
octave rule (impulse clicks): 44100/119.5=119.436 44100/120=120.056 44100/160=159.828 44100/180=179.964 48000/119.5=119.587 48000/120=119.797 48000/160=160.176 48000/180=179.858
refinement fixtures (burst clicks): 44100/131.5: 131.389 (own lag 130.835, off 0.555) 44100/137: 137.109 (own lag 137.812, off 0.703) 44100/142.5: 142.373 (own lag 141.588, off 0.785) 44100/153.5: 153.584 (own lag 154.268, off 0.684) 48000/131.5: 131.323 (own lag 130.814, off 0.509) 48000/164.5: 164.583 (own lag 165.441, off 0.858) 48000/192: 191.664 (own lag 190.678, off 0.986)
range ends (impulse clicks): 44100/60: bpm 60.092660 conf 0.844 44100/199: bpm 198.768029 conf 0.980 48000/60: bpm 60.160428 conf 0.737 48000/199: bpm 197.368421 conf 0.844
single click at 3.0 s in 6 s: 44100: frame 12236 (formula 12236), bpm 198.768029 conf 0.000000 48000: frame 12416 (formula 12416), bpm 197.368421 conf 0.000000
below the range: 44100/40: bpm 198.768029 conf 0.000000 44100/50: bpm 198.768029 conf 0.000000 48000/40: bpm 197.368421 conf 0.000000 48000/50: bpm 197.368421 conf 0.000000
120 BPM impulse clicks: 44100: clean 120.056/0.933  noise0.1 120.039/0.818  48000: clean 119.797/0.916  noise0.1 119.811/0.780
440 Hz tone, amplitude 0.5, 10 s at 44100 Hz: bpm 186.756679 confidence 0.965048
white noise 0.1, 10 s at 44100 Hz: bpm 143.472451 confidence 0.036002
outside the range (impulse clicks): 44100/40=198.768(c0.000) 44100/50=198.768(c0.000) 44100/240=120.087(c0.950) 44100/300=149.860(c0.967) 48000/40=197.368(c0.000) 48000/50=197.368(c0.000) 48000/240=119.810(c0.925) 48000/300=149.975(c0.987)
worst first-beat distance to the click grid over every fixture: 14.417 ms (20 s 153.5 BPM 48000 Hz)
channel 0 alone vs channel 1 alone (44100, lead-in 0.3): 120.030273/0.937203/13040 vs 120.030273/0.937203/13040
R = L vs R = -L: 120.030273/0.937203/13072 vs 120.030273/0.937203/13072
dc bias 44100 Hz: 120.056000 vs 120.056000, delta 0.000000
dc bias 48000 Hz: 119.796978 vs 119.796978, delta 0.000000
same buffer, two rates: 48000 -> 119.797 BPM, 44100 -> 110.063 BPM
no result: silence 1, constant 0.5 1, frames 0 1, null buffer 1, rate 0 1, rate -44100 1, rate 200 1, boundary-1 44100 1, boundary-1 48000 1
result at the boundary: 44100 1, 48000 1
```

### Acceptance criteria, one by one
- [x] **Grid 60 + 5.5*i inside 70..180 at both rates, impulse and 440-sample bursts,
      clean and with noise 0.1, within 0.5 BPM** - slot 1 (160 fixtures). Worst error
      0.283 BPM, so the tolerance has room; on the same grid the lag-grid
      quantization alone is 0.941 BPM, which is what rule 10 buys.
- [x] **bpm always in 60..200, confidence always in [0, 1]** - `boundsError()` runs on
      every result in every slot; `bpm_and_confidence_stay_inside_their_bounds()`
      covers 40, 50, 240, 300 BPM, a steady tone and white noise at both rates
      (240 reads 120.087 / 119.810, i.e. as 120 within 0.5; 300 reads 149.9 / 150.0).
- [x] **Octave rule at 119.5, 120, 160, 180 BPM, both rates** -
      `the_octave_rule_rejects_the_half_tempo_reading()`: worst |error| 0.203 BPM
      (48000/120 -> 119.797); the slot also fails explicitly if a reading lands
      within 0.5 of the half or the double.
- [x] **The refinement is visible** - `the_refinement_moves_the_answer_off_the_lag_grid()`:
      all seven fixtures are within 0.34 of the true tempo and 0.509 to 0.986 BPM
      away from the tempo of their own integer lag (> 0.4 required).
- [x] **A peak at a range end is used as it stands** -
      `a_peak_at_a_range_end_is_used_as_it_stands()`: 60.092660 and 198.768029 at
      44100 Hz, 60.160428 and 197.368421 at 48000 Hz, each against
      `60 * sampleRate / (lagEnd * HOP_SIZE)` to within 1e-6, confidences 0.844,
      0.980, 0.737, 0.844. The slot also pins the lag range itself: 52..172 and
      57..187.
- [x] **First beat within 20 ms of the click grid, with and without a 0.7 s lead-in** -
      `the_first_beat_sits_on_the_click_grid()`, `both_channels_carry_the_energy()`
      and `the_first_beat_holds_on_a_long_buffer()` (20 s bursts at 131.5, 137,
      142.5, 153.5, both rates). Worst over all of them: 14.417 ms.
- [x] **The single-click first beat exactly** - `the_single_click_first_beat_is_the_earliest_tied_phase()`:
      12236 at 44100 Hz and 12416 at 48000 Hz, equal to
      `P % (lagMin * HOP_SIZE) - BEAT_WINDOW`.
- [x] **No result for** silence, a constant 0.5, `frames` 0 (also with a null buffer),
      88319 at 44100 / 95999 at 48000, sampleRate 0, -44100 and 200 -
      `silence_constant_and_too_short_input_give_no_result()`; and a result at
      exactly 88320 / 96000.
- [x] **A result everywhere else** - a steady 440 Hz tone, white noise, clicks outside
      the range: all give results (probe, last two lines). Noise confidence 0.036
      (< 0.2), clean 120 BPM confidence 0.933 at 44100 and 0.916 at 48000 (> 0.8),
      noise 0.1 pulls it to 0.818 / 0.780 while still reading 120 within 0.5
      (120.039 / 119.811).
- [x] **No periodicity inside 60..200 -> confidence exactly 0 and bpm = the lagMin
      tempo** - `no_periodicity_inside_the_range_gives_confidence_zero()`: 40 and
      50 BPM and a single click all answer 198.768029 at 44100 and 197.368421 at
      48000 with confidence 0.000000 - the slot fails on `confidence != 0.0`, so
      that comparison is exact and not a tolerance. The single click still gets a
      result.
- [x] **firstBeatFrame inside the buffer for lead-in 0, 0.05 and 1.3 s** -
      `the_first_beat_frame_is_a_frame_index_in_the_buffer()`; `boundsError()` checks
      it on every other result too.
- [x] **Tone and noise pinned** - `a_steady_tone_and_white_noise_get_a_result()`:
      440 Hz, amplitude 0.5, 10 s at 44100 Hz gives bpm 186.756679 (pinned 186.757,
      off 0.0003) and confidence 0.965048 (pinned 0.965, off 0.000048).
- [x] **Both channels carry the energy** - `both_channels_carry_the_energy()`: channel 0
      alone and channel 1 alone give bit-identical fields (120.030273 / 0.937203 /
      13040), and R = -L gives exactly the fields of R = L (120.030273 / 0.937203 /
      13072), with lead-ins 0.0 and 0.3 where the beat frame is within 20 ms of the
      grid for both.
- [x] **20 s burst tracks stay on the grid** - same 14.417 ms worst case above.
- [x] **A +0.01 / -0.01 channel bias changes nothing** - `a_dc_bias_changes_the_answer_nothing()`:
      the tempo moves by 0.000000 BPM at both rates (the onset differences of a
      constant bias cancel, and rule 7 removes the mean).
- [x] **Two calls, same buffer, same fields; the buffer unchanged** -
      `the_function_is_deterministic_and_only_reads_its_input()` compares the three
      fields with `==` (not a tolerance) and the samples with `memcmp` against a
      copy; the same fixture built from scratch a second time gives the same answer.
      `the_same_buffer_at_two_sample_rates()` shows the same frames read at their own
      rate: 119.797 at 48000, 110.063 at 44100 (the click spacing of that buffer is
      24000 frames, which is 110.25 BPM at 44100).
- [x] **Five named slots, no engine, passing; warning-free build; every unit test
      passes** - the two runs above.

### Hard rules, checked
```
$ grep -n "^#include" src/core/EstimateTempo.cpp
26:#include "EstimateTempo.h"
28:#include <algorithm>  29:#include <cmath>  30:#include <cstddef>
31:#include <numeric>    32:#include <optional> 33:#include <vector>
35:#include "LmmsTypes.h"       36:#include "SampleFrame.h"
37:#include "lmms_constants.h"  38:#include "lmms_export.h"
$ grep -nE "qDebug|qInfo|qWarning|qCritical|qFatal|qCDebug|cout|cerr|clog|printf|puts|stdout|Engine|Song|QWidget|fopen|srand|std::thread" src/core/EstimateTempo.cpp
(none)
$ grep -niE "fft|fourier|dft|math\.h|QtCore/" include/EstimateTempo.h src/core/EstimateTempo.cpp tests/src/core/EstimateTempoTest.cpp
(none)
$ grep -n "/home/" include/EstimateTempo.h src/core/EstimateTempo.cpp tests/src/core/EstimateTempoTest.cpp
(none)
```
No engine, no GUI, no file access, no global or static mutable state (only
`constexpr` constants in an anonymous namespace), no threads, no randomness,
nothing printed. `buffer` is only read. The envelope arrays are sized by the
window count (4 arrays of `frames / 256` doubles) plus the 8 bytes per input frame
of beat-window prefix sums.

### Notes for the review
1. The four pinned range-end decimals in the spec are the formula values widened to
   `float`, not the doubles: `60 * 44100 / (172 * 256)` is 60.092660, written in the
   task as 60.092655, and `60 * 48000 / (187 * 256)` is 60.160428, written as
   60.160432 - float spacing near 60 is 7.6e-6, which explains both. The returned
   `bpm` is compared against the formula itself to within 1e-6 (what the criterion
   normatively asks), and the pinned decimals to within 1e-5, in the test, with that
   reason in a comment.
   PROPOSE: the task file's `60.092655` and `60.160432` be written as 60.09266 and
   60.16043 (or the sentence say "as a float"), so the numbers match the formula they
   quote.
2. The white-noise tempo and confidence are not comparable to the spec's 84.192 /
   0.081: the noise generator and its seed belong to the fixture, and the criterion
   is "confidence below 0.2". Measured here: 143.472 at 0.036 confidence - no
   periodicity, and not rejected. Likewise the clean 120 BPM confidence is 0.933 /
   0.916 against the spec's 0.944 / 0.915 (different exact click positions), and the
   worst first-beat grid distance is 14.4 ms against their 7 ms: both inside the
   thresholds the criteria set (> 0.8, < 20 ms).
3. Kept to the package: no CLI, no GUI, nothing calls `estimateTempo` yet, and the
   accepted half-tempo limitation for alternating beat loudness was not probed, as
   the task says.

### Git
Branch `wp-1022-tempo-detection-from-an-audio-buffer` from the integration HEAD
(57647037d), one commit:
`WP-1022: estimateTempo - detect BPM and the first beat of an audio buffer`.
Staged paths: the five source files plus this task file. Not pushed, not merged.
Working tree clean.
