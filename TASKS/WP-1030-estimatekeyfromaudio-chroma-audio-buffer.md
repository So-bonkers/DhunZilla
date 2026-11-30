---
id: WP-1030
title: estimateKeyFromAudio() - the musical key of an imported audio buffer, from its chromagram
phase: C
status: ready
depends_on: [WP-1020]
estimate_agent_hours: 4
human_review: none
touches: [include/EstimateKeyFromAudio.h, src/core/EstimateKeyFromAudio.cpp, src/core/CMakeLists.txt, tests/src/core/EstimateKeyFromAudioTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §3 ("key detection on imported audio") wants the copilot to be able to say something useful about
a sample the user dragged in - "that loop is around F minor" - without the user typing anything. WP-1020 already put
the *note-list* key estimator in the tree; what is missing is the bridge from **audio** to that estimator. This
package is that bridge and nothing else: an audio buffer goes in, a chromagram comes out, and the chromagram is
handed to `estimateKey`.

Measured on the base commit, verify it yourself:

- **WP-1020's estimator is there and takes no audio.** `include/EstimateKey.h` gives
  `LMMS_EXPORT std::optional<KeyEstimate> estimateKey(const std::vector<KeyedNote>& notes)` - a duration-weighted
  pitch-class histogram against the two Krumhansl-Kessler profiles, Pearson correlation over all 24 candidates,
  winner plus runner-up, ties broken deterministically at a tolerance of `1e-9` in the order tonic 0 major, tonic 0
  minor, tonic 1 major, … Nothing in the fork feeds it from a buffer.
- **Nothing turns samples into pitch classes.** `include/AudioAnalysis.h` (WP-1015) gives peak, RMS, DC offset,
  clipped samples and silence - its own Out of scope says *"No spectrum / FFT / loudness (LUFS)"*. No chromagram
  exists anywhere in the tree.
- **The FFT library is already there and already used**: CMake finds FFTW3 single precision
  (`cmake/modules/FindFFTW.cmake`, `${FFTW3F_LIBRARIES}` in `LMMS_REQUIRED_LIBS` in `src/CMakeLists.txt`) and
  `src/core/Oscillator.cpp:226` calls `fftwf_plan_dft_r2c_1d(…, FFTW_ESTIMATE)`. `src/core/BandEnergy.cpp` (WP-1021)
  is the closest model: it allocates with `fftwf_alloc_real` / `fftwf_alloc_complex`, builds one
  `fftwf_plan_dft_r2c_1d` plan per call, executes it per window, and destroys it before returning. `<fftw3.h>` is on
  the include path for `lmmsobjs` **and** for the unit tests, so this package needs **no new dependency**.
- **Do not use `include/fft_helpers.h`'s `precomputeWindow()`**: it builds a **symmetric** Hann
  (`src/core/fft_helpers.cpp:146` divides the cosine argument by `length - 1`, not `length`) and then divides by an
  amplitude *gain*. The numbers below need the **periodic** Hann (`/ length`) and no gain. Keep the window local to
  `src/core/EstimateKeyFromAudio.cpp`, as `BandEnergy.cpp` does.
- **8192, not 2048.** At 44100 Hz a 2048-frame window has 21.5 Hz bins, which cannot tell 110 Hz (A2) from 116.5 Hz
  (A#2) apart - they are 6.5 Hz apart. An 8192-frame window gives 5.38 Hz bins, which can. That is the whole reason
  for the window size below; do not "align with `BandEnergy`" and change it.

This is one pure core function over an in-memory buffer: no CLI action, no GUI, no widget, no project model, no LLM
call, no verdict about "is this loop in key with the song". Nothing consumes `ChromaAnalysis` yet; the caller that
does is a later package.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/EstimateKeyFromAudio.h` (new) - the struct and the function below, in `namespace lmms`, include guard
  `LMMS_ESTIMATE_KEY_FROM_AUDIO_H`, GPL header like `include/EstimateKey.h`. It needs `<array>`, `<optional>`,
  `<vector>`, `"EstimateKey.h"`, `"LmmsTypes.h"`, `"SampleFrame.h"` and `"lmms_export.h"` - nothing else.
- `src/core/EstimateKeyFromAudio.cpp` (new) - the implementation, in LMMS style (tabs, `namespace lmms`). Its
  includes are its own header, `#include <fftw3.h>` (that spelling, so the FFTW use is visible in the file) and C++
  standard headers - no other LMMS header, no engine, no GUI (engine and GUI includes are probed).
- `src/core/CMakeLists.txt` - ONE added line `	core/EstimateKeyFromAudio.cpp`, keeping that list in its existing
  sorted order (it belongs between `core/EstimateKey.cpp` and `core/fft_helpers.cpp`). Add nothing else, change
  nothing else.
- `tests/src/core/EstimateKeyFromAudioTest.cpp` (new) - QtTest class `EstimateKeyFromAudioTest`,
  `QTEST_GUILESS_MAIN(EstimateKeyFromAudioTest)`.
- `tests/CMakeLists.txt` - ONE added line `	src/core/EstimateKeyFromAudioTest.cpp`, keeping that list in its existing
  sorted order (it belongs between `src/core/ControlCatalogTest.cpp` and `src/core/EstimateKeyTest.cpp` - note that
  `EstimateKeyFromAudioTest` sorts *before* `EstimateKeyTest`, since `f` < `t`).
(+ `TASKS/WP-1030-estimatekeyfromaudio-chroma-audio-buffer.md` with the Handoff report filled.)

### Interface (exact)
```cpp
struct ChromaAnalysis
{
	int sampleRate = 0;                             // echoed back as given
	f_cnt_t frames = 0;                             // echoed back as given
	f_cnt_t windows = 0;                            // analysis windows that fitted into the buffer
	std::array<double, 12> pitchClassWeight = {};   // the chromagram: pitch class 0..11 -> weight
	std::vector<KeyedNote> notes;                   // the notes handed to estimateKey, key 0..11
	KeyEstimate key;                                // what estimateKey made of them
};

LMMS_EXPORT auto estimateKeyFromAudio(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate) -> std::optional<ChromaAnalysis>;
```
Declared exactly like that (same names, same spelling, same `-> std::optional<ChromaAnalysis>` trailing return type),
with no constructor of its own. Checked with runs of whitespace collapsed to one space, and no space kept after `(`, so a legal line wrap still
passes; these fragments must appear verbatim in `include/EstimateKeyFromAudio.h`: `struct ChromaAnalysis {`, the six
member lines above as written, and `-> std::optional<ChromaAnalysis>;`, and
`LMMS_EXPORT auto estimateKeyFromAudio(const SampleFrame* buffer, f_cnt_t frames, int sampleRate)`. `buffer` holds `frames` stereo frames of `SampleFrame` and is **only read**. The
values are **returned, never printed**: none of `qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`, `qCDebug`,
`qCInfo`, `qCWarning`, `qCCritical`, `clog`, `cout`, `cerr`, `stdout`, `stderr`, `printf`, `puts`, `fputs`,
`fprintf`, `sprintf` may appear in `src/core/EstimateKeyFromAudio.cpp` or `include/EstimateKeyFromAudio.h` (as whole
words, anywhere in the file, comments included), and neither file may include a GUI header or reach for `Engine` /
`AudioEngine` / `ProjectJournal`. The chromagram, the twelve notes *and* the key are all returned, because a caller
that wants to say "the strongest pitch class is B, but it only just beat F" needs them - and because the rules below
are then checkable one at a time.

### The measurement (normative)
1. **Refused requests return `std::nullopt`** - no chromagram, no notes, no key - for a null `buffer`,
   `sampleRate <= 0`, and `frames < 8192` (a buffer shorter than one analysis window). Which of those tests fires
   first is not observable and is not specified - they all give the same `std::nullopt`.
2. **Windows**: `windowFrames = 8192` analysis frames, **periodic Hann**
   `w[n] = 0.5 - 0.5 * cos(2 * pi * n / 8192)` for `n = 0 … 8191`, hop `hopFrames = 4096` (50 % overlap). Window `m`
   starts at frame `m * 4096`; only windows lying completely inside the buffer count, so their number is
   `windows = (frames - 8192) / 4096 + 1` (integer division) and it is echoed back in `ChromaAnalysis::windows`.
   `sampleRate` and `frames` are echoed back as given, bit for bit.
   Window `m` covers exactly the frames `m * 4096 … m * 4096 + 8191` or nothing at all: no window is ever zero-padded,
   clipped at the end of the buffer or slid back so that it ends at the last sample. With `frames = 12287` the one
   window is frames `0 … 8191` and the samples from frame 8192 on are never read. The impulse and tail rows of the
   anchor table are what make those two sentences checkable.
3. **The analysed signal is the mono mix** `((left + right) / 2)`, computed **per channel sample, in double, before
   the transform** - never the average of two separately-transformed channels' powers. A sample that is not finite
   (NaN, ±Inf) counts as **0.0** *per channel, before that average*, so a NaN in the left channel measures exactly
   like a 0.0 there and a NaN, a +Inf or a -Inf in the **right** channel of a left-only tone measures exactly like a
   0.0 there too - the rule is per channel, not per buffer, and it is probed on both channels. The mix halves the
   amplitude of a tone in only one channel, so it **quarters** its power; a
   tone that is anti-phase in the two channels averages to silence and gives no answer at all.
4. **Transform**: FFTW single precision, `fftwf_plan_dft_r2c_1d(8192, real, spectrum, FFTW_ESTIMATE)` (as
   `src/core/Oscillator.cpp:226` and `src/core/BandEnergy.cpp` do), one plan per call, executed once per window,
   destroyed and its buffers freed before returning. A window's spectrum is the **4097** bins `X[0] … X[4096]`.
5. **Bin frequency**: bin `k` stands for `f_k = k * sampleRate / 8192` Hz.
6. **Analysed range, per bin**: a bin is used when `55.0 <= f_k <= 1046.5` (A1 through C6, both edges **included**),
   and every other bin contributes nothing. The rule is about bins, not about content: a tone below 55 Hz has a Hann
   sidelobe in a used bin, and that sidelobe counts.
7. **Bin to pitch class**: a used bin counts for its **nearest equal-tempered semitone**,
   `note = round(69 + 12 * log2(f_k / 440.0))` with **A4 = 440 Hz** (`round` = to nearest, halves away from zero;
   `llround` in a double), and its pitch class is `note % 12`. So a bin at exactly 440 Hz gives 69 (pitch class 9,
   A), 446.76 Hz still gives A, and 452.06 Hz gives A#. Every bin in the range has a positive semitone number (33 at
   the bottom), so `%` needs no sign fix.
8. **The chromagram**: `pitchClassWeight[pc]` is the sum, over every window and every used bin of that pitch class,
   of the **squared magnitude** `|X[k]|^2 = re^2 + im^2` - not the magnitude, not dB, not normalised - accumulated
   in `double`. It is reported **as measured**, so it grows with the square of the buffer's amplitude and linearly
   with the number of windows: doubling the amplitude quadruples it, and one more window over the same tone adds
   exactly one more copy of it.
9. **The twelve notes handed on**: `notes.size() == 12`, one `KeyedNote` per pitch class with `key` 0, 1, …, 11 in
   that order, and `length = round(pitchClassWeight[pc] * 1000000.0 / heaviestWeight)` (`round` = `llround`), where
   `heaviestWeight` is the largest of the twelve weights; if that largest weight is 0 every length is 0. The scale
   of the lengths cannot change the correlations `estimateKey` computes, and 1000000 leaves room for twelve lengths
   in an `int`.
10. **The key is exactly `estimateKey(notes)`** - the winner, the runner-up and the tolerance of WP-1020, unchanged,
    called once, on those twelve notes and no others. If it returns no value, `estimateKeyFromAudio` returns
    `std::nullopt`: digital silence (every sample of every analysed window exactly 0.0 — which includes a buffer
    whose non-zero samples are all in a tail no window reaches, rule 2) has twelve weights of exactly 0, so twelve
    lengths of exactly 0, which is the "notes carry nothing to correlate" case of WP-1020. Stopping as soon as that
    largest weight is seen to be 0, instead of dividing by it, gives the same `std::nullopt` and is not specified
    either way. Nothing is added on top - no score
    threshold, no confidence rule, no gap rule, no second pass - so **an answer is returned whatever its score**. The
    twelve-tone buffer of the anchor table below is the case that pins this: `estimateKey` answers with `score`
    **0.34** with its runner-up only **0.03** below it - numbers that any score or gap filter would refuse - and they
    have to come back unchanged.
11. **Deterministic and pure**: the same buffer gives bit-identical numbers in the same process and across processes;
    no state survives a call; `buffer` is not modified. Any positive `sampleRate` works - 44100 and 48000 are both
    in the acceptance criteria, and neither may be hard-coded.

### Tolerance and the anchors you can check yourself
The hidden check compares `pitchClassWeight` entries with a **relative** tolerance of 1e-5, a weight whose true
answer is 0 to **1.0 absolute**, `notes[].length` **exactly**, and the key with the tolerance stated under "chord
progressions". `sampleRate = 8192` in the single-tone rows is chosen so that bin `k` is exactly `k` Hz - the bin
numbers below *are* the frequencies, which is what makes these numbers exact rather than approximate. A sine of
amplitude 0.5 sitting exactly on a bin centre, windowed by that periodic Hann, puts `(0.5 * 8192 / 4)^2 = 1048576`
in that bin and `(0.5 * 8192 / 8)^2 = 262144` in each neighbour; those two numbers are all the totals are made of.
All single-tone buffers are dual mono unless the row says otherwise.

| buffer | the numbers |
|---|---|
| 8192 frames @ 8192, sine 440 Hz amp 0.5 | `windows` **1**, `frames` 8192, `sampleRate` 8192; `pitchClassWeight[9]` **1572864** (= 1048576 + 262144 + 262144, bins 439/440/441 are all A), **every other** `pitchClassWeight[pc]` **0.0**; `notes[9].length` **1000000**, the other eleven lengths **0** |
| the same at amplitude 1.0 | `pitchClassWeight[9]` **6291456** - squared magnitude, not magnitude: double the amplitude, quadruple the weight |
| the same at amplitude 0.125 | `pitchClassWeight[9]` **98304** - a quarter of the amplitude is a sixteenth of the weight |
| 8192 @ 8192, sine **452 Hz** amp 0.5 | `pitchClassWeight[9]` **1310720**, `pitchClassWeight[10]` **262144** (bin 452 = semitone 69.35 rounds to A, its neighbour bin 453 = 69.51 rounds to A#), everything else 0.0; `notes[9].length` **1000000**, `notes[10].length` **200000** - the length rule, and A4 = 440, both in one row |
| 8192 @ 8192, sine **455 Hz** amp 0.5 | `pitchClassWeight[10]` **1572864**, `pitchClassWeight[9]` **0.0** (bin 455 = semitone 69.73 rounds up to A#) |
| 8192 @ 8192, sine **56 Hz** amp 0.5 | `pitchClassWeight[9]` **1310720**, `pitchClassWeight[10]` **262144** (bins 55 and 56 are 33.0 and 33.13 - both A; bin 57 is 33.62 - A#) - bin 55 is **inside** the range |
| 8192 @ 8192, sine **54 Hz** amp 0.5 | `pitchClassWeight[9]` **262144** and every other weight 0.0 - bin 54 itself is **below 55.0** and counts nowhere, but its Hann sidelobe in bin 55 does |
| 8192 @ 8192, sine **1046 Hz** amp 0.5 | `pitchClassWeight[0]` **1310720** and every other weight 0.0 - bins 1045 and 1046 are inside the range and both C; bin 1047 is **above 1046.5** and its quarter is lost (a range top of 1048 would give 1572864) |
| 8192 @ 8192, sine **1047 Hz** amp 0.5 | `pitchClassWeight[0]` **262144** and every other weight 0.0 - only the sidelobe in bin 1046 survives |
| 8192 frames @ **8372**, sine **1046.5 Hz** amp 0.5 | `pitchClassWeight[0]` **1310720** and every other weight 0.0 - bin 1024 is exactly 1046.5 Hz and is **included** (an exclusive top gives 262144); bin 1025 is above and its quarter is lost |
| the 440 Hz tone over **12288** frames @ 8192 | `windows` **2**, `pitchClassWeight[9]` **3145728** - exactly twice the one-window number |
| a sine on **bin 82 of 8192 at 44100 Hz** (= 441.430664 Hz) amp 0.5, 8192 frames | `pitchClassWeight[9]` **1572864**, every other weight 0.0 - bins 81/82/83 are semitones 68.84/69.06/69.27, all rounding to A, so the number is the same 1572864 as the 440 Hz anchor |
| a sine on **bin 75 of 8192 at 48000 Hz** (= 439.453125 Hz) amp 0.5, 8192 frames | `pitchClassWeight[9]` **1572864**, every other weight 0.0 (semitone 68.98, rounds back up to A) - the range and tuning rules are stated per **bin number**, `bin * sampleRate / 8192` Hz, not per hertz; 440 Hz itself falls between bins at both real rates and is not an anchor |
| `frames` 0 / 1 / 4096 / 8191 @ 8192 | **no answer at all** (`std::nullopt`), refused per rule 1 |
| `frames` 8192 / 12287 / 12288 / 16384 / 20480 @ 8192, 440 Hz | `windows` **1 / 1 / 2 / 3 / 4**, `frames` echoed exactly as given |
| **12288 silent frames** @ 8192 with a dual-mono **impulse of 1.0 at frame 5120** - one sample of 1.0 in both channels, every other sample exactly 0.0 | `windows` **2**, and the **sum of all twelve** `pitchClassWeight` entries **744**: a single non-zero sample, windowed by that periodic Hann, has the window's value at *every* bin, so each of the **992** used bins (55 … 1046) holds `w[5120]² + w[1024]² = 0.8535534² + 0.1464466² = 0.75` and `992 * 0.75 = 744`. Where the windows actually sit, which window shape, and which bins are used - one row pins all three |
| the same 12288-frame buffer with the impulse at **frame 4096** | the same sum **992** = `992 * (w[4096]² + w[0]²) = 992 * (1 + 0)` - the window's peak and its first sample, both exact |
| **16384 silent frames** @ 8192 (`windows` **3**) with the impulse at **frame 12288** | the sum **992** - only the window starting at frame 8192 reaches it, at its local index 4096; with the impulse at **frame 5120** the same buffer gives **744** again, because that third window (frames 8192 … 16383) does not reach frame 5120 |
| **8192 silent frames** @ 8192 with the impulse at **frame 5120** | **722.7249634505312** = `992 * w[5120]²` - one window, one copy |
| 12287 frames @ 8192, exactly 0.0 for frames 0 … 8191 and a 440 Hz tone of amplitude 0.5 from frame 8192 on | **no answer at all** - `windows` would come out **1**, and that one window, frames 0 … 8191, is silence, so the twelve weights are exactly 0; the 4095 non-zero tail samples are never read. The same buffer at **12288** frames has `windows` **2** and **does** give an answer, `pitchClassWeight[9]` well above 0 (rule 2) |
| twelve dual-mono tones @ 8192, one per pitch class, on bins **220, 233, 247, 262, 277, 294, 311, 330, 349, 370, 392, 415**, every one amplitude 0.5 **except the bin-220 tone at 0.4**, 8192 frames | twelve weights of **1572864** except **1006632.96** (= `1572864 * 0.4² / 0.5²`) for pitch class 9, so eleven `notes` lengths of **1000000** and `notes[9].length` **640000**; `estimateKey` answers with `score` **0.3378** and `runnerUpScore` **0.3052** - a near-flat chromagram, and rule 10 says that answer comes back as it is |
| 440 Hz amp 0.5 in the **left channel only** | `pitchClassWeight[9]` **393216** (= 1572864 / 4, the mix halves the amplitude); a right-only buffer gives the **same** number; dual mono gives 1572864 |
| the same tone **anti-phase** in the two channels | **no answer at all** - the mix is exactly silence |
| 8192 @ 8192, digital silence (every sample exactly 0.0) | **no answer at all** - twelve weights of exactly 0, twelve lengths of exactly 0, `estimateKey` refuses (rule 10) |
| a buffer with NaN, +Inf or -Inf in the left channel of the right-only 440 Hz tone | `pitchClassWeight[9]` **393216** in all three cases - bit-equal to the left-channel-0.0 buffer (rule 3) |
| the same three cases the other way round: NaN, +Inf or -Inf in the **right** channel of the **left-only** 440 Hz tone | `pitchClassWeight[9]` **393216** in all three as well, bit-equal to the right-channel-0.0 buffer - rule 3 is per channel, both of them (rule 3) |
| both channels non-finite (NaN left, +Inf right), no tone at all | **no answer at all** - the mix is silence once every non-finite sample is taken as 0.0 |

**Chord progressions (the acceptance part the WP asks for).** Generate them in the test: chords back to back, each
one a root-position triad (root, third, fifth) doubled an octave up - six notes - and every note the sum of three
sine partials at `f`, `2 f` and `3 f` with amplitudes `1/6`, `1/12` and `1/18` (that is the "harmonics" part). The
triad's root sits at MIDI `48 + tonic + offset`, so all fundamentals are inside the analysed range. **Every triad of a
fixture takes that fixture's mode**: the third is `+4` in a major fixture and `+3` in a minor one, for all four
chords - the ones at offsets 8, 3 and 10 of a minor fixture are minor triads too, which is why the programme is
written `i-vi-iii-vii` and not `i-VI-III-VII` (VI, III and VII in the sense of the natural minor scale would be
major). Which quality each chord has is part of the fixture, not of the analysis: a different quality gives different
chord content, different scores and a different margin, so the reference's numbers and the "every tonic" claim below
are stated for the all-triads-in-the-fixture's-mode rule and for nothing else. "Noise" is added to both channels of
every sample, from a fixed seed, scaled by the noise level. The seven fixtures below are the ones the reference was
accepted on; at 44100 and 48000 Hz alike they hold for **every** tonic with that quality rule, and adding noise moves
the numbers in the fourth decimal.

**Stated tolerance**: a fixture is detected when the returned key has exactly the fixture's `tonic` **and** `mode`,
`score >= 0.75`, and `score - runnerUpScore >= 0.05`. That is the tolerance - assert it, not the digits in the table
below, which are this reference's measurements and depend on the noise sequence. The reference's tightest case is
**C# major at 44100 Hz**: score **0.8058** against the 0.75 floor (a factor 1.07) and gap **0.0779** against the 0.05
floor (a factor 1.56); the minor fixtures clear the gap by 4x or more.

| fixture | programme (semitone offsets of the chord roots) | chord length | the numbers |
|---|---|---|---|
| C major, 44100, noise 0.05 | I-V-IV-I = 0, 7, 5, 0, every triad major | 22050 frames each | `C major`, `score` **0.8108**, gap **0.0989** |
| C# major, 44100, noise 0.05 | I-V-IV-I | 22050 each | `C# major`, **0.8058**, gap **0.0779** (the tightest of the twelve tonics) |
| F# major, 48000, noise 0.05 | I-V-IV-I | 24000 each | `F# major`, **0.8233**, gap **0.1504** |
| A major, 48000, no noise | I-V-IV-I | 24000 each | `A major`, **0.8044**, gap **0.1314** |
| A minor, 44100, noise 0.05 | i-vi-iii-vii = 0, 8, 3, 10, every triad minor | tonic **4 x** 22050, the rest 22050 | `A minor`, **0.8553**, gap **0.2430** |
| C# minor, 48000, noise 0.05 | i-vi-iii-vii, every triad minor | tonic 4 x 24000, the rest 24000 | `C# minor`, **0.8511**, gap **0.2121** |
| E minor, 48000, no noise | i-vi-iii-vii, every triad minor | tonic 4 x 24000, the rest 24000 | `E minor`, **0.8037**, gap **0.2112** |

The two programmes are the two shapes the estimator must not confuse: with the tonic chord as long as the others a
major I-V-IV-I is found in all twelve tonics, but a minor i-vi-iii-vii needs its tonic chord longer (four times does
it) - which is a fact about the Krumhansl-Kessler estimator of WP-1020, not something to fix here.

### Your own test (named cases required)
`tests/src/core/EstimateKeyFromAudioTest.cpp` must contain slots named exactly
`a_sine_lands_entirely_on_its_pitch_class`,
`the_tuning_reference_is_a4_at_440_hz`,
`the_analysed_range_ends_at_55_and_1046_5_hz`,
`windows_are_counted_and_a_shorter_buffer_has_no_answer`,
`the_mono_mix_of_the_two_channels_is_analysed`,
`silence_and_refused_requests_give_no_answer`,
`the_weight_is_a_squared_magnitude_and_the_notes_are_scaled_to_a_million`,
`a_chord_progression_is_detected_in_its_key`, `the_window_positions_are_pinned_by_an_impulse` and
`no_partial_tail_window_is_analysed`, and each must assert what its name says. Generate the signals in the
test (`std::sin` for the tones and the triads, a fixed linear congruential generator for the noise - not
`std::mt19937` with an unspecified seed) and hard-code only the expected values of the cases you test, with the
tolerances above. Cover at least: the 440 Hz anchor (weights, all other pitch classes empty, `notes`, the echoed
`sampleRate` / `frames` / `windows`); the 452 Hz and 455 Hz rounding anchors; the 56 / 54 / 1046 / 1047 Hz range
anchors; the `windows` boundary set and the refused `frames`; the **impulse rows** of the anchor table (the sums 744
and 992 pin where the windows sit) and the **12287-frame tail buffer** that must give no answer while the same buffer
at 12288 frames does; dual mono against left-only against right-only against anti-phase; digital silence and every
refused request of rule 1; the amplitude-doubling-times-four row and the 452 Hz `notes` lengths; a non-finite sample in
**each** channel of a tone that is only in the other one; the twelve-tone low-score buffer, which must come back with
its low score and not be refused; and the seven chord fixtures above - every triad of a fixture in that fixture's mode
- in both sample rates, with and without noise, asserted to the stated tolerance.

## Acceptance criteria
- [x] A 440 Hz sine of amplitude 0.5, 8192 frames at sample rate 8192, gives `windows` 1, `frames` and `sampleRate`
      echoed as given, `pitchClassWeight[9]` **1572864** and **0.0** (within 1.0) in all eleven other pitch classes,
      `notes[9].length` **1000000** and the other eleven lengths **0**.
- [x] The bin-to-pitch-class rule is exactly rule 7 with **A4 = 440 Hz**: 452 Hz gives 1310720 on A and 262144 on
      A# (with `notes` lengths 1000000 and 200000), 455 Hz gives 1572864 on A# and 0.0 on A.
- [x] The range is 55.0 Hz to 1046.5 Hz inclusive **per bin** (rule 6): 56 Hz keeps the bin-55 quarter
      (1310720 on A, 262144 on A#), 54 Hz leaves only its bin-55 sidelobe (262144), 1046 Hz keeps bin 1045 and 1046
      (1310720 on C, nothing on the out-of-range bin 1047), 1047 Hz leaves only its bin-1046 sidelobe (262144); at
      sampleRate 8372, where bin 1024 is exactly 1046.5 Hz, a 1046.5 Hz sine gives 1310720 on C: the top edge is included.
- [x] Geometry: `windows` is **1 / 1 / 2 / 3 / 4** for 8192 / 12287 / 12288 / 16384 / 20480 frames, `frames` echoed
      exactly; 0, 1, 4096 and 8191 frames give **no answer**; the same tone over twice as many windows weighs exactly
      twice as much (440 Hz: 1572864 for 8192 frames, 3145728 for 12288).
- [x] Window **positions**, not only their number (rule 2): a dual-mono impulse of 1.0 at frame 5120 of 12288 silent
      frames @ 8192 gives `windows` 2 and a **sum of the twelve weights of 744**, at frame 4096 of the same buffer
      **992**, and at frame 12288 of 16384 silent frames **992** (`windows` 3); and 12287 frames that are silent for
      frames 0 … 8191 and a loud 440 Hz tone from frame 8192 on give **no answer** - no padded, clipped or slid-back
      tail window - while the same signal in 12288 frames does.
- [x] The mono mix is the average of the samples before the transform (rule 3): a left-only 440 Hz tone weighs
      **393216** - a quarter of dual mono - a right-only tone weighs the same, and the same tone anti-phase in the two
      channels gives **no answer at all**.
- [x] `pitchClassWeight` is a squared magnitude (rule 8): amplitude 0.5 gives 1572864 at 440 Hz, amplitude 1.0 gives
      **6291456**. The twelve `notes` are `key` 0..11 in order with `length = round(weight * 1000000 / heaviest)`
      (rule 9) - checked on the 452 Hz anchor and on every chord fixture.
- [x] No answer (`std::nullopt`) for: digital silence, a null `buffer`, `sampleRate` 0 and negative, and `frames`
      below 8192. The key comes from `estimateKey` with nothing added (rule 10): the twelve-tone anchor buffer (one
      tone per pitch class, the bin-220 one at amplitude 0.4) **is** answered, with its `score` **0.3378** and its
      gap of **0.0326** intact - no score, confidence or gap threshold of this package's own may refuse it.
- [x] A non-finite sample counts as 0.0 **per channel before the mix** (rule 3): NaN, +Inf and -Inf in the left
      channel of a right-only tone each give bit-identical numbers to that tone with the left channel at 0.0
      (393216), **and the same three in the right channel of a left-only tone** do the same against a right channel
      of 0.0; nothing in the result is NaN, and a buffer whose channels are both non-finite gives no answer.
- [x] Chord progressions in several keys, both modes, with and without noise, at **44100 and 48000 Hz**, are
      detected to the stated tolerance: exactly the fixture's tonic and mode, `score >= 0.75`, and at least **0.05**
      above `runnerUpScore`, for the seven fixtures of the table (C, C#, F# and A major; A, C# and E minor) - each one
      with **every triad in the fixture's own mode** (`i-vi-iii-vii` with four minor triads, `I-V-IV-I` with four
      major ones).
- [x] The chromagram comes from the FFTW LMMS already links (`<fftw3.h>`, `fftwf_plan_dft_r2c_1d`,
      `fftwf_execute`) - no hand-rolled DFT, no new dependency, no change to `fft_helpers`.
- [x] The same buffer analysed twice gives bit-identical numbers, the buffer is not modified, and no state leaks
      between calls. Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including
      `EstimateKeyFromAudioTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no CLI action, no GUI, no widget, no piano-roll or editor integration, no
  project model, no `main.cpp` change, and no change to `src/core/CMakeLists.txt` / `tests/CMakeLists.txt` beyond the
  one added line each. Nothing here is wired into a song, a track or the copilot yet.
- **No change to WP-1020's `EstimateKey.h` / `EstimateKey.cpp`**, no extra candidates, no profile changes, no score
  adjustment, no blending of the two, and no second estimator.
- **Not specified, and deliberately untested**: what a buffer whose content lies *entirely* outside 55-1046.5 Hz
  reports. Its twelve weights are float rounding, its key is meaningless, and no rule here says it is refused - do
  **not** add a magnitude threshold, a "nothing in range" check or any other rule that would make such a buffer
  return nothing. Only the refusals of rule 1 and digital silence give no answer here. (WP-1020 also refuses a
  histogram whose twelve weights come out **exactly** equal; whether a non-silent buffer reaches that exactly is
  floating-point luck, so it is not specified, not required and not probed - do not write a case for it either.)
- No window size other than 8192 and no hop other than 4096; no other window function (no Hamming, no
  Blackman, no symmetric Hann); no zero-padding, no resampling, no sample-rate conversion, no phase vocoder, no
  spectral interpolation of a bin that falls between two semitones; no weighting of the pitch classes by octave or by
  bin count; no log-frequency or constant-Q analysis. Stereo only (`SampleFrame`): no multichannel, no mid/side, no
  file reading, no decoder, no per-track or per-clip iteration.
- No tuning other than A4 = 440 Hz and 12-tone equal temperament; no microtonal or just-intonation support; no
  per-note or per-onset output (this package answers for the whole buffer, once); no chromagram time series
  (`pitchClassWeight` is the sum over all windows - the "key changed halfway through" question is another package).
- No network except the local AI sidecar on 127.0.0.1 (and this package makes no call at all), no new dependency, no
  test fixtures added to `data/`, no audio files generated into the repository.

## Git
- Branch `wp-1030-estimate-key-from-audio` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1030: estimateKeyFromAudio - chromagram of an
  audio buffer fed to the key estimator`. Stage explicit paths only (never `git add -A`). Include
  `TASKS/WP-1030-estimatekeyfromaudio-chroma-audio-buffer.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What was written
Exactly the five files of the "Files" section, nothing else:
`include/EstimateKeyFromAudio.h`, `src/core/EstimateKeyFromAudio.cpp` (new), one added line each in
`src/core/CMakeLists.txt` (`core/EstimateKeyFromAudio.cpp` after `core/EstimateKey.cpp`) and in
`tests/CMakeLists.txt` (`src/core/EstimateKeyFromAudioTest.cpp` before `src/core/EstimateKeyTest.cpp`),
`tests/src/core/EstimateKeyFromAudioTest.cpp` (new), plus this task file. `git diff --stat` against the base:

```
 include/EstimateKeyFromAudio.h               |  83 ++++++
 src/core/CMakeLists.txt                      |   1 +
 src/core/EstimateKeyFromAudio.cpp            | 221 ++++++++++++++++++
 tests/CMakeLists.txt                         |   1 +
 tests/src/core/EstimateKeyFromAudioTest.cpp  | 862 ++++++++++++++++++++++++++++++++++++++++++++++++++
```

(The header's interface block is verbatim as specified; a whitespace-collapsing fragment check over the
header finds `struct ChromaAnalysis {`, all six member lines,
`-> std::optional<ChromaAnalysis>;` and
`LMMS_EXPORT auto estimateKeyFromAudio(const SampleFrame* buffer, f_cnt_t frames, int sampleRate)`.
The whole-word probe over the two library files finds none of the forbidden output words and no GUI /
`Engine` / `AudioEngine` / `ProjectJournal` reference; the only non-standard include in the .cpp is
`<fftw3.h>`.)

### Build - warning-free
```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1030-estimatekeyfromaudio-chroma-audio-buffer/build/lzb.gd0YYI
$ grep -c "warning:" "$B/lz_build.log"
0
```
(Exit status 0; the full log contains zero `warning:` lines.)

### Unit tests - EstimateKeyFromAudioTest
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
PASS   : EstimateKeyFromAudioTest::the_weight_is_a_squared_magnitude_and_the_notes_are_scaled_to_a_million()
PASS   : EstimateKeyFromAudioTest::a_chord_progression_is_detected_in_its_key()
PASS   : EstimateKeyFromAudioTest::the_window_positions_are_pinned_by_an_impulse()
PASS   : EstimateKeyFromAudioTest::no_partial_tail_window_is_analysed()
PASS   : EstimateKeyFromAudioTest::cleanupTestCase()
Totals: 12 passed, 0 failed, 0 skipped, 0 blacklisted, 169ms
********* Finished testing of EstimateKeyFromAudioTest *********
```
All ten required slot names are present and each asserts what its name says; the anchor numbers are
asserted with the stated tolerances (relative 1e-5, 1.0 absolute against 0, `notes[].length` exactly)
and the chord fixtures to the stated tolerance (tonic and mode exact, `score >= 0.75`, gap `>= 0.05`).
Measured chord-fixture numbers from this implementation (same LCG fixture code) were, e.g.,
C major @ 44100: score 0.8101, gap 0.0974; C# major @ 44100: 0.8074 / 0.0810; F# major @ 48000:
0.8223 / 0.1481; A major @ 48000: 0.8044 / 0.1314; A minor @ 44100: 0.8558 / 0.2422; C# minor @ 48000:
0.8507 / 0.2119; E minor @ 48000: 0.8037 / 0.2112 - every one clears the floors, and the deviations
from the table's digits are in the fourth decimal as the task file predicts for a different noise
sequence. The twelve-tone low-score buffer comes back answered with its score 0.3378 and gap 0.0326
intact.

### Unit tests - every test in the tree passes
```
$ for t in "$B"/tests/*Test; do echo "$(basename "$t"): $("$t" | grep '^Totals:')"; done
AiDataTest: Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 497ms
AiJobRecordsTest: Totals: 13 passed, 0 failed, 0 skipped, 0 blacklisted, 507ms
AiSidecarClientTest: Totals: 23 passed, 0 failed, 0 skipped, 0 blacklisted, 16369ms
ArrayVectorTest: Totals: 39 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
AudioAnalysisTest: Totals: 11 passed, 0 failed, 0 skipped, 0 blacklisted, 504ms
AudioBufferTest: Totals: 31 passed, 0 failed, 0 skipped, 0 blacklisted, 2ms
AudioEngineTeardownTest: Totals: 5 passed, 0 failed, 0 skipped, 0 blacklisted, 604ms
AutomatableModelTest: Totals: 6 passed, 0 failed, 0 skipped, 0 blacklisted, 488ms
AutomationTrackTest: Totals: 9 passed, 0 failed, 0 skipped, 0 blacklisted, 471ms
BandEnergyTest: Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 35ms
ControlCatalogTest: Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 507ms
DetectClipKeyTest: Totals: 14 passed, 0 failed, 0 skipped, 0 blacklisted, 531ms
EstimateKeyFromAudioTest: Totals: 12 passed, 0 failed, 0 skipped, 0 blacklisted, 181ms
EstimateKeyTest: Totals: 13 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
EstimateTempoTest: Totals: 18 passed, 0 failed, 0 skipped, 0 blacklisted, 534ms
Loudness1770Test: Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 118ms
MathTest: Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
ProjectSummaryTest: Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 493ms
ProjectVersionTest: Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 0ms
QuantizeNotesTest: Totals: 14 passed, 0 failed, 0 skipped, 0 blacklisted, 70ms
RelativePathsTest: Totals: 6 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
SampleTrackExportTest: Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 474ms
SongLoadTest: Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 498ms
StemBundleTest: Totals: 21 passed, 0 failed, 0 skipped, 0 blacklisted, 4ms
StemImportTest: Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 481ms
StemIntegrityTest: Totals: 27 passed, 0 failed, 0 skipped, 0 blacklisted, 707ms
StemResidualTest: Totals: 14 passed, 0 failed, 0 skipped, 0 blacklisted, 535ms
StemSplitJobTest: Totals: 16 passed, 0 failed, 0 skipped, 0 blacklisted, 15239ms
TimelineTest: Totals: 6 passed, 0 failed, 0 skipped, 0 blacklisted, 516ms
```
29 test binaries, 0 failures.

### Acceptance criteria, one by one
Every criterion is asserted by a named slot of `EstimateKeyFromAudioTest` (slot names as required),
and all pass in the run above:
1. 440 Hz anchor (`a_sine_lands_entirely_on_its_pitch_class`): `windows` 1, echoes exact,
   `pitchClassWeight[9]` 1572864 ± 1e-5 relative, all other weights ≤ 1.0 absolute, lengths 1000000 / 0.
2. A4 = 440 rounding (`the_tuning_reference_is_a4_at_440_hz`): 452 Hz → 1310720 / 262144 with lengths
   1000000 / 200000; 455 Hz → 1572864 on A#, 0.0 on A; plus the bin-82@44100 and bin-75@48000 anchors.
3. Range per bin, edges included (`the_analysed_range_ends_at_55_and_1046_5_hz`): 56 / 54 / 1046 /
   1047 Hz and 1046.5 Hz @ 8372 all give exactly the table's numbers.
4. Geometry (`windows_are_counted_and_a_shorter_buffer_has_no_answer`): 1 / 1 / 2 / 3 / 4 for
   8192 / 12287 / 12288 / 16384 / 20480 with `frames` echoed exactly; 0 / 1 / 4096 / 8191 refused;
   1572864 → 3145728 over twice the windows.
5. Window positions (`the_window_positions_are_pinned_by_an_impulse`,
   `no_partial_tail_window_is_analysed`): impulse weight sums 744 / 992 / 992 / 744 /
   722.7249634505312 as tabulated; the 12287-frame silent-head buffer gives `std::nullopt` while the
   12288-frame one is answered with `pitchClassWeight[9]` far above 0.
6. Mono mix (`the_mono_mix_of_the_two_channels_is_analysed`): left-only and right-only 393216, dual
   mono 1572864, anti-phase `std::nullopt`.
7. Squared magnitude and notes rule (`the_weight_is_a_squared_magnitude_and_the_notes_are_scaled_to_a_million`):
   0.5 / 1.0 / 0.125 → 1572864 / 6291456 / 98304; lengths checked exactly on 452 Hz and re-derived from
   the weights on every chord fixture (`lengthMismatches`), with `notes[i].key == i`.
8. Refusals and no added filter (`silence_and_refused_requests_give_no_answer`): silence, null buffer,
   sampleRate 0 and negative, `frames` < 8192 all `std::nullopt`; the twelve-tone buffer is answered
   with score 0.3378 ± 1e-4, runner-up 0.3052 ± 1e-4 and gap 0.0326 intact.
9. Non-finite per channel (`the_mono_mix_of_the_two_channels_is_analysed`): NaN / +Inf / -Inf in the
   left channel of a right-only tone, and the same three in the right channel of a left-only tone, are
   each **bit-identical** (`memcmp` of the twelve doubles, exact `==` on notes and key) to the
   corresponding 0.0-channel analysis (393216); every reported number is finite; NaN-left + Inf-right
   with no tone gives no answer.
10. Chord fixtures (`a_chord_progression_is_detected_in_its_key`): the seven fixtures of the table,
    every triad in the fixture's mode (four major triads in `I-V-IV-I`, four minor ones in
    `i-vi-iii-vii` with the tonic chord four times as long), at 44100 and 48000 with and without noise,
    each asserted to the stated tolerance (see measured numbers above).
11. FFTW, no new dependency: the .cpp calls `fftwf_plan_dft_r2c_1d` / `fftwf_execute` /
    `fftwf_destroy_plan` from `<fftw3.h>` as `BandEnergy.cpp` does; no DFT written by hand,
    `fft_helpers` untouched, CMakeLists changes are the two single lines above.
12. Determinism and purity (`a_sine_lands_entirely_on_its_pitch_class`): the same buffer analysed
    twice, with unrelated analyses in between, is bit-identical (`memcmp`), the buffer compares equal
    to a copy taken before the calls, and every anchor passed identically in the separately-built
    standalone driver and in two test runs - across processes.

### Notes / PROPOSE
- No `PROPOSE:` notes; nothing outside the five files needed to change.
- The first build attempt failed on five `QVERIFY2(sumMismatch(...))` conditions in the *test* passing
  a `QString` where a `bool` is required; fixed with `.isEmpty()`, rebuilt with
  `lz_build.sh ... --test --out "$B"`. Nothing in the library or spec changed.
- Not pushed, not merged; branch `wp-1030-estimate-key-from-audio` from the integration base HEAD.
