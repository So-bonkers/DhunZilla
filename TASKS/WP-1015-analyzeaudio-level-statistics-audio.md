---
id: WP-1015
title: analyzeSamples() / analyzeSampleFile() - peak, RMS, DC offset, clipping and silence statistics of audio
phase: C
status: ready
depends_on: []
estimate_agent_hours: 2
human_review: none
touches: [include/AudioAnalysis.h, src/core/AudioAnalysis.cpp, src/core/CMakeLists.txt, tests/src/core/AudioAnalysisTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §4b ("Read the session"): before the copilot or the mix assistant can answer *"what's
clipping?"* or *"is this track too quiet?"* - the phase C exit check - something has to turn a track's audio into
numbers. §5 ("Keep: analysis/loudness CLIs as scoring tools") says the same numbers are the scoring tool the
assistant calls. This package is that scorer, and only that: one core function over a decoded file and one over a
raw float buffer. Nothing consumes it yet - no CLI, no GUI, no panel, no LLM call. Later packages put the
spectrum, the masking estimate and the copilot panel on top of it.

Existing code this package reuses (read it first, do not reimplement it): `SampleDecoder`
(`include/SampleDecoder.h`, `src/core/SampleDecoder.cpp`) - `SampleDecoder::decode( const QString& )` returns
`std::optional<Result>` where `Result` holds `std::vector<SampleFrame> data` and `int sampleRate`;
`SampleFrame` (`include/SampleFrame.h` - a stereo pair of `sample_t`, which is `float`, indexed `operator[](0)` =
left, `operator[](1)` = right); `f_cnt_t` / `ch_cnt_t` / `DEFAULT_CHANNELS` (`include/LmmsTypes.h`); the test
set-up of `tests/src/core/AudioBufferTest.cpp` (`Engine::init(true)` in `initTestCase`, `Engine::destroy()` in
`cleanupTestCase`).

What actually exists on `main` (measured by running it - verify against the code yourself, do not take this file's
word for it):
- `SampleDecoder::decode` tries sndfile, then Ogg Vorbis, then the DrumSynth fallback, in that order. Mono input
  is up-mixed: **both** channels of the result hold the same value. Input with more than two channels keeps its
  **first two** - the rest are dropped.
- The sample rate in the result is the file's own rate (`Result::sampleRate`), not the engine's. `decode` still
  needs an initialized engine (`Engine::init(true)`) because the DrumSynth fallback reads
  `Engine::audioEngine()->outputSampleRate()`; without an engine, decoding something it cannot read crashes.
- A file that cannot be read or decoded gives `std::nullopt`: measured for a missing path, an empty path, a
  directory, a text file, a zero-byte file and a file with a RIFF header but no data. A WAV with a valid header and
  **zero frames** is *not* an error - it decodes successfully with `data.size() == 0`. A relative path is resolved
  against the current working directory (chdir is allowed; it is what a CLI does).
- 16-bit PCM is scaled by 1/32768, so the loudest 16-bit sample the decoder can produce is 0.999969482421875 -
  **never** 1.0. Clipping in a 16-bit file therefore needs the negative end (-32768 = -1.0). A 32-bit float file
  passes its values through unchanged, so values above 1.0 do reach the analysis. `data/samples/shapes/micro.wav`
  is mono 16-bit at 44100 Hz, 372 frames, peak 0.999969482421875: no clipping, whatever the threshold.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/AudioAnalysis.h` (new) - the two structs and the two functions below, in `namespace lmms`, include guard
  `LMMS_AUDIO_ANALYSIS_H`, GPL header like `include/StemBundle.h`. Include `"LmmsTypes.h"`, `"SampleFrame.h"`,
  `"lmms_constants.h"`, `"lmms_export.h"`, `<QString>`, `<array>` and `<optional>` - those are all the header
  itself needs (`<array>` for the channel array: do not rely on `SampleFrame.h` pulling it in).
- `src/core/AudioAnalysis.cpp` (new) - the implementation. No GUI header may be included here.
- `src/core/CMakeLists.txt` - ONE added line `	core/AudioAnalysis.cpp`, keeping that list in its existing sorted
  order. Add nothing else, change nothing else.
- `tests/src/core/AudioAnalysisTest.cpp` (new) - QtTest class `AudioAnalysisTest`,
  `QTEST_GUILESS_MAIN( AudioAnalysisTest )`.
- `tests/CMakeLists.txt` - ONE added line `	src/core/AudioAnalysisTest.cpp`, keeping that list in its existing
  sorted order.
(+ `TASKS/WP-1015-analyzeaudio-level-statistics-audio.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {

struct ChannelLevels
{
	double peak = 0;                    // largest abs(sample)
	double rms = 0;                     // sqrt(mean(sample * sample))
	double dcOffset = 0;                // mean(sample)
	f_cnt_t clippedSamples = 0;         // samples with abs(sample) >= 1.0
	f_cnt_t longestClippedRun = 0;      // longest run of consecutive clipped samples
	f_cnt_t leadingSilentFrames = 0;    // silent samples counted from the first frame
	f_cnt_t trailingSilentFrames = 0;   // silent samples counted from the last frame
};

struct AudioLevels
{
	int sampleRate = 0;
	f_cnt_t frames = 0;
	double duration = 0;                        // frames / sampleRate, in seconds
	std::array<ChannelLevels, DEFAULT_CHANNELS> channels;   // [0] left, [1] right
};

LMMS_EXPORT AudioLevels analyzeSamples( const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate, double silenceThreshold );

LMMS_EXPORT std::optional<AudioLevels> analyzeSampleFile( const QString& filePath,
	double silenceThreshold );

}
```
Both structs are plain data: every member above, with those exact names and types, and no others. Every default is 0 as written
(a default-constructed result is all zeros). Every field of
both structs is filled - there is no "computed on demand" in this package. `analyzeSampleFile` needs an
initialized engine (`Engine::init(true)`) because the decoder does; that is the only engine dependence. The
statistics are returned, never printed: no output stream (`cout`, `cerr`, `clog`, `stdout`, `stderr`, `printf`,
`fprintf`, `puts`, `fputs`) and no logging (`qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`, `qCDebug`, `qCInfo`,
`qCWarning`, `qCCritical`), in either function (code only: naming one in a comment is fine) - a caller that wants a report prints it, not this code.

### The numbers (normative definitions - all of them are per channel, over `frames` frames)
- A sample of channel `c` of frame `f` is `buffer[f][c]`. Nothing is clamped, rescaled, filtered or otherwise
  modified before measuring: the buffer is only read. (Widening the `sample_t` to `double` for the arithmetic
  changes no value - see Precision below.)
- `peak` - the largest `abs(sample)`, or 0 when there are no samples.
- `rms` - `sqrt(mean(sample * sample))`, i.e. the root mean square of the samples themselves (not of their
  absolute values), or 0 when there are no samples.
- `dcOffset` - `mean(sample)`, **signed**: the mean, not the mean of absolute values, so a signal biased downwards
  reports a negative DC offset. 0 when there are no samples.
- `clippedSamples` - how many samples have `abs(sample) >= 1.0`. **At least** 1.0: a sample of exactly 1.0 counts,
  and `0.999999` does not. A value above 1.0 (a float file) counts once, and counts with its full magnitude in
  `peak`.
- `longestClippedRun` - the length of the longest run of consecutive clipped samples in that channel: consecutive
  **in the same channel** (a clipped left sample and a clipped right sample in the same frame are two runs of one,
  not a run of two), 0 when nothing is clipped, and a run that reaches the first or the last frame is not cut short.
  It is the **longest** run anywhere in the channel, not the last one: a channel holding `1, 1, 1, 0, 1, 0` has 4
  clipped samples and a longest run of 3, not 1. Together with the sentence above this means the running maximum,
  taken at every clipped sample - a run that ends the buffer has to be counted, and a short run that comes after a
  long one must not replace it.
- `leadingSilentFrames` / `trailingSilentFrames` - how many samples at that end are **silent**, where a sample is
  silent when `abs(sample) < silenceThreshold`. Compare in `double`: `std::fabs( double( sample ) ) <
  silenceThreshold`; never narrow the threshold to `float` (the sample `0.9f` is silent at the threshold `0.9`, because
  `double( 0.9f ) < 0.9`). Strictly below: a sample exactly at the threshold is **not**
  silent and stops the count. The count stops at the first non-silent sample, so it never skips over a loud sample
  to reach quieter ones. Both counts run over the same channel independently: they can overlap and add up to more
  than `frames`, and a channel that is silent throughout gives `frames` for **both** counts. A threshold of 0 or
  less makes nothing silent (not even a 0.0 sample), so both counts are 0.
- Non-finite samples (NaN, infinity) are out of scope: the result for them is unspecified.
- `duration` - `frames / sampleRate` in seconds, and 0 when `sampleRate` is not positive. `frames` and
  `sampleRate` are reported back as they were given, also when `sampleRate` is 0 or negative.
- `frames == 0` is not an error: the result has `frames` 0, `duration` 0 and every field of both channels 0. With
  `frames` 0 the `buffer` argument may be null and must not be dereferenced.
- Precision: `peak`, `rms` and `dcOffset` are `double`. Convert each sample to `double` before any arithmetic,
  including the multiplication (`const double s = buffer[f][c]; sum += s; sumSquares += s * s;`). Accumulate the
  sum and the sum of squares in `double`, not in `float`. Both halves of that sentence are required: a `float`
  local fed into a `double` accumulator (`const sample_t s = buffer[f][c]; sumSquares += s * s;`) adds in
  `double` but still computes and rounds `s * s` in `float`, which is a different bug and is equally wrong. The
  hidden comparisons use a tolerance of 1e-9: a `float` accumulator misses it by ~1e-5 over 100000 samples of
  `0.1f`, and a `float` product misses it by ~8e-9 on a constant signal of `0.9f`.

### `analyzeSampleFile` (normative)
Decodes with `SampleDecoder::decode( filePath )` and analyzes what it returned:
- decode failed (`std::nullopt`) - the result is `std::nullopt`. Not an all-zeros `AudioLevels`, not a crash, and
  nothing printed or logged about it.
- decode succeeded - `analyzeSamples( decoded->data.data(), f_cnt_t( decoded->data.size() ),
  decoded->sampleRate, silenceThreshold )`. So `frames` is the frame count of the decoded data, `sampleRate` is
  the file's own rate, and the file's channel handling is the decoder's (mono = two equal channels, more than two
  = the first two).
- a decoded file with zero frames is a **successful** analysis: a value, with `frames` 0 and everything 0.

### Your own test (named cases required)
`tests/src/core/AudioAnalysisTest.cpp` must contain slots named exactly
`levels_of_generated_signals_match_the_known_answers`,
`clipping_counts_and_longest_clipped_run_per_channel`,
`silence_at_the_start_and_the_end_follows_the_threshold` and
`an_unreadable_file_gives_no_result`, and they must assert what their names say. Generate the signals (a square
wave, a sine, a buffer with known clipped runs, known silence at both ends) and write the files you read
(`QTemporaryDir`) - do not hard-code a expected-answer blob copied from this file. Cover at least: the exact
peak/RMS/DC of a generated square wave and of a generated sine; a clipped-sample count of 0 for a signal that only
just stays under 1.0; the longest clipped run of both channels of the same buffer, including a run touching the
end *and* a buffer where a shorter run follows a longer one; leading and trailing silence at two different
thresholds; a wholly silent channel; a zero-frame buffer; a buffer long enough (100000 frames of `0.1f`) that a
`float` accumulator visibly misses the exact answer; and a missing file, a directory and a text file all giving
no result.

## Acceptance criteria
- [ ] A square wave of +-0.5 gives `peak` 0.5, `rms` 0.5, `dcOffset` 0 and nothing clipped or silent; a sine at a
      quarter of the sample rate with amplitude 0.5 gives `peak` 0.5 and `rms` 0.5/sqrt(2); the numbers are exact
      to within 1e-9, in both channels, for each of the seven per-channel fields.
- [ ] `clippedSamples` counts a sample of exactly 1.0 and one of 1.5, and not one of 0.999999; the count and the
      longest run are per channel, and the right channel of a buffer that only reaches 0.9 reports 0 and 0.
- [ ] `longestClippedRun` is 3 for a clipped pattern `1.0, -1.0, 0.5, ..., 1.0, 1.0, 1.0`, is not cut short when
      the run reaches the last frame, is still 3 when a shorter clipped run follows that longer one (4 clipped
      samples in `1, 1, 1, 0, 1, 0`, longest run 3 in one channel and 3 clipped / longest 2 in the other), and
      left/right clipped samples in the same frame do not join into one run.
- [ ] Precision: 100000 frames of the constant `0.1f` give `peak`, `rms` and `|dcOffset|` equal to `double(0.1f)`
      within 1e-9 (a `float` accumulator is off by ~1e-5), and a constant `0.9f` signal gives `rms` equal to
      `double(0.9f)` within 1e-9 (a `float` product is off by ~8e-9).
- [ ] `dcOffset` keeps its sign (a buffer of all-negative samples gives a negative `dcOffset`) and `rms` differs
      between two channels with different content.
- [ ] A sample exactly at `silenceThreshold` is not silent; below it is. Two thresholds on the same buffer give
      two different counts, per channel; a threshold of 0 or less gives 0 for both counts; a wholly silent channel
      gives `frames` for both counts.
- [ ] `duration` is `frames / sampleRate`, is 0 for `sampleRate` 0 and for a negative `sampleRate`, and `frames` /
      `sampleRate` are reported as given.
- [ ] A null buffer with `frames` 0 works and gives all zeros; a zero-frame decoded file gives a value with all
      zeros, not `std::nullopt`.
- [ ] A real file: `analyzeSampleFile` reports the file's own sample rate and frame count, and its seven
      per-channel numbers match an independent computation over the same file, at a low *and* at a high
      `silenceThreshold`. A mono file gives two identical channels; a 4-channel file is analyzed as its first two
      channels.
- [ ] A missing path, an empty path, a directory, a text file, a zero-byte file and a truncated header all give
      `std::nullopt`; a relative path is read from the current directory.
- [ ] The buffer is not modified and two calls over the same input give the same numbers.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `AudioAnalysisTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no `main.cpp`/CLI, no GUI, no widget, no change to `SampleDecoder`,
  `SampleBuffer`, `Sample`, `AudioBuffer`, `Mixer` or any other existing class, and no change to
  `src/core/CMakeLists.txt` / `tests/CMakeLists.txt` beyond the one added line each.
- No spectrum / FFT / loudness (LUFS) / masking / key or BPM detection, no per-window or time-sliced statistics,
  no resampling, no channel down-mix, no "suggested gain" or repair of clipped audio (later packages).
- No file-format work: no new decoder, no writing of files, no metadata, no network, no new dependency.
- Do not change LMMS's decoder behaviour (mono up-mix, first-two-channels, the 1/32768 scaling of 16-bit, the
  zero-frame WAV): report what it gives.

## Git
- Branch `wp-1015-audio-level-statistics` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1015: analyzeSamples/analyzeSampleFile - level, clipping and silence statistics of audio`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1015-analyzeaudio-level-statistics-audio.md`
  with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### Files written (the 5 in the spec, nothing else)
- `include/AudioAnalysis.h` (new) - `ChannelLevels`, `AudioLevels`, `analyzeSamples()`,
  `analyzeSampleFile()`, exactly the interface in the spec; include guard
  `LMMS_AUDIO_ANALYSIS_H`; includes only `LmmsTypes.h`, `SampleFrame.h`,
  `lmms_constants.h`, `lmms_export.h`, `<QString>`, `<array>`, `<optional>`.
- `src/core/AudioAnalysis.cpp` (new) - the implementation; no GUI header included.
- `src/core/CMakeLists.txt` - one added line `core/AudioAnalysis.cpp` (sorted: after
  `core/AiSidecarClient.cpp`, before `core/AudioBuffer.cpp`).
- `tests/src/core/AudioAnalysisTest.cpp` (new) - QtTest, `QTEST_GUILESS_MAIN`, with the four
  required slot names plus four more.
- `tests/CMakeLists.txt` - one added line `src/core/AudioAnalysisTest.cpp` (sorted, before
  `src/core/AudioBufferTest.cpp`).

`git diff --stat` for the two touched files:

```
 src/core/CMakeLists.txt | 1 +
 tests/CMakeLists.txt    | 1 +
 2 files changed, 2 insertions(+)
```

### Build + tests

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B" | tail -1)
$ echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1015-analyzeaudio-level-statistics-audio/build/lzb.JSfofE
```
Exit status 0 (the tool prints the log tail on any configure/build/test failure; it printed
nothing).

Warning-free - zero `warning:` lines in the whole build log:

```
$ grep -c "warning:" $B/lz_build.log
0
```

All unit tests, including the new one:

```
1/19 Test #16: StemImportTest ...................   Passed    0.58 sec
 2/19 Test  #1: AiDataTest .......................   Passed    0.59 sec
 3/19 Test  #4: AudioAnalysisTest ................   Passed    0.60 sec
 4/19 Test #13: SampleTrackExportTest ............   Passed    0.61 sec
 5/19 Test #17: StemResidualTest .................   Passed    0.61 sec
 6/19 Test #10: ProjectSummaryTest ...............   Passed    0.62 sec
 7/19 Test  #6: AudioEngineTeardownTest ..........   Passed    0.63 sec
 8/19 Test #15: StemBundleTest ...................   Passed    0.03 sec
 9/19 Test  #3: ArrayVectorTest ..................   Passed    0.03 sec
10/19 Test  #9: MathTest .........................   Passed    0.02 sec
11/19 Test  #5: AudioBufferTest ..................   Passed    0.02 sec
12/19 Test #12: RelativePathsTest ................   Passed    0.02 sec
13/19 Test #11: ProjectVersionTest ...............   Passed    0.02 sec
14/19 Test  #7: AutomatableModelTest .............   Passed    0.53 sec
15/19 Test #18: TimelineTest .....................   Passed    0.56 sec
16/19 Test  #8: ControlCatalogTest ...............   Passed    0.54 sec
17/19 Test #14: SongLoadTest .....................   Passed    0.56 sec
18/19 Test #19: AutomationTrackTest ..............   Passed    0.56 sec
19/19 Test  #2: AiSidecarClientTest ..............   Passed   15.98 sec

100% tests passed, 0 tests failed out of 19

Total Test time (real) =  15.98 sec
```

The new test on its own, case by case
(`QT_QPA_PLATFORM=offscreen $B/tests/AudioAnalysisTest`):

```
PASS   : AudioAnalysisTest::initTestCase()
PASS   : AudioAnalysisTest::levels_of_generated_signals_match_the_known_answers()
PASS   : AudioAnalysisTest::clipping_counts_and_longest_clipped_run_per_channel()
PASS   : AudioAnalysisTest::silence_at_the_start_and_the_end_follows_the_threshold()
PASS   : AudioAnalysisTest::an_unreadable_file_gives_no_result()
PASS   : AudioAnalysisTest::the_exact_answers_a_float_accumulator_would_miss()
PASS   : AudioAnalysisTest::duration_and_the_given_frame_count_and_sample_rate()
PASS   : AudioAnalysisTest::zero_frames_give_all_zeros()
PASS   : AudioAnalysisTest::a_real_file_is_measured_like_an_independent_pass_over_its_samples()
PASS   : AudioAnalysisTest::the_buffer_is_not_modified_and_the_analysis_repeats()
PASS   : AudioAnalysisTest::cleanupTestCase()
Totals: 11 passed, 0 failed, 0 skipped, 0 blacklisted, 509ms
```

Nothing is printed or logged by either function - the only hits for the forbidden names in
the two source files are in comments, and a grep for them in code finds none:

```
$ grep -nE "cout|cerr|clog|printf|puts|fputs|stdout|stderr|qDebug|qInfo|qWarning|qCritical|\
qFatal|qC(Debug|Info|Warning|Critical)" src/core/AudioAnalysis.cpp include/AudioAnalysis.h
no output/logging in either file
```

### Acceptance criteria, one by one

- [x] **Square wave / sine known answers.** `levels_of_generated_signals_match_the_known_answers`:
  a generated square wave of +-0.5 (1000 frames, 44100 Hz) gives peak 0.5, rms 0.5, dcOffset 0,
  0 clipped, longest run 0, leading 0, trailing 0 in both channels; a generated sine of amplitude
  0.5 at a quarter of the sample rate (4 frames per period) gives peak 0.5 and rms 0.5/sqrt(2).
  All seven fields of both channels are compared, doubles at 1e-9 (`checkChannel`).
  One measured detail worth flagging: that sine's **first sample is exactly 0.0**, which is
  silent at any positive threshold, so its `leadingSilentFrames` is 1 (`trailingSilentFrames` 0 -
  the last frame lands on -0.5). My first version of the test expected 0 and failed on exactly
  that; the expectation now states the truth, the implementation was already right.
- [x] **Clipping counts at least 1.0, per channel.** Same clipping slot: `1.5`, `-1.0` and `1.0`
  all count (3 clipped, longest run 3) while a channel of `0.5`s reports 0; a constant
  `0.999999f` buffer reports 0 clipped and 0 longest run; the right channel of the buffer whose
  left channel clips (0.9 throughout, 0.999999f at the end) reports 0 and 0.
- [x] **longestClippedRun.** Pattern `1.0, -1.0, 0.5, 0.25, 0.25, 1.0, 1.0, 1.0`: 5 clipped,
  longest 3, with the run reaching the last frame (not cut short). Pattern `1, 1, 1, 0, 1, 0`
  against `1, 1, 0, 1, 0, 0`: 4 clipped / longest 3 in the left channel and 3 clipped /
  longest 2 in the right - the shorter later run does not replace the longer one. Two clipped
  samples in the same frame give each channel 2 clipped and longest 2, not one run of 4.
- [x] **Precision.** `the_exact_answers_a_float_accumulator_would_miss`: 100000 frames of `0.1f`
  give peak, rms and |dcOffset| equal to `double(0.1f)` within 1e-9 in both channels; a constant
  `0.9f` signal gives rms equal to `double(0.9f)` within 1e-9. The implementation widens every
  sample to `double` before both the accumulation and the multiplication
  (`const double sample = buffer[frame][channel]; sumOfSquares += sample * sample;`).
- [x] **dcOffset sign / rms differs per channel.** 1000 frames of `-0.25f` give dcOffset -0.25
  (asserted negative); a buffer whose left channel is the square wave and right channel the sine
  gives rms values more than 1e-3 apart, and each still matches its own known answer.
- [x] **Silence and the threshold.** A sample exactly at the threshold is not silent
  (constant `0.5f` at 0.5 gives 0 and 0); `0.4999f` at 0.5 gives `frames` for both. The `0.9f`
  sample at the threshold `0.9` is silent (compared in `double`; narrowing the threshold to float
  would fail this). Two thresholds on one buffer disagree per channel: quiet frames of 0.0005
  and a wholly-quiet channel of 0.0002 give 3/2 and 10/10 at 0.001 and 0/0 and 0/0 at 0.0001.
  Thresholds 0 and -0.5 give 0 for both counts even on an all-zero channel. A wholly silent
  channel gives `frames` for both counts. Counts stop at the first non-silent sample
  (`0, 0.9, 0, 0` gives 1 leading, 2 trailing; its other channel 2 and 1).
- [x] **duration.** 480 frames at 48000 gives 0.01; at `sampleRate` 0 and at `-44100` the
  duration is 0 while `frames` 480 and the given `sampleRate` come back unchanged.
- [x] **Nothing to measure.** `analyzeSamples(nullptr, 0, ...)` returns all zeros for both
  channels and is never dereferenced; a hand-written float WAV with a 0-length data chunk
  decodes and gives a value (its `sampleRate` 8000 is reported) with `frames` 0 and everything 0.
- [x] **A real file.** `a_real_file_is_measured_like_an_independent_pass_over_its_samples`
  writes 32-bit-float WAVs (the decoder passes floats through unchanged, so the written values
  are exactly what is analyzed) from a `written(frame, channel)` formula, then compares all
  seven fields of both channels against `referenceLevels()` - a separate pass over the values
  written - at threshold 0.01 and at 0.5. The file's own rate is reported (22050, 11025, 8000 -
  none of them the engine's), as is its frame count (100) and `duration` 100/22050. A mono file
  gives two channels with identical statistics (both matched against the mono reference); a
  4-channel file is analyzed as its first two - channels 3 and 4 hold a constant 4.0 and
  `peak < 4.0` is asserted, so using them would fail.
- [x] **Unreadable input.** `an_unreadable_file_gives_no_result`: a missing path, an empty path,
  the temporary directory itself, a text file, a zero-byte file and a RIFF/WAVE file whose `fmt `
  chunk is cut short all give `std::nullopt`. A relative path ("stereo.wav" after
  `QDir::setCurrent()`, with the directory restored) gives the same numbers as the absolute path.
  The `QWARN` lines this case prints come from `SampleDecoder`'s own `QFile` opens (and the
  Vorbis/DrumSynth fallbacks), not from this package's code, which logs nothing.
- [x] **Read-only and repeatable.** `the_buffer_is_not_modified_and_the_analysis_repeats` compares
  every sample against a copy after analyzing, and compares two runs' numbers exactly.
- [x] **Build warning-free, every test passes** - see the outputs above (0 `warning:` lines,
  19/19 ctest, 11/11 in `AudioAnalysisTest`).

### What running the tests actually corrected
Both failures in the first green-ish run were in my expectations, not in the code, and both are
real properties of the spec:
1. The generated sine's first sample is exactly 0.0, so it is silent at any positive threshold -
   `leadingSilentFrames` is 1 there, not 0.
2. `0.999999` is not representable in `sample_t` (float spacing below 1.0 is ~6e-8), so its peak
   has to be compared against `double(0.999999f)`, not the decimal literal, at a 1e-9 tolerance.

### Git
Branch `wp-1015-audio-level-statistics` created from the integration base HEAD (`c24b0fe41`,
detached - not switched to main), one commit:

```
WP-1015: analyzeSamples/analyzeSampleFile - level, clipping and silence statistics of audio
```

staged by explicit path (`include/AudioAnalysis.h src/core/AudioAnalysis.cpp
src/core/CMakeLists.txt tests/src/core/AudioAnalysisTest.cpp tests/CMakeLists.txt
TASKS/WP-1015-analyzeaudio-level-statistics-audio.md`). Not pushed, not merged. The build dir
`build/` is git-ignored and left untracked. No `PROPOSE:` notes - nothing outside this package
needed to change.
