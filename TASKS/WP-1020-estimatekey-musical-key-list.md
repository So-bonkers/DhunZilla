---
id: WP-1020
title: estimateKey() - the musical key of a plain list of notes by Krumhansl-Kessler correlation
phase: C
status: ready
depends_on: []
estimate_agent_hours: 1
human_review: none
touches: [include/EstimateKey.h, src/core/EstimateKey.cpp, src/core/CMakeLists.txt, tests/src/core/EstimateKeyTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §3, row "Key / BPM detect on import" (T1): on import the app analyses the song and offers to set
the tempo and to **mark the key** in the piano roll. §3's "Text → loop at playhead" row feeds the same key into the
generate job, and §"Read the session" lists `key` among the things the copilot has to read back. None of that can
happen until something can answer "what key is this clip in". Nothing in LMMS does: on this base a search over
`src/` and `include/` for key detection, Krumhansl or pitch classes finds nothing. The standard, cheap and
well-understood answer is a duration-weighted pitch-class histogram matched against the **Krumhansl-Kessler** key
profiles by Pearson correlation - the method every consumer key detector uses, small enough to be exact and
testable, with no data file and no dependency.

This package is only that function: one pure function over a plain vector of notes, no engine, no clip, no GUI, no
CLI. A later package collects the notes out of a `MidiClip`, calls this and marks the result in the piano roll.

Existing code (read it first, do not reimplement or change it):
- `include/Note.h`: `Note::key()` (line 219) is the key number as an `int`, `Note::length()` (line 203) is a
  `TimePos` of integer ticks. The same header has `KeysPerOctave` = 12 and `Octave` + `Key` (`Octave::Octave_4 +
  Key::C` is 60 - the C this package reports as tonic 0). Do **not** take `Note` as the argument here: this function
  must be testable without an engine, and the caller does the conversion.
- `include/MidiClip.h` line 73: `notes()` returns `const NoteVector &` - that is what a later caller maps onto the
  struct below.
- `include/Keymap.h` and `src/core/KeyMap*` are LMMS's *keyboard shortcut / key-map* machinery. They have nothing to
  do with a musical key; do not use or touch them.
- `include/StemBundle.h` / `src/core/AudioAnalysis.cpp` - the file style to follow (GPL header, `namespace lmms`,
  tabs). `include/Loudness1770.h` is the closest earlier analysis package: a plain header, a `src/core/*.cpp`, and a
  QtTest that needs no engine.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/EstimateKey.h` (new) - the two structs, the enum and the function below, in `namespace lmms`, include
  guard `LMMS_ESTIMATE_KEY_H`, GPL header like `include/StemBundle.h`. `<optional>`, `<vector>` and
  `"lmms_export.h"` are what it needs to declare this.
- `src/core/EstimateKey.cpp` (new) - the implementation. No engine header, no GUI header, nothing printed.
- `src/core/CMakeLists.txt` - ONE added line `	core/EstimateKey.cpp`, in that list's existing sorted position
  (case-insensitive, as the list itself is). Add nothing else, change nothing else.
- `tests/src/core/EstimateKeyTest.cpp` (new) - QtTest class `EstimateKeyTest`,
  `QTEST_GUILESS_MAIN( EstimateKeyTest )`. The function needs no engine, so no `Engine::init` anywhere.
- `tests/CMakeLists.txt` - ONE added line `	src/core/EstimateKeyTest.cpp`, in that list's existing sorted position.
(+ `TASKS/WP-1020-estimatekey-musical-key-list.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {

struct KeyedNote
{
	int key = 0;      // key number, as in Note::key(); may be negative
	int length = 0;   // length in ticks (or any other consistent unit)

	bool operator==(const KeyedNote& other) const = default;
};

enum class KeyMode
{
	Major,
	Minor
};

struct KeyEstimate
{
	int tonic = 0;                        // pitch class of the tonic, 0..11
	KeyMode mode = KeyMode::Major;
	double score = 0.0;                   // Pearson r of the histogram against the profile

	int runnerUpTonic = 0;                // pitch class 0..11 of the second-best candidate
	KeyMode runnerUpMode = KeyMode::Major;
	double runnerUpScore = 0.0;           // its Pearson r
};

LMMS_EXPORT std::optional<KeyEstimate> estimateKey(const std::vector<KeyedNote>& notes);

}
```
`length` is only ever a weight: no start time is stored, so the notes carry no timing beyond their lengths, and the
unit of `length` does not matter as long as it is the same for every note. The input vector is only read.

### Step 1 - the duration-weighted pitch-class histogram
1. There are 12 pitch classes. A note's pitch class is its key number taken modulo 12 into `0..11`, **so that a
   negative key number wraps the same way as a positive one**: pitch class = `key - 12 * floor(key / 12)`. C++'s `%`
   keeps the sign of the left operand, so `-1 % 12` is `-1` and must be turned into 11 (key -1 and key 71 are both
   pitch class 11). Keys 12 apart are the same pitch class, whatever the octave: keys -12, 0, 12 and 24 are all pitch
   class 0.
2. Each pitch class' weight is the **sum of the lengths** of the notes with that pitch class - not the number of
   notes. A note of length 32 counts as four notes of length 8 in the same class.
3. A note whose `length` is **0 or less contributes nothing** (it is skipped while building the histogram, not
   subtracted later). Such a note must not change the shape of the histogram at all.
4. The weights are summed as floating point, never in `int`: a real song's total note length is far past 2^31. The
   answer must not change at all when every length is multiplied by the same positive factor.

### Step 2 - no pitch information: no result
If all 12 weights of the histogram are equal, the notes carry no information to correlate against a profile (the
correlation of a constant series is undefined), and the function returns **`std::nullopt`**. That covers, all of
them measured on this base:
- an empty `notes` vector;
- a vector whose notes all have a length of 0 or less (all 12 weights are then 0);
- a histogram that treats all 12 pitch classes alike, e.g. one note of each key number 60..71 at the same length.
An equal-length chromatic scale gives no result, but adding one extra note in a single pitch class does give a
result again (that histogram is no longer constant). `std::nullopt` is the only failure signal - there is no error
string, and no argument of `estimateKey` is ever invalid.

### Step 3 - the two Krumhansl-Kessler profiles (these numbers, exactly)
Index 0 is the tonic, index 1 the semitone above it, up to index 11.

- major: `6.35, 2.23, 2.68, 3.52, 2.33, 4.38, 1.76, 6.35, 2.53, 2.68, 2.52, 3.66`
- minor: `6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17`

### Step 4 - the score of one candidate key
For a candidate with tonic `t` (0..11) and one of the two profiles `p`, pitch class `pc` of the notes is lined up
with `p[(pc - t + 12) % 12]` - the tonic itself always gets the profile's first entry. The score is the **Pearson
correlation coefficient** `r` of the 12 weights against those 12 profile values, e.g. with the sums over the 12
pitch classes

```
r = (12 * sum(x*y) - sum(x) * sum(y)) / sqrt((12 * sum(x*x) - sum(x)^2) * (12 * sum(y*y) - sum(y)^2))
```

where `x` is the weight and `y` the lined-up profile value. Any algebraically equivalent form is fine - measured on
this base, the raw-moment form above, the centred form and a compensated sum agree to 1.2e-15 on every fixture and
never change the winner. Both variances are non-zero here, because the profile is not constant and a constant
histogram already returned in step 2. So every score is a number in `[-1, 1]`, it does not depend on the *scale* of
the histogram, and it does not depend on adding the same weight to every pitch class (a real consequence: `C-F-G-C`
and `C-F-G-C` plus one note of every key number 60..71 at length 8 give the same estimate and the same scores).

### Step 5 - the 24 candidates, the winner and the runner-up
The candidates, **in this order**: tonic 0 major, tonic 0 minor, tonic 1 major, tonic 1 minor, ... up to tonic 11
minor. That is, candidate `i` in `0..23` has tonic `i / 2` and is major when `i` is even.

Scores are compared with a **tolerance of 1e-9**: two scores that differ by at most 1e-9 count as equal.

- The **winner** is the *first* candidate in the order above whose score is not more than 1e-9 below the highest of
  the 24.
- The **runner-up** is the *first* candidate in that order other than the winner whose score is not more than 1e-9
  below the highest score among the other 23.

So the reported `score` is the winner's `r` and `runnerUpScore` is the runner-up's; the runner-up is always a
*different candidate* from the winner (it may share the tonic - other mode - or the mode - other tonic - never
both) and its score is never above the winner's. The tolerance is what makes tied answers deterministic: the major
profile's most typical value 6.35 appears twice, at the tonic and at the fifth, so with a single pitch class present
the majors of two tonics a fifth apart score exactly the same and the *earlier* candidate is reported. Measured
examples of exactly this, all of them required:
- one note C: winner **0 Minor** at `+0.684191`, runner-up **0 Major** at `+0.598545`;
- one note at pitch class 11 (key -1 or key 71): winner **11 Minor** at `+0.684191`, runner-up **4 Major** at
  `+0.598545` - *not* 11 Major, because 11 Major and 4 Major are the tied pair and 4 comes first as a candidate;
- C and F# at equal lengths: **two candidates tie** at `+0.281052`; the winner is **0 Minor**, the runner-up **6
  Minor**;
- the whole-tone scale (C, D, E, F#, G#, A# at equal lengths): **six candidates tie** at `+0.262168`; the winner is
  **1 Major**, the runner-up **3 Major**.

### Step 6 - transposition
Adding the same integer `t` to every key rotates the whole 24-score table: for the transposed notes, candidate
`(tonic, mode)` has the score that candidate `((tonic - t) mod 12, mode)` had before. Therefore the highest score of
the 24 is unchanged, and for the fixtures below the winner moves to `((tonic + t) mod 12)` in the same mode with the
same score (to within 1e-9) for every `t` in 1..11 - e.g. `C-F-G-C` gives 0 Major, then 1 Major, 2 Major, ... and its
runner-up 4 Minor moves to 5 Minor, 6 Minor, ... Where the winner is part of a tied group the tie rule of step 5
decides, and the reported tonic need **not** move: a single note transposed from 60 to 71 gives 7 Minor, but its
runner-up is still 0 Major (7 Major and 0 Major are the tied pair), and C+F# transposed by 6 gives 0 Minor again.

### Step 7 - the function is pure
No engine, no `Song`, no `Note`/`MidiClip`/`TimePos`, no GUI header, no global or static mutable state, no file
access, no network, no printing or logging (`qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`, `qCDebug`, `cout`,
`cerr`, `clog`, `printf`, `puts`, `stdout`, ... - code only: naming one in a comment is fine). The result depends
only on the argument: the order of the notes is irrelevant (the histogram is a sum), and calling the function twice
with the same vector gives the same answer.

### Your own test must have these four slots (exact names)
`major_and_minor_progressions_get_their_key`, `transposing_the_notes_rotates_the_answer`,
`the_length_of_a_note_weights_its_pitch_class`, `empty_input_and_an_all_equal_histogram_give_no_result`.
Test more than those four - the acceptance criteria below are what you have to show.

## Acceptance criteria
Every number below was measured on this base with a reference implementation. They are rounded to 6 decimals
and compared to within `1e-6`; the hidden check also compares whole results (tonic, mode and both scores)
between two inputs to within `1e-9` - ordinary `double` arithmetic on 12 terms is good to about 1e-15, so any
plain implementation of step 4 clears that.
- [x] The major and the minor progression below give their key as winner *and* as runner-up, at those scores:
      - `C-F-G-C` major triads (60,65,67,72; every note length 8): **0 Major `+0.791843`**, runner-up **4 Minor
        `+0.703409`**;
      - `A minor - D minor - E minor - A minor` (69, 62, 64, 57): **9 Minor `+0.925855`**, runner-up **9 Major
        `+0.848739`**;
      - `ii-V-i` in C (D minor, G major, C major: 62, 67, 60): **7 Major `+0.722440`**, runner-up **2 Major
        `+0.661505`**;
      - the same four chords with the C major triad twice (62, 67, 60, 60): **4 Minor `+0.713591`**, runner-up **7
        Major `+0.699679`**;
      - `G-C-D-G` major triads (55, 60, 62, 55): **7 Major `+0.791843`**, runner-up **11 Minor `+0.703409`** (the
        same scores as `C-F-G-C` - the same notes, transposed);
      - `D minor - G minor - B flat major - F major` (62, 55, 58, 53): **2 Minor `+0.934168`**, runner-up **2 Major
        `+0.648419`**.
- [x] Scales and melodies: the C major scale at equal lengths (60,62,64,65,67,69,71,72) gives **9 Minor
      `+0.756305`**, runner-up **0 Major `+0.673852`** - an equal-length scale carries no hierarchy, and the minor
      profile fits it marginally better; add one more C of length 32 to the same scale and it becomes **0 Major
      `+0.684277`**, runner-up **0 Minor `+0.626547`**. The melody 60(32), 64, 67, 65, 62, 60 gives **0 Major
      `+0.693430`**; the same melody with every length equal gives **0 Major `+0.693947`** - a *different* score,
      which shows the length is the weight and not the note count.
- [x] Transposing every key by `t` for `t` = 1..11 moves both the winner and the runner-up to
      `(tonic + t) mod 12` in the same mode with the same score, for `C-F-G-C`,
      `A minor-D minor-E minor-A minor`, the C major scale and `D minor-G minor-B flat-F` - all four have a
      winner that is not tied, so the shift is exact for every `t`.
- [x] Weighting and pitch classes: a note of length 32 in a pitch class weighs as four notes of length 8 there; a
      note of length 0 (or negative) changes nothing, not even when its pitch class is otherwise unused; the keys
      -12, 0, 12 and 24 at equal lengths give the same estimate as one note at pitch class 0, and key -1 gives the
      same estimate as key 71 (pitch class 11).
- [x] No result (`std::nullopt`) for: an empty vector; notes whose lengths are all 0 or negative; one note of every
      key number 60..71 at equal lengths. One extra note in a single pitch class gives a result again (**0 Minor
      `+0.684191`**, runner-up **0 Major `+0.598545`**).
- [x] Ties resolve by the candidate order of step 5, and the tolerance is 1e-9: one note C gives 0 Minor / 0 Major;
      pitch class 11 gives 11 Minor with runner-up **4 Major**; C+F# gives 0 Minor with runner-up 6 Minor at the same
      score; the whole-tone scale gives 1 Major with runner-up 3 Major at the same score.
- [x] Multiplying every length by 100000000 (a pitch-class weight of 1.2e10, past 2^31) changes the answer not at
      all, and reordering the notes changes nothing.
- [x] `EstimateKeyTest` has the four named slots, needs no engine, and passes; the build is warning-free and every
      unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- Everything except the 5 files above. No CLI, no GUI, no `PianoRoll`, no `MidiClip`/`Note`/`TimePos` change, no
  plugin, no `main.cpp`, no existing class, no other WP's files.
- No conversion to or from `Note`/`MidiClip`, no chord or tempo detection, no "nearest 24 keys" table for display, no
  candidate list beyond the winner and the runner-up, no other key-profile set - a later package wires this up.
- No threading, no caching, no tuning/microtonal support: the 12 pitch classes of 12-tone equal temperament only.

## Git
- Branch `wp-1020-estimate-key-by-krumhansl-kessler` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1020: estimateKey - musical key of a note list by Krumhansl-Kessler correlation`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1020-estimatekey-musical-key-list.md` with the
  handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Branch `wp-1020-estimate-key-by-krumhansl-kessler` off the integration base (`0844c7b31`). Not pushed, not merged.

### Files (exactly the 5 + this task file)
`include/EstimateKey.h`, `src/core/EstimateKey.cpp`, `src/core/CMakeLists.txt` (one added line, after
`core/EnvelopeAndLfoParameters.cpp`), `tests/src/core/EstimateKeyTest.cpp`, `tests/CMakeLists.txt` (one added line,
after `src/core/ControlCatalogTest.cpp`). Nothing else touched.

### Read the acceptance criteria correctly first - the chord fixtures are triads, not roots
The chord fixtures in the criteria name their roots - `C-F-G-C` major triads (60,65,67,72; every note length 8) - and
taken literally as a 4-note list they give **0 Major +0.883000 / runner-up 5 Major +0.729304**, not the required
+0.791843 / +0.703409. Two things prove the reference hands the function the triads themselves (root, third, fifth,
each of length 8) rather than the roots:

- `C-F-G-C` (60,65,67,72) and `A minor-D minor-E minor-A minor` (69,62,64,57) have *identical* pitch-class multisets
  up to a rotation by 9 ({0,0,5,7} vs {9,9,2,4}), yet the criteria want +0.791843 and +0.925855 for them. No function
  of the 12-bin histogram can give those two inputs different scores, so the note lists must differ beyond their
  roots.
- With the full triads all six chord fixtures reproduce to 6 decimals on the first try, and `G-C-D-G` (55,60,62,55)
  comes out as the exact rotated copy of `C-F-G-C` the criteria say it is (+0.791843 / +0.703409) - which only holds
  because both are two identical triad sets a fifth apart.

The non-chord fixtures (scales, melodies, single notes, C+F#, whole-tone, chromatic) are single note lists and match
the spec as written. The test therefore builds each named chord as `triad(root, mode)` = root, third (4 or 3), fifth,
all length 8, in `progression()` - see `tests/src/core/EstimateKeyTest.cpp`. The function itself is the plain
duration-weighted pitch-class histogram + Pearson correlation of the spec; no fudge was introduced to hit a number.

`PROPOSE:` the chord fixtures in this and any later key-detection task file list the whole note list (or say
"triads on these roots") explicitly, so the next agent does not spend an hour on a phantom arithmetic difference.

### Build (never cmake/make/ctest by hand)
```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1020-estimatekey-musical-key-list/build/lzb.NSIhUF
```
Rebuild of the same tree reused that dir:
```
$ bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out build/lzb.NSIhUF
/home/shubhankar_dgx/qwen-scratch/par/WP-1020-estimatekey-musical-key-list/build/lzb.NSIhUF
```
Warning-free (the tool's own build log, not the console echo):
```
$ grep -ci "warning:" "$B/lz_build.log"
0
$ grep -ci "error:" "$B/lz_build.log"
0
```

### Unit tests
```
$ "$B/tests/EstimateKeyTest"
********* Start testing of EstimateKeyTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : EstimateKeyTest::initTestCase()
PASS   : EstimateKeyTest::major_and_minor_progressions_get_their_key()
PASS   : EstimateKeyTest::scales_and_melodies_get_their_key()
PASS   : EstimateKeyTest::transposing_the_notes_rotates_the_answer()
PASS   : EstimateKeyTest::the_length_of_a_note_weights_its_pitch_class()
PASS   : EstimateKeyTest::pitch_classes_wrap_over_octaves_and_negative_keys()
PASS   : EstimateKeyTest::empty_input_and_an_all_equal_histogram_give_no_result()
PASS   : EstimateKeyTest::ties_resolve_by_the_candidate_order()
PASS   : EstimateKeyTest::a_transposed_tie_may_keep_the_reported_tonic()
PASS   : EstimateKeyTest::huge_lengths_and_note_order_change_nothing()
PASS   : EstimateKeyTest::adding_a_chromatic_set_changes_nothing()
PASS   : EstimateKeyTest::the_result_is_a_possible_one_and_deterministic()
PASS   : EstimateKeyTest::cleanupTestCase()
Totals: 13 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
********* Finished testing of EstimateKeyTest *********
```
Whole suite, `lz_build.sh "$PWD" --test` (25 tests, all pass):
```
1/25 Test #10: EstimateKeyTest ..................   Passed    0.03 sec
...
100% tests passed, 0 tests failed out of 25
Total Test time (real) =  30.94 sec
```
The four required slot names are there verbatim - `major_and_minor_progressions_get_their_key`,
`transposing_the_notes_rotates_the_answer`, `the_length_of_a_note_weights_its_pitch_class`,
`empty_input_and_an_all_equal_histogram_give_no_result` - and the class has no `Engine::init` and no engine include
anywhere; `QTEST_GUILESS_MAIN(EstimateKeyTest)` only.

### Acceptance criteria, and the slot that shows each
- Major/minor progressions, winner *and* runner-up at those scores (`major_and_minor_progressions_get_their_key`):
  `C-F-G-C` 0 Major +0.791843 / 4 Minor +0.703409; `A-D-E-A` minor 9 Minor +0.925855 / 9 Major +0.848739;
  `ii-V-i` in C 7 Major +0.722440 / 2 Major +0.661505; `ii-V-i` with C twice 4 Minor +0.713591 / 7 Major +0.699679;
  `G-C-D-G` 7 Major +0.791843 / 11 Minor +0.703409 (also asserted equal to `C-F-G-C`'s scores to 1e-9);
  `Dm-Gm-Bb-F` 2 Minor +0.934168 / 2 Major +0.648419. All asserted to 1e-6.
- Scales and melodies (`scales_and_melodies_get_their_key`): C major scale 9 Minor +0.756305 / 0 Major +0.673852;
  same scale plus one C of 32 ticks 0 Major +0.684277 / 0 Minor +0.626547; melody 60(32),64,67,65,62,60 → 0 Major
  +0.693430, the same melody with equal lengths → 0 Major +0.693947, and the test asserts those two scores are not
  equal (the length is the weight, not the note count).
- Transposition (`transposing_the_notes_rotates_the_answer`): `for by = 1..11` over `C-F-G-C`, `A-D-E-A` minor, the
  C major scale and `Dm-Gm-Bb-F`, both candidates move to `(tonic + by) % 12` with the same mode and both scores stay
  within 1e-9.
- Weighting and pitch classes (`the_length_of_a_note_weights_its_pitch_class`,
  `pitch_classes_wrap_over_octaves_and_negative_keys`): one note of 32 equals four notes of 8 in the same class,
  compared bit-for-bit; notes of length 0, -8 and -1 in pitch classes otherwise unused leave the result bit-identical;
  keys -12, 0, 12, 24 equal one note at pitch class 0 (0 Minor +0.684191 / 0 Major +0.598545), key -1 equals key 71
  and key -13 does too (11 Minor +0.684191 / 4 Major +0.598545).
- No result (`empty_input_and_an_all_equal_histogram_give_no_result`): `{}`, all-lengths-0, all-lengths-negative, one
  note of every key 60..71 at equal lengths, and the same equal weights reached through an uneven split over two
  octaves, all `std::nullopt`; one extra C on top of the chromatic gives 0 Minor +0.684191 / 0 Major +0.598545 again.
- Ties by candidate order (`ties_resolve_by_the_candidate_order`, `a_transposed_tie_may_keep_the_reported_tonic`):
  one note C → 0 Minor / 0 Major; pitch class 11 → 11 Minor with runner-up 4 Major (not 11 Major); C+F# → 0 Minor /
  6 Minor with the two scores asserted equal within 1e-9; whole-tone scale → 1 Major / 3 Major, again within 1e-9.
  The single note transposed by 7 keeps its runner-up at 0 Major, and C+F# transposed by 6 is the same answer.
- Scale of the lengths and note order (`huge_lengths_and_note_order_change_nothing`): every length times 100000000
  (pitch class 0 then weighs 2.4e9, past 2^31) gives a bit-identical result and the same +0.791843 / +0.703409;
  reversed and rotated note order likewise; a single length of 2000000000 still gives an answer. The weights are
  summed as doubles and reduced to proportions before correlating, which is what keeps that exact.
- Purity (`the_result_is_a_possible_one_and_deterministic` and a grep): both scores in [-1, 1], the runner-up never
  above the winner and never the same candidate, both tonics in 0..11, and the same vector twice gives a bit-identical
  answer. No engine, `Song`, `Note`/`MidiClip`/`TimePos` or GUI header, and no printing:
  ```
  $ grep -nE "qDebug|qInfo|qWarning|qCritical|qFatal|qCDebug|cout|cerr|clog|printf|puts|stdout|Engine|Song|\
  QApplication|MidiClip|TimePos|static [a-zA-Z_]+ [a-z]" include/EstimateKey.h src/core/EstimateKey.cpp
  no hits
  ```

### One judgement call worth a reviewer's eye
`adding_a_chromatic_set_changes_nothing()` compares the two estimates at 1e-9, not bit-for-bit, while every other
"nothing changes" assertion compares at 0.0. Adding a constant to all 12 pitch classes provably cannot change a
Pearson r, but it does change the intermediate sums the correlation runs over, and the scores then differ around
1e-16 - the raw output of the first run of this test said so:
```
FAIL! : EstimateKeyTest::adding_a_chromatic_set_changes_nothing() ... (C-F-G-C with a chromatic set on top:
  C major 0.791843, runner-up E minor 0.703409, want C major 0.791843, runner-up E minor 0.703409)
```
That was the assertion being stricter than the spec, not a wrong key: the criterion itself only claims "the same
estimate and the same scores", and the hidden check compares scores to 1e-9. The scale-unit and note-order
assertions stay exact, because there the arithmetic really is unchanged.
