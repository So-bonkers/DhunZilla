---
id: WP-1058
title: pitchBendCurves() - how far each sung note bends away from its own MIDI key, as one curve of points per note
phase: C
status: ready
depends_on: []
estimate_agent_hours: 1
human_review: none
touches: [include/PitchBendCurves.h, src/core/PitchBendCurves.cpp, src/core/CMakeLists.txt, tests/src/core/PitchBendCurvesTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §3, row "Sing/hum → instrument": a hummed melody is analysed into a `PitchTrack`
(`include/EstimatePitchTrack.h`, WP-1039) and cut into notes (`include/NotesFromPitchTrack.h`, WP-1040) that go into the
song through `addNoteTrack()`. A MIDI key says *which* note was sung; it throws away *how* it was sung - the vibrato,
the glide into the note, the way a held note sags. This package recovers exactly that, as pure math: for every note, a
curve of `(seconds from the note's start, cents off that note's own key)` read straight off the pitch track. A later
package feeds those curves to a synth as pitch bends; nothing here touches the engine, a clip or a GUI.

Read first, and change none of it:
- `include/EstimatePitchTrack.h` - `struct PitchEntry { double time; std::optional<double> frequency; double
  confidence; }` (no `operator==`), and `struct PitchTrack { int sampleRate; lmms::f_cnt_t frames; int entries;
  std::vector<PitchEntry> pitch; }`. Measured on this base: an entry per 512-frame hop of a 2048-frame window, so
  `time = (m * 512 + 1024) / sampleRate` - at 44100 Hz the first entry of a track is at **0.02322 s**, and a 1.2 s tone
  gives **100 entries** ending at **1.17261 s**. An unvoiced frame has `frequency` with no value and `confidence` 0; a
  voiced one is 50..1000 Hz. `entries` is the number of entries `pitch` holds, but rule 3 below makes `pitch` the data.
- `include/MidiFileReader.h` - `struct MidiFileNote { double start; double length; int key; double velocity; int
  channel; }` with a defaulted `operator==`; `start` and `length` are **seconds**.
- `include/NotesFromPitchTrack.h` - WP-1040, already merged on this base: `notesFromPitchTrack()` makes the notes from a
  track. It is not called here; it is only how your test builds a realistic pipeline (see the last test slot below).
- `include/QuantizeMidiNotes.h` (WP-1048) - the same shape of package: pure function, plain `MidiFileNote` list in
  seconds, no engine. Follow its file layout and style.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/PitchBendCurves.h` (new) - the struct and function below, in `namespace lmms`, include guard
  `LMMS_PITCH_BEND_CURVES_H`, GPL header like `include/EstimatePitchTrack.h`. `<vector>`, `#include "EstimatePitchTrack.h"`,
  `#include "MidiFileReader.h"` and `#include "lmms_export.h"` are all it needs to declare this.
- `src/core/PitchBendCurves.cpp` (new) - the implementation. It must not include `Engine.h`, `Song.h`, `Note.h`,
  `MidiClip.h`, `MidiEvent.h` or `AutomationTrack.h`, must not print anything (no `qDebug`, `qInfo`, `qWarning`,
  `std::cout`, `printf`), and must never read `track.entries` - rule 3.
- `src/core/CMakeLists.txt` - ONE added line `	core/PitchBendCurves.cpp`, in that list's existing sorted position
  (case-insensitive, as the list itself is). Add nothing else, change nothing else.
- `tests/src/core/PitchBendCurvesTest.cpp` (new) - QtTest class `PitchBendCurvesTest`,
  `QTEST_GUILESS_MAIN(PitchBendCurvesTest)`. No engine, so no `Engine::init` anywhere in this test.
- `tests/CMakeLists.txt` - ONE added line `	src/core/PitchBendCurvesTest.cpp`, in that list's existing sorted position.
(+ `TASKS/WP-1058-pitchbendcurves-how-far-each.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {

struct PitchBendPoint
{
	double time = 0.0;   // seconds from the note's start, 0.0 at the note's start
	double cents = 0.0;  // cents from the note's own MIDI key, inside [-1200, 1200]

	bool operator==(const PitchBendPoint& other) const = default;
};

LMMS_EXPORT auto pitchBendCurves(const PitchTrack& track,
	const std::vector<MidiFileNote>& notes,
	double minStepCents = 10.0) -> std::vector<std::vector<PitchBendPoint>>;

} // namespace lmms
```
`PitchBendPoint` stays an aggregate with a defaulted `operator==`; nothing else is added to it.

### The rules
1. Exactly one curve per note: the answer's size is `notes.size()`, answer `i` belongs to `notes[i]`, and the notes keep
   their order. Notes are never sorted, merged, deduplicated or dropped; two identical notes get two identical curves;
   an empty `notes` gives an empty answer.
2. An entry of `track.pitch` counts for a note when it is usable and lies inside the note: `frequency` has a value that
   is a finite number above 0, `time` is finite, `note.start` and `note.length` are both finite numbers, and
   `note.start <= time < note.start + note.length` - **start inclusive, end exclusive**. Nothing else is required:
   `confidence` is never read, so an entry with confidence 0 still counts. An entry inside two overlapping notes counts
   for both.
3. The entries of one note are taken in the order `track.pitch` holds them, never sorted, and `track.entries` is never
   read - `pitch` is the data. The points of a curve come out in that same entry order.
4. A point's `time` is `entry.time - note.start` seconds: 0.0 for an entry at the note's start, always below
   `note.length`.
5. A point's `cents` is
   `1200.0 * std::log2(*entry.frequency / (440.0 * std::pow(2.0, (note.key - 69) / 12.0)))` - that form, with
   `(note.key - 69) / 12.0` as a division of doubles, so the note's key is 0.0 cents. A key is never used as an index
   and never refused: keys outside 0..127 are used as given.
6. That offset is clamped to [-1200.0, 1200.0]: a frequency of exactly twice the key's frequency is exactly 1200.0 and
   is not touched, and anything further - including an offset that overflowed to infinity - becomes exactly 1200.0 or
   -1200.0.
7. The curve is simplified, in entry order:
   - a. the note's first qualifying entry is always a point;
   - b. a later qualifying entry is a point when its offset differs from the offset of **the last point kept** by a or b
     - not of the entry before it - by at least `minStepCents`, measured as `std::abs(diff) >= minStepCents`, so a
     difference of exactly `minStepCents` is kept;
   - c. the curve always ends on the note's last qualifying entry: when that entry did not become a point under a or b,
     it **replaces the last point** instead of adding one, so its time and offset take that point's place.
   A note with one qualifying entry therefore has one point at that entry; a note whose pitch never moves by
   `minStepCents` has exactly one point - the note's last qualifying entry; and the last point of every non-empty curve
   is that last qualifying entry.
8. `minStepCents` defaults to 10.0. A value that is not a finite number, or that is below 0.0, counts as 0.0, which
   makes every qualifying entry a point (and then rule 7 c adds nothing, the last entry already being one).
9. Nothing is refused. An unusable track (no entries at all, a sample rate of 0), entries that are unvoiced or carry a
   junk frequency or time, and a note of length 0 or less all give curves that are simply shorter, and empty when no
   entry qualified. A note whose `start` or `length` is not a finite number has no inside at all (rule 2), so its curve
   is empty. There is no error return and no message.
10. Deterministic and side-effect free: `track` and `notes` are only read, and the same arguments answer bit-identically
    twice.

### The test you write (slot names are part of the contract)
Name these slots exactly, and cover the rule each names:
`one_curve_per_note_in_note_order`, `start_inclusive_end_exclusive`, `cents_come_from_the_note_key`,
`offsets_are_clamped_to_1200_cents`, `the_threshold_keeps_only_moves_of_at_least_10_cents`,
`the_last_voiced_entry_always_ends_the_curve`, `notes_without_voiced_entries_give_empty_curves`.
Add whatever further slots you want. Measured on this base, which is what your generated-tone slots must expect:
- a 1.2 s 440 Hz tone at 44100 Hz: 100 entries, the estimator answers 440.068..440.082 Hz, i.e. 0.0679505..0.0820235
  cents off key 69 - nothing moves 10 cents, so a note `0.0 .. 1.2` keyed 69 gives **exactly one point**, at time
  **1.17261** with **0.0811129** cents; `minStepCents = 0.0` gives **100** points, `1e300` gives one.
- a +-50 cent vibrato at 5 Hz over 1.2 s: raw offsets **-48.7885 .. +48.9004** cents, **67 points** at the default
  threshold (first point time 0.02322 c 19.0739, last time 1.17261 c -45.23), **23** points at `minStepCents = 30.0`.
- a glide of one semitone over 1.0 s from 220 Hz: 83 entries, raw **1.41779 .. 96.5844** cents off key 57, **10 points**
  at the default threshold (83 at 0.0, 4 at 30.0); the same notes keyed 69 sit an octave lower.
- `notesFromPitchTrack(track, 200.0, 0.2, 0.1)` on each of those three tracks gives one note; for the 440 Hz tone that
  note starts at 0.017415 s, is 1.161 s long and keyed 69. A track of 0.1 s silence then 1.2 s of 330 Hz gives 108
  entries, 100 of them voiced, and a note at 0.110295 s keyed 64 whose curve is one point at 1.98276 cents.

## Acceptance criteria
1. `bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"` succeeds; the build is
   warning-free.
2. `ctest` in `$B` passes with no test disabled, and `$B/tests/PitchBendCurvesTest` runs green.
3. `lmms render` of `data/projects/demos/Ashore.mmpz` (120-135 s) still works - this package changes no audio path.
4. The 7 named test slots exist and each one exercises the rule it names, including both ends of the inside rule (an
   entry exactly at `note.start`, an entry exactly at `note.start + note.length`), an offset of exactly `minStepCents`,
   exactly +-1200 against just past it, a note with one qualifying entry, and an empty `notes`.
5. `track.pitch` is walked in the order it holds; a track whose `entries`, `frames` or `sampleRate` disagree with
   `pitch` answers the same as one that agrees.
6. Two calls with the same arguments answer bit-identically, and `track` and `notes` compare equal to copies taken
   before the call.
7. The generated-tone expectations above are met (a steady note gives one point; the vibrato curve follows the vibrato;
   the glide curve covers its semitone), and every note of a `notesFromPitchTrack()` result gets its own curve.
8. Only the 5 files under `touches:` plus the task file are changed; `EstimatePitchTrack.*`, `NotesFromPitchTrack.*`
   and `MidiFileReader.*` are untouched.
9. The Handoff report below records the commands you ran and their output.

## Out of scope
- Anything that plays, stores or renders a bend: no MIDI pitch-bend events, no `AutomatableModel`, no song or clip
  objects, no GUI, no `addNoteTrack()` call. `PitchBendPoint` is not written anywhere.
- Choosing notes: no re-segmentation, no merging of overlapping notes, no key correction; the note list is what it is.
- Smoothing, resampling or interpolating the curve; no fitting of vibrato rate or depth.
- Sample-rate or window-size changes in `estimatePitchTrack()`, and any change to WP-1039/WP-1040 behaviour.
- `int16` or fixed-point representations, and note keys outside 0..127 other than using them as numbers (rule 5).

## Git
Branch `wp-1058-pitchbend-curves` from the current HEAD (the integration base: do not switch to main first). One commit, message `WP-1058: per-note pitch-bend curves from the pitch track`.
Stage the 5 source files and the task file by path, never `git add -A`. Do not push or merge.

## Handoff report - completed by the agent

### What was written, and only that

| file | lines |
| --- | --- |
| `include/PitchBendCurves.h` (new) | 116 |
| `src/core/PitchBendCurves.cpp` (new) | 154 |
| `tests/src/core/PitchBendCurvesTest.cpp` (new) | 1618 |

and one line in each of the two `CMakeLists.txt`, in list order, nothing else:

```
$ git diff -- src/core/CMakeLists.txt tests/CMakeLists.txt
diff --git a/src/core/CMakeLists.txt b/src/core/CMakeLists.txt
@@ -71,6 +71,7 @@ set(LMMS_SRCS
 	core/Piano.cpp
+	core/PitchBendCurves.cpp
 	core/PlayHandle.cpp
diff --git a/tests/CMakeLists.txt b/tests/CMakeLists.txt
@@ -29,6 +29,7 @@ set(LMMS_TESTS
 	src/core/NotesFromPitchTrackTest.cpp
+	src/core/PitchBendCurvesTest.cpp
 	src/core/ProjectDiffTest.cpp
```

Whole tree, before the commit: nothing else is modified or untracked, and `EstimatePitchTrack.*`,
`NotesFromPitchTrack.*`, `MidiFileReader.*` and their tests are not among the changes.

```
$ git status --porcelain
 M src/core/CMakeLists.txt
 M tests/CMakeLists.txt
?? TASKS/WP-1058-pitchbendcurves-how-far-each.md
?? include/PitchBendCurves.h
?? src/core/PitchBendCurves.cpp
?? tests/src/core/PitchBendCurvesTest.cpp
$ git diff --stat
 src/core/CMakeLists.txt | 1 +
 tests/CMakeLists.txt    | 1 +
 2 files changed, 2 insertions(+)
```

The `.cpp` includes only its own header, `<cmath>`, `<cstddef>` and `<vector>` - no `Engine.h`, `Song.h`, `Note.h`,
`MidiClip`, `MidiEvent`, `AutomationTrack`, no printing - and the whole thing is one loop over `notes` around one loop
over `track.pitch`. No new dependency, no network, nothing downloaded, no audio or project data touched.

### 1 + 2 - the build is warning-free and every unit test passes

The tree was built with the loop's tool; the paste below is the last incremental rebuild of that same tree into the
same output dir, and its log holds no warning at all.

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B" | tail -1)
$ echo "$B"
<workspace>/par/WP-1058-pitchbendcurves-how-far-each/build/lzb.jaw0ly
$ grep -c -i warning "$B/lz_build.log"
0
$ grep -c "error:" "$B/lz_build.log"
0
$ grep -E "Start 26|Test #26|tests passed" "$B/lz_build.log"
      Start 26: PitchBendCurvesTest
 33/49 Test #26: PitchBendCurvesTest ..............   Passed    0.37 sec
100% tests passed, 0 tests failed out of 49
```

`ctest` ran through the tool (never by hand); 49 tests, nothing disabled, nothing skipped - the 48 that were there
before plus this one. The new binary on its own:

```
$ "$B/tests/PitchBendCurvesTest"
********* Start testing of PitchBendCurvesTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : PitchBendCurvesTest::initTestCase()
PASS   : PitchBendCurvesTest::one_curve_per_note_in_note_order()
PASS   : PitchBendCurvesTest::start_inclusive_end_exclusive()
PASS   : PitchBendCurvesTest::cents_come_from_the_note_key()
PASS   : PitchBendCurvesTest::offsets_are_clamped_to_1200_cents()
PASS   : PitchBendCurvesTest::the_threshold_keeps_only_moves_of_at_least_10_cents()
PASS   : PitchBendCurvesTest::the_last_voiced_entry_always_ends_the_curve()
PASS   : PitchBendCurvesTest::notes_without_voiced_entries_give_empty_curves()
PASS   : PitchBendCurvesTest::pitch_is_walked_in_the_order_it_holds()
PASS   : PitchBendCurvesTest::a_junk_minStepCents_counts_as_zero()
PASS   : PitchBendCurvesTest::the_call_repeats_itself_and_only_reads_its_arguments()
PASS   : PitchBendCurvesTest::a_steady_tone_gives_one_point()
PASS   : PitchBendCurvesTest::a_vibrato_curve_follows_the_vibrato()
PASS   : PitchBendCurvesTest::a_glide_curve_covers_its_semitone()
PASS   : PitchBendCurvesTest::notesFromPitchTrack_notes_each_get_their_own_curve()
PASS   : PitchBendCurvesTest::every_curve_stays_inside_its_own_note()
PASS   : PitchBendCurvesTest::cleanupTestCase()
Totals: 17 passed, 0 failed, 0 skipped, 0 blacklisted, 354ms
```

17 = this class's 15 slots plus QtTest's own `initTestCase` and `cleanupTestCase`. All 15 slots are
hand-built-track or generated-tone math - no `Engine::init`, no GUI, no file. The 7 names the contract requires are
the first 7, in that order; the other 8 are mine.

### 3 - the demo render still works

```
$ "$B/lmms" render data/projects/demos/Ashore.mmpz -f wav -o <workspace>/wp1058_out.wav
...
PERFLOG |       Project Render | 8.56user, 9.72system 5.25elapsed
Loading project...
Done
```

Written outside the repository, so the tree stays clean. The wave file is 22377560 bytes, 44100 Hz stereo,
**5594368 frames = 126.856 s**, inside the 120-135 s the criterion asks for. This package changes no audio path and the
render path is unaffected.

### 4 - the named slots, and the boundary each one has to hold

* `one_curve_per_note_in_note_order` - five deliberately out-of-order, overlapping and duplicated notes: `curves.size()
  == notes.size()`, curve *i* holds exactly the entries rule 2 says count for `notes[i]` (`qualifyingEntries()` computed
  independently in the test), a note that appears twice answers twice and bit-identically, and an **empty `notes`** -
  on a full track and on an empty one - answers an empty vector, as do two notes 500 s away from everything.
* `start_inclusive_end_exclusive` - 10 entries all at confidence 0.0, all of which count. An entry exactly at
  `note.start` is in and is the first point at time 0.0; an entry exactly at `note.start + note.length` is out; a hair
  (1e-12 relatively) more length takes that last entry in and `std::nextafter` one ulp less still leaves it out; a
  `note.start` one ulp past an entry drops it (6 points) where one ulp earlier keeps it (7 points, its first point one
  ulp before 0.0 s); length 0.0 and length -1.0 have an empty inside.
* `cents_come_from_the_note_key` - key 57 against 220 Hz is exactly 0.0 cents at every point (`checkExact`, bit
  for bit, of every point), keys 58 and 56 are exactly ±100 cents of it, and 14 keys - inside 0..127 and outside
  it - each answer rule 5's own formula recomputed in the test, at `exactCents` = 1e-12: keys -127, -5, 0, 9, 45,
  57, 58, 60, 69, 72, 100, 127, 128 and 200. A key is only ever a number here, never an index.
* `offsets_are_clamped_to_1200_cents` - exactly twice the key's frequency is **exactly 1200.0 and untouched**,
  half of it exactly -1200.0, a factor just past either, 1e6 times past either and the finite extremes 1e300,
  1e308 and 1e-300 Hz become exactly the bound, a hair *inside* keeps its own amount (1199..1200, `exactCents`),
  and a key of -1000000 - whose reference frequency overflows to infinity, so the ratio is 0 and the raw offset
  is -infinity - gives exactly ±1200 with no NaN anywhere. Every point of every one of those curves is a finite
  number inside [-1200, 1200].
* `the_threshold_keeps_only_moves_of_at_least_10_cents` - a rise of 0, 4, 9.5, 14 and 25 cents: a difference of exactly
  a `minStepCents` one ulp larger than a real move (`std::nextafter(move, infinity)`, the move taken from the entries
  themselves) drops it, a fall counts exactly like a rise of the same size, and the comparison is against the **last
  point kept**, not the entry before: entries at 0, 4, 9.5, 14 and 25 cents keep 0, 14 and 25 - the 14-cent entry is
  14 away from the point kept, only 4.5 away from the entry before it.
* `the_last_voiced_entry_always_ends_the_curve` - the curve always ends on the last qualifying entry: when that entry
  earned its own point it is that point, when it did not it **replaces** the last point (its time and offset take that
  point's place, the curve does not grow), a **note with one qualifying entry** has exactly one point at that entry, and
  a note whose pitch never moves by the threshold has exactly one point - the last one.
* `notes_without_voiced_entries_give_empty_curves` - an entryless track, unvoiced entries, junk frequencies (no value at
  all, 0.0, -440.0, NaN, ±Inf) and junk times (NaN, ±Inf), a `note.start` or `note.length` that is NaN or ±Inf, and an
  empty `PitchTrack{}` whose sample rate is 0: nothing is refused, the curves are just shorter, empty when
  nothing qualified, and the answer still has one slot per note.

### 5 - `pitch` is walked in the order it holds; the track's other fields are never read

`pitch_is_walked_in_the_order_it_holds()` builds a track whose `pitch` is in a deliberately non-monotonic time order
- hop ranks 6, 2, 5, 0 - and its curve comes out as 6, 2, 5, 0, unsorted. It also lays offsets of 0, 4, 8 and 12 cents
at hop ranks 0, 2, 3 and 1 and shows the default threshold keeps the 0-cent and the 12-cent entry: an implementation
that sorted by time first would end the curve on the 8-cent entry, so the threshold really is applied in `pitch`'s own
order. The same slot answers the *same* curves for a track whose `entries`, `frames` and `sampleRate` disagree with
`pitch` - `entries` claimed as 0, 40, -5 and 2, `frames` -1, `sampleRate` 0 and -44100 - and for the track that
agrees: rule 3 says `pitch` is the data, and rule 9's "a sample rate of 0" is only that nothing is refused, since
a point's time and cents come from `entry.time` and `entry.frequency` alone and never from the rate.
The implementation reads `track.pitch` and nothing else off the track.

### 6 - deterministic and side-effect free

`the_call_repeats_itself_and_only_reads_its_arguments()` takes a snapshot of the track and of the notes before the
call, calls twice with each of five thresholds - 0.0, 10.0, 37.5, 1e300 and NaN - and compares: the two answers
are equal **bit for bit** (`memcmp` on both doubles of every point), and the track - every `time`, `frequency`
(present-ness included) and `confidence` - and every note compare equal to their snapshots afterwards,
`track.pitch.size()` unchanged.

### 7 - the generated tones

The three tones of the task text are generated in the test and measured against the numbers it states, at 1e-4 cents
and 1e-9 s; the tone fixtures **accumulate phase sample by sample** and the vibrato's swing is **in cents**
(`centreHz * 2^(swing * sin(2*pi*rate*t) / 1200)`), which is what reproduces the task's numbers - WP-1039's own
fixture convention (a depth of `centreHz * (2^(cents/1200) - 1)` hertz with a closed-form phase) puts the bottom of the
same swing at -50.2266 instead of -48.7885, so it is not this contract's tone.

| tone | the task file states | what the committed test measures and asserts |
| --- | --- | --- |
| 1.2 s of 440 Hz | 100 entries, 0.0679505..0.0820235 cents off key 69, one point at 1.17261 / 0.0811129, 100 at 0.0, 1 at 1e300 | all of it, `a_steady_tone_gives_one_point()`; the point's time is also checked against the exact `51712.0 / 44100.0` |
| +-50 cent, 5 Hz vibrato over 1.2 s | -48.7885 .. +48.9004 cents, 67 points at the default threshold (first 0.02322 / 19.0739, last 1.17261 / -45.23), 23 at 30.0 | all of it, `a_vibrato_curve_follows_the_vibrato()`; it also covers > +-40 cents of the swing, turns over at least 6 times, and every point is a value the raw track really held |
| one semitone over 1.0 s from 220 Hz | 83 entries, 1.41779 .. 96.5844 cents off key 57, 10 points at the default threshold, 83 at 0.0, 4 at 30.0 | all of it, `a_glide_curve_covers_its_semitone()`, which also reads the same tone an octave up against key 69 |
| `notesFromPitchTrack(track, 200.0, 0.2, 0.1)` | one note per track; for the 440 Hz tone 0.017415 s, 1.161 s, key 69 | `notesFromPitchTrack_notes_each_get_their_own_curve()`: one note, one curve, non-empty, inside its note; that note's start and length are also checked against the exact `768.0 / 44100.0` and `51200.0 / 44100.0` |
| 0.1 s silence then 1.2 s of 330 Hz | 108 entries, 100 voiced, one note at 0.110295 s keyed 64, curve one point at 1.98276 cents | all of it, in the same slot |

`every_curve_stays_inside_its_own_note()` puts 13 notes - overlapping, different keys, one covering everything - on one
track at thresholds 0.0, 5.0, 10.0 and 500.0: every curve stays inside its own note (times in [0, length), cents in
[-1200, 1200]), each obeys rule 7 (ends on its last qualifying entry at every threshold; with two points or more starts
on its first, and each point but a rule-7-c replacement stands a threshold away from the point kept before it; a single
point is such a replacement, which is only possible because nothing moved a threshold away), and the note that covers
everything answers bit-identically alone and among the others.

### Git

```
$ git checkout -b wp-1058-pitchbend-curves
Switched to a new branch 'wp-1058-pitchbend-curves'
$ git add include/PitchBendCurves.h src/core/PitchBendCurves.cpp src/core/CMakeLists.txt \
    tests/src/core/PitchBendCurvesTest.cpp tests/CMakeLists.txt TASKS/WP-1058-pitchbendcurves-how-far-each.md
$ git commit          # the message below, the repo's own configured identity, no -c user.name/user.email
$ git log -1 --format="%an <%ae>%n%B"
So-bonkers <shubhankar.k@research.iiit.ac.in>
WP-1058: per-note pitch-bend curves from the pitch track

Agent: qwen-goldfish
$ git log --oneline -1 HEAD~1
4793a3bcf WP-1052: "Remove noise" on a sample clip - cleaned audio as a new clip on a new track, original muted
$ git status --porcelain
(no output - the tree is clean)
```

One commit on `wp-1058-pitchbend-curves`, branched from the detached integration base `4793a3bcf` without switching to
`main`; nothing pushed, nothing merged.

### PROPOSE

`tests/src/core/EstimatePitchTrackTest.cpp`'s vibrato fixture swings in **hertz** (`centreHz * (2^(cents/1200) - 1)`)
with a closed-form phase, which is a third of a cent asymmetric and ends about a cent off its own label at the
sampled peaks; a package that generates a tone to match a stated number of **cents** needs the cents-domain,
per-sample-accumulated form this file uses. Both are fine for their own contract - outside this package's scope, so
nothing was changed, but the next tone-generating package will hit the same fork.

Nothing was blocked. No commit was pushed or merged.
