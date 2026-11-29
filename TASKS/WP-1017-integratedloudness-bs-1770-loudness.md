---
id: WP-1017
title: measureLoudness() - integrated loudness (LUFS) per ITU-R BS.1770-4 and sample peak in dBFS
phase: C
status: ready
depends_on: []
estimate_agent_hours: 3
human_review: none
touches: [include/Loudness1770.h, src/core/Loudness1770.cpp, src/core/CMakeLists.txt, tests/src/core/Loudness1770Test.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §"Read the session" ends with *"Sound: `lmms rendertracks` renders every track to its own file →
our analysis tools per track (loudness, spectrum, clipping, masking between tracks)"*, and §Keep lists
*"analysis/loudness CLIs as"* the scoring tools the copilot calls. WP-1015 (`AudioAnalysis`) delivers peak, RMS,
DC, clipping and silence - and its own Out of scope says *"No spectrum / FFT / loudness (LUFS)"*. LUFS is a
different measurement, not a variant of those numbers: it is K-weighted, gated and averaged over 400 ms blocks, and
it is the only level number that answers "is this track at broadcast/ streaming loudness". This package is that
measurement and nothing else: one core function over an in-memory buffer. Nothing consumes it yet - no CLI, no GUI,
no meter widget, no LLM call.

What actually exists on `main` (measured, verify it yourself):
- **No loudness code exists to reuse.** `grep -rniE 'lufs|bs\.?1770|ebur|k-?weight' src include` hits only
  `src/core/lv2/Lv2Manager.cpp:90` and `:137`, which are entries in a list of allowed LV2 plugin URIs
  (`"http://gareus.org/oss/lv2/meters#EBUr128"`, `"https://github.com/klangfreund/lufsmeter"`) - a plugin
  allow-list, not a measurement. Write your own from the formulas below.
- Types: `sample_t` is `float`, `f_cnt_t` is `std::uint64_t` (**unsigned** - a negative frame count is not a case
  that can reach you), `ch_cnt_t`, `DEFAULT_CHANNELS = 2` (`include/LmmsTypes.h`). `LMMS_EXPORT` comes from
  `include/lmms_export.h`. `std::optional` return values are already the house style
  (`SampleDecoder::decode` returns `std::optional<Result>`).
- Cross-check, for your own benefit: an independent BS.1770-4 implementation (`ffmpeg -af ebur128=peak=sample`)
  gives, for signals like the ones you will generate: a **full-scale 1 kHz mono sine = -3.01 LUFS** (the classic
  BS.1770 anchor), a 1 kHz sine with peak 0.25 = **-15.05 LUFS** with sample peak -12.04 dBFS, and the same tone
  duplicated into both channels of a stereo buffer = **-12.04 LUFS** (+3.01 LU). K-weighting is ~0 dB at 1 kHz by
  construction, which is why those two numbers differ by exactly the amplitude. Everything the acceptance check
  asserts was produced with the coefficient tables given below and agrees with that implementation to
  **0.007 dB or better over 36 signals** (both sample rates, both gates, the geometry boundaries, DC, clicks).

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/Loudness1770.h` (new) - the struct and the function below, in `namespace lmms`, include guard
  `LMMS_LOUDNESS1770_H`, GPL header like `include/MicroTimer.h`. It needs `<optional>`, `"LmmsTypes.h"` and
  `"lmms_export.h"` - nothing else.
- `src/core/Loudness1770.cpp` (new) - the implementation. No GUI header may be included here.
- `src/core/CMakeLists.txt` - ONE added line `	core/Loudness1770.cpp`, keeping that list in its existing sorted
  order. Add nothing else, change nothing else.
- `tests/src/core/Loudness1770Test.cpp` (new) - QtTest class `Loudness1770Test`,
  `QTEST_GUILESS_MAIN(Loudness1770Test)`.
- `tests/CMakeLists.txt` - ONE added line `	src/core/Loudness1770Test.cpp`, keeping that list in its existing
  sorted order.
(+ `TASKS/WP-1017-integratedloudness-bs-1770-loudness.md` with the Handoff report filled.)

### Interface (exact)
```cpp
struct LoudnessLevels
{
	int sampleRate = 0;
	int channels = 0;
	f_cnt_t frames = 0;
	double duration = 0.0;        // frames / sampleRate, 0.0 if sampleRate <= 0

	std::optional<double> integratedLufs;   // empty when nothing passed both gates
	std::optional<double> samplePeakDbFs;   // empty when the loudest sample is exactly zero
};

LMMS_EXPORT auto measureLoudness(const sample_t* interleaved, f_cnt_t frames,
	int channels, int sampleRate) -> LoudnessLevels;
```
`interleaved` holds `frames` frames of `channels` channels, channel-major (`frame * channels + channel`).
The struct is declared exactly like that, with no constructor of its own: a **default-constructed**
`LoudnessLevels` reports `sampleRate` 0, `channels` 0, `frames` 0, `duration` 0.0 and **both optionals empty**;
`measureLoudness` fills the four plain fields in afterwards.
The four plain fields always echo the request back, also for a request that cannot be measured. The buffer is only
read. The values are **returned, never printed**: no `qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`,
`qCDebug`, `qCInfo`, `qCWarning`, `qCCritical`, `clog`, `cout`, `cerr`, `stdout`, `stderr`, `printf`, `puts`,
`fputs`, `fprintf` in `src/core/Loudness1770.cpp`.

### The measurement (normative)
1. **Supported requests**: `channels` 1 or 2, `sampleRate` 44100 or 48000. For `interleaved == nullptr`,
   `frames == 0`, `channels < 1`, `channels > 2` or any other sample rate: return with **both** optionals empty
   (and `samplePeakDbFs` empty too - an unsupported request is not measured at all), after echoing the four plain
   fields. A null buffer is refused the same way however large `frames` is: `measureLoudness(nullptr, 48000, 2,
   48000)` echoes `frames` 48000, `channels` 2, `sampleRate` 48000 and `duration` 1.0 and reads nothing; a
   refused request echoes `duration` too (`0.0` when `frames` is 0 or the rate is <= 0).
2. **K-weighting** - two biquads in series, this order (high shelf first, then high-pass), Direct Form I,
   `y[n] = b0 x[n] + b1 x[n-1] + b2 x[n-2] - a1 y[n-1] - a2 y[n-2]`, **all filter state zero at the start of every
   call** (and independent state per channel - a second call over the same buffer must give the same answer; and
   nothing may survive the call either: measuring a buffer of zeros straight after a buffer of a constant 1000.0
   gives no loudness and no peak):

   | rate | stage | b0 | b1 | b2 | a1 | a2 |
   |---|---|---|---|---|---|---|
   | 48000 | shelf | 1.53459724974977 | -2.69280222383724 | 1.19968539563715 | -1.69180829701742 | 0.733288718567105 |
   | 48000 | high-pass | 1.0 | -2.0 | 1.0 | -1.990047456620287 | 0.990072250366686 |
   | 44100 | shelf | 1.53034265175618 | -2.65260806740672 | 1.17074236865423 | -1.66515082358286 | 0.713627776586552 |
   | 44100 | high-pass | 1.0 | -2.0 | 1.0 | -1.9891696798867 | 0.989199039906759 |

   These are the house definition (both rates come from the same analogue design - the standard's published
   +4 dB high shelf at ~1682 Hz with Q ~ 0.707 followed by a ~38 Hz high-pass - re-warped per rate by the bilinear
   transform, fitted to and validated against an independent implementation as noted above). **Use these numbers.**
   The coefficient sets that circulate in third-party code differ from them by up to ~0.1 LU at 48 kHz and up to
   0.4 LU at 44.1 kHz, which the tolerance below does not forgive at 44.1 kHz.
3. **Power**: for every frame, `power = sum over channels of y2^2` where `y2` is that channel's K-weighted output -
   every channel counts with weight 1.0 (mono and stereo alike; stereo is not averaged). Accumulate in `double`.
   A sample that is not finite (NaN, +Inf, -Inf) counts as **0.0**, both for the filters and for the peak scan.
4. **Gating blocks**: `length = (4 * sampleRate + 5) / 10`, `step = (sampleRate + 5) / 10` (integer division:
   19200/4800 at 48 kHz, 17640/4410 at 44.1 kHz - 400 ms with 75 % overlap). Blocks start at 0, `step`, `2 * step`,
   ... and only blocks lying completely inside the buffer count (`start + length <= frames`): a buffer shorter than
   one block has no blocks and therefore no loudness.
5. **Loudness of a block**: `L(z) = -0.691 + 10 * log10(z)`, `z` = mean K-weighted power of that block;
   `z <= 0` gives -infinity.
6. **Absolute gate**: keep the blocks with `L(z) > -70.0` (**strictly** greater).
7. **Relative gate**: computed from and applied to **the blocks the absolute gate kept**, never to all blocks:
   `G = L(mean of their z) - 10.0`, then keep those of the same set with `L(z) > G` (**strictly**). The two gates
   are chained - a block the absolute gate rejected contributes nothing to that mean, cannot lower `G`, and can
   never be brought back by the relative gate.
8. **Integrated loudness**: `integratedLufs = L(mean z of the blocks that passed both gates)` - the mean is over
   the blocks that survived **both** gates, so an absolute-gated block is in neither mean. If no block passed
   the absolute gate, or none passed the relative gate, the optional is empty.
9. **Sample peak**: `samplePeakDbFs = 20 * log10(max |x|)` over the **input** samples - before K-weighting, over
   all channels; empty exactly when that maximum is 0. It is reported even when the loudness is not (a buffer
   shorter than one block still has a peak).
10. `duration = frames / sampleRate` as a `double`, `0.0` when `sampleRate <= 0`.

### Tolerance and the anchors you can check yourself
`integratedLufs` is compared to 4 decimals within **0.15 LU**, `samplePeakDbFs` within **0.02 dB**. Generated
float buffers with the signals above give:

| signal | integratedLufs | samplePeakDbFs |
|---|---|---|
| 1 kHz sine, amplitude 0.25, mono, 5 s @ 48000 | -15.0510 | -12.0412 |
| same @ 44100 | -15.0466 | -12.0413 |
| 50 Hz sine, 0.25, mono, 5 s @ 48000 | -19.6780 | -12.0412 |
| 5 kHz sine, 0.25, mono, 5 s @ 48000 | -11.7337 | -12.0412 |
| 1 kHz sine, amplitude 1.0, mono, 3 s @ 48000 | -3.0098 | 0.0000 |
| that 1 kHz/0.25 tone in both channels of a stereo buffer | -12.0407 | -12.0412 |
| stereo, left = that tone, right all zero | -15.0510 | -12.0412 |
| stereo, left amplitude 0.125, right 0.5 (the loud channel is the right one) | -8.7671 | -6.0206 |
| 1 kHz sine, amplitude 0.00043199, mono, 3 s | *empty* | -67.2905 |
| 1 kHz sine, amplitude 0.000462416, mono, 3 s | -69.7091 | -66.6993 |
| 4 s of amplitude 0.05 then 4 s 20 dB quieter, both channels | -26.1844 | -26.0206 |
| the same with the quiet half 12.5 dB down | -28.7927 | -26.0206 |
| the same with the quiet half 13.5 dB down | -26.1785 | -26.0206 |
| that 13.5 dB clip again, then 20 s of digital silence (28 s, stereo) | -26.1785 | -26.0206 |
| 1 kHz sine, mono 48 kHz: 4 s at 0.000795 then 4 s at 0.000355 | -65.1348 | -61.9927 |
| 1 s @ 48000, a 1 kHz/0.25 tone in its first 400 ms only | -17.0920 | -12.0412 |
| 19200 frames @ 48000 / 19199 frames @ 48000 of that tone | -15.0513 / *empty* | -12.0412 |
| 17640 frames @ 44100 / 17639 frames @ 44100 | -15.0468 / *empty* | -12.0413 |
| 20 Hz sine, amplitude 1.0, mono, 3 s @ 48000 | -16.9771 | 0.0000 |
| a single sample of -1.25 in a sea of zeros, 3 s @ 48000 | -37.7597 | 1.9382 |
| constant 0.5 (DC), 3 s @ 48000 | -32.2985 | -6.0206 |
| 3 s of stereo silence | *empty* | *empty* |

Do not paste this table into your test: generate the signals and compare against values you computed, as required
below. It is here so you can see what the standard's shape is supposed to do (the 50 Hz tone is ~4.6 LU under the
1 kHz one because of the high-pass; the 400 ms-in-1 s clip is ~2 LU under the same tone playing all second because
of the 75 % overlap; the quiet half of a two-part clip disappears at ~12.8 dB of separation; appending 20 s of
silence to that clip changes nothing at all, because the silent blocks are already out of the set the relative gate
is measured against; and in the last row the -72 LUFS half is out before the relative gate is reached, so the
answer is the loud half alone (-65.13) and not the -67.22 that comparing every block against `G` would give).

### Your own test (named cases required)
`tests/src/core/Loudness1770Test.cpp` must contain slots named exactly
`integrated_loudness_of_a_generated_sine_matches_the_known_answer`,
`channel_weights_dual_mono_and_silent_channel`,
`gates_absolute_and_relative_at_their_boundaries`,
`gating_block_geometry_and_overlap` and
`sample_peak_of_the_unfiltered_input`, and they must assert what their names say. Generate the signals in the test
(sines from `std::sin`, buffers shorter than one block, a two-part clip, a click, DC, silence) and compare with
`std::optional` checks. Cover at least: a known sine at **both** sample rates and the metadata echo
(`sampleRate`, `channels`, `frames`, `duration`); dual-mono exactly 3.0103 LU above the same mono tone, and a
stereo buffer whose right channel is all zeros measuring the same as the mono one; the absolute gate on both sides
of -70 LUFS and the relative gate on both sides of its threshold (a separation just below and just above the flip),
**including the chaining of the two gates** (a two-part clip whose quiet part is below -70 LUFS, and the same clip
with a long silent run appended, each measuring the loud part alone); the 75 % overlap effect of a 400 ms tone
inside a 1 s clip, and `length` frames measurable versus `length - 1`
frames not, at **both** rates; a 20 Hz full-scale tone reporting peak 0.0 dBFS while its loudness is ~17 LU lower,
a click of -1.25 reporting +1.94 dBFS, exact silence reporting no peak; and silence, `channels` 0 and 3, and an
unsupported sample rate each giving no value while still echoing the request (`duration` included), a `nullptr`
buffer with a non-zero frame count the same, and a default-constructed `LoudnessLevels` reporting 0, 0, 0, 0.0 with
both optionals empty.

## Acceptance criteria
- [ ] A 1 kHz sine of amplitude 0.25 in mono at 48 kHz measures -15.05 LUFS with sample peak -12.04 dBFS, and at
      44.1 kHz -15.05 LUFS; a 50 Hz tone of the same amplitude is ~4.6 LU quieter and a 5 kHz tone ~3.3 LU louder
      (the K-weighting shape), and a full-scale 1 kHz sine is -3.01 LUFS. Within 0.15 LU.
- [ ] `samplePeakDbFs` comes from the **input**: a full-scale 20 Hz tone gives 0.0 dBFS even though its K-weighted
      loudness is -17.0 LUFS, and a single sample of -1.25 gives +1.94 dBFS. A buffer shorter than one block still
      gets a peak. Exact silence gives no peak.
- [ ] Every channel counts with weight 1.0: the same tone duplicated into both channels of a stereo buffer is
      3.0103 LU above the mono measurement (within 0.02 LU), and a stereo buffer with a silent right channel
      measures the same as the mono one. Uneven channels sum in power (0.125 in the left with 0.5 in the right
      gives -8.77 LUFS), and the peak is the loudest sample of either channel there, -6.02 dBFS.
- [ ] 400 ms blocks with 75 % overlap: a 1 kHz tone occupying only the first 400 ms of a 1 s clip measures
      -17.09 LUFS, not the -15.05 of the tone alone (no overlap would give -15.05, 50 % overlap -16.30).
- [ ] Complete blocks only, at both rates: exactly 19200 frames @ 48 kHz (17640 @ 44.1 kHz) gives a value, one
      frame less gives none, one frame more gives the same value.
- [ ] Absolute gate: a 1 kHz tone at amplitude 0.00043199 (about -70.3 LUFS) gives **no** value, at 0.000462416
      (about -69.7 LUFS) gives a value of about -69.71 LUFS.
- [ ] Relative gate: a clip that is loud for 4 s and then quieter by 20 dB measures the loud part alone
      (-26.18 LUFS); with the quiet half 12.5 dB down both halves are kept (-28.79 LUFS) and with 13.5 dB the quiet
      half is dropped (-26.18 LUFS) - i.e. the threshold is 10 LU below the ungated mean, not more and not less,
      and it is applied at all.
- [ ] The gates are chained: the mean that `G` is measured against, and the set the relative gate selects from,
      are both the absolute-gated blocks only. Appending 20 s of digital silence to the 13.5 dB clip above leaves
      the answer at -26.1785 LUFS (a `G` taken over all blocks gives -28.95), and 4 s at 0.000795 followed by 4 s
      at 0.000355 - about -65 and about -72 LUFS - measures -65.1348 LUFS, the loud half alone (selecting every
      block above `G` instead gives -67.22).
- [ ] DC is attenuated by the high-pass: a constant 0.5 measures -32.30 LUFS. A NaN or Inf sample counts as 0.0
      (a buffer of all NaNs and a buffer of all Infs each give no loudness and no peak; NaNs inside a tone leave the
      tone's own answer intact).
- [ ] Unsupported requests are refused without measuring: `channels` 0, 3 or negative, a sample rate other than
      44100/48000, `frames` 0 and a null buffer give both optionals empty while `sampleRate`, `channels`, `frames`
      and `duration` are echoed (`duration` 0.0 for a rate <= 0). A null buffer is refused with a non-zero frame
      count too: `measureLoudness(nullptr, 48000, 2, 48000)` echoes `frames` 48000, `channels` 2, `sampleRate`
      48000 and `duration` 1.0 and measures nothing. A default-constructed `LoudnessLevels` reports 0, 0, 0, 0.0
      and both optionals empty.
- [ ] The buffer is not modified, no state leaks between calls (two calls over the same buffer agree), and each
      channel keeps its own filter state. Nothing survives a call: measuring 19200 mono frames at 48 kHz of zeros
      **immediately after** measuring 19200 mono frames of a constant 1000.0 (which itself reports a peak of
      +60.0 dBFS) gives neither a loudness nor a peak, and a tone measured before and after that loud call gives
      the same number twice.
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `Loudness1770Test`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no GUI, no widget, no meter, no `main.cpp`/CLI, no change to `AudioAnalysis`,
  `SampleDecoder`, `SampleBuffer`, `Sample`, `AudioBuffer`, `Mixer` or any other existing class, and no change to
  `src/core/CMakeLists.txt` / `tests/CMakeLists.txt` beyond the one added line each.
- No momentary / short-term loudness, no loudness range (`LRA`), no per-block or time-sliced output, no gating
  profile variants, no loudness normalization or gain suggestion (later packages).
- Sample peak only - **no** true-peak / inter-sample peak estimation, no resampling, no dithering.
- Only 44100 and 48000 Hz, 1 and 2 channels. Do not synthesize K-weighting coefficients for other rates, and do not
  resample to 48 kHz: report no value.
- No file reading (that is WP-1015's `SampleDecoder` path), no new dependency, no network, no test fixtures added to
  `data/`.

## Git
- Branch `wp-1017-loudness-lufs` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1017: measureLoudness - integrated loudness (LUFS) per BS.1770-4 and sample peak`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1017-integratedloudness-bs-1770-loudness.md`
  with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### Files (exactly the 5 + this task file)
`include/Loudness1770.h`, `src/core/Loudness1770.cpp` (new), `src/core/CMakeLists.txt` (one added line
`core/Loudness1770.cpp` between `core/LocklessAllocator.cpp` and `core/MeterModel.cpp`),
`tests/src/core/Loudness1770Test.cpp` (new), `tests/CMakeLists.txt` (one added line
`src/core/Loudness1770Test.cpp` between `ControlCatalogTest.cpp` and `MathTest.cpp`).

### Build + tests (real commands, real output)

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
```

Configure and compile were warning-free (`grep -ci warning $B/lz_build.log` → `0`). The first ctest run
found exactly one failure — a bug in my own test (a reused `levels` variable compared against the wrong
result, not an implementation error); fixed in the test and rebuilt into the same dir with

```
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"
BUILD_DIR=/home/shubhankar_dgx/qwen-scratch/par/WP-1017-integratedloudness-bs-1770-loudness/build/lzb.Sx5Qfl
```

Full suite afterwards:

```
$ QT_QPA_PLATFORM=offscreen ctest --test-dir build/lzb.Sx5Qfl/tests --output-on-failure -j 8
...
21/21 Test  #3: AiSidecarClientTest ..............   Passed   15.92 sec

100% tests passed, 0 tests failed out of 21

Total Test time (real) =  15.92 sec
```

The new test:

```
$ build/lzb.Sx5Qfl/tests/Loudness1770Test
********* Start testing of Loudness1770Test *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : Loudness1770Test::initTestCase()
PASS   : Loudness1770Test::integrated_loudness_of_a_generated_sine_matches_the_known_answer()
PASS   : Loudness1770Test::channel_weights_dual_mono_and_silent_channel()
PASS   : Loudness1770Test::gates_absolute_and_relative_at_their_boundaries()
PASS   : Loudness1770Test::gating_block_geometry_and_overlap()
PASS   : Loudness1770Test::sample_peak_of_the_unfiltered_input()
PASS   : Loudness1770Test::cleanupTestCase()
Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 87ms
********* Finished testing of Loudness1770Test *********
```

### Independent cross-check against the anchor table
Before writing the test I compiled `src/core/Loudness1770.cpp` standalone (g++ -std=c++17 -Wall -Wextra,
stub `LMMS_EXPORT`, in a scratch dir outside the repo) and ran every row of the spec's anchor table.
Every row reproduced its listed values to at most **0.00005 dB** deviation, e.g.

```
1k/0.25 mono 5s 48k          dLUFS=+0.0000 dpeak=+0.00000 | want -15.0510/-12.0412 got -15.0510/-12.0412
1k/0.25 mono 5s 44.1k        dLUFS=+0.0000 dpeak=+0.00005 | want -15.0466/-12.0413 got -15.0466/-12.0413
1k/1.0 mono 3s 48k           dLUFS=+0.0000 dpeak=+0.00000 | want -3.0098/0.0000 got -3.0098/0.0000
dual mono 5s 48k             dLUFS=+0.0000 dpeak=+0.00000 | want -12.0407/-12.0412
stereo L0.125 R0.5           dLUFS=+0.0000 dpeak=+0.00000 | want -8.7671/-6.0206
1k/0.00043199 mono 3s        LUFS=empty peak=present      | want LUFS=empty peak=-67.2905
4s 0.05 + 4s -20dB stereo    dLUFS=+0.0000                | want -26.1844
same, quiet -12.5dB          dLUFS=-0.0000                | want -28.7927
same, quiet -13.5dB          dLUFS=+0.0000                | want -26.1785
same -13.5dB + 20s silence   dLUFS=+0.0000                | want -26.1785
4s 0.000795 + 4s 0.000355    dLUFS=+0.0000                | want -65.1348
1s clip, tone in first 400ms dLUFS=-0.0000                | want -17.0920
19200/19199 frames 48k       -15.0513 / LUFS=empty        | want same
17640/17639 frames 44.1k     -15.0468 / LUFS=empty        | want same
click -1.25 mono 3s          dLUFS=+0.0000 dpeak=+0.00000 | want -37.7597/1.9382
DC 0.5 mono 3s               dLUFS=+0.0000                | want -32.2985
3s stereo silence / all-NaN / all-Inf                     | all empty/empty
NaN every 997th frame in tone LUFS=-15.0507               | want -15.0510 within 0.15
```

(The click row is mono. The harness was scratch tooling, not committed; the QtTest then re-measures all
of it inside the repo's own test suite.)

### Acceptance criteria — where each is proven
- 1 kHz sine 0.25 → -15.05/-12.04 at 48 kHz, -15.05 at 44.1 kHz; 50 Hz ~4.6 LU quieter; 5 kHz ~3.3 LU
  louder; full-scale sine -3.01: `integrated_loudness_of_a_generated_sine_matches_the_known_answer`.
- Peak from the input: 20 Hz full-scale 0.0 dBFS vs -17.0 LUFS; click -1.25 → +1.94 dBFS; short buffer
  gets a peak; exact silence none: `sample_peak_of_the_unfiltered_input`.
- Weight 1.0 per channel: dual mono +3.0103 LU (within 0.02); silent channel changes nothing (both
  sides, so filter state is per-channel); 0.125/0.5 → -8.77 LUFS with -6.02 dBFS peak:
  `channel_weights_dual_mono_and_silent_channel`.
- 75 % overlap: 400 ms tone in 1 s → -17.09: `gating_block_geometry_and_overlap`.
- Complete blocks only, both rates (19200/19199/19201 @ 48 kHz, 17640/17639 @ 44.1 kHz): same slot.
- Absolute gate both sides (-70.3 → none, -69.7 → -69.71); relative gate at 20/12.5/13.5 dB:
  `gates_absolute_and_relative_at_their_boundaries`.
- Chained gates: 13.5 dB clip + 20 s silence → -26.1785; 0.000795/0.000355 → -65.1348: same slot.
- DC 0.5 → -32.30; all-NaN and all-Inf → nothing; NaNs inside a tone intact: first slot.
- Refused requests (channels 0/3/-1, foreign rates, frames 0, nullptr with 48000 frames, rates 0 and
  -48000 → duration 0.0) echoing all four fields; default-constructed struct 0/0/0/0.0 + both empty:
  `sample_peak_of_the_unfiltered_input`.
- Buffer not modified (byte-compare before/after), two calls agree bit-for-bit, tone before/after a
  +60 dBFS call identical, zeros right after the constant 1000.0 → no loudness and no peak:
  first and last slot.
- No printing: `grep -nE 'qDebug|qInfo|qWarning|qCritical|qFatal|qCDebug|qCInfo|qCWarning|qCCritical|
  clog|cout|cerr|stdout|stderr|printf|puts|fputs|fprintf' src/core/Loudness1770.cpp` → no matches.
- Build warning-free (0 warning lines in `lz_build.log`); ctest: `100% tests passed, 0 tests failed out
  of 21`, `Loudness1770Test` included.

### Notes
- No `PROPOSE:` items. Nothing outside the 5 files touched.
- Git: branch `wp-1017-loudness-lufs` from HEAD 677606523, one commit, not pushed, not merged.
