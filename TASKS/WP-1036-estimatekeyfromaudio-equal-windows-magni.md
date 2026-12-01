---
id: WP-1036
title: estimateKeyFromAudio() - every window counts once: per-window magnitude shares instead of power summed over all windows
phase: C
status: ready
depends_on: [WP-1030]
estimate_agent_hours: 3
human_review: none
touches: [include/EstimateKeyFromAudio.h, src/core/EstimateKeyFromAudio.cpp, tests/src/core/EstimateKeyFromAudioTest.cpp]
---

## Context - why this exists

WP-1030 put `lmms::estimateKeyFromAudio()` in the tree: it turns a stereo buffer into a chromagram and hands that
to `estimateKey`. Its chromagram is a **power** spectrum summed over all windows - `pitchClassWeight[pc]` is
`sum over windows and used bins of |X[k]|^2`. That makes the answer a function of **loudness**: a two-second fortissimo
passage in a foreign key out-weighs three minutes of the piece's own key, because its contribution is both more
windows *and* a bigger number per window.

Measured on real music on 2026-12-01 (23 preludes of the Well-Tempered Clavier, CC0): the shipped detector names the
right key for **8 of 23** pieces. Same windows, same range, same bin-to-pitch-class rule, same key profile, but *per
window* the twelve sums of the **magnitude** `|X|` divided by that window's own total, then added over the windows:
**17 of 23**, and **9 of 12** on pieces that were not used to choose the rule. This package changes exactly that and
nothing else.

Measured by this draft on the material in the repository, on top of those numbers (base commit f157bd4b18ed; the
demos have no ground-truth key, so these are the facts, not a score):

- Rendering all 33 demo projects of `data/projects/demos` to WAV gives 32 renders (`Thaledric-Armageddon` aborts
  without writing a file); **2 of the 32 render to digital silence** (`Oglsdl-Dr8v2`, `unfa-Spoken` - every sample
  0) and are refused by both the old and the new rule. Of the 30
  answered, the new rule names a **different key than the shipped rule on 17**; the scores of the new rule run
  0.4088 .. 0.8445 and those of the shipped rule 0.3923 .. 0.7928. Examples: `Ashore` shipped **F major**
  (score 0.5436, runner-up only 0.028 below) against new-rule **A minor** 0.5367; `CapDan-ReggaeTry` shipped
  **A# minor** 0.5298 against new-rule **G minor** 0.6541.
- Scaling such a rendered buffer as a whole leaves the new-rule weights where they are: `x0.5`, `x0.25` and `x2`
  change **no bit at all**, and the worst deviation for a non-power-of-two factor (`x0.6`, `x0.06`) over all 32
  renders is **2.4e-05 absolute on a weight of ~4300**, a relative **1.5e-07**. The shipped rule's weights instead
  scale with the square of the factor.
- On generated music-like fixtures (fixture below: silence at the start, a quiet chord body, two chords of the
  foreign key at 200 times the level of the body (`loudGain` 10.0 against `quietGain` 0.05), off-beat accents and a
  tremolo), the shipped rule answers **G# minor with
  score 0.9209** - the key of those two loud chords - where the new rule answers **C# minor 0.6921**, the key of the
  whole piece.

Only three files use this function in the whole tree (`include/EstimateKeyFromAudio.h`,
`src/core/EstimateKeyFromAudio.cpp`, `tests/src/core/EstimateKeyFromAudioTest.cpp`) - nothing else consumes
`ChromaAnalysis` yet, so changing what `pitchClassWeight` means is contained to those three files. The interface,
the refusals, the window geometry, the analysed range, the tuning reference, the twelve notes and `estimateKey()`
all stay exactly as WP-1030 shipped them; **only the accumulation rule changes**, and the numbers of the existing
own test are updated to what the new rule measures.

## Spec - normative (this task file is the contract)

### Files (these 3 source files, plus the task file; stage no others)
- `include/EstimateKeyFromAudio.h` - the doxygen of `estimateKeyFromAudio` says what the numbers now are. The
  comment text **must contain the words `magnitude`, `total` and `windows`** (`total` in the sense "each window is
  divided by its own total", `windows` in the sense "the unit of `pitchClassWeight` is windows"): the check looks
  for those three words in the comments of that header and in nothing else. The `ChromaAnalysis` struct and the
  function signature do **not** change.
- `src/core/EstimateKeyFromAudio.cpp` - the accumulation inside the window loop changes; the includes may gain a C++
  standard header. No other LMMS header, no engine, no GUI, no printing (probed).
- `tests/src/core/EstimateKeyFromAudioTest.cpp` - the numbers of the existing cases are updated to the new rule, the
  cases named under "Your own test" are present, and each asserts what its name says.

No file is added or removed, so **no `CMakeLists.txt` changes** - `src/core/CMakeLists.txt` and
`tests/CMakeLists.txt` must stay exactly as they are (probed: they are part of the untouched set). No new
dependency: the spectrum still comes from the FFTW LMMS already links (`<fftw3.h>`,
`fftwf_plan_dft_r2c_1d(..., FFTW_ESTIMATE)`, `fftwf_execute` - probed to still be there).

### Interface (exact, unchanged from WP-1030)
`include/EstimateKeyFromAudio.h` keeps, verbatim, the include guard `LMMS_ESTIMATE_KEY_FROM_AUDIO_H`,
`namespace lmms`, `struct ChromaAnalysis {` with `int sampleRate = 0;`, `f_cnt_t frames = 0;`, `f_cnt_t windows = 0;`,
`std::array<double, 12> pitchClassWeight = {};`, `std::vector<KeyedNote> notes;`, `KeyEstimate key;`, and

```cpp
LMMS_EXPORT auto estimateKeyFromAudio(const SampleFrame* buffer, f_cnt_t frames,
	int sampleRate) -> std::optional<ChromaAnalysis>;
```

`EstimateKey.h`, `EstimateKey.cpp` and every other file stay byte-for-byte as they are.

### The measurement (normative)

Rules 1 to 7 and 11 to 13 are WP-1030's, **unchanged** and restated here so this file is self-contained. Rules 8 to
10 are what this package changes.

1. **Refused requests return `std::nullopt`** - no chromagram, no notes, no key - for a null `buffer`,
   `sampleRate <= 0`, and `frames < 8192`. Which of those tests fires first is not observable and not specified.
2. **Windows**: `windowFrames = 8192` analysis frames, **periodic Hann**
   `w[n] = 0.5 - 0.5 * cos(2 * pi * n / 8192)`, hop `hopFrames = 4096`. Window `m` starts at frame `m * 4096` and
   covers exactly the frames `m * 4096 ... m * 4096 + 8191` or nothing at all - never zero-padded, clipped at the end
   of the buffer or slid back. `windows = (frames - 8192) / 4096 + 1` (integer division), echoed back in
   `ChromaAnalysis::windows`; `sampleRate` and `frames` are echoed back as given.
3. **The analysed signal is the mono mix** `((left + right) / 2)`, computed **per channel sample, in double, before
   the transform**. A sample that is not finite (NaN, ±Inf) counts as **0.0** *per channel, before that average* -
   probed on each channel separately. An anti-phase tone averages to exact silence and gives no answer.
4. **Transform**: FFTW single precision, `fftwf_plan_dft_r2c_1d(8192, real, spectrum, FFTW_ESTIMATE)`, one plan per
   call, executed once per window, destroyed and its buffers freed before returning. A window's spectrum is the
   **4097** bins `X[0] ... X[4096]`.
5. **Bin frequency**: bin `k` stands for `f_k = k * sampleRate / 8192` Hz.
6. **Analysed range, per bin**: a bin is **used** when `55.0 <= f_k <= 1046.5` (both edges included); every other
   bin contributes nothing. The rule is about bins, not about content: a tone below 55 Hz has a Hann sidelobe in a
   used bin, and that sidelobe counts.
7. **Bin to pitch class**: a used bin counts for its nearest equal-tempered semitone,
   `note = round(69 + 12 * log2(f_k / 440.0))` with **A4 = 440 Hz**, and its pitch class is `note % 12`.
8. **Changed - the per-window sums**: for **each window separately**, and for each of the twelve pitch classes, add
   up the **magnitude** `|X[k]| = sqrt(re^2 + im^2)` - in double - of that window's used bins of that pitch class.
   That window's **total** is the sum of those twelve sums, i.e. the sum of the magnitudes of that window's **used**
   bins and of nothing else: a bin below 55.0 or above 1046.5 Hz counts neither towards a pitch class nor towards the
   total, so a strong rumble below the range cannot dilute the shares.
9. **New - the silent-window rule**: the only window that is skipped is the one whose total is **exactly 0** - it
   contributes **nothing**, it adds no weight to any pitch class and nothing is divided by 0. There is **no
   threshold and no epsilon**: every total above 0 counts, however small - a window of a 2^-20 tone, and even a
   window of a 2^-60 tone whose magnitudes are of the order of 1e-15, is a full window worth exactly 1.0, exactly
   like a window of a 0.5 tone, and it is answered rather than refused. Skipping a window because its total is
   below some small bound - `std::numeric_limits<double>::epsilon()` included - is a bug and is probed (the `2^-60` rows
   and the 2^-100 impulse of the table). A window whose Hann factor makes
   a sample invisible (a non-zero sample sitting at the window's first or last frame, where the periodic Hann is 0)
   has a total of exactly 0 and contributes nothing, and no partial or zero-padded window is ever analysed instead.
10. **Changed - what `pitchClassWeight` means**: for a window whose total is above 0, add
    `windowMagnitude[pc] / windowTotal` to `pitchClassWeight[pc]` for each of the twelve pitch classes - the
    **normalisation is per window, never over the whole buffer and never at the end**. Consequences, all probed:
    - the twelve shares of a window that heard something add up to **1.0**, so `pitchClassWeight` summed over the
      twelve entries equals **the number of windows that heard something**, and its unit is **windows**, not power;
    - every such window counts **exactly once**, so the loudness of one window, of one passage, or of the whole
      buffer cannot change the twelve weights: scaling the whole buffer by a factor scales every window's
      magnitudes and every window's total by the same factor, and the factor cancels;
    - a window of a tone at 2^-20, at 2^-60 or at 0.5 each add 1.0 - a quiet window is never "rounded away" next to
      a loud one, and the first window's total is never reused for the later ones;
    - where the quiet and the loud passage of a buffer sit is what the twelve weights are made of, but **which of
      them comes first is not**: the same two levels in the opposite order give the same twelve weights within the
      tolerance (the two swapped rows of the table).
11. **The twelve notes handed on** (unchanged): `notes.size() == 12`, one `KeyedNote` per pitch class with `key` 0,
    1, ..., 11 in that order, and `length = round(pitchClassWeight[pc] * 1000000.0 / heaviestWeight)` where
    `heaviestWeight` is the largest of the twelve weights; if that largest weight is 0 every length is 0.
12. **The key is exactly `estimateKey(notes)`** (unchanged) - winner, runner-up and tolerance, called once, on those
    twelve notes and no others, with **nothing added on top**: no score threshold, no confidence rule, no gap rule,
    no second pass. If it returns no value, `estimateKeyFromAudio` returns `std::nullopt` - that is how digital
    silence is refused (every window total 0, so twelve weights of exactly 0, so twelve lengths of 0, which is
    `estimateKey`'s own "nothing to correlate" refusal). An answer is returned **whatever its score**: the
    twelve-tone buffer of the anchor table comes back with score **0.3378** and a runner-up only **0.033** below it.
13. **Deterministic and pure** (unchanged): the same buffer gives bit-identical numbers in the same process, no
    state survives a call, `buffer` is never modified, and any positive `sampleRate` works - 44100 and 48000 are
    both in the acceptance criteria and neither may be hard-coded.

### Tolerance and the anchors you can check yourself
The hidden check compares `pitchClassWeight` entries with a **relative** tolerance of 1e-5 and never tighter than
**1e-6 absolute**, `notes[].length` **exactly**, `windows` / `frames` / `sampleRate` **exactly**, and the key's score
and runner-up score to **1e-4** absolute. In the single-tone rows `sampleRate = 8192` makes bin `k` exactly `k` Hz,
and all buffers are dual mono unless the row says otherwise. These numbers are what the reference measures on the
base commit; a 440 Hz sine of amplitude 0.5 at a bin centre puts `0.5 * 8192 / 4 = 1024` in that bin and half that
in each neighbour, and a share is a magnitude over that window's total - which is why the top weight is
0.9999993849 and not exactly 1.0.

| buffer | the numbers |
|---|---|
| 8192 frames @ 8192, sine 440 Hz amp 0.5 | `windows` **1**; `pitchClassWeight[9]` **0.9999993849**, every other weight **< 1e-6** (largest 8.5e-8); the twelve weights add up to **1.0**; `notes[9].length` **1000000**, the other eleven **0** |
| the same at amplitude **1.0 / 0.125 / 0.001 / 2^-20 / 2^-60** | **the same twelve weights** - shares, not power; both tiny amplitudes are answered, not refused, and 2^-60 gives `pitchClassWeight[9]` **0.9999993849** and a weight sum of **1.0** like every other amplitude |
| the 440 Hz tone over **12288** / **16384** frames @ 8192 | `windows` **2** / **3**; `pitchClassWeight[9]` **1.9999987699** / **2.9999981548**; weight sum **2.0** / **3.0** |
| 8192 @ 8192, sine **452 Hz** amp 0.5 | `pitchClassWeight[9]` **0.7499995325**, `pitchClassWeight[10]` **0.2499998869**; `notes[9].length` **1000000**, `notes[10].length` **333333** |
| 8192 @ 8192, sine **455 Hz** amp 0.5 | `pitchClassWeight[10]` **0.9999993528**, everything else < 1e-6 |
| 8192 @ 8192, sine **55 Hz** amp 0.5 | `pitchClassWeight[9]` **0.9999991790** - bin 55 is exactly 55.0 Hz and **inside** the range (an exclusive bottom edge would leave only sidelobes, < 1e-5) |
| 8192 @ 8192, sine **56 Hz** amp 0.5 | `pitchClassWeight[9]` **0.7499995755**, `pitchClassWeight[10]` **0.2499999169** |
| 8192 @ 8192, sine **54 Hz** amp 0.5 | `pitchClassWeight[9]` **0.9999972568**, `pitchClassWeight[8]` **< 1e-6** - bin 54 itself counts nowhere, its sidelobe in bin 55 is the whole window |
| 8192 @ 8192, sine **1046 Hz** amp 0.5 | `pitchClassWeight[0]` **0.9999991408**, everything else < 1e-6 |
| 8192 @ 8192, sine **1047 Hz** amp 0.5 | `pitchClassWeight[0]` **0.9999974046** - bin 1047 is above 1046.5 and counts nowhere |
| 8192 frames @ **8372**, sine **1046.5 Hz** amp 0.5 | `pitchClassWeight[0]` **0.9999993427** - bin 1024 is exactly 1046.5 Hz and is **included** |
| sine on **bin 82 of 8192 at 44100 Hz** amp 0.5, 8192 frames | `pitchClassWeight[9]` **1.0**, everything else < 1e-6 |
| sine on **bin 75 of 8192 at 48000 Hz** amp 0.5, 8192 frames | `pitchClassWeight[9]` **1.0**, everything else < 1e-6 |
| **impulse 1.0 at frame 5120** of 8192 silent frames @ 8192 | `windows` **1**; `pitchClassWeight[pc]` = `n[pc] / 992` with `n` = **86, 60, 64, 68, 70, 75, 81, 84, 90, 98, 103, 113** for pitch classes 0..11 (992 used bins at 8192 Hz); sum **1.0**; the same for an impulse of **2^-100**, **0.001**, **0.25** or **4.0** (the 2^-100 window total is about 7e-28: also below `std::numeric_limits<double>::epsilon()`) |
| impulse 1.0 at frame **4096** of 12288 silent frames | `windows` **2**, weight sum **1.0** - the window starting at 4096 holds the impulse where the Hann is 0, heard nothing, adds nothing (rule 9) |
| impulse 1.0 at frame **5120** of 12288 silent frames | `windows` **2**, weight sum **2.0**, every weight exactly twice the one-window numbers |
| impulse 1.0 at frame **12288** of 16384 silent frames | `windows` **3**, weight sum **1.0** |
| 8192 @ 8192, **two tones** 440 Hz amp 0.5 **plus** 262 Hz amp 0.1 | `pitchClassWeight[9]` **0.8333329026**, `pitchClassWeight[0]` **0.1666666056** - the share of one window follows the **amplitude ratio 5:1**, not the power ratio 25:1 (a squared-magnitude window would give 0.962 and 0.038) |
| 8192 @ 8192, 440 Hz amp 0.5 **plus 30 Hz amp 0.4** | `pitchClassWeight[9]` **0.9999990767** - the total is over **used bins only**; a total over all bins would give 0.27 |
| 12288 @ 8192, 440 Hz at **0.001 for frames 0..6143 and 0.5 from 6144** | `windows` **2**, weight sum **2.0**, `pitchClassWeight[9]` **1.1653534237** - the quiet window counts as much as the loud one |
| the same 12288-frame buffer with the **levels swapped** (0.5 for frames 0..6143, 0.001 from 6144) | `windows` **2**, weight sum **2.0**, `pitchClassWeight[9]` **1.1653534445** - within the tolerance of the unswapped row: which level comes first does not matter |
| 16384 @ 8192, 440 Hz at **0.001 for frames 0..8191 and 0.5 from 8192** | `windows` **3**, weight sum **3.0**, `pitchClassWeight[9]` **2.5540830484**; the same buffer with the **levels swapped** gives weight sum **3.0** and `pitchClassWeight[9]` **2.5540830630** |
| 16384 @ 8192, 440 Hz at **2^-60 for frames 0..8191 and 0.5 from 8192** | `windows` **3**, weight sum **3.0**, `pitchClassWeight[9]` **2.5538004501**; the same buffer with the **levels swapped** gives weight sum **3.0** and `pitchClassWeight[9]` **2.5538004505** - the first window's total is of the order of 1e-15 and still counts as a whole window (rule 9: no threshold, nothing skipped) |
| 16384 @ 8192, frames 0..8191 exactly 0.0, 440 Hz from frame 8192 | `windows` **3**, weight sum **2.0**, `pitchClassWeight[9]` **1.5538010651** |
| 12287 / **12288** @ 8192, frames 0..8191 exactly 0.0, 440 Hz from 8192 | **no answer** / `windows` **2**, weight sum **1.0**, `pitchClassWeight[9]` **0.5538010651** - the 4095 tail samples of the 12287-frame buffer are never read |
| 8192 @ 8192, twelve tones on bins **220, 233, 247, 262, 277, 294, 311, 330, 349, 370, 392 and 415** (one per pitch class, in that pitch-class order) amp 0.5 with **bin 220 at 0.4** | eleven weights **0.0847458**, `pitchClassWeight[9]` **0.0677966**; sum **1.0**; eleven lengths **1000000** and `notes[9].length` **800000**; key **D# major score 0.3378**, runner-up **0.3052** - answered, whatever the score |
| digital silence, an impulse of exactly **0.0**, both channels non-finite | **no answer at all** |
| any of the buffers above **scaled as a whole** by **0.5 / 0.25 / 2** | **bit-identical** numbers (a power of two is exact in float and cancels in the window's own normalisation) |
| the same **scaled by 0.6 / 0.06 / 0.002** | the same key and the same twelve note lengths, every weight within **1e-6 absolute** on the fixtures (worst measured 4.3e-08) |

Chord fixtures - the `chordProgression` generator the own test already has, **pasted here verbatim** together with
its noise generator: the chord numbers below are reproducible only with exactly this code, seed included.

```cpp
class LcgNoise
{
public:
	explicit LcgNoise(unsigned long long seed) :
		m_state(seed)
	{
	}

	double next()
	{
		m_state = m_state * 6364136223846793005ULL + 1442695040888963407ULL;
		return static_cast<double>(m_state >> 11) * (2.0 / 9007199254740992.0) - 1.0;
	}

private:
	unsigned long long m_state;
};

struct Chord
{
	int rootOffset;
	int lengthFactor;
};

struct ChordFixture
{
	std::string name;
	int tonic;
	KeyMode mode;
	int sampleRate;
	double noiseLevel;
	int chordFrames;
	std::vector<Chord> chords;
};

const std::vector<Chord> majorProgramme = {{0, 1}, {7, 1}, {5, 1}, {0, 1}};
const std::vector<Chord> minorProgramme = {{0, 4}, {8, 1}, {3, 1}, {10, 1}};

// The chord generator the task file describes: back-to-back root-position triads doubled an octave up,
// every note three partials at f, 2 f and 3 f with 1/6, 1/12 and 1/18, noise from a fixed seed.
std::vector<SampleFrame> chordProgression(const ChordFixture& fixture)
{
	f_cnt_t frames = 0;
	for (const auto& chord : fixture.chords)
	{
		frames += static_cast<f_cnt_t>(chord.lengthFactor) * fixture.chordFrames;
	}
	std::vector<SampleFrame> buffer(frames);

	auto noise = LcgNoise(20261130ULL);
	const auto third = fixture.mode == KeyMode::Major ? 4 : 3;

	f_cnt_t n = 0;
	for (const auto& chord : fixture.chords)
	{
		const auto chordFrames = static_cast<f_cnt_t>(chord.lengthFactor) * fixture.chordFrames;
		const auto root = 48 + fixture.tonic + chord.rootOffset;
		const int notes[6] = {root, root + third, root + 7,
			root + 12, root + third + 12, root + 7 + 12};
		double frequencies[6];
		for (int note = 0; note < 6; ++note)
		{
			frequencies[note] = 440.0 * std::pow(2.0, static_cast<double>(notes[note] - 69) / 12.0);
		}
		for (f_cnt_t k = 0; k < chordFrames; ++k, ++n)
		{
			auto sample = 0.0;
			for (int note = 0; note < 6; ++note)
			{
				const auto phase = 2.0 * std::numbers::pi * frequencies[note]
					* static_cast<double>(n) / static_cast<double>(fixture.sampleRate);
				sample += std::sin(phase) / 6.0
					+ std::sin(2.0 * phase) / 12.0
					+ std::sin(3.0 * phase) / 18.0;
			}
			sample += fixture.noiseLevel * noise.next();
			const auto value = static_cast<sample_t>(sample);
			buffer[n] = SampleFrame(value, value);
		}
	}
	return buffer;
}
```

`windows` is the fixture's frame count under rule 2 (`chordFrames` times the sum of the programme's
`lengthFactor`s): 4 chords of 22050 frames = 88200 frames = 20 windows, 4 of 24000 = 96000 = 22 windows, the minor
programme's 7 chords (the tonic is four times as long) give 154350 = 36 and 168000 = 40 windows. These are the
reference's measured answers, pinned so that a later change becomes a failure:

| fixture (tonic, mode, rate, `chordFrames`, noise level, programme) | key | score | runner-up | weight sum |
|---|---|---|---|---|
| C major - tonic 0, Major, 44100, chordFrames **22050**, noise **0.05**, majorProgramme | C major | 0.7610 | 0.7553 | 20.0 |
| C# major - tonic 1, Major, 44100, chordFrames **22050**, noise **0.05**, majorProgramme | **F minor** (measured - not C# major) | 0.7801 | 0.7454 | 20.0 |
| F# major - tonic 6, Major, 48000, chordFrames **24000**, noise **0.05**, majorProgramme | F# major | 0.7873 | 0.6987 | 22.0 |
| A major - tonic 9, Major, 48000, chordFrames **24000**, noise **0.00**, majorProgramme | A major | 0.7969 | 0.6561 | 22.0 |
| A minor - tonic 9, Minor, 44100, chordFrames **22050**, noise **0.05**, minorProgramme | A minor | 0.8595 | 0.5832 | 36.0 |
| C# minor - tonic 1, Minor, 48000, chordFrames **24000**, noise **0.05**, minorProgramme | C# minor | 0.8139 | 0.5814 | 40.0 |
| E minor - tonic 4, Minor, 48000, chordFrames **24000**, noise **0.00**, minorProgramme | E minor | 0.7794 | 0.5740 | 40.0 |

The music-like fixture (`musicLike` in the own test), likewise **verbatim**: `leadingSilence` frames of digital
silence, then the four chords of the fixture's programme, then `loudChords` short triads rooted 5 semitones apart
on `loudTonic` (`48 + loudTonic + 5 * c`). Every note is generated at unit level, then the gain of its segment
(`quietGain` for the programme, `loudGain` for the loud chords) is applied and the noise floor added from the first
non-silent frame on; the accent, the tremolo and the noise seed are in the code and are what the pinned numbers
below depend on.

```cpp
struct MusicFixture
{
	int tonic = 1;
	KeyMode mode = KeyMode::Minor;
	int loudTonic = 8;
	KeyMode loudMode = KeyMode::Minor;
	int sampleRate = 44100;
	int chordFrames = 22050;
	f_cnt_t leadingSilence = 10000;
	int loudChords = 2;
	int loudChordFrames = 4410;
	double loudGain = 10.0;
	double quietGain = 0.05;
	double noise = 0.002;
};

// The music-like fixture: silence at the start, the four chords of the programme at quietGain, then
// loudChords short foreign chords at loudGain, a noise floor from the first non-silent frame on, and an
// accent every 0.19 s offset 0.07 s plus a slow tremolo, so no loud sample sits at a window boundary.
std::vector<SampleFrame> musicLike(const MusicFixture& fixture)
{
	const auto quietProgramme = fixture.mode == KeyMode::Major ? majorProgramme : minorProgramme;
	const auto third = fixture.mode == KeyMode::Major ? 4 : 3;
	const auto loudThird = fixture.loudMode == KeyMode::Major ? 4 : 3;

	auto frames = fixture.leadingSilence;
	for (const auto& chord : quietProgramme)
	{
		frames += static_cast<f_cnt_t>(chord.lengthFactor) * fixture.chordFrames;
	}
	frames += static_cast<f_cnt_t>(fixture.loudChords) * fixture.loudChordFrames;

	std::vector<SampleFrame> buffer(frames);

	auto fill = [&](f_cnt_t from, int root, int length, int chordIndex, int triadThird)
	{
		const int notes[6] = {root, root + triadThird, root + 7,
			root + 12, root + triadThird + 12, root + 7 + 12};
		double frequencies[6];
		for (int note = 0; note < 6; ++note)
		{
			frequencies[note] = 440.0 * std::pow(2.0, static_cast<double>(notes[note] - 69) / 12.0);
		}
		for (int k = 0; k < length; ++k)
		{
			const auto n = static_cast<double>(from + k);
			auto sample = 0.0;
			for (int note = 0; note < 6; ++note)
			{
				const auto phase = 2.0 * std::numbers::pi * frequencies[note]
					* n / static_cast<double>(fixture.sampleRate);
				const auto weight = note < 3 ? 1.0 : 0.5;
				sample += weight * (std::sin(phase) / 6.0
					+ std::sin(2.0 * phase) / 14.0
					+ std::sin(3.0 * phase) / 22.0);
			}
			const auto sinceAccent = std::fmod(n / static_cast<double>(fixture.sampleRate)
				- 0.07 + 0.19, 0.19);
			const auto accent = sinceAccent < 0.09
				? 1.0 + 0.9 * (1.0 - sinceAccent / 0.09) : 1.0;
			const auto tremolo = 1.0 + 0.15 * std::sin(2.0 * std::numbers::pi * 0.8 * n
				/ static_cast<double>(fixture.sampleRate)
				+ 0.7 * static_cast<double>(chordIndex));
			buffer[from + static_cast<f_cnt_t>(k)] = SampleFrame(
				static_cast<sample_t>(sample * accent * tremolo),
				static_cast<sample_t>(sample * accent * tremolo));
		}
	};

	f_cnt_t position = fixture.leadingSilence;
	for (size_t c = 0; c < quietProgramme.size(); ++c)
	{
		const auto& chord = quietProgramme[c];
		const auto chordFrames = static_cast<int>(chord.lengthFactor) * fixture.chordFrames;
		fill(position, 48 + fixture.tonic + chord.rootOffset, chordFrames, int(c), third);
		position += static_cast<f_cnt_t>(chord.lengthFactor) * fixture.chordFrames;
	}
	const auto loudStart = position;
	for (int c = 0; c < fixture.loudChords; ++c)
	{
		fill(position, 48 + fixture.loudTonic + 5 * c, fixture.loudChordFrames, 10 + c, loudThird);
		position += fixture.loudChordFrames;
	}

	auto noise = LcgNoise(20261201ULL);
	for (f_cnt_t n = fixture.leadingSilence; n < frames; ++n)
	{
		const auto loud = n >= loudStart;
		const auto gain = loud ? fixture.loudGain : fixture.quietGain;
		const auto value = static_cast<sample_t>(
			static_cast<double>(buffer[n].left()) * gain + fixture.noise * noise.next());
		buffer[n] = SampleFrame(value, value);
	}
	return buffer;
}
```

| fixture (tonic, mode, loudTonic, loudMode, rate, chordFrames, leadingSilence, loudChords, loudChordFrames, loudGain, quietGain, noise) | the numbers |
|---|---|
| 1, Minor, 8, Minor, 44100, 22050, 10000, 2, 4410, **10.0**, 0.05, 0.002 | `frames` **173170**, `windows` **41**, weight sum **40.0** (the leading silence makes one window silent); weights for pitch classes 0..11: **3.1707729262, 4.1220569119, 2.8750554173, 1.8328204456, 8.0529660112, 1.0634201182, 2.1931144504, 2.3251662436, 6.1878348866, 2.6232006620, 0.8393894146, 4.7142025123**; key **C# minor score 0.6921**, runner-up **E major 0.5899** |
| the same buffer at **half the amplitude** | **bit-identical** numbers |
| 9, Major, 3, Minor, **48000**, 24000, 12000, 2, 4800, 10.0, 0.05, 0.002 | `frames` **117600**, `windows` **27**, weight sum **26.0**, key **A major score 0.7530**, runner-up **0.6781** |

That first row is the fixture the change is about: each loud chord is **4410 frames - a bit over half a window - at
200 times the level** of the body (`loudGain` 10.0 against `quietGain` 0.05), and under a power summed over all
windows they decide the answer: the shipped rule gives **G# minor**, the key of those two chords, with score
**0.9209** on this very buffer. Under rules 8-10 the piece's own key wins.

### Your own test (named cases required)
`tests/src/core/EstimateKeyFromAudioTest.cpp` must contain slots named exactly
`a_sine_lands_entirely_on_its_pitch_class`,
`the_tuning_reference_is_a4_at_440_hz`,
`the_analysed_range_ends_at_55_and_1046_5_hz`,
`windows_are_counted_and_a_shorter_buffer_has_no_answer`,
`the_mono_mix_of_the_two_channels_is_analysed`,
`silence_and_refused_requests_give_no_answer`,
`the_weights_are_per_window_magnitude_shares`,
`a_silent_window_adds_nothing`,
`loudness_does_not_change_the_weights_or_the_key`,
`a_short_loud_passage_in_another_key_does_not_win`,
`the_window_positions_are_pinned_by_an_impulse`,
`no_partial_tail_window_is_analysed` and
`a_chord_progression_is_detected_in_its_key`, and each must assert what its name says. Keep the generators the
test already has (sine tones, the impulse, `chordProgression`, and the fixed linear congruential noise generator -
**never `std::mt19937`, with any seed, anywhere in the test**) and add the `musicLike` generator for the
loud-passage fixture; both generators and their seeds are pasted above, and the pinned numbers of the two fixture
tables are reproducible only with that code.
Hard-code only the expected values, with the tolerances above. Cover at least: the 440 Hz anchor and its
amplitude-invariant rows including 2^-20 and 2^-60; the 452 / 455 Hz rounding anchors; the 55 / 56 / 54 / 1046 /
1047 Hz and 1046.5 Hz @ 8372 range anchors; the `windows` boundary set and the refused `frames`; every impulse row
of the table, the 2^-100 one included (they pin both where the windows sit and that a silent window adds nothing); the 12287-frame tail
buffer against the 12288-frame one; every two-level row of the table **and its level-swapped twin**; dual mono
against left-only against right-only against anti-phase against a non-finite sample in **each** channel; digital
silence and every refused request of rule 1; the weight sum equal to the number of windows that heard something, on buffers with 2, 3, 20, 27
and 41 windows; the whole-buffer scaling rows including a non-power-of-two factor; the two-tone 5:1 row; the
440 Hz-plus-30 Hz rumble row; the twelve-tone buffer, which must come back with its low score; the seven chord
fixtures with the `chordFrames` their rows give; and the loud-passage fixture at both sample rates. You do not have
to sweep all twelve tonics yourself - the acceptance criterion below states what a sweep of the same fixtures must
score.

## Acceptance criteria
- [x] A 440 Hz sine of amplitude 0.5, 8192 frames at sample rate 8192, gives `windows` 1, `frames` and `sampleRate`
      echoed as given, `pitchClassWeight[9]` **0.9999993849**, every other weight below **1e-6**, and the twelve
      weights adding up to **1.0**; `notes[9].length` **1000000** and the other eleven **0**.
- [x] The same buffer at amplitude 1.0, 0.125, 0.001, **2^-20** and **2^-60** gives the **same** twelve weights, and
      is answered (not refused); the same tone over 12288 and 16384 frames gives `pitchClassWeight[9]`
      **1.9999987699** and **2.9999981548**, i.e. the weight sum equals the number of windows.
- [x] No window is dropped for being quiet: a 12288-frame buffer of a 440 Hz tone at **0.001 for frames 0..6143 and
      0.5 from 6144** gives weight sum **2.0** and `pitchClassWeight[9]` **1.1653534237**, and the same buffer with
      the **two levels swapped** gives sum **2.0** and **1.1653534445**; the 16384-frame buffer split at 8192 gives
      sum **3.0** and **2.5540830484** (**2.5540830630** swapped), and with **2^-60** in place of 0.001 - a first
      window whose total is of the order of 1e-15 - the sum is still **3.0**, with **2.5538004501** and
      **2.5538004505** for the two orders.
- [x] Sweeping the chord generator over all twelve tonics - the 12 major fixtures at 44100 Hz with `chordFrames`
      **22050** and noise **0.05**, and the 12 minor fixtures at 48000 Hz with `chordFrames` **24000** and noise
      **0.05**, each in its own mode - names the right tonic **and** mode for **at least 21 of the 24**. The
      reference names **23 of 24**; its one miss is the C# major fixture, whose measured answer is F minor (the
      second row of the chord table). The required minimum is 21.
- [x] One window of two tones (440 Hz at 0.5 and 262 Hz at 0.1) splits **0.83333 / 0.16667** - the amplitude ratio,
      not the power ratio; one window of 440 Hz plus a 30 Hz tone at 0.4 still gives **0.9999990767** on pitch
      class 9 (the total is over used bins only).
- [x] An impulse at frame 5120 of 8192 silent frames gives `n[pc] / 992` with
      `n` = 86, 60, 64, 68, 70, 75, 81, 84, 90, 98, 103, 113, for an impulse of 1.0 and of 2^-100 alike; at frame 4096 of 12288 the sum is **1.0** with
      `windows` 2; at frame 5120 of 12288 it is **2.0**; at frame 12288 of 16384 **1.0** with `windows` 3.
- [x] The range edges hold at both ends: 55 Hz **in** (0.9999991790), 54 Hz out (its own bin counts nowhere),
      1046 Hz **in**, 1047 Hz out, 1046.5 Hz at 8372 Hz **in**; tuning: 452 Hz splits 0.75/0.25, 455 Hz is all
      pitch class 10, bins 82 @ 44100 and 75 @ 48000 both give 1.0 on pitch class 9.
- [x] The music-like fixture with two short chords at 200 times the level of the body, in another key, answers **C# minor** (score
      0.6921, runner-up 0.5899) with weight sum **40.0** over 41 windows, and the same fixture at 48000 Hz answers
      **A major** (0.7530 / 0.6781) with sum **26.0** over 27 windows.
- [x] Every one of the seven chord fixtures comes back with exactly the key, score, runner-up and weight sum of its
      row above, at both sample rates.
- [x] Scaling a buffer as a whole by 0.5, 0.25 or 2 changes **no number at all**; by 0.6, 0.06 or 0.002 the key, the
      twelve note lengths and every weight stay within the stated tolerance.
- [x] Nothing else moved: refusals (null buffer, `sampleRate <= 0`, `frames` 0 / 1 / 4096 / 8191), the echoed
      geometry, the mono mix and the per-channel non-finite rule, the twelve-tone buffer's low score, the
      `notes` scaling, and `estimateKey`'s own answer as it is.
- [x] `git diff --stat` touches exactly the three files under `touches:` plus this task file; `src/core/CMakeLists.txt` and
      `tests/CMakeLists.txt` are unchanged; the build is warning-free and **all** unit tests pass.

## Out of scope - do NOT touch
- `include/EstimateKey.h`, `src/core/EstimateKey.cpp` (the estimator and its profiles: unchanged, WP-1030's),
  `include/BandEnergy.h`, `src/core/BandEnergy.cpp`, `include/fft_helpers.h`, `src/core/fft_helpers.cpp`,
  `include/Loudness1770.h`, `src/core/Loudness1770.cpp`, `include/AudioAnalysis.h`, `src/core/AudioAnalysis.cpp`,
  `include/SampleFrame.h`, `include/AudioBuffer.h`, `src/core/AudioBuffer.cpp`, `include/LmmsTypes.h`,
  `tests/src/core/EstimateKeyTest.cpp`, `src/CMakeLists.txt`, `cmake/`, `data/projects`, `src/gui`,
  `src/core/CMakeLists.txt`, `tests/CMakeLists.txt`.
- The window length, the hop, the Hann definition, the analysed range, the tuning reference, the mono mix, the
  non-finite rule, the twelve `notes` scaling and the refusal set. They stay as they are; only the accumulation of
  a window into `pitchClassWeight` changes.
- No CLI action, no GUI, no engine call, no project model, no sidecar, no new file, no new dependency, no test
  fixtures or audio added to `data/`, no `TASKS/` file of another package.
- No new threshold, confidence or gap rule of this package's own, and no re-tuning of the key profiles or of the
  window size - the topic keeps all of those, and the twelve-tone anchor row is there to prove nothing was added.

## Git
- Branch `wp-1036-per-window-magnitude-shares` from the current HEAD (the integration base: do not switch to main first). Commit: `WP-1036: estimateKeyFromAudio - normalise each
  window's magnitudes so loudness stops deciding the key`. Stage explicit paths only (never `git add -A`). Include
  `TASKS/WP-1036-estimatekeyfromaudio-equal-windows-magni.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What changed
Exactly the three files under `touches:`, nothing else.

- `src/core/EstimateKeyFromAudio.cpp` - inside the window loop, the per-window
  sums are now the **magnitudes** `sqrt(re*re + im*im)` of the window's used
  bins (in double), and the window's own **total** is the sum of those twelve
  sums; the twelve `windowWeight[pc] / windowTotal` shares are what is added to
  `pitchClassWeight`. Only a `windowTotal <= 0.0` - i.e. exactly 0, every
  magnitude being non-negative - skips a window; there is no threshold and no
  epsilon. `<array>` joined the standard-header block. Window geometry, the
  periodic Hann, the mono mix, the per-channel non-finite rule, the range, the
  bin-to-pitch-class rule, the twelve `notes` scaling and the single
  `estimateKey()` call are untouched.
- `include/EstimateKeyFromAudio.h` - only the doxygen paragraph describing the
  accumulation; it says `magnitude`, the window's own `total` over its used
  bins, that the only skipped windows are the ones whose total is exactly 0,
  that the shares of a window add up to 1.0 and that the unit of
  `pitchClassWeight` is `windows`. The include guard, the `ChromaAnalysis`
  struct and the signature are byte-identical.
- `tests/src/core/EstimateKeyFromAudioTest.cpp` - rewritten around the 13
  required slots, pinning every row of the two anchor tables, both fixture
  tables and the 24-fixture sweep. `chordProgression`, `LcgNoise`,
  `majorProgramme` / `minorProgramme` and the fixture structs are the task
  file's code verbatim (seeds 20261130 / 20261201); `musicLike` added.

### Build - warning-free
```
$ export QT_QPA_PLATFORM=offscreen
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$PWD/build/wp1036"
<workspace>/par/WP-1036-estimatekeyfromaudio-equal-windows-magni/build/wp1036
$ echo $?
0
$ grep -ciE 'warning' "$PWD/build/wp1036/lz_build.log"
0
```

### All unit tests pass (ctest, run by the same command)
```
$ grep -E "tests passed|tests failed" build/wp1036/lz_build.log
100% tests passed, 0 tests failed out of 35
$ grep "Test #14" build/wp1036/lz_build.log
 3/35 Test #14: EstimateKeyFromAudioTest .........   Passed    0.88 sec
```

### The own test, all 13 required slots
```
$ build/wp1036/tests/EstimateKeyFromAudioTest      # QT_QPA_PLATFORM=offscreen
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
PASS   : EstimateKeyFromAudioTest::cleanupTestCase()
Totals: 15 passed, 0 failed, 0 skipped, 0 blacklisted, 842ms
```
Every pinned number of the task file was reproduced as written - none of them
had to be re-derived, and no tolerance was loosened: weights at relative 1e-5
with a 1e-6 absolute floor (`weightRelTolerance` / `weightAbsFloor`, the
hidden check's), scores at 1e-4, `notes[].length`, `windows`, `frames` and
`sampleRate` exactly. In particular, all on the first run of the new test:

- anchor `pitchClassWeight[9]` **0.9999993849**, eleven weights below 1e-6, sum
  **1.0**, `notes[9].length` **1000000**; the same twelve weights at 1.0, 0.125,
  0.001, 2^-20 and 2^-60, and 0.5 / 1.0 / 0.125 / 2^-20 / 2^-60 are
  **bit-identical** to each other;
- 12288 / 16384 frames: **1.9999987699** / **2.9999981548**, sums 2.0 / 3.0;
- the four two-level rows **and their level-swapped twins**
  (1.1653534237 / 1.1653534445, 2.5540830484 / 2.5540830630) and the two
  2^-60 rows (2.5538004501 / 2.5538004505), all with sums 2.0 / 3.0;
- range edges 55 (**0.9999991790**), 56, 54 (own bin counts nowhere), 1046,
  1047, and 1046.5 Hz @ 8372; tuning 452 (**0.7499995325** / **0.2499998869**,
  lengths 1000000 / 333333), 455, bin 82 @ 44100 and bin 75 @ 48000 both 1.0;
- every impulse row: `n[pc] / 992` with n = 86, 60, 64, 68, 70, 75, 81, 84, 90,
  98, 103, 113 for impulses of 1.0, 2^-100, 0.001, 0.25 and 4.0 alike; sum 1.0
  at frame 4096 of 12288 with `windows` 2 (the window starting at 4096 heard
  nothing), 2.0 at frame 5120 of 12288, 1.0 at frame 12288 of 16384 with
  `windows` 3;
- the 12287-frame tail buffer gives **no answer**, the 12288-frame one
  `windows` 2, sum 1.0, `pitchClassWeight[9]` **0.5538010651**;
- the 16384-frame buffer silent for frames 0..8191: `windows` 3, sum **2.0**,
  **1.5538010651**;
- two tones 5:1 → **0.8333329026** / **0.1666666056**; 440 Hz + 30 Hz rumble →
  **0.9999990767** (the total is over used bins only);
- the twelve-tone buffer is answered with its low score: eleven weights
  **0.0847458**, `pitchClassWeight[9]` **0.0677966**, lengths 1000000 /
  800000, **D# major 0.3378** with runner-up **0.3052** - a gap of 0.0326, so
  nothing was added on top of `estimateKey`;
- mono mix: a 1.0 left-only tone and a 1.0 right-only tone are each
  **bit-identical** to 0.5 dual mono, 0.5 against -0.25 is bit-identical to
  0.125 dual mono, anti-phase gives no answer, and NaN / +Inf / -Inf in
  **each** channel measured bit-identically to that channel at 0.0;
- whole-buffer scaling by 0.5 / 0.25 / 2 changed **no number at all** on five
  buffers (tone, two-level, impulse, a chord fixture and the music-like
  fixture); by 0.6 / 0.06 / 0.002 the key, all twelve lengths and the weight
  sum stayed the same with every weight within 1e-6 absolute (worst measured on
  these fixtures stayed far inside it);
- the seven chord fixtures came back with exactly their rows, including the
  C# major fixture answering **F minor** 0.7801 / 0.7454, with the weight sums
  20 / 20 / 22 / 22 / 36 / 40 / 40;
- the music-like fixture: `frames` 173170, `windows` 41, sum **40.0**, the
  twelve pinned weights, **C# minor 0.6921** with runner-up **E major 0.5899**
  - not the loud chords' G# minor - and at 48000 Hz `frames` 117600,
  `windows` 27, sum **26.0**, **A major 0.7530 / 0.6781**; half the amplitude
  is bit-identical.

### The sweep criterion (at least 21 of 24) - measured 23
The slot sweeps all twelve tonics in both modes and asserts `named >= 21`. To
report the actual figure I temporarily raised that one assertion to
`named >= 25`, rebuilt and read the failure message, then put it back to 21;
the committed test asserts the required minimum and passes.
```
FAIL! : EstimateKeyFromAudioTest::a_chord_progression_is_detected_in_its_key()
        'named >= 25' returned FALSE. (only 23 of 24 fixtures named their own
        key: C# major @ 44100: F minor; )
```
23 of 24, and the single miss is exactly the reference's miss - the C# major
fixture at 44100 Hz answering F minor, which the same test pins as a row.

### Nothing else moved
```
$ git diff --stat
 include/EstimateKeyFromAudio.h              |   24 +-
 src/core/EstimateKeyFromAudio.cpp           |   33 +-
 tests/src/core/EstimateKeyFromAudioTest.cpp | 1039 ++++++++++++++++++++++-----
 3 files changed, 906 insertions(+), 190 deletions(-)
$ git diff --stat -- src/core/CMakeLists.txt tests/CMakeLists.txt \
      include/EstimateKey.h src/core/EstimateKey.cpp
(empty - no CMakeLists.txt, no EstimateKey.{h,cpp}, no other file touched)
$ grep -c "void <slot>()" ... for each of the 13 required slot names
1 each (all 13 present, spelled exactly)
$ grep -c "mt19937" tests/src/core/EstimateKeyFromAudioTest.cpp
0
$ grep -c magnitude include/EstimateKeyFromAudio.h   # and total, windows
1   4   6
```
Refusals (null buffer, `sampleRate` 0 and negative, `frames` 0 / 1 / 4096 /
8191), digital silence, an impulse of exactly 0.0 and both channels non-finite
still give no answer at all; `windows` / `frames` / `sampleRate` are echoed
exactly; the `notes` scaling is checked against the implementation's own
weights and against the pinned lengths.

### PROPOSE (outside this package's scope, no change made)
None.

### Git
Branch `wp-1036-per-window-magnitude-shares` created from the integration HEAD
(534eb6314), one commit `WP-1036: estimateKeyFromAudio - normalise each
window's magnitudes so loudness stops deciding the key`, staging the four
paths explicitly. Not pushed, not merged. The working tree is clean.
