---
id: WP-1048
title: quantizeNotes() - pull the starts of a MidiFileNote list toward a beat grid by a strength fraction
phase: C
status: ready
depends_on: []
estimate_agent_hours: 1
human_review: none
touches: [include/QuantizeMidiNotes.h, src/core/QuantizeMidiNotes.cpp, src/core/CMakeLists.txt, tests/src/core/QuantizeMidiNotesTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
`dz/docs/PLAN.md` §3, row "Sing/hum → instrument": a hummed melody comes back from the transcriber as a
`std::vector<MidiFileNote>` (`include/MidiFileReader.h`, `start` and `length` in **seconds**) and goes into the song
through `addNoteTrack()` (`include/NoteImport.h`). Before it does, the plan wants a *quantize-strength slider*: a
human performance moves **part of the way** onto the beat grid, not all the way, or it loses its feel. This package is
only that math - one pure function over the plain `MidiFileNote` list the loader already produces, in seconds, before
any engine object exists. A later package puts the slider on it and hands the result to `addNoteTrack()`.

Read first, and change none of it:
- `include/MidiFileReader.h` - `struct MidiFileNote { double start; double length; int key; double velocity; int
  channel; }` with a defaulted `operator==`. `readMidiNotes()` returns the notes sorted by start; your function must
  not sort, so an unsorted input stays unsorted.
- `include/NoteImport.h` / `src/core/NoteImport.cpp` - what consumes the result. Measured on this base at the song's
  tempo: it converts seconds to ticks with `ticksPerSecond = DefaultTicksPerBar * tempo / 240.0`
  (`DefaultTicksPerBar` is 192, so **96 ticks per second at 120 bpm** - a beat is 48 ticks, half a beat 24), rounds
  with `std::llround`, and **refuses a `start` below 0**. That last point is why rule 3 of the rule list below clamps a
  negative result to 0: for every argument this package accepts, a quantized list stays loadable. The extreme
  magnitudes at which that stops being true are named in "Out of scope" below. Its error messages count notes from 1 (`note 1: start must be a finite number of seconds
  at least 0`), and check 5 below counts its notes the same way.
- `include/QuantizeNotes.h` / `src/core/QuantizeNotes.cpp` - WP-1019, already merged on this base: a
  `quantizeNotes()` overload for **integer ticks** (`NoteInTicks`, strength as a percent, `quantizeLength` flag). It is
  the same idea in a different domain. Do **not** modify it, do **not** call it, and do not reuse its types: this
  package works in seconds on `MidiFileNote`, where the grid step is not a whole number. Same name, different
  argument types, different header - that is deliberate.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/QuantizeMidiNotes.h` (new) - the function below, in `namespace lmms`, include guard
  `LMMS_QUANTIZE_MIDI_NOTES_H`, GPL header like `include/StemBundle.h`. `<optional>`, `<vector>`, `<QString>`,
  `"MidiFileReader.h"` and `"lmms_export.h"` are all it needs to declare this.
- `src/core/QuantizeMidiNotes.cpp` (new) - the implementation. It must not include any of
  `#include "QuantizeNotes.h"`, `#include "Note.h"`, `#include "MidiClip.h"`, `#include "Song.h"`,
  `#include "Engine.h"`, and the name `NoteInTicks` (WP-1019's type) must not appear in it at all: the seconds rule
  below is written here from scratch. Nothing is printed (see rule 7).
- `src/core/CMakeLists.txt` - ONE added line `	core/QuantizeMidiNotes.cpp`, in that list's existing sorted position
  (case-insensitive, as the list itself is). Add nothing else, change nothing else.
- `tests/src/core/QuantizeMidiNotesTest.cpp` (new) - QtTest class `QuantizeMidiNotesTest`,
  `QTEST_GUILESS_MAIN(QuantizeMidiNotesTest)`. The function needs no engine, so no `Engine::init` is needed anywhere
  in this test.
- `tests/CMakeLists.txt` - ONE added line `	src/core/QuantizeMidiNotesTest.cpp`, in that list's existing sorted
  position.
(+ `TASKS/WP-1048-quantizenotes-pull-notes-toward.md` with the Handoff report filled.)

### Interface (exact)
```cpp
namespace lmms {

LMMS_EXPORT std::optional<std::vector<MidiFileNote>> quantizeNotes(
	const std::vector<MidiFileNote>& notes,
	double bpm,
	double gridBeats,
	double strength,
	QString* error = nullptr);

}
```
The `QString* error = nullptr` default is part of the contract: `quantizeNotes(notes, 120.0, 0.5, 0.5)` is a call
without the last argument, and passing `nullptr` explicitly must not crash. `bpm` is the tempo the seconds are beats
of, `gridBeats` is the distance between two grid lines **in beats** (1 for whole beats, 0.5 for eighth notes), and
`strength` is a fraction in [0, 1] - not a percent.

### Valid arguments: these five checks run in this exact order, before a single note is looked at
1. `bpm` must be finite and greater than 0: `!std::isfinite(bpm) || bpm <= 0.0` is refused. Every positive finite
   value is accepted, including `1e-300` and `1e300`.
2. `gridBeats` must be finite and greater than 0: `!std::isfinite(gridBeats) || gridBeats <= 0.0` is refused.
3. `strength` must be finite and inside [0, 1]: `!std::isfinite(strength) || strength < 0.0 || strength > 1.0` is
   refused. `0.0` and `1.0` are valid; `1e-300` below 0 and `1e300` above 1 are not.
4. **The grid step itself must be finite.** Compute `const double gridStep = gridBeats * 60.0 / bpm;` - that exact
   order of operations, the multiplication before the division - and refuse `!std::isfinite(gridStep)`. A tiny `bpm`
   with a huge `gridBeats` overflows it: `bpm = 1e-3` with `gridBeats = 1e306` is `6e310`, i.e. infinity, and an
   infinite grid step would turn every start into NaN. `bpm = 1.0` with `gridBeats = 1e306` gives `6e307`, still
   finite, and is accepted.
   The order of operations is part of the contract, and it is observable: `bpm = 1e10` with `gridBeats = 1e307` must
   be refused, because `1e307 * 60.0` is `6e308`, already past the largest double (`1.7976931348623157e308`), so the
   step is infinity - whereas re-associated as `gridBeats * (60.0 / bpm)` the same call gives a finite `6e298` s and
   returns a list. One decade of `gridBeats` down, `bpm = 1e10` with `gridBeats = 1e306` gives a finite `6e297` s and
   is accepted: the refusal is the overflow, not the size of the arguments.
5. Every note's `start`, `length` and `velocity` must be finite, checked in list order. "Finite" covers both NaN and
   either infinity: refuse `!std::isfinite(note.start) || !std::isfinite(note.length)
   || !std::isfinite(note.velocity)`, so a `-inf` start, an `inf` velocity and a NaN length are refused exactly like a
   NaN one. The **earliest** offending note in list order names itself with a 1-based index, like `addNoteTrack()`
   counts its notes, no matter which other notes are bad or where they are: with bad notes 2 and 4 in one list, the
   message names note 2.

A refused call returns `std::nullopt` - nothing at all, no partial list - and sets `*error` (when `error` is not null)
to exactly
- `"bpm must be a finite number greater than 0"` for check 1,
- `"gridBeats must be a finite number greater than 0"` for check 2,
- `"strength must be a finite number between 0 and 1"` for check 3,
- `"grid step must be a finite number of seconds"` for check 4,
- `"note %1: start, length and velocity must be finite numbers"` with `%1` the 1-based index, for check 5,

and changes nothing else: the caller's `notes` is left exactly as it was. The order above is the precedence - with a
bad `bpm` *and* a bad `gridBeats` *and* a NaN note, the `bpm` message is the one reported; with a bad `strength` *and*
an overflowing grid step, the `strength` message wins (check 3 comes before check 4); with everything valid except two
bad notes, the one earliest in the list is named. On success `*error` is left exactly as it was - including a call
with an empty list.

### The rule, for every note in the same order it was given
1. **The grid line nearest the note's start.** `low = std::floor(start / gridStep) * gridStep` - the multiple of
   `gridStep` at or below `start`, using division that rounds toward negative infinity (not C++'s `/`, which rounds
   toward zero), and `offset = start - low` (`0 <= offset < gridStep` whatever the sign of `start`). The nearest line
   is `low` when `2.0 * offset < gridStep` and `low + gridStep` otherwise. So a start exactly halfway between two
   lines moves to the **later** line (the larger value, toward positive infinity): with a 1 s grid step, `0.5` goes to
   `1.0`, `1.5` to `2.0`, and `-0.5` to `0.0`. At 120 bpm with `gridBeats = 2` the step is `2 * 60.0 / 120 = 1.0` s;
   at 96 bpm with `gridBeats = 0.5` it is `0.3125` s, so `0.2` belongs to `0.3125` and `0.9` to `0.9375`.
2. **The move is the fraction `strength` of the distance.** The new start is **exactly**
   `(1.0 - strength) * start + strength * line`. That expression, in that form, is the contract - not
   `start + strength * (line - start)`, which is algebraically the same and numerically different (it forms
   `line - start` first, and that shows up in the last bit). With this form the two ends are exact in IEEE doubles for
   every input: at `strength = 0.0` the result is `start` bit for bit, and at `strength = 1.0` it is `line` bit for
   bit. A start never moves past its line: the result stays between `start` and `line`, **up to the last-bit rounding
   of that expression** - for values that are not exact in binary it can fall one ulp outside the closed interval, so
   compare such a case with a tolerance and do not add a clamp to the interval (only rule 3's clamp to 0 is required).
   Worked values, all of them exact in binary (grid step 0.75 s = three beats at 240 bpm):

   | start | nearest line | strength 0.25 | strength 0.5 | strength 0.75 | strength 1 |
   |---|---|---|---|---|---|
   | 0.25 | 0.0 | 0.1875 | 0.125 | 0.0625 | 0.0 |
   | 0.5 | 0.75 | 0.5625 | 0.625 | 0.6875 | 0.75 |
   | 1.0 | 0.75 | 0.9375 | 0.875 | 0.8125 | 0.75 |
   | 1.25 | 1.5 | 1.3125 | 1.375 | 1.4375 | 1.5 |

   A `strength` that is not exact in binary (0.3, 0.9, ...) needs a tolerance in a test, not an exact literal: `0.4`
   with a 0.5 s grid step (120 bpm, `gridBeats` 1 - its line is 0.5, so the move is 0.1) at strength 0.3 is
   `0.42999999999999994`, which is `0.43` within 1e-12. Keep the exact table
   for the dyadic arguments (bpm 60, 96, 120, 240 with gridBeats 0.5, 1, 2, 3, 4) - every grid step and every product
   above is then a negative power of two, so the result is bit-exact whatever the compiler does with the
   multiplication. A non-dyadic step is not: at 100 bpm the step is `0.6` s, and `3 * 0.6` is `1.7999999999999998`,
   so a start of `1.8` there quantizes to `1.7999999999999998`.
3. **Never below 0.** A start below 0 becomes 0 - the note cannot start before the beginning of the song, and
   `addNoteTrack()` would refuse it. The clamp applies to the result of rule 2, so it applies at `strength = 0.0` as
   well: a note whose own start is negative is *not* an error, it just lands on 0 (with a 0.5 s grid step at 120 bpm,
   `-0.4` goes to `-0.5` at strength 1, and therefore to 0 at every strength).
4. **Only `start` is touched.** `length`, `key`, `velocity` and `channel` are carried through unchanged, bit for bit,
   and are never interpreted: a length of 0, a negative length or a velocity of 7.5 stay exactly as they are (it is
   `addNoteTrack()` that refuses them, not this function).
5. **Nothing else happens.** `result[i]` is the quantization of `notes[i]`: no note is dropped, merged, duplicated or
   reordered, even when the input is not sorted by `start` and even when several notes are identical. The input vector
   is only read.
6. An empty `notes` is not an error: it gives an empty result, and checks 1-4 above still apply to it (a call with an
   empty list and `bpm = 0` is refused).
7. The function is pure and deterministic: no engine, no `Song`, no `Note`/`MidiClip`, no global state, no file
   access, no printing or logging (`qDebug`, `qInfo`, `qWarning`, `qCritical`, `std::cout`, `std::cerr`, `printf`,
   `puts` - code only: naming one in a comment is fine). Two calls with the same arguments give the same bits, and
   the caller's list is unchanged after either a valid or a refused call.

### Your own test must have these five slots (exact names)
`strength_zero_changes_nothing_bit_for_bit`, `strength_one_puts_every_start_on_a_grid_line`,
`a_halfway_start_moves_to_the_later_line`, `a_start_never_becomes_negative`,
`invalid_arguments_are_refused`. Test more than those five - the acceptance criteria below are what you have to show,
with the expected values computed by hand in the test (a rule stated above is worth a slot only if a wrong
implementation would fail it: a start of 0.0, or a start sitting on a grid line, proves nothing).

## Acceptance criteria
- [ ] At strength 1 every start is exactly on a grid line: with a 0.3125 s step (96 bpm, `gridBeats` 0.5) the starts
      `0.2, 0.35, 0.5, 1.0, 2.0` give `0.3125, 0.3125, 0.625, 0.9375, 1.875`; with a 0.75 s step (240 bpm,
      `gridBeats` 3) `0.25, 0.5, 1.0, 1.25` give `0.0, 0.75, 0.75, 1.5`.
- [ ] At strength 0 the list comes back unchanged bit for bit (a list containing 0.0 lengths, a negative length,
      keys 0 and 127, velocities 0.0 and 1.0 and channels 0 and 15).
- [ ] A start exactly halfway between two lines goes to the later line: with a 1 s step (120 bpm, `gridBeats` 2),
      `0.5, 1.5, 2.5, -0.5` give `1.0, 2.0, 3.0, 0.0`; `0.375` with a 0.25 s step (240 bpm, `gridBeats` 1) gives
      `0.5`.
- [ ] Intermediate strengths give exactly the fraction of the distance - the table in rule 2 at strengths 0.25, 0.5
      and 0.75 - and no strength in [0, 1] moves a start past its line (that interval holds up to the last-bit
      rounding of rule 2: assert it on dyadic values, or with a tolerance).
- [ ] No result start is negative: with a 0.5 s step (120 bpm, `gridBeats` 1) the starts `-1.0, -0.4, -0.6, -0.1,
      0.4` give `0.0, 0.0, 0.0, 0.0, 0.5` at strength 1, `0.0, 0.0, 0.0, 0.0, 0.45` at 0.5 and
      `0.0, 0.0, 0.0, 0.0, 0.4` at 0.
- [ ] `length`, `key`, `velocity` and `channel` survive unchanged (including 0.0, negative and out-of-range values);
      an unsorted list with duplicates keeps its order and count; the caller's vector is unchanged after a valid call
      and after a refused one; two calls give the same bits.
- [ ] Refused, with exactly the five messages above and in that precedence order: `bpm` 0.0, negative and
      non-finite; `gridBeats` 0.0, negative and non-finite; `strength` below 0, above 1 and non-finite; an
      overflowing grid step (including `bpm = 1e10` with `gridBeats = 1e307`, which only the order of operations of
      check 4 overflows); a note with a non-finite `start`, `length` or `velocity` - each of those three fields as NaN,
      as `+inf` and as `-inf` (named by its 1-based index; a note in the middle of a good list refuses the whole list;
      and when two notes are bad it is the earliest of them that is named).
- [ ] Both ends of every range are exercised, one extreme argument at a time with the other one sane (pairing two
      extremes is out of scope): `bpm` 0.0 refused and `1e-300` and `1e300` accepted; `gridBeats` 0.0 refused,
      `1e-300` accepted and `1e306` accepted at `bpm` 1.0 but refused at `bpm` 1e-3 (check 4); at `bpm` 1e10,
      `gridBeats` `1e306` accepted and `1e307` refused, which pins check 4's order of operations; `strength`
      -0.0001 and 1.0001 refused, 0.0 and 1.0 accepted. An empty list gives an empty result and is still checked.
- [ ] A null `error` pointer is accepted for a refused call and for a valid one; `*error` is left untouched on
      success.
- [ ] `QuantizeMidiNotesTest` has the five named slots, needs no engine, and passes; the build is warning-free and
      every unit test passes (`lz_build.sh "$PWD" --test`).

## Out of scope - do NOT touch
- Starts, lengths or grid steps so large that the nearest grid line does not fit in a `double` (magnitudes near
  1e308), and the sign of a zero start (`-0.0`): undefined here, not checked.
- A grid step that underflows to 0, or is so small that `start / gridStep` is not finite: behaviour undefined, not
  checked; do not add a refusal or a message for it. It takes an extreme `bpm` *and* an extreme `gridBeats` at the
  same time - `bpm = 1e300` with `gridBeats = 1e-300` gives `1e-300 * 60.0 / 1e300 = 0` - while every extreme value in
  the acceptance criteria below is exercised one at a time, with the other argument sane. Check 4 refuses exactly one
  thing: a grid step that overflows to infinity (check 4's `bpm = 1e10` / `gridBeats = 1e307` example).
- Everything except the 5 files above. No CLI, no GUI, no plugin, no `main.cpp`. No change to
  `include/QuantizeNotes.h`, `src/core/QuantizeNotes.cpp` or `tests/src/core/QuantizeNotesTest.cpp` (WP-1019's
  tick-domain overload), to `NoteImport.h/.cpp`, or to `MidiFileReader.h/.cpp`.
- Do not call `TimePos::quantize()`, `Note::quantized()`, `PianoRoll::quantizeNotes()` or WP-1019's
  `quantizeNotes()` - the seconds rule above is implemented here, in the open.
- No swing or groove template, no humanize, no tempo or time-signature handling, no converting `MidiFileNote` to
  `Note`/`MidiClip` and no call to `addNoteTrack()` - a later package wires this to the slider and the song.

## Git
- Branch `wp-1048-quantize-midi-note-starts` from the current HEAD (the integration base: do not switch to main first). Commit:
  `WP-1048: quantizeNotes - pull the starts of a MidiFileNote list toward a beat grid by a strength fraction`.
  Stage explicit paths only (never `git add -A`). Include
  `TASKS/WP-1048-quantizenotes-pull-notes-toward.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

### What changed

Exactly the five files under `touches:`, plus this task file.

* `include/QuantizeMidiNotes.h` (new) - the one declaration, in `namespace lmms`, guard
  `LMMS_QUANTIZE_MIDI_NOTES_H`, GPL header in the `StemBundle.h` shape. Includes only
  `<optional>`, `<vector>`, `<QString>`, `"MidiFileReader.h"` and `"lmms_export.h"`. The
  doxygen block states the rule in the task's terms: seconds, `gridBeats` in beats,
  `strength` as a fraction in [0, 1], only `start` moved, the list never sorted/merged/
  reordered, a negative start not an error but clamped to 0, `*error` left alone on success.
* `src/core/QuantizeMidiNotes.cpp` (new) - the seconds rule written from scratch.
  `nearestGridLine()` is `std::floor(start / gridStep) * gridStep` plus `offset` and the
  `2.0 * offset < gridStep` test, so a halfway start takes the later line. The four
  argument checks come first in the given order, with `const double gridStep =
  gridBeats * 60.0 / bpm;` written in exactly that order (the comment says the order is the
  contract and names `bpm = 1e10` / `gridBeats = 1e307`), then the per-note finiteness
  check in list order naming the 1-based index. The move is `(1.0 - strength) * note.start
  + strength * line` in exactly that form, then `moved < 0.0 ? 0.0 : moved`. No printing,
  no engine, no `NoteInTicks`, none of the forbidden includes (proven by the greps under
  criterion 10).
* `src/core/CMakeLists.txt` - the single line `	core/QuantizeMidiNotes.cpp` after
  `core/ProjectVersion.cpp` and before `core/QuantizeNotes.cpp` (the list's case-insensitive
  sorted position). Nothing else.
* `tests/src/core/QuantizeMidiNotesTest.cpp` (new) - `QuantizeMidiNotesTest`,
  `QTEST_GUILESS_MAIN`, 13 slots: the five named ones plus
  `intermediate_strengths_move_the_exact_fraction`, `no_start_moves_past_its_line`,
  `a_step_that_is_not_exact_in_binary_is_not_exact`, `other_fields_order_and_count_survive`,
  `the_callers_list_is_only_read`, `extreme_arguments_at_both_ends_of_every_range`,
  `an_empty_list_gives_an_empty_result`, `a_null_error_pointer_is_accepted`. No `Engine`
  anywhere. Every expected start is written by hand and compared **exactly**, through two
  helpers: `exact()` (`QString::number(v, 'g', 17)`, injective over doubles, so a
  difference in the last bit fails) for values, and `bitPattern()` (the three `double`
  fields as 16 hex digits of their bits via `memcpy`) where the criterion says bit for bit.
  Tolerances (1e-12) are used only where the task says a non-dyadic value needs one.
* `tests/CMakeLists.txt` - the single line `	src/core/QuantizeMidiNotesTest.cpp` in the same
  sorted position. Nothing else.

### Build, warning-free, and all unit tests

The canonical command, three runs; the last one after `touch`ing the two new sources, so
their own compilation lines and their warning count are in the log:

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
<worktree>/build/lzb.49YzNQ

$ grep -nE "Building CXX object.*(QuantizeMidiNotes)" "$B/lz_build.log"
219:[ 13%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/QuantizeMidiNotes.cpp.o
348:[ 48%] Building CXX object tests/CMakeFiles/QuantizeMidiNotesTest.dir/src/core/QuantizeMidiNotesTest.cpp.o

$ grep -icE "warning:|error:" "$B/lz_build.log"
0

$ grep -nE "Test #26: QuantizeMidiNotes|tests passed|Total Test time" "$B/lz_build.log"
498:26/39 Test #26: QuantizeMidiNotesTest ............   Passed    0.04 sec
519:100% tests passed, 0 tests failed out of 39
521:Total Test time (real) =  18.44 sec
```

39 tests is the base's 38 plus this one; none of the existing ones changed.

The test binary on its own (this is the same one ctest ran):

```
$ QT_QPA_PLATFORM=offscreen "$B/tests/QuantizeMidiNotesTest"
********* Start testing of QuantizeMidiNotesTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : QuantizeMidiNotesTest::initTestCase()
PASS   : QuantizeMidiNotesTest::strength_zero_changes_nothing_bit_for_bit()
PASS   : QuantizeMidiNotesTest::strength_one_puts_every_start_on_a_grid_line()
PASS   : QuantizeMidiNotesTest::a_halfway_start_moves_to_the_later_line()
PASS   : QuantizeMidiNotesTest::a_start_never_becomes_negative()
PASS   : QuantizeMidiNotesTest::intermediate_strengths_move_the_exact_fraction()
PASS   : QuantizeMidiNotesTest::no_start_moves_past_its_line()
PASS   : QuantizeMidiNotesTest::a_step_that_is_not_exact_in_binary_is_not_exact()
PASS   : QuantizeMidiNotesTest::other_fields_order_and_count_survive()
PASS   : QuantizeMidiNotesTest::the_callers_list_is_only_read()
PASS   : QuantizeMidiNotesTest::invalid_arguments_are_refused()
PASS   : QuantizeMidiNotesTest::extreme_arguments_at_both_ends_of_every_range()
PASS   : QuantizeMidiNotesTest::an_empty_list_gives_an_empty_result()
PASS   : QuantizeMidiNotesTest::a_null_error_pointer_is_accepted()
PASS   : QuantizeMidiNotesTest::cleanupTestCase()
Totals: 15 passed, 0 failed, 0 skipped, 0 blacklisted, 10ms
```

Honest note on how that was reached: the **first** run of the new test failed three of its
own slots. All three were wrong expectations in the test, not in the implementation - a
start mis-transcribed in an expected list, a negative start sitting in the strength-0
"unchanged bit for bit" list (rule 3 clamps it to 0 there too, exactly as the task says),
and one case where I read `gridBeats 0.5` at 120 bpm as a 0.5 s step when it is 0.25 s.
`src/core/QuantizeMidiNotes.cpp` was never touched in between; only the test was fixed, and
the second run passed. Those three cases are still in the test, now with the correct
expected values.

### Scope

```
$ git status --porcelain
 M src/core/CMakeLists.txt
 M tests/CMakeLists.txt
?? TASKS/WP-1048-quantizenotes-pull-notes-toward.md
?? include/QuantizeMidiNotes.h
?? src/core/QuantizeMidiNotes.cpp
?? tests/src/core/QuantizeMidiNotesTest.cpp

$ git diff --stat
 src/core/CMakeLists.txt | 1 +
 tests/CMakeLists.txt    | 1 +
 2 files changed, 2 insertions(+)
```

Nothing else in the repo moved: `QuantizeNotes.h/.cpp`, its test, `NoteImport.*` and
`MidiFileReader.*` are untouched, and no `TimePos::quantize()`, `Note::quantized()`,
`PianoRoll::quantizeNotes()` or `addNoteTrack()` call appears anywhere in the new files.

### Criterion 1 - strength 1 puts every start on a grid line

`strength_one_puts_every_start_on_a_grid_line`, exact (no tolerance):

* 96 bpm, `gridBeats` 0.5 (step `0.5 * 60.0 / 96.0 = 0.3125` s): starts
  `0.2, 0.35, 0.5, 1.0, 2.0` -> `0.3125, 0.3125, 0.625, 0.9375, 1.875`, and `0.9` -> `0.9375`.
* 240 bpm, `gridBeats` 3 (step 0.75 s): `0.25, 0.5, 1.0, 1.25` -> `0.0, 0.75, 0.75, 1.5`.
* 120 bpm, `gridBeats` 1 (step 0.5 s): `0.1, 0.4, 1.3, 0.0` -> `0.0, 0.5, 1.5, 0.0`.
* A start already on a line stays: a 0.25 s step, `0.25, 0.5, 1.0` unchanged; the mid-grid
  `0.125` of that same grid is not on a line and goes up to `0.25`.
* `gridBeats` really counts beats: 120 bpm with `gridBeats` 2 is a 1 s step, so `0.75` goes
  to `1.0` - treating `gridBeats` as 2 seconds would give `0.0`.
* The step follows the tempo: `0.4` at `gridBeats` 1 goes to `0.0` at 60 bpm and to `0.5` at
  120 bpm.
* Quantizing the result again changes nothing bit for bit, and the same call twice gives the
  same bits.

### Criterion 2 - strength 0 gives the list back bit for bit

`strength_zero_changes_nothing_bit_for_bit` at 120 bpm / `gridBeats` 1, comparing
`bitPatterns(*result)` with `bitPatterns(notes)` - the `start`, `length` and `velocity`
fields as raw bits - for a list holding `0.0` lengths, a `-2.5` length, keys 0, 1, 60, 61,
126 and 127, velocities 0.0, 1.0 and 1/127, channels 0, 1, 9 and 15, and starts `0.0`,
`0.4`, `0.7`, `1.0`, `1.8`, `2.0`. A second list with the inexact `0.1`, `1/3`, `0.3` and the extremes
`1e-300`, `1e300` is likewise bit-identical. What strength 0 still does is rule 3's clamp:
`-0.4, -1000.0, 0.4, -1e-300` -> `0.0, 0.0, 0.4, 0.0`.

### Criterion 3 - a halfway start moves to the later line

`a_halfway_start_moves_to_the_later_line`, 120 bpm / `gridBeats` 2 (1 s step):
`0.5, 1.5, 2.5, -0.5` -> `1.0, 2.0, 3.0, 0.0`. `0.375` with a 0.25 s step (240 bpm,
`gridBeats` 1) -> `0.5`. `-1.5` with the 1 s step has its line at `-1.0` (never `-2.0`) and
rule 3 clamps it to `0.0`. Halfway at strength 0.25 moves toward that later line: `0.5` ->
`0.625`. Just off halfway decides the other way: `0.49` -> `0.0`, `0.51` -> `1.0`; below 0,
`-0.49` -> `0.0` and `-0.51` -> `0.0` (its line `-1.0`, clamped at every strength in
{0, 0.25, 0.5, 1}).

### Criterion 4 - intermediate strengths, and never past the line

`intermediate_strengths_move_the_exact_fraction` checks the rule-2 table (0.75 s step, all
values exact in binary) column by column against hand-written expected lists:

| start | 0.25 | 0.5 | 0.75 | 1.0 |
|---|---|---|---|---|
| 0.25 | 0.1875 | 0.125 | 0.0625 | 0.0 |
| 0.5 | 0.5625 | 0.625 | 0.6875 | 0.75 |
| 1.0 | 0.9375 | 0.875 | 0.8125 | 0.75 |
| 1.25 | 1.3125 | 1.375 | 1.4375 | 1.5 |

with strength 0 giving the starts back and strength 1 the lines. Direction both ways, exact:
a 0.5 s step, `0.625` (line 0.5) -> `0.59375` at 0.25 and `0.53125` at 0.75; `0.375` (line
0.5) -> `0.40625` at 0.25 and `0.46875` at 0.75. The non-dyadic cases use a 1e-12 tolerance,
as the task says they must: `0.4` at strength 0.3 is `0.42999999999999994` = `0.43 +- 1e-12`,
`1.3` at strength 0.5 is `1.4 +- 1e-12`.

`no_start_moves_past_its_line` sweeps two grids sets against a `lineOf()` written out in the
test. Dyadic bpm {60, 96, 120, 240} x `gridBeats` {0.5, 1, 2, 3, 4} x 9 dyadic starts x 8
dyadic strengths: the closed interval `[min(start, line), max(start, line)]` holds with **no
tolerance**. The non-dyadic sweep (bpm {100, 110, 125, 127, 99, 1e6} x `gridBeats` {0.3, 0.5,
1.0, 1.1, 7.0} x 13 starts x 7 strengths) uses the same interval widened by two ulps on each
side - enough for the last-bit rounding of rule 2's expression, far too tight for any real
overshoot. `a_step_that_is_not_exact_in_binary_is_not_exact` pins the non-dyadic step
itself: at 100 bpm the step is 0.6 s and `1.8` -> `1.7999999999999998`, asserted not equal to
`1.8` and equal, bit for bit, to `1.7999999999999998`.

### Criterion 5 - no result start is negative

`a_start_never_becomes_negative`, 120 bpm / `gridBeats` 1 (0.5 s step), starts
`-1.0, -0.4, -0.6, -0.1, 0.4` (their lines are `-1.0, -0.5, -0.5, 0.0, 0.5`):
strength 1 -> `0.0, 0.0, 0.0, 0.0, 0.5`; strength 0.5 -> `0.0, 0.0, 0.0, 0.0, 0.45`;
strength 0 -> `0.0, 0.0, 0.0, 0.0, 0.4`, all exact. Then a 7 x 5 x 4 sweep of strengths
{0, 0.05, 0.25, 0.5, 0.7, 0.75, 1} x `gridBeats` {0.25, 0.5, 1, 2, 3} x bpm {60, 96, 120,
240} over `-0.4, -1.0, -0.6, -1e-300, -1e300, -12345.6789, -0.5, -2.0`: never an error, and
no start below 0.0.

### Criterion 6 - the other fields, the order, the count, and the caller's vector

`other_fields_order_and_count_survive`: an unsorted 7-note list with a duplicate pair, keys
0/1/60/61/62/127, channels 0/1/3/9/15, a 0.0 length, a `-2.5` length and the velocity 1/127.
At 120 bpm / `gridBeats` 1 / strength 0.5 the starts come back in the input order
(`0.95, 0.05, 0.95, 0.95, 2.0, 0.0, 0.0` - the third is the *third input note*, not a
sorted one), the count is still 7, and `untouchedFields()` - `length`, `key`, `velocity`,
`channel` of every note, the doubles as raw bits - equals the input's. The two identical
input notes are still two identical output notes; `(*result)[0].start > (*result)[1].start`
and `(*result)[4].start > (*result)[5].start` keep the unsorted order visible; the `-2.5`
length and the 1/127 velocity survive bit for bit. The same call twice gives the same bits.

`the_callers_list_is_only_read`: `bitPatterns(notes)` is compared with the list taken before
the call, after a valid call and after each of the five kinds of refused call.

### Criterion 7 - the refusals, their exact messages, and their precedence

`invalid_arguments_are_refused` drives a table of 21 refused calls, one bad argument per row
with the others sane, and compares the returned message string exactly:

* check 1 `bpm`: `0.0`, `-0.0001`, `-120.0`, NaN, +inf, -inf -> `bpm must be a finite number greater than 0`
* check 2 `gridBeats`: `0.0`, `-0.5`, NaN, +inf, -inf -> `gridBeats must be a finite number greater than 0`
* check 3 `strength`: `-0.0001`, `1.0001`, `-1.0`, `50.0` (the WP-1019 percent domain, refused
  here on purpose), NaN, +inf, -inf -> `strength must be a finite number between 0 and 1`
* check 4 step: `bpm 1e-3 / gridBeats 1e306`, `1e10 / 1e307`, `1e-300 / 1e306` ->
  `grid step must be a finite number of seconds`

Precedence, spelled out as separate comparisons: a bad `bpm` with a bad `gridBeats`, a bad
`strength` *and* a NaN note still reports `bpm`; a bad `gridBeats` with a bad `strength`
reports `gridBeats`; a bad `strength` with an overflowing step reports the **strength**, not
the step (check 3 before check 4); `gridBeats = inf` reports check 2, not check 4.

Check 5 loops `NaN`, `+inf`, `-inf` over each of `start`, `length` and `velocity`, in a list
where the offending note is third -> `note 3: start, length and velocity must be finite
numbers`, and first -> `note 1: ...`, and second in a list of four -> `note 2: ...`. Two bad
notes (positions 2 and 4) name **2**, with the two fields swapped as well. A note with a
negative start, a negative length, key 999, velocity 7.5 and channel -1 is *not* an error,
and one bad note in the middle of a good list returns `std::nullopt` - no partial list.

### Criterion 8 - both ends of every range, one extreme at a time

`extreme_arguments_at_both_ends_of_every_range` (helper `refusal()` returns the message, or
`"accepted"`):

* `bpm`: `0.0` refused; `1e-300`, `1e300`, `std::numeric_limits<double>::min()` (with the
  sane `gridBeats 1e-300`), and the smallest denormal `nextafter(0.0, 1.0)` accepted.
* `gridBeats`: `0.0` refused; `1e-300` accepted; `1e306` accepted at `bpm 1.0` (step 6e307 s)
  and refused at `bpm 1e-3`; at `bpm 1e10`, `1e306` accepted (step 6e297 s) and `1e307`
  refused - the comment spells out why only check 4's order of operations overflows there,
  and that re-associated as `gridBeats * (60.0 / bpm)` the same call would give 6e298 s and
  return a list. A step that underflows to 0 (`bpm max`, `gridBeats 1e-300`) is **not**
  refused: out of scope, no message added.
* `strength`: `0.0` and `1.0` accepted; `-0.0001`, `1.0001`, `nextafter(0.0, -1.0)` and
  `nextafter(1.0, 2.0)` refused.
* Every accepted pair (11 of them, one extreme at a time) still returns a list of the right
  size, with the other fields bit-identical and every start finite and >= 0.

`an_empty_list_gives_an_empty_result`: an empty list gives an empty result, and checks 1-4
still refuse it (`bpm 0.0`, `gridBeats 0.0`, `strength -0.5`, the overflowing step).

### Criterion 9 - the error pointer

`a_null_error_pointer_is_accepted`: the four-argument call with the default left out
(`quantizeNotes(notes, 120.0, 0.5, 0.5)` -> `0.4` becomes `0.45` on the 0.25 s step), the
same call with `nullptr` passed explicitly, and `nullptr` (or nothing at all) for each of the
five refusal reasons - none of them crashes, all still return `std::nullopt`.
`an_empty_list_gives_an_empty_result` sets `*error` to `"unchanged"` and checks it is still
`"unchanged"` after a valid call with an empty list and after a valid call with notes.

### Criterion 10 - the test needs no engine, and the source stays in its lane

```
$ grep -n "Engine" tests/src/core/QuantizeMidiNotesTest.cpp; echo "grep exit=$?"
grep exit=1
$ grep -nE '#include "(QuantizeNotes|Note|MidiClip|Song|Engine)\.h"|NoteInTicks|qDebug|qInfo|qWarning|qCritical|std::cout|std::cerr|printf|puts' src/core/QuantizeMidiNotes.cpp; echo "grep exit=$?"
grep exit=1
```

Both exit 1: the test mentions no engine, and the implementation includes none of the five
forbidden headers, never names `NoteInTicks`, and contains no printing call of any kind (the
only place any of those words appears in the new files is the task-file wording quoted in
comments).

### One thing for the reviewer

The build is arm64 and GCC contracts floating-point operations (no `-ffast-math`, but the
default `-ffp-contract=fast`), so the exactness of rule 2's expression was written to survive
that: every exact (`==`) expectation in the test uses dyadic arguments, where the products and
the sum are exact and contraction cannot change a bit; everything non-dyadic is compared with a
tolerance or with `nextafter` slack, exactly as the task requires. The observed values match
the task's own worked examples bit for bit (`0.4` at strength 0.3 -> `0.42999999999999994`,
100 bpm's `1.8` -> `1.7999999999999998`).

No `PROPOSE:` - nothing outside this package needed to change.
