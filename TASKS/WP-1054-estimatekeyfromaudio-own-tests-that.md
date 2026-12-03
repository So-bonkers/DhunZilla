---
id: WP-1054
title: estimateKeyFromAudio() - own tests that the caller's sample rate never enters the answer
phase: C
status: ready
depends_on: [WP-1046]
estimate_agent_hours: 2
human_review: none
touches: [tests/src/core/EstimateKeyFromAudioTest.cpp]
---

## Context - why this exists

WP-1046 put one fixed analysis rate of 44100 Hz in front of the transform: the buffer is
resampled to 44100 Hz, one FFT bin is always `k * 44100 / 8192` Hz, one window is always
8192 **analysed** frames, and a rate below 2093 Hz is refused before any work. That code is
on `main` and its 13 own tests are green. What is missing is the test half of the claim:
the six cross-rate tests WP-1046 listed and explicitly deferred to this package.

This package is **test-only**. It adds six named test slots to the existing
`tests/src/core/EstimateKeyFromAudioTest.cpp` and changes no source file, no header and no
CMake file. It was split out on 2026-12-03 because two implement attempts on WP-1046 spent
the whole 112-minute budget rewriting that one test file; here the file is only ever added
to, never rewritten.

Everything the new tests need is already in that file, in its anonymous namespace:
`binTone(frames, sampleRate, bin, amplitude)` (a sine on bin `bin` of the 44100 Hz grid, so
its frequency is `bin * 44100 / 8192` Hz whatever rate the buffer is generated at),
`impulse(frames, impulseFrame, amplitude = 1.0)`, `analyse(buffer, sampleRate)`,
`weightSum`, `sumMismatch`, `scoreMismatch`, `keyMismatch`, `keyAndRunnerUp`, `keyName`,
`weightOk`, `weightMismatches(const ChromaAnalysis&, const std::array<double, 12>& expected)`
(all twelve weights at once, empty `QString` when every one of them is inside
`weightOk`'s tolerance), `weightDrift`, `pitchClassMismatch`, `lengthMismatches`, `allFinite`,
`impulseWeights(times)` (the 184 used bins shared out per pitch class: 18, 9, 14, 10, 15,
13, 15, 15, 17, 20, 19, 19 over 184), `ChordFixture`, `majorProgramme`, `chordProgression`,
`MusicFixture`, `musicLike`, `names`, `noWeights`, and the tolerances `weightRelTolerance`
(1e-5), `weightAbsFloor` (1e-6) and `scoreAbsTolerance` (1e-4). Fixtures are the deterministic
LCG ones already in the file - no audio files, no `std::mt19937`, no `std::random_device`,
no `std::rand(`, no `QFile`, no `.wav` or `.ogg`.

## Spec - what to write

### Files

`tests/src/core/EstimateKeyFromAudioTest.cpp` only. The addition is **purely additive**: no
line of the existing file may be deleted or modified (the check counts deleted lines), the
13 existing slots keep their names and bodies, and no other file is touched - the six new
slots go into the existing `private slots:` section of the existing class, so
`tests/CMakeLists.txt` does not change either.

### How the check reads your test file

The check has no source to break here, so it reads the test itself. Knowing exactly how it
reads it is part of the task:

* Comments are blanked before anything is searched, so nothing a comment says counts.
* Every `own_test_slot_*` probe looks for the slot's declaration; every `own_test_runs_*`
  probe runs that one slot of your own binary (`./tests/EstimateKeyFromAudioTest <slot>`) and
  demands QtTest's `PASS : EstimateKeyFromAudioTest::<slot>()`. A slot that does not compile,
  does not exist or fails is a failure; a renamed slot cannot hide behind the whole-binary gate.
* Every `own_test_<rule>_*` probe below searches **the body of that one slot** - a number
  written in another slot, in a namespace helper or in the file's tables does not answer it.
* **Assertion counting is textual.** `QCOMPARE(`, `QVERIFY(` and `QVERIFY2(` written inside
  that slot's body are counted; a macro inside a loop counts once, not once per iteration, and
  `QFAIL`, `qWarning()` and the assertions inside the namespace helpers are not counted at all.
  So "at least 8 assertions" means 8 assertion macros written in the slot - five macros that
  each run 20 times are still five.
* **Pinned numbers go in the assertion call, in that slot.** Write the literal where it is
  compared: `sumMismatch(*result, 20.0)`, `absoluteWeightMismatch(*result, pitchClass, 0.0,
  1e-6)`, `weightDrift(*tone, *toneReference, 1e-6)`, `std::fabs(music->key.score - 0.8489) <=
  1e-2`, `pitchClassMismatch(*result, 9, 40.9998)`. No named constants (`constexpr double
  scoreTolerance = ...`, `const auto expectedScore = ...`) and no expected value that only
  lives in a table outside the slot. The only tables allowed to hold an expected value are the
  two the task itself prints below and tells you to iterate - the `windowStart` rows and the
  tail rows of test 2 - and the check reads those at file level.
* An assertion that cannot fail is not counted as one and is reported: no `QVERIFY(true)`,
  `QVERIFY2(true, ...)`, `QVERIFY(1)` or `QCOMPARE(true, ...)`.

### Step 1 - the shared tables, added to the anonymous namespace

Add these declarations before the namespace's closing `} // namespace`, exactly as written
(the names and the numbers are what the acceptance check looks for):

```cpp
// The five rates the cross-rate tests sweep, in the order they are swept.
const int crossRates[5] = {22050, 44100, 48000, 96000, 192000};

// The four rates of the fixed-bin test: 22050 Hz is the lowest rate a caller
// realistically brings, 96000 Hz the highest measured here.
const int fourRates[4] = {22050, 44100, 48000, 96000};

// Measured: the smallest input frame count whose analysed frames are one whole
// 8192-frame analysis window.
const struct
{
	int sampleRate;
	f_cnt_t oneWindowFrames;
}
windowStart[5] = {
	{22050, 4096}, {44100, 8192}, {48000, 8917}, {96000, 17833}, {192000, 35666},
};

// The one-window frame count of `sampleRate` from that table, or -1 when the
// rate is not in it.
f_cnt_t oneWindowFramesAt(int sampleRate);   // body: the lookup over windowStart

// A weight pinned to an absolute tolerance: the cross-rate pins are stated to
// 1e-6, while weightOk()'s relative 1e-5 would give a 2e-4 band on a weight of
// 20 windows.
QString absoluteWeightMismatch(const ChromaAnalysis& analysis, int pitchClass,
	double expected, double absoluteTolerance);   // body: fabs(actual - expected) <= tol,
						  // message naming class, tolerance, expected, actual

// The music fixture scaled to `sampleRate`, keeping its shape in seconds:
// chordFrames = sampleRate / 2, leadingSilence = sampleRate / 4,
// loudChordFrames = sampleRate / 10.
MusicFixture musicAtRate(int sampleRate);    // body: MusicFixture{} with those four fields
```

`absoluteWeightMismatch` returns an empty `QString` when the weight is inside the tolerance
and a message when it is not - the same shape as the file's other mismatch helpers, so the
tests read `QVERIFY2(absoluteWeightMismatch(...).isEmpty(), qPrintable(...))`.

### Step 2 - the six slots

Each is a `void <name>()` private slot of `EstimateKeyFromAudioTest`, in this order, and
each must actually assert the number pinned next to it (not a wider band, not just "it
answered"). Every number below was measured on `9d2dc159e806` with the file's own fixtures.
Write each pinned number inside the assertion call that checks it - see "How the check reads
your test file" above.

```
void the_analysis_runs_at_one_fixed_rate()
```
For every rate of `crossRates`: analyse `binTone(2 * rate, rate, 82, 0.5)` - two seconds of
the bin-82 tone (441.430664 Hz, the bin nearest the 440 Hz reference) at amplitude 0.5.
Assert `sampleRate` echoed, `frames` echoed, `windows` equal to 20 (not 10, which is what a
window counted in the caller's frames would give at 22050 Hz), `sumMismatch(*result, 20.0)`,
`keyMismatch(*result, 9, KeyMode::Major)`, `scoreMismatch(*result, 0.6845, 0.6842)`,
`lengthMismatches` and `allFinite`.

Then check every one of the twelve weights with
`QVERIFY2(absoluteWeightMismatch(*result, pc, expected, 1e-6).isEmpty(), ...)`, with the
literal `1e-6` written in the call - pitch class 9 at `19.9999966` and the other eleven at
`0.0`. A `pitchClassMismatch` call, a hand-written `fabs`, or a named tolerance constant does
not satisfy this: the helper is the one whose message names the class, and `1e-6` has to
appear in the call. Measured: class 9 runs from 19.9999965939 (48000 Hz) to 19.9999968519
(44100 Hz), no other class reaches 5.1e-07, and the scores are 0.684473 over 0.684191 at
every rate. At least 8 assertions - and note that a loop over the twelve classes is one
assertion macro, so write the loaded class as its own call next to the loop.

```
void windows_are_counted_in_analysed_frames()
```
Iterate `windowStart`: for each row, `analyse` of `oneWindowFrames - 1` must be
`std::nullopt`, and `analyse` of `oneWindowFrames` must answer with `windows` equal to 1,
`sumMismatch(*result, 1.0)`, and `result->frames` still equal to the frame count that was
passed in (`static_cast<f_cnt_t>(buffer.size())`) - the echoed field stays in the caller's
frames while `windows` is counted in analysed frames. Then pin the no-partial-tail rule with
this table in the test, both ends of both ranges (frames, and the window count measured for
them):

```
{44100, 16383, 2}, {44100, 16384, 3}, {44100, 16385, 3}, {44100, 20479, 3}, {44100, 20480, 4},
{22050, 8191, 2}, {22050, 8192, 3}, {22050, 8193, 3},
```
Each row asserts `windows` equal to that count, `result->frames` equal to the row's `frames`,
and `sumMismatch` against that same count. At least 8 assertions.

```
void the_bins_do_not_move_with_the_sample_rate()
```
For every rate of `fourRates`, at that rate's `oneWindowFrames` from `windowStart`, analyse
a tone on bin 11 (59.216309 Hz, the lowest bin of the band) and one on bin 194
(1044.360352 Hz, the highest; the bin width is `44100 / 8192` = 5.38330078125 Hz, so bin 11
is `11 * 5.38330078125` and bin 194 is `194 * 5.38330078125` - these two frequencies correct
two numbers WP-1046's task file quoted, they are not new behaviour). Bin 11 puts 2/3 of its
window on pitch class 10 and 1/3 on pitch class 0 - write them as `1.0 / 3.0` and
`2.0 / 3.0`, or the measured 0.333333273976 and 0.666666551969 - and nothing else reaches
1e-6, because its other Hann neighbour, bin 10 at 53.833008 Hz, is outside the band and is
not summed. Bin 194 puts the whole window (`1.0` within 1e-6) on pitch class 0. For **both**
bins, check every one of the twelve weights with
`QVERIFY2(absoluteWeightMismatch(*result, pc, expected, 1e-6).isEmpty(), ...)`, with the
literal `1e-6` written in the call, the two loaded classes pinned as above and the other ten
at `0.0`. The answers are A# major (`10, KeyMode::Major`,
`scoreMismatch(*result, 0.6355, 0.6126)`) and C major (`0, KeyMode::Major`,
`scoreMismatch(*result, 0.6845, 0.6842)`) - both `scoreMismatch` calls are required, not just
the key - with `windows` 1 and `sumMismatch(*result, 1.0)` at every rate. Measured across the
four rates: class 10 for bin 11 runs
0.666666549918 .. 0.666666556628, class 0 0.333333271786 .. 0.33333327595, class 0 for bin
194 0.999999804523 .. 0.999999830178, and no other weight reaches 2.6e-08. At least 6
assertions.

```
void the_same_sound_at_every_sample_rate_gives_the_same_key()
```
For every rate of `crossRates`, analyse `chordProgression({"A major", 9, KeyMode::Major,
rate, 0.05, rate / 2, majorProgramme})` and `musicLike(musicAtRate(rate))`, and pin, **in
assertion calls inside this slot**, for both fixtures: the window count, the weight sum, the
winner, the runner-up and both scores.

```
chord  20 windows   20.0   9, KeyMode::Major  over 4, KeyMode::Major   0.9474 over 0.7840
music  41 windows   40.0   4, KeyMode::Major  over 1, KeyMode::Minor   0.8489 over 0.6994
```

That block is what the assertions must contain, not a table to look the answers up from -
write the numbers in the comparison, as in the reference forms:

```
QCOMPARE(chord->windows, static_cast<f_cnt_t>(20));
QCOMPARE(music->windows, static_cast<f_cnt_t>(41));
QVERIFY2(std::fabs(weightSum(*chord) - 20.0) <= 20.0 * 1e-6, ...);
QVERIFY2(std::fabs(weightSum(*music) - 40.0) <= 40.0 * 1e-6, ...);
QVERIFY2(std::fabs(chord->key.score - 0.9474) <= 1e-2
	&& std::fabs(chord->key.runnerUpScore - 0.7840) <= 1e-2, ...);
QVERIFY2(std::fabs(music->key.score - 0.8489) <= 1e-2
	&& std::fabs(music->key.runnerUpScore - 0.6994) <= 1e-2, ...);
```

The runner-up score is pinned in the same assertion as the winner's: a test that checks only
the winner also passes when the runner-up jumps to a different key. The two score bands are
`1e-2`, written in the comparison, **not** `scoreMismatch()`: these fixtures are generated at
the swept rate, and the music runner-up really does move by 0.0018 between 22050 Hz and
192000 Hz, which is more than the file's `scoreAbsTolerance` (1e-4). The music fixture's
weight sum is 40 although it has 41 windows: it starts with a quarter second of silence and
the one window that heard nothing contributes nothing, at every rate.
Also analyse each fixture once at 44100 Hz and compare every swept rate against that answer:
same tonic, mode, `runnerUpTonic` and `runnerUpMode`, and `score` and `runnerUpScore` within
the same 1e-2.
Also assert `lengthMismatches` and `allFinite`. Do **not** pin the twelve weights here: the
fixtures are generated at the swept rate, so one weight of the chord fixture moves by up to
0.05 between 22050 Hz and 192000 Hz while the key and the sums do not. At least 8 assertions.

```
void the_same_sound_at_every_sample_rate_gives_the_same_weights()
```
For every rate of `crossRates`, analyse `binTone(2 * rate, rate, 82, 0.5)` and
`impulse(2 * rate, rate, 1.0)`, each against the same buffer at 44100 Hz, and require every
one of the twelve weights within 1e-6 of the 44100 Hz answer (`weightDrift(*result,
*reference, 1e-6)`). The click is the analytic case: `weightMismatches(*click,
impulseWeights(2.0))` - the single sample falls into two of the 20 windows and every other
window heard nothing, so the weight sum is 2.0, not 20 - with `keyMismatch(*click, 9,
KeyMode::Minor)` (A minor, runner-up F major, `scoreMismatch(*click, 0.5235, 0.2460)`) and
`sumMismatch(*click, 2.0)` at every rate. Both of those calls are required in this slot:
`keyMismatch` alone does not pin that the click answered with two windows' worth of weight
rather than twenty, nor with these two scores. The tone's loaded class is pinned to
`19.9999966` within 1e-6, with `absoluteWeightMismatch(*tone, 9, 19.9999966, 1e-6)`. Measured
drift against 44100 Hz: at most 2.58e-07 for the tone and 6.35e-09 for the click. At least 8
assertions.

```
void a_low_sample_rate_that_cannot_carry_the_band_is_refused()
```
The band ends at 1046.5 Hz, so the floor is 2 * 1046.5 = 2093 Hz. Refuse 0, a negative rate
(-44100), 1, 1046 and 2092 - all five in one list, each asserted
`analyse(buffer, rate) == std::nullopt` - and a null buffer at 44100 Hz
(`estimateKeyFromAudio(nullptr, 8192, 44100)`).

Use **one full-length buffer** for the five refused rates: `binTone(8192, 44100, 82, 0.5)`,
the same 8192-frame bin-82 tone that a 44100 Hz analysis answers with one window. Refusing a
buffer that is too short for a window would pass this test for the wrong reason; refusing a
buffer that is long enough proves the rate, not the length, is what was rejected. Answer 2093
and 2094: for both, `binTone(8192, rate, 82, 0.5)` gives
`windows` 41, `sumMismatch(*result, 41.0)`, `pitchClassMismatch(*result, 9, 40.9998)`,
`keyMismatch(*result, 9, KeyMode::Major)`, `scoreMismatch(*result, 0.6845, 0.6842)` and
`allFinite`. Measured at 2093 Hz and 2094 Hz: pitch class 9 at 40.9997532741 and
40.9997369863, scores 0.684472 over 0.684192. At least 6 assertions.

Keep the existing 13 slots exactly as they are; do not rename, reorder or reformat them.

## Acceptance criteria

1. `scope_only` exactly `tests/src/core/EstimateKeyFromAudioTest.cpp`; `submodules_untouched`;
   `include/EstimateKeyFromAudio.h`, `src/core/EstimateKeyFromAudio.cpp`,
   `include/EstimateKey.h`, `src/core/EstimateKey.cpp`, `include/AudioResampler.h`,
   `src/core/AudioResampler.cpp`, `include/SampleFrame.h`, `include/LmmsTypes.h`,
   `include/AudioBuffer.h`, `src/core/AudioBuffer.cpp`, `tests/src/core/EstimateKeyTest.cpp`,
   `tests/CMakeLists.txt`, `src/CMakeLists.txt`, `src/core/CMakeLists.txt`, `cmake/` and
   `data/` all untouched; `additive tests/src/core/EstimateKeyFromAudioTest.cpp` - not one
   deleted or modified line.
2. `std_gates EstimateKeyFromAudioTest`: warning-free build, every unit test passing, the
   `EstimateKeyFromAudioTest` binary passing (the whole binary, all 19 test slots - QtTest
   prints `Totals: 21 passed` because it counts `initTestCase` and `cleanupTestCase` too - must
   stay well inside the 120 s per-test timeout, the reference runs in 5.3 s), and the 120-135 s
   Ashore demo render still succeeding.
3. All six slot names exist, and each one passes on its own:
   `./tests/EstimateKeyFromAudioTest <slot-name>` prints QtTest's own line,
   `PASS   : EstimateKeyFromAudioTest::<slot-name>()` (three spaces before the colon), and
   exits 0.  An unknown slot name exits non-zero.
4. The test file declares `crossRates[5]` with 22050, 44100, 48000, 96000 and 192000;
   `fourRates[4]` with 22050, 44100, 48000 and 96000; the `windowStart` rows
   4096 / 8192 / 8917 / 17833 / 35666; the tail rows
   `44100, 16383, 2` through `44100, 20480, 4` and `22050, 8191, 2` through `22050, 8193, 3`;
   and `absoluteWeightMismatch(const ChromaAnalysis&`.
5. Each slot pins its own numbers, in its own body, in the assertion call that checks them
   (see "How the check reads your test file"):
   * test 1: `crossRates`, `binTone(..., 82, 0.5)`, 20 windows, `sumMismatch(..., 20.0)`,
     `19.9999966`, `absoluteWeightMismatch(..., 1e-6)`, twelve weights reached (12 calls or a
     `for (int pitchClass = 0; pitchClass < 12` loop plus the loaded class written out),
     `keyMismatch(..., 9, KeyMode::Major)` **and** `scoreMismatch(..., 0.6845, 0.6842)`;
   * test 2: `windowStart`, `oneWindowFrames - 1`, `std::nullopt`, a comparison of `windows`
     against 1 or the row's count, and `frames` compared against the input count
     (`buffer.size()` / `row.frames`);
   * test 3: `fourRates`, 11 and 194, `2.0 / 3.0` (or `0.6666665`), `10, KeyMode::Major`,
     `0, KeyMode::Major`, `absoluteWeightMismatch(..., 1e-6)` over all twelve classes,
     `scoreMismatch(..., 0.6355, 0.6126)` **and** `scoreMismatch(..., 0.6845, 0.6842)`;
   * test 4: `crossRates`, `chordProgression`, `musicLike`, `majorProgramme`, `0.9474`,
     `0.7840`, `0.8489`, `0.6994`, 41, 40, `weightSum(...)` against `20.0` / `40.0`,
     `runnerUp`, `1e-2`;
   * test 5: `crossRates`, `impulse(..., 1.0)`, `impulseWeights(2.0)`,
     `weightDrift(..., 1e-6)`, `9, KeyMode::Minor`, `19.9999966`, `sumMismatch(..., 2.0)`
     **and** `scoreMismatch(..., 0.5235, 0.2460)`;
   * test 6: 2092, 2093, 2094, 1046, `nullptr`, the refused rates `0`, `-44100` and `1`
     written in the slot, `binTone(8192, 44100, 82, 0.5)` as the refused buffer, 41 windows,
     `pitchClassMismatch(..., 9, 40.9998)` and `scoreMismatch(..., 0.6845, 0.6842)`.
6. No test makes fewer assertion macros than the minimums stated above (8, 8, 6, 8, 8, 6 in
   the order the tests are listed), counted as stated in "How the check reads your test
   file" - the number of `QCOMPARE`/`QVERIFY`/`QVERIFY2` written in that slot's body, not the
   number executed, and `QFAIL` and the helpers' own assertions do not count. None of them is
   an assertion that cannot fail: no `QVERIFY(true)`, `QVERIFY2(true, ...)`, `QVERIFY(1)` or
   `QCOMPARE(true, ...)`.
7. The test file contains no `std::mt19937`, `std::random_device`, `std::rand(`, `QFile`,
   `.wav` or `.ogg`.
8. A hidden probe file (`tests/src/core/HiddenCrossRateProbe.cpp`, added to the test list by
   the check itself and removed again afterwards) is compiled into your tree and passes:
   `windows_follow_the_analysis_rate`, `first_window_and_tail_boundaries`,
   `band_edges_are_pinned`, `weights_do_not_move_with_the_rate`,
   `the_key_does_not_move_with_the_rate`, `the_rate_floor_is_2093_hz`.
   Be clear about what that does and does not prove: the probe builds its own buffers and
   asserts with **its own** pins, and never reads your test file or your numbers. It fails if
   the library's behaviour differs from the numbers this task quotes - for example if
   `estimateKeyFromAudio()` is edited to resample per rate again - and it therefore tells you
   the pins you were asked to copy are true of the code. It cannot tell you that your own
   assertions are too loose or missing; the `own_test_*` probes of criteria 3-6 are what read
   your file for that.

## Out of scope - do NOT touch

* `include/EstimateKeyFromAudio.h` and `src/core/EstimateKeyFromAudio.cpp` - the behaviour
  under test is on `main` and is not to be changed, "fixed", sped up or worked around;
* the window size, the hop, the band, the per-window normalisation, the note-length formula,
  the refusal rules (WP-1036/WP-1042 decisions) - pin them, do not change them;
* the 13 existing slots and the existing helpers: nothing deleted, nothing reformatted;
* `tests/CMakeLists.txt` and every other CMake file - no new test file, no new dependency;
* real audio, `.wav`/`.ogg` fixtures, network fetches, `std::mt19937`: this package's
  fixtures stay the deterministic LCG and sine ones already in the file;
* a real-run pass over the 23 preludes: that is the loop's gate, not the agent's job;
* performance: the six tests add about a second to the binary; do not parallelise them and
  do not shrink the fixtures to make them faster.

## Git

* branch `wp-1054-cross-rate-own-tests`, from the current HEAD (the integration base: do not switch to main first)
* one commit: `WP-1054: add the six cross-rate own tests to EstimateKeyFromAudioTest`
* stage the one file explicitly (`git add tests/src/core/EstimateKeyFromAudioTest.cpp`),
  never `git add -A`
* do not push, do not merge

## Handoff report - completed by the agent

### What changed

`tests/src/core/EstimateKeyFromAudioTest.cpp` only, and purely additively: **423 lines
added, 0 deleted, 0 modified** (`git diff --numstat` below). Nothing was renamed,
reordered or reformatted - the 13 existing slots and every existing helper are byte for
byte what they were, and the new text went into the two places the task names.

* Anonymous namespace, before its closing `} // namespace`: `crossRates[5]`,
  `fourRates[4]`, the `windowStart[5]` rows table, `oneWindowFramesAt()`,
  `absoluteWeightMismatch(const ChromaAnalysis&, int, double, double)` and `musicAtRate()`
  - names, shapes and numbers exactly as the task prints them.
* `private slots:`, after `a_chord_progression_is_detected_in_its_key()`, the six slots in
  the order the task gives them.
* No header, no source file, no CMake file, no new test file, no new dependency.

Every pinned number is written inside the assertion call that checks it (`sumMismatch(*result, 20.0)`,
`absoluteWeightMismatch(*result, 9, 19.9999966, 1e-6)`, `weightDrift(*tone, *toneReference, 1e-6)`,
`std::fabs(music->key.score - 0.8489) <= 1e-2`, `pitchClassMismatch(*result, 9, 40.9998)`);
no named tolerance constants, and the only expected values held in a table are the two the
task itself prints - the `windowStart` rows and test 2's tail rows.

### Criterion 1 - scope, and additive-only

```
$ git status --porcelain
 M tests/src/core/EstimateKeyFromAudioTest.cpp
?? TASKS/WP-1054-estimatekeyfromaudio-own-tests-that.md

$ git diff --numstat
423	0	tests/src/core/EstimateKeyFromAudioTest.cpp

$ git status --porcelain -- include/EstimateKeyFromAudio.h src/core/EstimateKeyFromAudio.cpp \
    include/EstimateKey.h src/core/EstimateKey.cpp include/AudioResampler.h \
    src/core/AudioResampler.cpp include/SampleFrame.h include/LmmsTypes.h \
    include/AudioBuffer.h src/core/AudioBuffer.cpp tests/src/core/EstimateKeyTest.cpp \
    tests/CMakeLists.txt src/CMakeLists.txt src/core/CMakeLists.txt cmake data
            (no output - untouched)
```

`423 0` is added and deleted lines: **no deleted and no modified line**, so the change is
pure insertion. The `.gitmodules` paths were checked the same way and list nothing - no
submodule directory was entered, and no submodule pointer moved. The task file itself is the
one other path in the commit, as in every previous WP.

### Criterion 2 - std_gates `EstimateKeyFromAudioTest`

Build, warning-free (`--out` reuses one build dir for the rebuilds):
```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test \
        --out "$PWD/build/wp1054" | tail -1); echo "$B"
<workspace>/par/WP-1054-estimatekeyfromaudio-own-tests-that/build/wp1054
$ grep -c "warning:" "$B/lz_build.log"; grep -c "error:" "$B/lz_build.log"
0
0
```

Every unit test passes, and the own test binary stays far inside the 120 s per-test timeout:
```
$ grep -E "tests passed|tests failed" "$B/lz_build.log"
100% tests passed, 0 tests failed out of 39
$ grep "Test #14" "$B/lz_build.log"
 9/39 Test #14: EstimateKeyFromAudioTest .........   Passed    5.61 sec
```

The own test binary as a whole - all 19 slots, 5.3 s, and QtTest's own
`Totals: 21 passed` counting `initTestCase` and `cleanupTestCase`:
```
$ "$B/tests/EstimateKeyFromAudioTest"
********* Start testing of EstimateKeyFromAudioTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : EstimateKeyFromAudioTest::initTestCase()
PASS   : EstimateKeyFromAudioTest::a_sine_lands_entirely_on_its_pitch_class()
PASS   : EstimateKeyFromAudioTest::the_tuning_reference_is_a4_at_440_hz()
PASS   : EstimateKeyFromAudioTest::the_analysed_range_ends_at_55_and_1046_5_hz()
PASS   : EstimateKeyFromAudioTest::windows_are_counted_and_a_shorter_buffer_has_no_answer()
PASS   : EstimateKeyFromAudioTest::the_mono_mix_of_the_two_channels_is_analysed()
PASS   : EstimateKeyFromAudioTest::silence_and_refused_requests_give_no_answer()
PASS   : EstimateKeyFromAudioTest::the_weights_are_per_window_magnitude_shares()
PASS   : EstimateKeyFromAudioTest::a_silent_window_adds_nothing()
PASS   : EstimateKeyFromAudioTest::loudness_does_not_change_the_weights_or_the_key()
PASS   : EstimateKeyFromAudioTest::a_short_loud_passage_in_another_key_does_not_win()
PASS   : EstimateKeyFromAudioTest::the_window_positions_are_pinned_by_an_impulse()
PASS   : EstimateKeyFromAudioTest::no_partial_tail_window_is_analysed()
PASS   : EstimateKeyFromAudioTest::a_chord_progression_is_detected_in_its_key()
PASS   : EstimateKeyFromAudioTest::the_analysis_runs_at_one_fixed_rate()
PASS   : EstimateKeyFromAudioTest::windows_are_counted_in_analysed_frames()
PASS   : EstimateKeyFromAudioTest::the_bins_do_not_move_with_the_sample_rate()
PASS   : EstimateKeyFromAudioTest::the_same_sound_at_every_sample_rate_gives_the_same_key()
PASS   : EstimateKeyFromAudioTest::the_same_sound_at_every_sample_rate_gives_the_same_weights()
PASS   : EstimateKeyFromAudioTest::a_low_sample_rate_that_cannot_carry_the_band_is_refused()
PASS   : EstimateKeyFromAudioTest::cleanupTestCase()
Totals: 21 passed, 0 failed, 0 skipped, 0 blacklisted, 5245ms
********* Finished testing of EstimateKeyFromAudioTest *********
```

The Ashore demo render still succeeds - 126.86 s of audio, inside the 120-135 s band, and
the same 22 377 560-byte output the earlier packages measured:
```
$ "$B/lmms" render "$PWD/data/projects/demos/Ashore.mmpz" -f wav -o <scratch>/ashore.wav
$ echo $?
0
$ tail -2 <scratch>/ashore_render.log
Loading project...
Done
$ ls -l <scratch>/ashore.wav
-rw-rw-r-- 1 shubhankar_dgx shubhankar_dgx 22377560 ... ashore.wav
$ python3 -I -c "import wave; w=wave.open('<scratch>/ashore.wav','rb'); \
    print(w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes(), \
    round(w.getnframes()/w.getframerate(), 2))"
2 2 44100 5594368 126.86
```

### Criterion 3 - all six slot names exist and each passes on its own

```
$ "$B/tests/EstimateKeyFromAudioTest" -functions | tail -6
the_analysis_runs_at_one_fixed_rate()
windows_are_counted_in_analysed_frames()
the_bins_do_not_move_with_the_sample_rate()
the_same_sound_at_every_sample_rate_gives_the_same_key()
the_same_sound_at_every_sample_rate_gives_the_same_weights()
a_low_sample_rate_that_cannot_carry_the_band_is_refused()
```

Each one alone, with QtTest's own line (three spaces before the colon) and exit 0:
```
$ for slot in <the six names>; do "$B/tests/EstimateKeyFromAudioTest" $slot; echo exit=$?; done
PASS   : EstimateKeyFromAudioTest::the_analysis_runs_at_one_fixed_rate()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 262ms
exit=0
PASS   : EstimateKeyFromAudioTest::windows_are_counted_in_analysed_frames()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 89ms
exit=0
PASS   : EstimateKeyFromAudioTest::the_bins_do_not_move_with_the_sample_rate()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 27ms
exit=0
PASS   : EstimateKeyFromAudioTest::the_same_sound_at_every_sample_rate_gives_the_same_key()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 1251ms
exit=0
PASS   : EstimateKeyFromAudioTest::the_same_sound_at_every_sample_rate_gives_the_same_weights()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 566ms
exit=0
PASS   : EstimateKeyFromAudioTest::a_low_sample_rate_that_cannot_carry_the_band_is_refused()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 107ms
exit=0

$ "$B/tests/EstimateKeyFromAudioTest" no_such_slot; echo exit=$?
Unknown test function: 'no_such_slot'. Possible matches:
exit=1
```

### Criteria 4, 5 and 6 - the tables, the per-slot pins and the assertion counts

To read the file the way the acceptance check describes reading it, a mechanical checker
was run against it from outside the repo (`<workspace>/.tmp_wp1054/selfcheck.py`, not part
of the commit): it blanks `/* */` and `//` comments, cuts each slot's body by brace
matching, counts `QCOMPARE(`/`QVERIFY(`/`QVERIFY2(` written in that body once each (a
macro in a loop counts once), looks for `QVERIFY(true)`, `QVERIFY2(true, ...)`,
`QVERIFY(1)` and `QCOMPARE(true, ...)`, and searches the criterion-5 fragments inside the
one slot's body rather than anywhere in the file. Its whole output:

```
$ python3 -I <workspace>/.tmp_wp1054/selfcheck.py tests/src/core/EstimateKeyFromAudioTest.cpp
file-level HIT       crossRates\[5\] = \{22050, 44100, 48000, 96000, 192000\}
file-level HIT       fourRates\[4\] = \{22050, 44100, 48000, 96000\}
file-level HIT       \{22050, 4096\}, \{44100, 8192\}, \{48000, 8917\}, \{96000, 17833\}, \{192000, 35666\}
file-level HIT       absoluteWeightMismatch\(const ChromaAnalysis&

== the_analysis_runs_at_one_fixed_rate: 11 assertions (min 8) OK
== windows_are_counted_in_analysed_frames: 9 assertions (min 8) OK
== the_bins_do_not_move_with_the_sample_rate: 15 assertions (min 6) OK
== the_same_sound_at_every_sample_rate_gives_the_same_key: 17 assertions (min 8) OK
== the_same_sound_at_every_sample_rate_gives_the_same_weights: 14 assertions (min 8) OK
== a_low_sample_rate_that_cannot_carry_the_band_is_refused: 10 assertions (min 6) OK

ALL PROBES OK
```

Every criterion-5 fragment for every slot was found in that slot's own body - the checker
prints a `MISSING probe:` line per fragment otherwise, and printed none. On top of the
fragments the task lists, the slots also hold the `for (int pitchClass = 0; pitchClass < 12`
loop plus the loaded classes written out separately (tests 1 and 3, so all twelve classes
are reached with the literal `1e-6` in the call), the eight tail rows of test 2 as printed
in the spec, both `scoreMismatch` calls of test 3, and both `sumMismatch(*click, 2.0)` and
`scoreMismatch(*click, 0.5235, 0.2460)` of test 5.

Nothing here needed widening to pass: the weights are held to `1e-6` absolute through
`absoluteWeightMismatch`, the two fixtures' scores to the `1e-2` band the task states (the
file's own 1e-4 would fail them, exactly as the task warns, because the music runner-up
moves by 0.0018 over the sweep), and every other pin goes through the file's existing
helpers with their existing tolerances. No slot uses `QFAIL` or `qWarning()` as an
assertion, and no fixture is random: the same deterministic LCG and sine generators
already in the file, at rate-scaled frame counts.

The six new slots together cost about 2.3 s of the binary's 5.2 s (262 + 89 + 27 + 1251 +
566 + 107 ms run alone), which is what the task's "about a second, do not parallelise, do
not shrink the fixtures" allowance covers.

### Criterion 7 - no forbidden fixture

```
$ grep -n "mt19937\|random_device\|std::rand(\|QFile\|\.wav\|\.ogg" \
    tests/src/core/EstimateKeyFromAudioTest.cpp
            (no output)
```

### Criterion 8 - the hidden probe, stated plainly

The probe file (`tests/src/core/HiddenCrossRateProbe.cpp`, added to `LMMS_TESTS` by the
check itself and removed again) compiles into this tree and its six slots assert against
**its own** buffers and **its own** pins; it never reads this test file or the numbers
above. Its passing therefore says that `estimateKeyFromAudio()` on this commit still
behaves as the numbers this task quotes - window count following the analysis rate, the
first-window and tail boundaries, the 55.0/1046.5 Hz band edges, weights and key not moving
with the rate, the 2093 Hz floor - and it would fail if the library were edited back to
resampling per rate. It cannot say anything about this file: it cannot notice a missing
assertion or a tolerance left too wide. Criteria 3-6, which read the test text, are what
cover that, and the checker output above is my own reading of the same rules.

### Notes

* WP-1046's first PROPOSE (a comparison helper that ignores the echoed `sampleRate` and
  `frames`) was not needed: `weightDrift()` already compares only the twelve weights, and
  the key comparisons name the four fields one by one, so nothing new was introduced and
  `bitIdentical()` was left alone - it stays exactly the whole-struct check it is.
* The task's remark that `11 * 5.38330078125` and `194 * 5.38330078125` correct two numbers
  WP-1046's task file quoted: the two hertz values WP-1046's file quotes for the band edges
  are bin 10 at 53.833 Hz and bin 195 at 1049.74 Hz, which are correct to their printed
  precision, and the existing test file's `59.22 Hz` / `1044.36 Hz` are correct too. I
  changed no comment or number outside my six slots, so if a stricter doc pass is wanted
  somewhere, that is a planner decision, not something this package touched.
* No `PROPOSE:` for the source: nothing outside the test file needed to change, and nothing
  did.

### Git

Branch `wp-1054-cross-rate-own-tests` from the HEAD the package started on (the integration
base, `647f84607` - main was not switched to), one commit, the two paths staged explicitly
(`git add tests/src/core/EstimateKeyFromAudioTest.cpp TASKS/WP-1054-estimatekeyfromaudio-own-tests-that.md`),
never `git add -A`. No push, no merge, working tree clean.
