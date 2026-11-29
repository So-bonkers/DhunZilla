---
id: WP-1021
title: bandEnergies() - mean power per frequency band, in the mono mix and per channel, over a stereo buffer
phase: C
status: ready
depends_on: []
estimate_agent_hours: 3
human_review: none
touches: [include/BandEnergy.h, src/core/BandEnergy.cpp, src/core/CMakeLists.txt, tests/src/core/BandEnergyTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §4b ("the copilot reads the session") wants the mixer's problems stated in words: the copilot has
to answer *"what is muddy"* and *"which tracks mask each other below 200 Hz"*. Both questions start from the same
measured fact: how much of a rendered buffer's power sits in each band of a low-frequency view (… 60 / 120 / 200 /
400 Hz …), track by track. Nothing in this fork can answer that today (measured on `main`, verify it yourself):

- **WP-1015's `AudioAnalysis` measures no spectrum.** `include/AudioAnalysis.h` gives peak, RMS, DC offset, clipped
  samples and silence; its own Out of scope says *"No spectrum / FFT / loudness (LUFS)"*.
- **WP-1017's `Loudness1770` is one number for the whole spectrum** - K-weighted, gated, no bands.
- **The FFT library is already there and already used**: CMake finds FFTW3 single precision
  (`cmake/modules/FindFFTW.cmake`, `${FFTW3F_LIBRARIES}` in `LMMS_REQUIRED_LIBS` in `src/CMakeLists.txt`) and
  `src/core/Oscillator.cpp:226` calls `fftwf_plan_dft_r2c_1d(OscillatorConstants::WAVETABLE_LENGTH, …, FFTW_ESTIMATE)`;
  `plugins/SlicerT/SlicerT.cpp:184` does the same. `<fftw3.h>` is on the include path for `lmmsobjs` **and** for the
  unit tests (they copy `lmmsobjs`' include directories), so this package needs **no new dependency**.
- `include/fft_helpers.h` is the house FFT helper: `FFT_BUFFER_SIZE` (2048, and the header itself says *"should be
  considered deprecated … Use a value from `FFT_BLOCK_SIZES`"*), `FFT_BLOCK_SIZES`, `enum class FFTWindow`,
  `precomputeWindow(window, length, type, normalized)` and `absspec()`. Measured on this base, `precomputeWindow()`
  builds a **symmetric** Hann - `src/core/fft_helpers.cpp:146` divides the cosine argument by
  `(static_cast<float>(length) - 1.0)`, not by `length` - and then divides by an amplitude **gain**. That is right
  for a filter bank and wrong for the exact numbers below, which need the **periodic** Hann (`/ length`) and a
  window-**power** normalisation. Do not use `precomputeWindow()` here, and do not change `fft_helpers`: keep a
  local `windowFrames = 2048` constant in `src/core/BandEnergy.cpp` and compute the window per rule 2.

This package is one pure core function over an in-memory buffer and nothing else: no CLI, no GUI, no widget, no LLM
call, no verdict about masking ("muddy" is a later package's decision - this one only answers "how much power is in
this band"). `BandEnergies` is a value the caller can put into a track report; nothing consumes it yet.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/BandEnergy.h` (new) - the two structs and the function below, in `namespace lmms`, include guard
  `LMMS_BAND_ENERGY_H`, GPL header like `include/Loudness1770.h`. It needs `<optional>`, `<vector>`,
  `"LmmsTypes.h"`, `"SampleFrame.h"` and `"lmms_export.h"` - nothing else.
- `src/core/BandEnergy.cpp` (new) - the implementation, in LMMS style (tabs, `namespace lmms`). Its includes are
  its own header, `<fftw3.h>` and C++ standard headers - no other LMMS header, no engine, no GUI (probed).
- `src/core/CMakeLists.txt` - ONE added line `	core/BandEnergy.cpp`, keeping that list in its existing sorted
  order (it belongs between `core/AutomationNode.cpp` and `core/BandLimitedWave.cpp`). Add nothing else, change
  nothing else.
- `tests/src/core/BandEnergyTest.cpp` (new) - QtTest class `BandEnergyTest`,
  `QTEST_GUILESS_MAIN(BandEnergyTest)`.
- `tests/CMakeLists.txt` - ONE added line `	src/core/BandEnergyTest.cpp`, keeping that list in its existing sorted
  order (between `src/core/AutomatableModelTest.cpp` and `src/core/ControlCatalogTest.cpp`).
(+ `TASKS/WP-1021-bandenergies-energy-frequency-band.md` with the Handoff report filled.)

### Interface (exact)
```cpp
struct BandEnergy
{
	double lowerHz = 0.0;           // this band's lower edge, echoed back as given
	double upperHz = 0.0;           // this band's upper edge, echoed back as given
	double monoMeanPower = 0.0;     // mean power of (left + right) / 2 in this band
	double leftMeanPower = 0.0;
	double rightMeanPower = 0.0;
};

struct BandEnergies
{
	int sampleRate = 0;             // echoed back as given
	f_cnt_t frames = 0;             // echoed back as given
	f_cnt_t windows = 0;            // analysis windows that fitted into the buffer
	std::vector<BandEnergy> bands;  // one entry per band, in the caller's edge order
};

LMMS_EXPORT auto bandEnergies(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate, const std::vector<double>& edgesHz) -> std::optional<BandEnergies>;
```
Declared exactly like that (same names, same spelling, same `-> std::optional<BandEnergies>` trailing return type),
with no constructor of its own. `buffer` holds `frames` stereo frames of `SampleFrame` and is **only read**. The
values are **returned, never printed**: none of `qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`, `qCDebug`,
`qCInfo`, `qCWarning`, `qCCritical`, `clog`, `cout`, `cerr`, `stdout`, `stderr`, `printf`, `puts`, `fputs`,
`fprintf`, `sprintf` may appear in `src/core/BandEnergy.cpp` or `include/BandEnergy.h` (as whole words, anywhere in
the file, comments included), and neither file may include a GUI header or reach for `Engine` / `AudioEngine` /
`ProjectJournal`.

### The measurement (normative)
1. **Refused requests return `std::nullopt`** - nothing is measured and no band is reported either - for a null
   `buffer`, `sampleRate <= 0`, fewer than 2 edges, any edge that is not finite (NaN, ±Inf), edges that are not
   **strictly** increasing (`edgesHz[i] <= edgesHz[i-1]`), a first edge below 0.0, or a last edge above
   `sampleRate / 2` (exactly Nyquist is allowed). Which of those tests fires first is not observable and is not
   specified - they all give the same `std::nullopt`.
2. **Windows**: `windowFrames = 2048` analysis frames, **periodic Hann**
   `w[n] = 0.5 - 0.5 * cos(2 * pi * n / 2048)` for `n = 0 … 2047`, hop `hopFrames = 1024` (50 % overlap). Window
   `m` starts at frame `m * 1024`; only windows lying completely inside the buffer count, so their number is
   `windows = frames >= 2048 ? (frames - 2048) / 1024 + 1 : 0` (integer division) and it is echoed back in
   `BandEnergies::windows`. `frames` below 2048 is **not** an error: `windows` is 0 and every band is 0.0.
3. **Three signals are measured separately**, each windowed and transformed on its own: the **mono mix**
   `((left + right) / 2)` computed per sample *before* the transform, then `left`, then `right`. A sample that is not
   finite counts as **0.0** in all three. The mono number is the power of the averaged samples, **never** the average
   of the two channels' powers - a tone that is anti-phase in the two channels has no mono power at all.
4. **Transform**: FFTW single precision, `fftwf_plan_dft_r2c_1d(2048, real, spectrum, flags)` (as
   `src/core/Oscillator.cpp:226` does), one plan per call, executed once per signal per window, destroyed before
   returning. The spectrum of a window is the 1025 bins `X[0] … X[1024]` of that 2048-sample window.
5. **One-sided bin power**: `p[k] = c_k * |X[k]|^2 / 2048` with `c_0 = c_1024 = 1` and `c_k = 2` for
   `0 < k < 1024` (every bin but DC and Nyquist stands for a positive *and* a negative frequency, so it counts
   twice). Accumulate in `double` over all windows and all bins of the band.
6. **Normalisation**: divide each band's accumulated total by `windows * W` where
   `W = sum over n of w[n]^2` (= 768 for that window: `3 * 2048 / 8`). That is *mean power per frame*: with edges
   from 0 to Nyquist the bands add up to the mean power of the analysed part of the signal (rule 9).
7. **Bin to band**: bin `k` has frequency `f_k = k * sampleRate / 2048`. It belongs to the **first** band whose
   upper edge is **strictly above** `f_k` (`f_k < edgesHz[b + 1]`), and the **last** band also keeps a bin sitting
   exactly on its top edge (`f_k == edgesHz.back()`); so every band is half-open at the top except the last one,
   which is closed. A bin with `f_k < edgesHz.front()` or `f_k > edgesHz.back()` belongs to **no** band and its
   power is not reported anywhere. Two edges less than one bin apart give a band holding no bin at all, i.e. 0.0.
8. **Bands**: `bands.size() == edgesHz.size() - 1`, one entry per band in the caller's order, with `lowerHz` and
   `upperHz` the caller's edges unchanged (bit for bit). `sampleRate` and `frames` are echoed back as given. No state
   survives a call: two calls over the same buffer agree exactly, and nothing from an earlier call leaks into a
   later one.

### Tolerance and the anchors you can check yourself
The hidden check compares a band value to the table below with a **relative** tolerance of 1 %, and a band whose true
answer is 0.0 because the signal leaks no power there to within **1e-9 absolute** (a band that is empty *by
construction* - digital silence, a buffer whose samples are all non-finite, the unused channel - is compared to
exactly 0.0, which any rule-following implementation produces). Values are mean power (mean of `x^2` over the frames
of that band), not dB, not amplitude. `sr = 2048` below is chosen so that bin `k` is exactly `k` Hz - band edges are
bin numbers, which is what makes these numbers exact. 4096 frames = 3 windows, 87040 frames = 84 windows at any rate.

| buffer | edges (Hz) | the numbers |
|---|---|---|
| 4096 frames @ 2048, sine 300 Hz amp 0.5, **left only** | 0, 100, 200, 400, 600, 1024 | `bands[2].leftMeanPower` **0.125**; `bands[0/1/3/4].leftMeanPower` **0.0**; every `rightMeanPower` **0.0**; `bands[2].monoMeanPower` **0.03125** (= 0.125 / 4, the mix halves the amplitude) |
| 4096 @ 2048, sine **200 Hz** amp 1.0, both channels | 0, 100, **200**, 400, 1024 | `bands[1].leftMeanPower` **0.083333333** (= 1/12), `bands[2].leftMeanPower` **0.416666667** (= 5/12) - bin 200 sits on the edge and goes **up**, and the Hann window puts a quarter of the tone's power in the bin below |
| 4096 @ 2048, sine 200.5 Hz amp 1.0 (exactly between bins 200 and 201) | 0, **200.5**, 1024 | both bands **0.25** each |
| 4096 @ 2048, constant 0.5 (DC) | 0, 100, 1024 | `bands[0]` **0.25** in all three fields, `bands[1]` **0.0** (bin 0 counts once, `c_0 = 1`) |
| 4096 @ 2048, alternating ±1 (Nyquist bin only) | 0, 100, **1024** | `bands[1]` **1.0** - the top edge is Nyquist, so bin 1024 is kept (rule 7) |
| the same buffer | 0, 100, **1023** | `bands[1]` **0.333333333** - bin 1024 is above the top edge and unreported; bin 1023, sitting exactly on the top edge, is kept |
| 87040 @ 44100, sine at bin 47 (1012.06 Hz) amp 0.5 in **both** channels | 0, 100, 1000, 10000, 22050 | `bands[1]` **0.020833333** and `bands[2]` **0.104166667**, `bands[0]` and `bands[3]` **0.0**, in all three fields (bin 46 = 990.5 Hz is the one the window leaks into) |
| the same tone with the right channel all zeros | same | `leftMeanPower` as above; `monoMeanPower` = a quarter of it (0.005208333 and 0.026041667); `rightMeanPower` 0.0 |
| the same tone **anti-phase** in the right channel | same | `monoMeanPower` **0.0** in every band, `leftMeanPower` and `rightMeanPower` as above |
| 87040 @ 44100, same tone | 0, 1000, **1000.5**, 22050 | `bands[1]` (1000 … 1000.5 Hz, narrower than one bin) **0.0**, `bands[0]` **0.020833333**, `bands[2]` **0.104166667** |
| 87040 @ 44100, digital silence | 0, 100, 1000, 22050 | every field **0.0**, `windows` **84** |
| 87040 @ 44100, white noise, 8 equal bin-aligned bands (edges `i * 2756.25`) | 0 … 22050 | each band within 25 % of the total / 8; the total within 1 % of the buffer's own mean power |
| the same noise, edges 0, 1378.125, 6890.625, 22050 | 64 bins then 256 bins | `bands[1] / bands[0]` between **3** and **5** (256 bins against 64) |
| the same noise, edges 1000 … 4000 | one band, 139 of the 1025 bins | its `leftMeanPower` between 8 % and 20 % of the buffer's mean power - a band reports its own bins and nothing else |
| `frames` 2047 / 2048 / 3071 / 3072 / 4096 @ 44100 | any | `windows` **0 / 1 / 1 / 2 / 3**, `frames` echoed |

The same function over the low-frequency view (0, 60, 120, 200, 400, 800, Nyquist - six bands) of a 1012 Hz tone
puts all its power in the 800 Hz-Nyquist band and exactly 0.0 in the five bands below it - which is the "below
200 Hz is empty, the mud is not there" answer the copilot will eventually read.

### Your own test (named cases required)
`tests/src/core/BandEnergyTest.cpp` must contain slots named exactly
`a_sine_powers_the_band_holding_its_bins_and_no_other`,
`the_mono_mix_is_the_power_of_the_channel_average`,
`the_bin_to_band_rule_at_the_edges`,
`the_bands_add_up_to_the_signal_power`,
`white_noise_power_follows_the_band_width` and
`silence_short_buffers_and_refused_requests`, and they must assert what their names say. Generate the signals in
the test (sines from `std::sin`, a DC buffer, an alternating buffer, white noise from `std::mt19937` +
`std::uniform_real_distribution`, silence, buffers of 2047/2048/3071/3072 frames) and hard-code only the expected
values of the cases you test, with the tolerances above. Cover at least: the 300 Hz left-only tone and the
band-count/edge/metadata echo; the three mono rules (dual mono, left-only = a quarter, anti-phase = zero); the edge
cases of rule 7 (a tone exactly on an interior edge, a tone exactly between two bins, DC, the Nyquist bin with a
Nyquist top edge and with a lower one, a band narrower than one bin); the total of a full 0..Nyquist edge set
against the buffer's own mean power for a tone **and** for noise, and a partial edge set reporting strictly less;
noise band widths; silence, the `windows` boundaries, every refused request of rule 1, and a second call giving the
same numbers.

## Acceptance criteria
- [ ] A sine of 300 Hz and amplitude 0.5 in the left channel only, 4096 frames at 2048 Hz, with edges
      0/100/200/400/600/1024 reports `leftMeanPower` 0.125 in the band `[200, 400)` and 0.0 (within 1e-9) in every
      other band, `rightMeanPower` 0.0 everywhere, and `monoMeanPower` 0.03125 - a quarter of the left number,
      because the mono mix is `(left + right) / 2`. `bands.size()` is 5, `lowerHz`/`upperHz` are the caller's edges
      unchanged, and `sampleRate`, `frames`, `windows` are echoed (3 windows for 4096 frames).
- [ ] The bin-to-band rule is exactly rule 7: a sine **on** an interior edge (200 Hz with an edge at 200) splits
      1/12 : 5/12 - its own bin goes to the band above, the bin the Hann window leaks into stays below; a sine
      exactly between two bins (200.5 Hz with an edge at 200.5) splits half and half; DC (constant 0.5) gives 0.25 in
      the band holding bin 0 and 0.0 above it; alternating ±1 gives 1.0 when the top edge is Nyquist (bin 1024 kept)
      and 0.333333333 when the top edge is 1023; an edge pair **narrower than one bin** (1000 … 1000.5 Hz at 44100)
      gives a band of exactly 0.0 while its neighbours keep their bins; bins below the first edge and above the last
      edge are reported nowhere.
- [ ] `monoMeanPower` is the power of the averaged samples, not the average of the channel powers: dual mono equals
      the channel number, left-only is a quarter of it, and the same tone anti-phase in the right channel gives
      **0.0** mono in every band with the two channels still at their own value.
- [ ] A full 0..Nyquist edge set adds up to the signal's own mean power of the analysed frames within 1 %, for a
      sine and for white noise at 44100 Hz (84 windows), mono, left and right; a partial edge set adds up to
      strictly less.
- [ ] White noise: 8 equal-width bin-aligned bands at 44100 each hold within 25 % of one eighth of the total, and
      a 256-bin band holds between 3 and 5 times what a 64-bin band holds - power follows the number of bins.
- [ ] Geometry and nothing-to-measure: `windows` is 0 / 1 / 1 / 2 / 3 for 2047 / 2048 / 3071 / 3072 / 4096 frames, a
      buffer shorter than one window is **not** refused (bands 0.0, `frames` echoed), and digital silence reports
      exactly 0.0 in every band with `windows` 84 for 87040 frames.
- [ ] Refusals return `std::nullopt` (not an empty result): no edges, one edge, two equal edges, decreasing edges,
      a NaN or infinite edge, a negative edge, a top edge above `sampleRate / 2`, `sampleRate` 0 or negative, and a
      null `buffer`; a top edge exactly at Nyquist is **not** refused.
- [ ] A NaN or infinite sample counts as 0.0 (a buffer of all NaNs gives 0.0 in every band, not NaN - and no band is
      NaN); the buffer is not modified; no state leaks between calls (the same buffer measured twice gives equal
      numbers, and a loud call followed by silence gives silence).
- [ ] Build warning-free and every unit test passes (`lz_build.sh "$PWD" --test`), including `BandEnergyTest`.

## Out of scope - do NOT touch
- Everything except the 5 files above: no GUI, no widget, no spectrum display, no `main.cpp`/CLI, no change to
  `AudioAnalysis`, `Loudness1770`, `AudioBuffer`, `SampleBuffer`, `Sample`, `SampleDecoder`, `Mixer`, `Oscillator`,
  `fft_helpers` or any other existing class, and no change to `src/core/CMakeLists.txt` / `tests/CMakeLists.txt`
  beyond the one added line each.
- **No masking or "muddy" verdict, no comparison between tracks or buffers, no per-band thresholds, no dB or
  dBFS conversion, no peak/RMS/DC numbers** (those exist already in WP-1015/WP-1017 or come later). This package
  only answers "how much mean power is in this band".
- Stereo only (`SampleFrame`): no multichannel, no mid/side, no per-track iteration, no file reading, no resampling,
  no sample-rate conversion. Any positive `sampleRate` is fine - do not hard-code 44100.
- No new dependency (FFTW is already linked), no network, no test fixtures added to `data/`, no fixed window size
  other than 2048 (a later package may want another one; that is its problem, not this one's).

## Git
- Branch `wp-1021-band-energies` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1021: bandEnergies - mean power per frequency band in the
  mono mix and per channel`. Stage explicit paths only (never `git add -A`). Include
  `TASKS/WP-1021-bandenergies-energy-frequency-band.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Status: done. Branch `wp-1021-band-energies`, one commit, nothing pushed or merged.

### Files written - exactly the 5 named ones plus this task file

| file | change |
|---|---|
| `include/BandEnergy.h` | new; the two structs and `bandEnergies()` as specified, `namespace lmms`, guard `LMMS_BAND_ENERGY_H`, GPL header in the style of `include/Loudness1770.h`. Includes only `<optional>`, `<vector>`, `"LmmsTypes.h"`, `"SampleFrame.h"`, `"lmms_export.h"`. |
| `src/core/BandEnergy.cpp` | new; implementation. Includes only its own header, `<fftw3.h>`, `<cmath>`, `<numbers>`, `<vector>` - no other LMMS header, no engine, no GUI. |
| `src/core/CMakeLists.txt` | one added line, sorted position. |
| `tests/src/core/BandEnergyTest.cpp` | new; QtTest class `BandEnergyTest`, `QTEST_GUILESS_MAIN(BandEnergyTest)`, the six required slot names. |
| `tests/CMakeLists.txt` | one added line, sorted position. |

```
$ git diff -U1 src/core/CMakeLists.txt tests/CMakeLists.txt
diff --git a/src/core/CMakeLists.txt b/src/core/CMakeLists.txt
index 11f85e643..e752f7156 100644
--- a/src/core/CMakeLists.txt
+++ b/src/core/CMakeLists.txt
@@ -15,2 +15,3 @@ set(LMMS_SRCS
 	core/AutomationNode.cpp
+	core/BandEnergy.cpp
 	core/BandLimitedWave.cpp
diff --git a/tests/CMakeLists.txt b/tests/CMakeLists.txt
index 6a0ffe189..9cecb75cf 100644
--- a/tests/CMakeLists.txt
+++ b/tests/CMakeLists.txt
@@ -14,2 +14,3 @@ set(LMMS_TESTS
 	src/core/AutomatableModelTest.cpp
+	src/core/BandEnergyTest.cpp
 	src/core/ControlCatalogTest.cpp
```

Nothing else in the repo changed: `git status --short` before the commit shows only the two
modified CMakeLists, the three new sources, the new header and this task file.

### How it measures

* `windowFrames = 2048` as a local constant in `src/core/BandEnergy.cpp`, hop 1024,
  `windows = frames >= 2048 ? (frames - 2048) / 1024 + 1 : 0`, echoed back. Only windows lying
  completely inside the buffer are transformed; `frames` < 2048 and `frames` 0 measure nothing and
  return bands of 0.0 rather than being refused.
* Periodic Hann `0.5 - 0.5 * cos(2 * pi * n / 2048)` computed locally, and `W = sum w[n]^2` summed
  from the window values actually applied (it comes out at 768). `fft_helpers::precomputeWindow()`
  is deliberately not used and `fft_helpers` was not touched: it is symmetric (`src/core/fft_helpers.cpp:148`
  divides the cosine argument by `static_cast<float>(length) - 1.0`) and divides by an amplitude gain.
* Mono mix `((left + right) / 2)` computed per sample before the transform (in double, then narrowed),
  then left, then right - three signals, each windowed and transformed on its own, so anti-phase
  channels give no mono power. A sample that is not finite counts as 0.0 in all three.
* One `fftwf_plan_dft_r2c_1d(2048, …, FFTW_ESTIMATE)` per call on `fftwf_alloc_real` /
  `fftwf_alloc_complex` buffers, executed once per signal per window, plan destroyed and buffers freed
  before returning. Bin power `c_k * |X[k]|^2 / 2048` with `c_0 = c_1024 = 1` and `c_k = 2` otherwise,
  accumulated in `double` over all windows and bins, divided by `windows * W` at the end.
* Bin to band decided once per call: the first band whose upper edge is strictly above
  `k * sampleRate / 2048`, the last band also keeping a bin sitting exactly on its top edge, every
  other out-of-range bin mapped to "no band" and added nowhere. A band with no bin keeps 0.0 exactly.
* Refusals (rule 1) all return `std::nullopt`; no print, log or engine call anywhere in the two
  new non-test files (checked with a word-boundary grep, see below).

No new dependency: `<fftw3.h>` and `${FFTW3F_LIBRARIES}` are already on `lmmsobjs`
(`src/CMakeLists.txt:78` and `:186`, linked at `:192`), and the unit tests copy `lmmsobjs`' include
directories (`tests/CMakeLists.txt:43`), which is how `SlicerT` and `Oscillator` already reach FFTW.
`LMMS_EXPORT` comes from the CMake-generated `lmms_export.h` (`src/CMakeLists.txt:110`).

### Build - warning-free

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1021-bandenergies-energy-frequency-band/build/lzb.fj9NIJ
$ grep -ciE "warning:|error:" "$B/lz_build.log"
0
```

That run was from scratch (no `--out`): it configured, compiled `core/BandEnergy.cpp` and
`BandEnergyTest.cpp`, linked the app and all 26 test binaries, and ran the suite. The new files are
in that log:

```
$ grep -n "BandEnergy" "$B/lz_build.log"
488:[ 19%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/BandEnergy.cpp.o
785:[ 43%] Automatic MOC for target BandEnergyTest
854:[ 47%] Building CXX object tests/CMakeFiles/BandEnergyTest.dir/src/core/BandEnergyTest.cpp.o
879:[ 49%] Linking CXX executable BandEnergyTest
887:[ 50%] Built target BandEnergyTest
1546: 3/26 Test  #9: BandEnergyTest ...................   Passed    0.07 sec
```

### Unit tests - every one passes

```
$ cd "$B/tests" && ctest --output-on-failure -j 8
...
100% tests passed, 0 tests failed out of 26

Total Test time (real) =  15.90 sec
```

The new test on its own:

```
$ QT_QPA_PLATFORM=offscreen "$B/tests/BandEnergyTest"
********* Start testing of BandEnergyTest *********
PASS   : BandEnergyTest::initTestCase()
PASS   : BandEnergyTest::a_sine_powers_the_band_holding_its_bins_and_no_other()
PASS   : BandEnergyTest::the_mono_mix_is_the_power_of_the_channel_average()
PASS   : BandEnergyTest::the_bin_to_band_rule_at_the_edges()
PASS   : BandEnergyTest::the_bands_add_up_to_the_signal_power()
PASS   : BandEnergyTest::white_noise_power_follows_the_band_width()
PASS   : BandEnergyTest::silence_short_buffers_and_refused_requests()
PASS   : BandEnergyTest::cleanupTestCase()
Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 45ms
********* Finished testing of BandEnergyTest *********
```

### Acceptance criteria, one by one

- [x] **300 Hz amp 0.5 in the left channel only, 4096 frames at 2048, edges 0/100/200/400/600/1024** -
      `a_sine_powers_the_band_holding_its_bins_and_no_other`: `bands.size()` 5, `bands[2].leftMeanPower`
      0.125, every other left band within 1e-9 of 0.0, every `rightMeanPower` exactly 0.0,
      `bands[2].monoMeanPower` 0.03125, and `sampleRate` 2048, `frames` 4096, `windows` 3 echoed with
      `lowerHz`/`upperHz` back bit for bit. The same slot measures the low-frequency view of the plan
      (0/60/120/200/400/800/Nyquist of a 1012 Hz tone at 44100): 0.0 in the five bands below 800 Hz and
      0.125 in the top one, in all three fields.
- [x] **Bin-to-band rule exactly rule 7** - `the_bin_to_band_rule_at_the_edges`: 200 Hz with an edge at
      200 splits 1/12 (bin 199) : 5/12 (bins 200 and 201); 200.5 Hz with an edge at 200.5 splits
      0.25 : 0.25; DC 0.5 gives 0.25 in the band holding bin 0 and 0.0 above; alternating +-1 gives 1.0
      with a Nyquist top edge (bin 1024 kept) and 1/3 with a top edge at 1023 (bin 1024 unreported,
      bin 1023 on the edge kept); edges 1000 ... 1000.5 Hz at 44100 give a band of exactly 0.0 while
      its neighbours keep 1/48 and 5/48; edges 1000 ... 10000 lose bin 46 below the first edge and
      edges 0 ... 1000 lose bins 47 and 48 above the last one (both asserted strictly below the full
      0.125).
- [x] **`monoMeanPower` is the power of the averaged samples** -
      `the_mono_mix_is_the_power_of_the_channel_average`: dual mono 0.125 in all three fields,
      left-only mono 0.03125 with the right channel exactly 0.0, and anti-phase mono exactly 0.0 in a
      one-band and a five-band edge set while left and right stay at 0.125. The slot additionally
      asserts that the mono number is not the average of the two channel powers.
- [x] **A full 0..Nyquist edge set adds up to the signal's own mean power** -
      `the_bands_add_up_to_the_signal_power`: 87040 frames at 44100 (84 windows) - the bin-47 tone over
      0/60/120/200/400/800/22050 and white noise over 8 equal bands, each summed against the buffer's
      own mean power computed in the test, within 1 %, mono, left and right (the tone also against
      A^2/2 = 0.125). A partial edge set is asserted strictly smaller in both cases, and the noise band
      1000 ... 4000 Hz lands between 8 % and 20 % of the buffer's mean power (139 of 1025 bins).
- [x] **Noise power follows the number of bins** - `white_noise_power_follows_the_band_width`: the 8
      bin-aligned bands of 128 bins each are all within 25 % of one eighth of the measured total, the
      total is within 1 % of the buffer's mean power, and the 256-bin band / 64-bin band ratio lands
      between 3 and 5 (edges 0 / 1378.125 / 6890.625 / 22050).
- [x] **Geometry and nothing to measure** - `silence_short_buffers_and_refused_requests`: `windows`
      0/1/1/2/3 for 2047/2048/3071/3072/4096 frames with `frames` echoed, the 2047-frame buffer not
      refused and every band exactly 0.0, `frames` 0 measured rather than refused, digital silence at
      87040 frames exactly 0.0 in every band of every field with `windows` 84.
- [x] **Refusals return `std::nullopt`** - same slot: no edges, one edge, two equal edges, decreasing
      edges, NaN edge, infinite edge, negative-infinite edge, negative first edge, negative second
      edge, top edge at 22050.1 and at 100000 (above Nyquist), `sampleRate` 0 and -44100, and a null
      buffer with 87040 and with 0 frames - all `!has_value()`. A top edge exactly at Nyquist, and one
      exactly at the Nyquist of an odd rate (22050.5 at 44101), are measured rather than refused.
- [x] **Non-finite samples, read-only buffer, no state between calls** - same slot: a buffer of all
      NaN and infinite samples gives exactly 0.0 in every band of every field with `windows` 84 and no
      NaN anywhere, and a tone with a NaN or infinite sample every 1000 frames stays finite in every
      field. Every frame of the buffer is compared against an untouched copy after the call. The same
      buffer measured twice is `QCOMPARE`d field by field for exact equality, and silence measured
      right after that loud anti-phase buffer is exactly 0.0 again.
- [x] **Build warning-free, every unit test passes** - the blocks above: `grep -ciE "warning:|error:"`
      over the whole from-scratch build log is 0, and `ctest` is 26/26 with `BandEnergyTest` passing.

### The Context section's claims, re-measured on this base

* `include/AudioAnalysis.h` measures no spectrum: `grep -n "spectrum\|FFT\|LUFS" include/AudioAnalysis.h`
  returns nothing. The quoted sentence "No spectrum / FFT / loudness (LUFS)" is that package's Out of
  scope line in `TASKS/WP-1015-analyzeaudio-level-statistics-audio.md:200` - the header itself does not
  carry it.
* `Loudness1770` really is one number for the whole spectrum (`include/Loudness1770.h`: one
  `integratedLufs`, no bands).
* FFTW3 single precision is already found and linked: `cmake/modules/FindFFTW.cmake`,
  `src/CMakeLists.txt:78` / `:186` / `:192`; `src/core/Oscillator.cpp:226` and
  `plugins/SlicerT/SlicerT.cpp:184` both call `fftwf_plan_dft_r2c_1d`. No new dependency was added.
* `include/fft_helpers.h:37` says `FFT_BUFFER_SIZE` is deprecated and `:40` sets it to 2048; the
  symmetric window is at `src/core/fft_helpers.cpp:148` (the task text says 146 - the same statement,
  two lines off on this base). `precomputeWindow()` was not used and `fft_helpers` was not changed.

### The numbers the implementation actually produces

The unit tests assert the spec's values within its tolerances, but they do not print them. To see the
magnitudes directly I compiled `src/core/BandEnergy.cpp` (it needs nothing from LMMS but the headers,
so this links against `fftw3f` alone) together with a throwaway probe outside the repo - no committed
file prints anything:

```
$ g++ -std=c++20 -I include -I "$B" -I "$B/src" probe.cpp src/core/BandEnergy.cpp -lfftw3f -o probe
$ ./probe
largest out-of-band residual, 300 Hz tone: 4.278e-16
bands[2].left=0.124999999639 mono=0.031249999910 right=0.000000000000 windows=3
largest sub-800Hz residual, 1012 Hz tone: 2.662e-17; top band left=0.124999984737 windows=84
DC: bands[0]=0.249999999277 bands[1]=7.765e-16
```

So the anchors of the spec's table come out at 0.125, 0.03125 and 0.25 with relative errors of
`3e-9` (the 4096-frame cases) and `1.2e-7` (the 87040-frame case) against their exact values - the
single-precision transform at work, with 1 % allowed. A band that holds no power of a bin-aligned tone
sits at 4.3e-16 or 2.7e-17 absolute (1e-9 allowed), and the unused channel is exactly 0.0.

### Notes for the reviewer

* The test file names its three signal indices `sigMono` / `sigLeft` / `sigRight`. Plain `left` and
  `right` were ambiguous with Qt's global `QTextStreamFunctions::left` / `::right` from
  `<QtTest>`'s `qtextstream.h`, which failed the build in the first run; the name clash is a Qt quirk,
  not a decision about the interface.
* `fftwf_alloc_real` / `fftwf_alloc_complex` / `fftwf_plan_dft_r2c_1d` failing (an allocation failure)
  is not covered by the spec; the implementation returns `std::nullopt` in that case after freeing
  whatever it got, rather than measuring garbage.
* Band values that are 0.0 "because the signal leaks no power there" come out at 4.3e-16 absolute or
  less (measured in the block above), well inside the 1e-9 the spec allows; bands that are empty by
  construction (silence, all-non-finite input, the unused channel, a band holding no bin) are exactly
  0.0 and the test asserts `== 0.0`, not a tolerance, for those.
* `PROPOSE:` none. Nothing outside the 5 files was touched and nothing was renamed, disabled or
  weakened; no `PROPOSE` change is needed for a later package to reuse this (a caller that wants a
  different window length will need a parameter, which is explicitly that later package's problem).
