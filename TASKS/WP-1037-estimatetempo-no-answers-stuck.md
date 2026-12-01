---
id: WP-1037
title: estimateTempo() - the fast range end and the choice between metrical levels, measured on real songs
phase: C
status: ready
depends_on: [WP-1022]
estimate_agent_hours: 2
human_review: none
touches: [src/core/EstimateTempo.cpp, tests/src/core/EstimateTempoTest.cpp]
---

## Context - why this exists
WP-1022 added `estimateTempo()`: an onset-strength envelope, a normalized autocorrelation over the lag range of
60..200 BPM, the octave rule (the shortest peak at >= half the highest value), parabolic refinement inside the
range, the beat-phase comb and `confidence`. It was tuned on generated click tracks and it passes them all. Measured
on real music on 2026-12-01 - every bundled demo project under `data/projects/demos` (33 of them) rendered to WAV
with the built app, the tempo stored in each project (`<head bpm=...>`) as the truth - it reads **17 of the 29 that
give an answer within 1 BPM**; 1 render is silent (no result, correctly) and 3 further demo projects abort while being
rendered (exit status 134, no WAV at all - unrelated to this package, and unrelated to `estimateTempo`), 6 answers are
off by a simple ratio (2/3, 4/3, 1/2), 6 are simply wrong, **2 of them at exactly 198.768 = the tempo of `lagMin`**,
and 12 of the 14 songs with `confidence` >= 0.5 are right. Those two 198.768 BPM answers are exactly
`60 * sampleRate / (lagMin * HOP_SIZE)`: the answer is stuck at the fast end of the search.

Why it gets stuck is visible in the correlation, not in the tempo: the correlation of a real mix **falls off from the
first hop of the range** - the macro envelope (long notes, sustained pads, the loud/quiet shape of a song) makes
neighbouring envelope windows look alike, and that similarity decays as the lag grows. Over the searched range there
is no value to the left of `lagMin`, so the WP-1022 peak test at the range end compares only to the right: a value
that is merely the last point of a falling slope counts as a local maximum there, it reaches the octave band (it only
has to reach half the highest value in the range, and it *is* near the top of a falling slope), and being the
shortest it wins. `Root84-Initialize.mmpz` (140 BPM) is answered 198.768 BPM at lag 52 = `lagMin`, with confidence
0.337, while the true period sits at lag 74 with 0.669.

The second problem is the choice *between* metrical levels. WP-1022 picks the shortest peak that competes, which is
the right tie-break in general but it looks at exactly one correlation value per candidate. A real beat period is
supported by the correlation at the period *and* at its whole multiples; a peak that only comes from a pattern that
repeats every two or three beats is not. Reading one value per candidate gives up when the peak at the true period is
weak in height but strong in support: `Popsip-Electric Dancer.mmpz` (125 BPM) is answered 166.172 (a 4/3 read),
`Skiessi-RandomProjectNumber14253.mmpz` (130) 187.006, `Jousboxx-BuzzerBeater.mmpz` (128) 135.384.

This package fixes those two things and nothing else. The interface, the refusals, the confidence range, the beat
comb and the octave band stay exactly as WP-1022 wrote them, and every accuracy criterion the generated-track tests
of WP-1022 pin still has to hold - including the tone fingerprint (186.757 BPM, confidence 0.965) and the exact
range-end answers at 60 and 199 BPM, which is what keeps this change from being "just score the biggest peak".

Existing code (read it first):
- `src/core/EstimateTempo.cpp`, `include/EstimateTempo.h` (WP-1022) - the whole algorithm; rules 1-13 are in the
  task file `TASKS/WP-1022-*.md` and in the comments of the implementation. This package changes only the peak search
  (rules 8 and 9) and the correlation's lag span.
- `tests/src/core/EstimateTempoTest.cpp` - the 16 slots that pin WP-1022's behaviour. They all stay; two are added.
- Measured on this base: `lagMin`/`lagMax` are 52/172 at 44100 Hz and 57/187 at 48000 Hz, so the range ends are
  198.768029/60.092655 BPM at 44100 Hz and 197.368421/60.160432 BPM at 48000 Hz. A bundled demo renders at 44100 Hz,
  16 bit, two channels.

## Spec - normative (this task file is the contract)

### Files (these 2 source files, plus the task file; stage no others)
- `src/core/EstimateTempo.cpp` - the two changes below, in the same file style (tabs, `namespace lmms`, a comment
  that says *why* for each). No new file, no new dependency, nothing printed, no engine or GUI header. The
  `#include` lines stay exactly the ones that are already there: the five LMMS headers `EstimateTempo.h`,
  `LmmsTypes.h`, `SampleFrame.h`, `lmms_constants.h`, `lmms_export.h` plus the standard library headers the file
  already uses (`<algorithm>`, `<cmath>`, `<cstddef>`, `<numeric>`, `<optional>`, `<vector>`); other standard
  library headers may be added, no other LMMS or third-party header.
- `tests/src/core/EstimateTempoTest.cpp` - add the two slots named under "Own test" below. Do not change or delete an
  existing slot; do not weaken one.

### Rule A - the correlation is computed one hop below the fast end of the range
The normalized autocorrelation of rule 7 of WP-1022 is computed for every lag from `lagMin - 1` to `lagMax` (clamped
so it never starts below lag 1 - that clamp is only reachable for a sample rate below about 854 Hz, where `lagMin`
would be 1, and it changes no answer there: measured with and without it at 512, 600, 700, 767, 768 and 853 Hz),
normalized per lag over the two stretches that overlap at it and clamped at 0, as before. `lagMin - 1` is used for one thing only: the peak test at the fast range end (rule B). The highest value of
the range, and with it the octave band of rule 8, is still taken over `lagMin..lagMax` - the value below the range
never raises the band.

### Rule B - a range end is a peak only against the correlation beyond the range
A lag `L` in `lagMin..lagMax` competes when `correlation[L] >= band` and it is a local maximum:
- `lagMin < L < lagMax`: `correlation[L] >= correlation[L - 1]` and `correlation[L] >= correlation[L + 1]` - as in
  WP-1022.
- `L == lagMin`: `correlation[lagMin] >= correlation[lagMin - 1]` **and** `correlation[lagMin] >=
  correlation[lagMin + 1]`. The left comparison is the new one: the fast end of the range may only be answered when
  the correlation computed *below* the range does not exceed it. Being the last point of a falling slope is not being
  a peak.
- `L == lagMax`: `correlation[lagMax] >= correlation[lagMax - 1]`, and nothing beyond `lagMax` is required. This is
  WP-1022 unchanged, and deliberately asymmetric: a true period a little longer than `lagMax` has to be reported as
  the slow end of the range (a 60 BPM fixture at 48000 Hz has its peak at lag 187.5, beyond `lagMax` = 187), and the
  answer never leaves 60..200 BPM.
With no competing lag at all, the answer is `lagMin`, as in WP-1022 (this is what keeps a buffer with no
periodicity in the range at `60 * sampleRate / (lagMin * HOP_SIZE)` with `confidence` 0).

### Rule C - the metrical level: score a lag by the correlation at its whole multiples
The competing lags of rule B are collected in increasing order. Each scores

    score(L) = correlation[L] + correlation[2L] + correlation[3L] + correlation[4L]

summed over the whole multiples `k * L` that are still inside the range (`k * L <= lagMax`, at most `k = 4`); a
multiple outside the range is not read and not counted. The peak is the competing lag with the **strictly** highest
score, and a tie keeps the shorter lag - scanning from the shortest lag and only replacing on a strictly higher
score gives that. `lagMin` stays the answer when nothing competes. Two consequences worth reasoning about, both of
which the tests pin: a shorter lag always counts at least its own term plus the terms of the longer lags related to
it, so the octave preference of WP-1022 survives (a steady 440 Hz tone has a comb of near-equal peaks at lags 65,
74, 83, ... and must still be answered 186.757 BPM); and a candidate whose own peak is the highest in the range can
still lose to a shorter one that is supported at its multiples.

### Rule D - everything else is unchanged
Rules 1-7, 10-13 of WP-1022 and the interface stay as they are: `TempoEstimate { double bpm; double confidence;
f_cnt_t firstBeatFrame; }`, `std::optional<TempoEstimate> estimateTempo(const SampleFrame* buffer, f_cnt_t frames,
int sampleRate)`, the same include guard `LMMS_ESTIMATE_TEMPO_H`, the refusals (`sampleRate <= 0`, `lagMax <
lagMin`, a buffer shorter than two sweeps of the slowest tempo, a buffer with nothing varying in it), the
`[BPM_MIN, BPM_MAX]` and `[0, 1]` bounds, the parabolic refinement only strictly inside the range, the earliest tied
beat phase, `confidence = min(1, correlation[peak])`, determinism, and the buffer only being read.

### Measured on real songs (the reference, all 33 bundled demos, rendered 16-bit/44100 Hz WAV, truth = `<head bpm>`)
Of the 33 projects, 29 give an answer (one renders silent, three abort while rendering - see Context). Within 1 BPM of
the stored tempo: **17 of those 29 before, 21 after**; at `confidence >= 0.5`: **12 of 14 before, 15 of 18 after** (the
change lifts four songs across the 0.5 line and takes none below it). Nine projects store more than one tempo (tempo
automation), among them `Popsip-Electric Dancer.mmpz` and `Skiessi-RandomProjectNumber14253.mmpz`, so their stored
`<head bpm>` is only the starting tempo; restricted to the 20 songs with one stored tempo the count is **13 before, 15
after**. Those two automation songs are therefore only ever asserted at the 1 BPM level, never at a `confidence`.
The numbers below are one measured run; a re-render can move their last digits by a few hundredths of a BPM. The four
that the change fixes:

| song | stored BPM | before | after (reference) | why |
|---|---|---|---|---|
| `Root84-Initialize.mmpz` | 140 | 198.768 (lag 52 = `lagMin`, conf 0.337) | **139.457** (conf 0.669) | rule B: the fast end was the last point of a falling slope |
| `Skiessi-RandomProjectNumber14253.mmpz` | 130 | 187.006 (lag 55, conf 0.369) | **130.354** (conf 0.504) | rule C |
| `Popsip-Electric Dancer.mmpz` | 125 | 166.172 (lag 62, conf 0.418) | **124.976** (conf 0.415) | rule C, a 4/3 read |
| `Jousboxx-BuzzerBeater.mmpz` | 128 | 135.384 (lag 76, conf 0.266) | **127.779** (conf 0.531) | rule C |

Twenty-one songs answer exactly as they did before (right or wrong), among them these right ones, which the acceptance
criteria pin: `Ashore.mmpz` 140 -> 139.887, `AngryLlama-NewFangled.mmpz` 135 -> 134.978, `Momo64-esp.mmpz` 138 ->
137.960, `Shovon-ProgressiveHousePluckDemo.mmpz` 128 -> 127.924, `Skiessi-C64.mmpz` 127 -> 127.022,
`CapDan-ReggaetonTry.mmpz` 180 -> 179.983, `TobyDox-Psycho.mmpz` 180 -> 180.280, `Farbro-Tectonic.mmpz` 140 ->
139.896. Four songs change from one wrong answer to another wrong answer - `Alf42red-Mauiwowi.mmpz` 102 (198.768 ->
68.053), `CapDan-TwilightArea-OriginalByAlf42red.mmpz` 170 (113.442 -> 68.005), `CapDan-ReggaeTry.mmpz` 180
(120.080 -> 90.001), `Settel-InnerRecreation.mmpz` 148 (106.445 -> 98.606) - and none moves from right to wrong.
Still wrong after the change, stated so nobody re-measures them as new bugs: the four just above plus
`DnB.mmpz` 174 -> 194.852, `Skiessi-Onion.mmpz` 140 -> 93.180, `Skiessi-TurningPoint.mmpz` 180 -> 120.425 and
`Socceroos-Progress.mmpz` 200 -> 100.062. `StrictProduction-DearJonDoe.mmp` renders silent and still gives no result,
and `Oglsdl-Dr8v2.mmpz`, `Thaledric-Armageddon.mmpz` and `unfa-Spoken.mmpz` still abort at `lmms render` (exit status
134, no output file) before `estimateTempo` is reached - all four behave the same before and after this change.

## Acceptance criteria
- [x] The four songs of the table above, rendered from the bundled demos with the built app, are read **within 1 BPM**
      of the tempo stored in the project: `Root84-Initialize.mmpz` 140, `Skiessi-RandomProjectNumber14253.mmpz` 130,
      `Popsip-Electric Dancer.mmpz` 125, `Jousboxx-BuzzerBeater.mmpz` 128. The first one is the fast-edge case; the
      other three are metrical-level cases.
- [x] And these, unchanged by the fix, still within 1 BPM: `Skiessi-C64.mmpz` 127, `CapDan-ReggaetonTry.mmpz` 180.
- [x] The fast range end is still used when it *is* a peak: impulse clicks at 199 BPM at both rates answer exactly
      `60 * sampleRate / (lagMin * HOP_SIZE)` - 198.768029 at 44100 Hz, 197.368421 at 48000 Hz - to within 1e-6, each
      with `confidence` above 0. At 48000 Hz the peak of that fixture lies at lag 56.45, *below* `lagMin` = 57, so
      `correlation[57] >= correlation[56]` still has to hold for the rule to answer the range end.
- [x] The slow range end is unchanged: impulse clicks at 60 BPM at both rates answer exactly
      `60 * sampleRate / (lagMax * HOP_SIZE)` - 60.092655 and 60.160432 - to within 1e-6, each with `confidence`
      above 0. No value beyond `lagMax` is required anywhere.
- [x] Input with no periodicity inside the range is unchanged: click tracks at 40 and at 50 BPM and a buffer with a
      single click give `confidence` exactly 0 and `bpm` equal to `60 * sampleRate / (lagMin * HOP_SIZE)` to within
      1e-6, at both rates.
- [x] The octave preference survives rule C: a 10 s 440 Hz tone at amplitude 0.5 at 44100 Hz still answers 186.757
      within 0.01 with `confidence` 0.965 within 0.002 (its correlation is a comb of near-equal peaks, where a score
      tie has to keep the shortest lag), and impulse clicks at 119.5, 120, 160 and 180 BPM at both rates are still
      read within 0.5 BPM of the true tempo, not at their half.
- [x] Rules A and B are visible on generated audio: a 6 s buffer of 1-frame impulse clicks at 140 and at 160 BPM at
      both rates, with `0.4 * (0.5 + 0.5 * sin(2 * pi * t / 3.2))` added to both channels over the whole buffer (a
      swell slower than any tempo of the range), is read within **1 BPM** of 140 / 160 at both rates, `confidence`
      above 0.4. The reference answers 139.880 (conf 0.487), 140.183 (0.480), 159.953 (0.578) and 160.280 (0.591); the
      base answers 198.768 at 44100 Hz and 197.368 at 48000 Hz there, because the falling slope makes `lagMin` the
      largest value in the range.
- [x] Rule C is visible on generated audio: a 12 s buffer of 1-frame impulse clicks at 130 and at 140 BPM at both
      rates, plus an extra 1-frame accent of amplitude 1.0 at every `(3t / 2 + 1/4) * (60 / bpm)` seconds (t = 0, 1,
      2, ...), is read within **0.5 BPM** of 130 / 140 at both rates, `confidence` above 0.4. The reference answers
      129.977 (conf 0.452), 129.915 (0.463), 139.832 (0.527) and 140.137 (0.485); the base answers 172.987, 173.155,
      186.199 and 187.172 - a fourth above the beat, because the accent lag is shorter and reaches the octave band
      while the true lag keeps the higher correlation.
- [x] Rule C does not move a clean grid: every tempo of the WP-1022 grid 70..180 BPM (71, 76.5, ..., 175.5) at both
      rates, as 1-frame clicks and as 440-sample bursts, clean and with white noise 0.1, is still read within
      **0.5 BPM**.
- [x] The bounds and the refusals are unchanged: `bpm` inside 60..200 and `confidence` inside [0, 1] for click
      tracks, clicks at 40/50/240/300 BPM, a steady tone and white noise; still no result for silence, a constant
      signal, `frames` 0, a null buffer with `frames` 0 (it must not crash), one frame under the shortest accepted
      length, and `sampleRate` 0, 1, 200 and a negative sample rate; the shortest accepted length itself - 88320
      frames at 44100 Hz and 96000 at 48000 Hz - still gives a result; `firstBeatFrame` inside the buffer.
- [x] The beat-phase rule is unchanged: one click at `P = round(3.0 * sampleRate)` in an otherwise silent 6 s buffer
      still gives `firstBeatFrame` equal to `P % (lagMin * HOP_SIZE) - BEAT_WINDOW` (12236 at 44100 Hz, 12416 at
      48000 Hz), and `firstBeatFrame` stays within 20 ms of the click grid on 20 s burst click tracks at 131.5, 137,
      142.5 and 153.5 BPM at both rates.
- [x] Two calls with the same buffer give the same three fields, and the buffer is unchanged afterwards.
- [x] `EstimateTempoTest` has the two new slots `a_three_two_accent_pattern_keeps_the_beat_period` and
      `a_slow_energy_swell_does_not_win_at_the_fast_range_end`, generates their fixtures in the test (no file is read),
      keeps all 16 WP-1022 slots, and passes; the build is warning-free and every unit test passes
      (`lz_build.sh "$PWD" --test`).

## Own test
`tests/src/core/EstimateTempoTest.cpp` gains exactly two slots, and both run at both sample rates (44100 and 48000 Hz)
on generated fixtures only:

- `a_slow_energy_swell_does_not_win_at_the_fast_range_end` - rules A and B: 6 s of 1-frame impulse clicks at 140 and at
  160 BPM, plus `0.4 * (0.5 + 0.5 * sin(2 * pi * frame / sampleRate / 3.2))` added to both channels at every frame;
  `bpm` within 1.0 of the true tempo. Reference: 139.880 / 140.183 / 159.953 / 160.280; the base answers 198.768 and
  197.368.
- `a_three_two_accent_pattern_keeps_the_beat_period` - rule C: 12 s of 1-frame impulse clicks at 130 and at 140 BPM,
  plus one extra 1-frame accent of amplitude 1.0 at every `(accent * 3 / 2 + 0.25) * (60 / bpm) * sampleRate` frame for
  accent = 0, 1, 2, ...; `bpm` within 0.5 of the true tempo. Reference: 129.977 / 129.915 / 139.832 / 140.137; the base
  answers 172.987 / 173.155 / 186.199 / 187.172.

The 16 existing slot names of that file stay exactly as they are - the acceptance check looks for each of them by
name: `click_tracks_from_70_to_180_bpm_are_found_within_half_a_bpm`,
`silence_constant_and_too_short_input_give_no_result`, `the_octave_rule_rejects_the_half_tempo_reading`,
`the_first_beat_sits_on_the_click_grid`, `the_function_is_deterministic_and_only_reads_its_input`,
`bpm_and_confidence_stay_inside_their_bounds`, `the_refinement_moves_the_answer_off_the_lag_grid`,
`a_peak_at_a_range_end_is_used_as_it_stands`, `the_single_click_first_beat_is_the_earliest_tied_phase`,
`a_steady_tone_and_white_noise_get_a_result`, `no_periodicity_inside_the_range_gives_confidence_zero`,
`the_first_beat_frame_is_a_frame_index_in_the_buffer`, `both_channels_carry_the_energy`,
`the_first_beat_holds_on_a_long_buffer`, `a_dc_bias_changes_the_answer_nothing`,
`the_same_buffer_at_two_sample_rates`.
Use the file's own helpers (`clickTrack`, `estimateOf`, `bpmError`, `number`, `boundsError`) and keep the fixtures at the
stated parameters: a triplet fixture (`(2t + 1) / 3` beats) was measured first and separates nothing at either rate, so
do not substitute one.

## Out of scope - do NOT touch
- Everything except the 2 files above. No CLI action, no GUI, no `main.cpp`, no `Song`, no engine.
- The interface in `include/EstimateTempo.h` (not a touched file: do not edit it), the tempo range 60..200 BPM, the
  window/hop sizes, the octave band, the confidence formula, the beat-phase comb.
- No new third-party dependency (no FFT, no spectrum): the metrical score reads the same autocorrelation.
- No test that reads a WAV, an MP3 or the demo projects: the generated fixtures stay generated. The real-song
  measurements are done by the acceptance harness, not by the unit test.

## Git
- Branch `wp-1037-estimatetempo-metrical-level`, one commit: `WP-1037: fix the fast range end and score metrical levels`.
- Stage the two paths explicitly (never `git add -A`). Do not push or merge.

## Handoff report - completed by the agent

### What was written - exactly the two touched files
```
$ git diff --stat
 src/core/EstimateTempo.cpp           |  66 ++++++++++++++----
 tests/src/core/EstimateTempoTest.cpp | 132 +++++++++++++++++++++++++++++++++++
```
- `src/core/EstimateTempo.cpp` - rule A: the autocorrelation loop starts at
  `correlationStart = max<std::size_t>(1, minLag - 1)`, so one hop below the fast range end is computed (clamped at
  lag 1); `highest` and `band` are still taken over `minLag..maxLag`, so that value never raises the octave band.
  Rule B: the left-hand side of the local-maximum test is now `lag > correlationStart` instead of `lag > minLag`,
  which is what makes the fast range end compete only against the correlation computed beyond the range; the right
  end and the `lag > correlationStart`-false case (a sample rate so low that `minLag` is 1) are unchanged. Rule C:
  the first competing lag no longer wins outright - every competitor scores `correlation[L] + correlation[2L] +
  correlation[3L] + correlation[4L]` over the multiples still inside the range, the scan runs from the shortest lag
  and replaces on a strictly higher score only (`bestLevelScore` - `bestScore` was already taken by the beat comb),
  and `peak` stays `minLag` when nothing competes.
  The includes are still the same eleven lines, the constants, the parabolic refinement, the beat-phase comb,
  `confidence`, the bounds and the refusals are untouched, nothing is printed, and no new header is used.
- `tests/src/core/EstimateTempoTest.cpp` - two fixture helpers (`addSlowSwell`, `addBeatAccents`) and the two new
  slots, appended to the slot list; the 16 WP-1022 slots are byte for byte what they were (visible in the diff: no
  `-` line in the test file touches an existing slot). Both new slots run at 44100 and 48000 Hz on generated
  fixtures only, and assert the stated `bpm` tolerance and `confidence` above 0.4.

### Build - warning-free
```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
<builddir>
$ grep -c "warning:" "$B/lz_build.log"
0
$ grep -c "error:" "$B/lz_build.log"
0
```

### Unit tests - `lz_build.sh "$PWD" --test`, and `EstimateTempoTest` on its own
```
$ cd "$B/tests" && ctest --output-on-failure
...
100% tests passed, 0 tests failed out of 35
Total Test time (real) =  48.63 sec

$ "$B/tests/EstimateTempoTest"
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
PASS   : EstimateTempoTest::a_slow_energy_swell_does_not_win_at_the_fast_range_end()
PASS   : EstimateTempoTest::a_three_two_accent_pattern_keeps_the_beat_period()
PASS   : EstimateTempoTest::cleanupTestCase()
Totals: 20 passed, 0 failed, 0 skipped, 0 blacklisted, 614ms
********* Finished testing of EstimateTempoTest *********
```
All 16 WP-1022 slot names are still there by name, the two required new ones are present, and each asserts what its
name says.

### Measured numbers behind the criteria that the unit test only asserts as a whole
To see the base answers next to the new ones, the same fixtures were also run through a scratch driver outside the
repo (`<workspace>/scratch/wp1037/fixtures.cpp` - generated fixtures only, no file read, not committed), compiled
once against `git show HEAD:src/core/EstimateTempo.cpp` and once against the changed file. Base: **8 failures, all 8
of them the two new-rule fixtures**; changed: **0 failures over 218 cases**.

The rules the change adds (`bpm`, `confidence`, first beat):
```
base    140 BPM clicks + 3.2 s swell   bpm 198.768029 conf 0.588585   changed  bpm 139.880390 conf 0.487357   44100 Hz
base    160 BPM clicks + 3.2 s swell   bpm 198.768029 conf 0.576035   changed  bpm 159.952661 conf 0.578405   44100 Hz
base    140 BPM clicks + 3.2 s swell   bpm 197.368421 conf 0.576818   changed  bpm 140.182754 conf 0.480295   48000 Hz
base    160 BPM clicks + 3.2 s swell   bpm 197.368421 conf 0.563267   changed  bpm 160.279843 conf 0.590715   48000 Hz
base    130 BPM clicks + 3-over-2 accents  bpm 172.986748 conf 0.339465  changed  bpm 129.977266 conf 0.451740  44100 Hz
base    140 BPM clicks + 3-over-2 accents  bpm 186.198689 conf 0.283830  changed  bpm 139.831536 conf 0.527034  44100 Hz
base    130 BPM clicks + 3-over-2 accents  bpm 173.155469 conf 0.385165  changed  bpm 129.914999 conf 0.463271  48000 Hz
base    140 BPM clicks + 3-over-2 accents  bpm 187.171941 conf 0.333612  changed  bpm 140.137392 conf 0.485170  48000 Hz
```
These are the reference numbers of the task file, to the last digit for the swell and to the third decimal for the
accents (129.977 / 129.915 / 139.832 / 140.137 and 172.987 / 173.155 / 186.199 / 187.172).

What did not move, with the changed code:
```
impulse clicks at 60 BPM    bpm 60.092660 conf 0.843796 (44100)   bpm 60.160428 conf 0.737465 (48000)   = lagMax tempo
impulse clicks at 199 BPM   bpm 198.768029 conf 0.980402 (44100)  bpm 197.368421 conf 0.843955 (48000)  = lagMin tempo
clicks at 40 and 50 BPM, a single click: conf 0.000000 and bpm 198.768029 / 197.368421 = the lagMin tempo
440 Hz tone, amplitude 0.5, 10 s, 44100 Hz: bpm 186.756679 conf 0.965048       (pinned 186.757 / 0.965)
white noise 0.1, 10 s: conf 0.061119 (below 0.2)
clicks at 119.5, 120, 160, 180 BPM, both rates: worst error 0.203 BPM, never at the half
the WP-1022 grid 70..180 BPM, both rates, widths 1 and 440, noise 0 and 0.1: 160 cases, worst error 0.283 BPM
the refinement still moves the answer off its own integer lag by more than 0.4 BPM on all seven pinned fixtures
single click at 3.0 s: firstBeatFrame 12236 at 44100 Hz and 12416 at 48000 Hz
20 s burst clicks at 131.5, 137, 142.5, 153.5 BPM, both rates: beat within 20 ms of the grid
refusals: silence, a constant 0.5, boundary-1 frames, sampleRate 0 / 1 / 200 / negative, a null buffer with 0 frames
the shortest accepted length (88320 / 96000 frames) still gives a result
```

### The bundled demos - rendered with the built app, read against the stored tempo
```
$ "$B/lmms" dump <project> | grep '<head'      # the truth, per project
Root84-Initialize.mmpz                      bpm="140"   Tempo automation patterns: 1
Skiessi/Skiessi-RandomProjectNumber14253.mmpz bpm="130" Tempo automation patterns: 2
Popsip-Electric Dancer.mmpz                 bpm="125"   Tempo automation patterns: 3
Jousboxx-BuzzerBeater.mmpz                  bpm="128"   Tempo automation patterns: 1
Skiessi/Skiessi-C64.mmpz                    bpm="127"   Tempo automation patterns: 1
CapDan/CapDan-ReggaetonTry.mmpz             bpm="180"   Tempo automation patterns: 1

$ "$B/lmms" render <project> -f wav -o out.wav     # all six rendered, exit status 0
```
Each WAV is 16-bit PCM stereo at 44100 Hz (`16102656`, `3989248`, `4233472`, `9922304`, `1499904` and `3233792`
frames), read by a scratch probe (the real `estimateTempo`, compiled once against the base file and once against the
changed one - `<workspace>/scratch/wp1037/tempo_probe.cpp`, not committed):

| song | stored | base | changed | error of the changed answer |
|---|---|---|---|---|
| `Root84-Initialize.mmpz` | 140 | 198.768029 conf 0.337580 | **139.457010 conf 0.668875** | 0.543 |
| `Skiessi-RandomProjectNumber14253.mmpz` | 130 | 186.024455 conf 0.352243 | **130.343748 conf 0.501615** | 0.344 |
| `Popsip-Electric Dancer.mmpz` | 125 | 166.163693 conf 0.418257 | **124.975430 conf 0.419220** | 0.025 |
| `Jousboxx-BuzzerBeater.mmpz` | 128 | 135.200974 conf 0.290395 | **127.780462 conf 0.552159** | 0.220 |
| `Skiessi-C64.mmpz` | 127 | 127.020313 conf 0.409860 | 127.020313 conf 0.409860 (identical) | 0.020 |
| `CapDan-ReggaetonTry.mmpz` | 180 | 179.982747 conf 0.433500 | 179.982747 conf 0.433500 (identical) | 0.017 |

All six are inside 1 BPM of the stored tempo; the four the change is supposed to fix are fixed, and the two that were
already right answer bit for bit as they did before. `Root84-Initialize` shows rule B exactly as the task describes -
the base sat at `lagMin`'s own 198.768 with confidence 0.337 and now reads 139.457 at 0.669. The last digits differ
from the task's reference (130.343748 vs 130.354, 0.501615 vs 0.504) by the run-to-run render variation the task file
warns about; `Popsip-Electric Dancer` and `Skiessi-RandomProjectNumber14253` carry several Tempo automation patterns,
so their `<head bpm>` is only the starting tempo and they are asserted at the 1 BPM level only.

### Kept to the package
- Only the two files of "Files" plus this task file are staged: `git show --stat` of the commit lists three paths.
- No CLI, no GUI, no engine, no `include/EstimateTempo.h` change, no new dependency, no test that reads a file: the
  two drivers used for the real-song and before/after measurements are scratch tools outside the repo
  (`<workspace>/scratch/wp1037/`), deliberately not committed.
- The 60..200 BPM range, the window/hop sizes, the octave band value, the confidence formula and the beat comb are
  untouched, and the diff shows it.

### Notes for the reviewer
- Nothing outside this package had to change, so there is no `PROPOSE:` note.
- One small thing worth knowing: with rule B a buffer whose correlation only ever falls across the range can now have
  *no* competitor at all (the old code argued that the largest in-range lag is always a local maximum - that argument
  only holds inside the range). The spec's "with no competing lag at all, the answer is `lagMin`" covers it, which is
  also what keeps the confidence-0 fixtures at exactly the lagMin tempo; the code comment now says that instead of the
  old "such a lag always exists".
